/* Phần chung của cảm ứng — pointer indev cho LVGL + nguồn mẫu cho gesture
 * classifier (ui_input). Đọc chip đi qua touch_hw.h.
 *
 * §4 kế hoạch UI:
 *   - Kết quả đọc phân biệt TOUCH/RELEASE/ERROR. Lỗi ngắn giữ contact
 *     (không tạo UP giả); lỗi liên tục ≥150ms hủy contact và suppress tới
 *     release thật. Nhả ngay ở mẫu no-touch đầu tiên — driver nào cần chống
 *     dội (XPT2046) thì tự lọc trước khi báo RELEASE.
 *   - Chỉ đọc bus khi chân ngắt báo hoặc đang giữ tay (touch_hw_should_read);
 *     driver tự quét dự phòng thưa nếu ngắt không hoạt động như mong đợi.
 *   - Calibration là owner ĐỘC QUYỀN của bus: mode được công bố (qua
 *     ui_router) TRƯỚC khi task đọc raw; mutex chờ giao dịch đang chạy;
 *     LVGL read_cb dừng đọc bus trong lúc đó.
 *   - Giữ tay 3s để phục hồi giờ do classifier quyết (raw displacement nhỏ,
 *     chưa bị claim) — không còn logic long-press trong driver.
 *   - Không sleep trong read_cb.
 */

#include "touch.h"
#include "touch_hw.h"

#include "ui_system.h"
#include "ui_input.h"
#include "ui_router.h"
#include "board.h"
#include "display.h"

#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>

#define TOUCH_READ_PERIOD_MS 15 /* chu kỳ đọc indev; LVGL mặc định 33ms quá thưa cho vuốt */

/* Bật khi cần soi toạ độ trên máy — mặc định tắt để không spam log. */
#define TOUCH_DEBUG 0

#define CAL_ERROR_MS 150    /* lỗi liên tục → hủy contact */
#define CAL_TAP_TIMEOUT_MS 30000 /* deadline mỗi điểm */

static const char *TAG = "touch";
static SemaphoreHandle_t bus_mutex;
static bool ready;
static const touch_hw_info_t *hw;

/* Calibration task là owner độc quyền khi đang đọc bus. */
static _Atomic bool cal_active;

/* Mapping: screen_x = cal.a * u + cal.b ; screen_y = cal.c * v + cal.d.
   Trục (u, v) và hệ số mặc định do driver chọn (touch_hw_info). Hệ số luôn
   theo hướng KHÔNG lật; xoay 180° (display_flipped) lật sau khi map. */
static touch_cal_t cal;
static _Atomic bool recal_flag;

#define CAL_NVS_NS "touch_cal"
#define CAL_NVS_KEY "abcd"

