/* Cảm ứng điện dung FT6336G của ES3C28P (I2C).
 *
 *   - FT6336 báo số điểm chạm đáng tin nên nhả ngay ở mẫu no-touch đầu tiên
 *     (debounce cũ làm mỗi lần bấm trễ ~70ms).
 *   - 2 điểm chạm (thường là điểm ma do nhiễu trên xe): lấy điểm đầu, không
 *     hủy contact.
 *   - Chân INT (IO17, theo BSP/ESPHome của ES3C28P): chỉ đọc I2C khi có ngắt
 *     hoặc đang giữ tay; vẫn quét dự phòng thưa để không mất chạm nếu INT
 *     không hoạt động như mong đợi.
 *   - Timeout I2C truyền thẳng 20ms.
 */

#include "touch_hw.h"

#include "board.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdatomic.h>

#define TOUCH_I2C_PORT I2C_NUM_0
#define TOUCH_SDA 16
#define TOUCH_SCL 15
#define TOUCH_RST 18
#define TOUCH_INT 17
#define TOUCH_ADDR 0x38

#define TOUCH_IDLE_POLL_TICKS 6 /* không có INT: vẫn đọc dự phòng mỗi ~90ms */

static const char *TAG = "ft6336";
static i2c_master_dev_handle_t touch_dev;

/* FT6336G luôn báo theo mặt phẳng portrait gốc 240×320 → swap trục: u = raw_y,
   v = raw_x. Mặc định đo trên board thật (repo esphome-es3c28p-light-panel),
   cùng cấu hình màn swap_xy + mirror_x + mirror_y như main.c: touch cần swap
   + mirror_x, KHÔNG mirror_y. Bản cũ lật cả Y nên bấm lệch dọc (vuốt ngang
   vẫn đúng). Raw đã là pixel nên scale hợp lệ quanh 1. */
static const touch_hw_info_t info = {
    .name = "FT6336G",
    .cal_default = {-1.0f, (float)(DISPLAY_W - 1), 1.0f, 0.0f},
    .scale_min = 0.7f,
    .scale_max = 1.4f,
    .cal_min_span = 40,
};

const touch_hw_info_t *touch_hw_info(void) { return &info; }

static esp_err_t read_regs(uint8_t reg, uint8_t *data, size_t length)
{
    if (!touch_dev) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(touch_dev, &reg, 1, data, length, 20);
}

touch_sample_t touch_hw_read(int *u, int *v)
{
    uint8_t data[5];
    if (read_regs(0x02, data, sizeof(data)) != ESP_OK) return TOUCH_SAMPLE_ERROR;
    uint8_t points = data[0] & 0x0F;
    if (points == 0 || points > 2) return TOUCH_SAMPLE_RELEASE; /* >2: giá trị rác */
    /* Cờ sự kiện điểm 1: 1 = lift up — coi như đã nhả. */
    if ((data[1] >> 6) == 1) return TOUCH_SAMPLE_RELEASE;
    *v = ((data[1] & 0x0F) << 8) | data[2];
    *u = ((data[3] & 0x0F) << 8) | data[4];
    return TOUCH_SAMPLE_TOUCH;
}

/* ---- Ngắt INT ---- */

static _Atomic bool int_pending;
static bool int_ok;

static void IRAM_ATTR touch_int_isr(void *arg)
{
    (void)arg;
    int_pending = true;
}

static void int_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << TOUCH_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    if (gpio_config(&io) != ESP_OK) return;
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return; /* đã cài: dùng chung */
    int_ok = gpio_isr_handler_add(TOUCH_INT, touch_int_isr, NULL) == ESP_OK;
    ESP_LOGI(TAG, "INT IO%d %s", TOUCH_INT, int_ok ? "bật" : "lỗi — chỉ polling");
}

bool touch_hw_should_read(bool pressed)
{
    static int idle_ticks;
    if (!int_ok || pressed) { idle_ticks = 0; return true; }
    bool hit = atomic_exchange(&int_pending, false) || gpio_get_level(TOUCH_INT) == 0;
    if (hit || ++idle_ticks >= TOUCH_IDLE_POLL_TICKS) { idle_ticks = 0; return true; }
    return false;
}

bool touch_hw_init(void)
{
    /* IDF 6.x: driver I2C legacy (i2c_param_config + i2c_driver_install)
       đã bị gỡ, chuyển sang API bus/device mới. */
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = TOUCH_I2C_PORT,
        .sda_io_num = TOUCH_SDA,
        .scl_io_num = TOUCH_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus = NULL;
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
    if (err == ESP_OK) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = TOUCH_ADDR,
            .scl_speed_hz = 400000,
        };
        err = i2c_master_bus_add_device(bus, &dev_cfg, &touch_dev);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C touch init lỗi: %s", esp_err_to_name(err));
        return false;
    }

    gpio_config_t rst = {
        .pin_bit_mask = 1ULL << TOUCH_RST,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&rst));
    gpio_set_level(TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    uint8_t chip = 0;
    bool ok = read_regs(0xA8, &chip, 1) == ESP_OK;
    ESP_LOGI(TAG, "chip id 0x%02x", chip);
    if (ok) int_init();
    return ok;
}
