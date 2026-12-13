#include "ui_side_buttons.h"

#include "board.h"
#include "ui_router.h"

#define BTN_W   30
#define BTN_H   120
#define BTN_HIT 14 /* nới vùng chạm ra ngoài phần vẽ — màng điện trở lệch vài px */

static lv_obj_t *buttons[2];

static void click_cb(lv_event_t *e)
{
    ui_screen_t target = (ui_screen_t)(intptr_t)lv_event_get_user_data(e);
    ui_router_request_screen(target);
}

/* Ẩn khi đang hiệu chỉnh/OTA/cấu hình WiFi hoặc trên màn Chuyến đi (đã có
   nút Menu riêng và nội dung sát hai mép) — không che UI hay bấm xuyên mode. */
static void mode_cb(lv_timer_t *timer)
{
    (void)timer;
    ui_screen_t scr = ui_router_screen();
    bool show = ui_router_mode() == UI_MODE_NORMAL && scr != UI_SCREEN_TRIP;
    for (int i = 0; i < 2; ++i) {
        if (show) lv_obj_remove_flag(buttons[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(buttons[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *make_button(lv_obj_t *parent, lv_align_t align, const char *symbol,
                             ui_screen_t target)
{
    lv_obj_t *btn = lv_button_create(parent);
    /* Chỉ hiện icon — khung/nền che mất nội dung màn. Bấm thì icon mờ đi
       để biết đã nhận. PHẢI gọi trước set_size/align: remove_style_all xoá
       cả kích thước/vị trí (đều là style cục bộ). */
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, BTN_W, BTN_H);
    lv_obj_align(btn, align, 0, 0);
    lv_obj_set_ext_click_area(btn, BTN_HIT);
    lv_obj_set_style_opa(btn, LV_OPA_50, LV_STATE_PRESSED);
    lv_obj_add_event_cb(btn, click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)target);

    lv_obj_t *label = lv_label_create(btn);
    lv_label_set_text(label, symbol);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_set_style_text_opa(label, LV_OPA_70, 0);
    lv_obj_center(label);
    return btn;
}

void ui_side_buttons_create(void)
{
    if (buttons[0]) return;
    lv_obj_t *parent = ui_router_root(UI_ROOT_STATUS);
    buttons[0] = make_button(parent, LV_ALIGN_LEFT_MID, LV_SYMBOL_LIST, UI_SCREEN_MENU);
    buttons[1] = make_button(parent, LV_ALIGN_RIGHT_MID, LV_SYMBOL_GPS, UI_SCREEN_NAV);
    lv_timer_create(mode_cb, 200, NULL);
}