static bool cal_load(touch_cal_t *out)
{
    nvs_handle_t h;
    if (nvs_open(CAL_NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sz = sizeof(*out);
    esp_err_t err = nvs_get_blob(h, CAL_NVS_KEY, out, &sz);
    nvs_close(h);
    return err == ESP_OK && sz == sizeof(*out);
}

static bool cal_save(const touch_cal_t *in)
{
    nvs_handle_t h;
    if (nvs_open(CAL_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(h, CAL_NVS_KEY, in, sizeof(*in));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

/* Hệ số đã lưu phải cùng hướng với mặc định và scale trong khoảng driver
   cho phép. Lệch thế là bản hiệu chỉnh hỏng/cũ — bỏ, dùng mặc định. */
static bool cal_plausible(const touch_cal_t *c)
{
    if (!isfinite(c->a) || !isfinite(c->b) || !isfinite(c->c) || !isfinite(c->d))
        return false;
    const touch_cal_t *def = &hw->cal_default;
    if ((c->a < 0) != (def->a < 0) || (c->c < 0) != (def->c < 0))
        return false;
    float sa = fabsf(c->a), sc = fabsf(c->c);
    return sa > hw->scale_min && sa < hw->scale_max
        && sc > hw->scale_min && sc < hw->scale_max;
}

static void map_point(int u, int v, int *x, int *y)
{
    *x = (int)lroundf(cal.a * (float)u + cal.b);
    *y = (int)lroundf(cal.c * (float)v + cal.d);
    if (display_flipped()) {
        *x = DISPLAY_W - 1 - *x;
        *y = DISPLAY_H - 1 - *y;
    }
    if (*x < 0) *x = 0;
    if (*x >= DISPLAY_W) *x = DISPLAY_W - 1;
    if (*y < 0) *y = 0;
    if (*y >= DISPLAY_H) *y = DISPLAY_H - 1;
}

/* ---- Trạng thái read_cb ---- */

static struct {
    bool pressed;
    bool suppressed;      /* sau CANCEL: chặn mọi thứ tới release thật */
    int release_streak;   /* số mẫu no-touch liên tiếp */
    int64_t error_since_us;
    lv_point_t last_point;
} tc;

static uint32_t sample_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void feed_gesture(gesture_event_t event, int x, int y, int raw_x, int raw_y)
{
    gesture_sample_t s = {
        .event = event,
        .time_ms = sample_ms(),
        .x = x, .y = y,
        .raw_x = raw_x, .raw_y = raw_y,
        .in_edge = x <= ui_input_edge_width() || x >= DISPLAY_W - ui_input_edge_width(),
    };
    ui_input_feed(&s);
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;

    if (cal_active || ui_router_input_locked()) {
        /* Calibration/special mode sở hữu bus — indev chỉ báo nhả, không đọc. */
        data->point = tc.last_point;
        data->state = LV_INDEV_STATE_RELEASED;
        if (tc.pressed)
            feed_gesture(GESTURE_EVENT_CANCEL, tc.last_point.x, tc.last_point.y, -1, -1);
        tc.pressed = false;
        tc.suppressed = true;
        tc.release_streak = 0;
        return;
    }

    /* Không có ngắt và không giữ tay: khỏi chiếm bus trong LVGL task. */
    if (ready && !touch_hw_should_read(tc.pressed || tc.suppressed)) {
        data->point = tc.last_point;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    int raw_x = 0, raw_y = 0;
    touch_sample_t s = ready ? touch_hw_read(&raw_x, &raw_y) : TOUCH_SAMPLE_ERROR;
    int64_t now = esp_timer_get_time();
    int x = 0, y = 0;
    if (s == TOUCH_SAMPLE_TOUCH) map_point(raw_x, raw_y, &x, &y);

    switch (s) {
    case TOUCH_SAMPLE_TOUCH: {
        tc.release_streak = 0;
        if (tc.suppressed) {
            data->point = tc.last_point;
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        }
        tc.error_since_us = -1;
        if (!tc.pressed) {
            tc.pressed = true;
            tc.release_streak = 0;
            feed_gesture(GESTURE_EVENT_DOWN, x, y, raw_x, raw_y);
#if TOUCH_DEBUG
            ESP_LOGI(TAG, "press x=%d y=%d (raw %d,%d)", x, y, raw_x, raw_y);
#endif
        } else {
            feed_gesture(GESTURE_EVENT_MOVE, x, y, raw_x, raw_y);
        }
        tc.last_point.x = x;
        tc.last_point.y = y;
        data->point = tc.last_point;
        data->state = LV_INDEV_STATE_PRESSED;
        return;
    }

    case TOUCH_SAMPLE_RELEASE: {
        tc.error_since_us = -1;
        tc.release_streak = 0;
        if (tc.suppressed) {
            /* Suppression kết thúc ở lần nhả thật đầu tiên. */
            tc.suppressed = false;
            tc.pressed = false;
        } else if (tc.pressed) {
            tc.pressed = false;
            feed_gesture(GESTURE_EVENT_UP, tc.last_point.x, tc.last_point.y, -1, -1);
#if TOUCH_DEBUG
            ESP_LOGI(TAG, "release x=%d y=%d", tc.last_point.x, tc.last_point.y);
#endif
        }
        data->point = tc.last_point;
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }

    case TOUCH_SAMPLE_ERROR:
    default: {
        tc.release_streak = 0;
        if (tc.pressed && !tc.suppressed) {
            if (tc.error_since_us < 0) tc.error_since_us = now;
            else if (now - tc.error_since_us >= CAL_ERROR_MS * 1000) {
                /* Lỗi liên tục: hủy contact, chặn tới release thật. */
                tc.pressed = false;
                tc.suppressed = true;
                tc.release_streak = 0;
                feed_gesture(GESTURE_EVENT_CANCEL, tc.last_point.x, tc.last_point.y,
                             -1, -1);
            }
        }
        /* Lỗi ngắn: giữ contact — không tạo UP. */
        data->point = tc.last_point;
        data->state = tc.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
        return;
    }
    }
}

/* ---- Hiệu chỉnh 2 điểm ---- */

static void cal_show(const char *msg, int x, int y)
{
    if (lvgl_port_lock(100)) {
        ui_show_touch_cal(msg, x, y);
        lvgl_port_unlock();
    }
}

static void cal_hide(void)
{
    if (lvgl_port_lock(100)) {
        ui_hide_touch_cal();
        lvgl_port_unlock();
    }
}

/* Đợi 1 chạm trong deadline; hết giờ trả false. Nhả hẳn tay trước khi về. */
static bool wait_for_tap(int *out_u, int *out_v)
{
    int64_t deadline = esp_timer_get_time() + (int64_t)CAL_TAP_TIMEOUT_MS * 1000;
    int u = 0, v = 0;

    for (;;) {
        touch_sample_t s = touch_hw_read(&u, &v);
        if (s == TOUCH_SAMPLE_TOUCH) break;
        if (esp_timer_get_time() > deadline) return false;
        vTaskDelay(pdMS_TO_TICKS(15));
    }

    long su = 0, sv = 0;
    int n = 0;
    for (int i = 0; i < 10; ++i) {
        int ru, rv;
        if (touch_hw_read(&ru, &rv) == TOUCH_SAMPLE_TOUCH) { su += ru; sv += rv; n++; }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    *out_u = n ? (int)(su / n) : u;
    *out_v = n ? (int)(sv / n) : v;

    int released_streak = 0;
    int ru, rv;
    while (released_streak < 4) {
        if (esp_timer_get_time() > deadline) return false;
        touch_sample_t s = touch_hw_read(&ru, &rv);
        released_streak = (s == TOUCH_SAMPLE_RELEASE) ? released_streak + 1 : 0;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    return true;
}

static bool cal_valid(const touch_cal_t *c, int u1, int v1, int u2, int v2)
{
    if (!isfinite(c->a) || !isfinite(c->b) || !isfinite(c->c) || !isfinite(c->d))
        return false;
    /* Scale hợp lý: 0.02..50 px/raw — ngoài khoảng là nhiễu hoặc chạm nhầm. */
    if (fabsf(c->a) < 0.02f || fabsf(c->a) > 50.0f) return false;
    if (fabsf(c->c) < 0.02f || fabsf(c->c) > 50.0f) return false;
    /* Hai điểm quá gần: phép nội suy không đáng tin — phải retry. */
    if (abs(u2 - u1) < hw->cal_min_span || abs(v2 - v1) < hw->cal_min_span) return false;
    /* Cùng ngưỡng với lúc nạp NVS — không lưu thứ lần boot sau sẽ bỏ. */
    return cal_plausible(c);
}

#define CAL_MARGIN 40

static void run_calibration(void)
{
    ESP_LOGI(TAG, "Bắt đầu hiệu chỉnh cảm ứng 2 điểm");
    const int tx1 = CAL_MARGIN, ty1 = CAL_MARGIN;
    const int tx2 = DISPLAY_W - CAL_MARGIN, ty2 = DISPLAY_H - CAL_MARGIN;

    /* Công bố mode CALIBRATION TRƯỚC khi đọc raw — LVGL read_cb thấy
       input_locked và ngừng đọc bus. Đợi tới khi router đã chuyển mode. */
    if (!lvgl_port_lock(1000)) return;
    if (ui_router_mode() != UI_MODE_NORMAL) {
        lvgl_port_unlock();
        return;
    }
    ui_router_set_mode(UI_MODE_CALIBRATION);
    /* Outside event dispatch, under the LVGL lock: publish before bus handoff. */
    ui_router_process();
    lvgl_port_unlock();

    /* Chờ giao dịch đang chạy dở (nếu có) kết thúc, rồi sở hữu bus. */
    xSemaphoreTake(bus_mutex, portMAX_DELAY);
    atomic_store(&cal_active, true);

    bool ok = false;
    int u1 = 0, v1 = 0, u2 = 0, v2 = 0;
    for (int attempt = 0; attempt < 3 && !ok; ++attempt) {
        cal_show("Chạm vào chấm xanh (1/2)", tx1, ty1);
        if (!wait_for_tap(&u1, &v1)) {
            ESP_LOGW(TAG, "hết giờ điểm 1 — giữ hệ số cũ");
            break;
        }
        cal_show("Chạm vào chấm xanh (2/2)", tx2, ty2);
        if (!wait_for_tap(&u2, &v2)) {
            ESP_LOGW(TAG, "hết giờ điểm 2 — giữ hệ số cũ");
            break;
        }
        cal_hide();

        /* Chấm vẽ theo toạ độ logic; hệ số giải theo toạ độ vật lý (chưa
           lật) để map_point lật đúng một lần. */
        bool flip = display_flipped();
        float px1 = flip ? DISPLAY_W - 1 - tx1 : tx1, py1 = flip ? DISPLAY_H - 1 - ty1 : ty1;
        float px2 = flip ? DISPLAY_W - 1 - tx2 : tx2, py2 = flip ? DISPLAY_H - 1 - ty2 : ty2;
        touch_cal_t c = cal;
        if (u2 != u1) {
            c.a = (px2 - px1) / (float)(u2 - u1);
            c.b = px1 - c.a * u1;
        }
        if (v2 != v1) {
            c.c = (py2 - py1) / (float)(v2 - v1);
            c.d = py1 - c.c * v1;
        }
        if (!cal_valid(&c, u1, v1, u2, v2)) {
            ESP_LOGW(TAG, "điểm chạm không hợp lệ — thử lại");
            cal_show("Điểm quá gần hoặc nhiễu — thử lại", tx1, ty1);
            vTaskDelay(pdMS_TO_TICKS(800));
            continue;
        }
        /* Apply ĐỦ bộ hệ số sau khi hợp lệ. NVS lỗi phải báo, RAM vẫn dùng. */
        cal = c;
        if (!cal_save(&c)) {
            ESP_LOGE(TAG, "không ghi NVS được hiệu chỉnh mới");
            cal_show("Không lưu được — chỉ dùng phiên này", DISPLAY_W / 2, DISPLAY_H / 2);
            vTaskDelay(pdMS_TO_TICKS(1500));
        }
        ok = true;
        ESP_LOGI(TAG, "Hiệu chỉnh xong: raw1=(%d,%d) raw2=(%d,%d) -> a=%.4f b=%.2f c=%.4f d=%.2f",
                 u1, v1, u2, v2, c.a, c.b, c.c, c.d);
    }

    /* Nhả bus, trả input cho LVGL, về màn trước. */
    atomic_store(&cal_active, false);
    xSemaphoreGive(bus_mutex);
    if (lvgl_port_lock(0)) {
        ui_hide_touch_cal();
        tc.suppressed = true;
        tc.pressed = false;
        tc.release_streak = 0;
        ui_router_return_from_calibration();
        lvgl_port_unlock();
    }
}

static void calibration_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (atomic_exchange(&recal_flag, false)) {
            run_calibration();
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

void touch_request_recalibrate(void)
{
    recal_flag = true;
}

void touch_calibrate_if_needed(void)
{
    if (!ready) return;
    if (!lvgl_port_lock(0)) return;
    /* Không ép hiệu chỉnh lần đầu: mapping mặc định của driver đã đo trên
       board thật. Bản lưu chỉ dùng khi cùng hướng với mặc định. */
    touch_cal_t stored;
    if (cal_load(&stored) && cal_plausible(&stored)) {
        cal = stored;
        ESP_LOGI(TAG, "Đã nạp hiệu chỉnh: a=%.4f b=%.2f c=%.4f d=%.2f",
                 cal.a, cal.b, cal.c, cal.d);
    } else {
        cal = hw->cal_default;
        ESP_LOGI(TAG, "Dùng mapping mặc định (không có/bỏ hiệu chỉnh đã lưu)");
    }
    lvgl_port_unlock();
    if (xTaskCreate(calibration_task, "touch_cal", 4096, NULL, 3, NULL) != pdPASS)
        ESP_LOGE(TAG, "Không tạo được task hiệu chỉnh");
}

void touch_init(void)
{
    hw = touch_hw_info();
    cal = hw->cal_default;
    tc.error_since_us = -1;

    ready = touch_hw_init();
    ESP_LOGI(TAG, "%s %s", hw->name, ready ? "sẵn sàng" : "không phản hồi");
    if (!ready) return;

    bus_mutex = xSemaphoreCreateMutex();
    if (!bus_mutex) {
        ready = false;
        return;
    }

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, read_cb);
    lv_timer_set_period(lv_indev_get_read_timer(indev), TOUCH_READ_PERIOD_MS);
    ui_input_init(indev);
}
