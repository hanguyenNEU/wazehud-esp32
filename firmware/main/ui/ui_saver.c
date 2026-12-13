#include "board.h"
#include "ui_saver.h"

#include "lvgl.h"
#include <stdio.h>

LV_FONT_DECLARE(font_circle_100)
LV_FONT_DECLARE(font_vn_22)

static lv_obj_t *root, *hh, *mm, *colon, *note;
static int shown_hour = -2, shown_minute = -2, shown_idle = -1;
static bool shown_on = false;

/* Đèn nền đã rất tối (screen_power) nên chữ để sáng vừa, không trắng gắt. */
#define SAVER_TEXT  0xB0B0B0
#define SAVER_DIM   0x808080
#define SAVER_WARN  0xFF453A

void ui_saver_create(void)
{
    if (root) return;
    /* Con trực tiếp của screen (không phải layer_top) để snapshot của sim chụp
       được; move_foreground khi bật để che cả status_root + nút cạnh. */
    root = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, DISPLAY_W, DISPLAY_H);
    lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(root, 14, 0);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    /* Không bắt chạm: contact đầu tiên do screen_power đánh thức + consume. */
    lv_obj_remove_flag(root, LV_OBJ_FLAG_CLICKABLE);

    /* Font số lớn không có ":" → giờ · 2 chấm · phút, như đồng hồ màn chờ. */
    lv_obj_t *clock = lv_obj_create(root);
    lv_obj_remove_style_all(clock);
    lv_obj_set_size(clock, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(clock, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clock, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(clock, 8, 0);
    hh = lv_label_create(clock);
    lv_obj_set_style_text_font(hh, &font_circle_100, 0);
    lv_obj_set_style_text_color(hh, lv_color_hex(SAVER_TEXT), 0);
    colon = lv_obj_create(clock);
    lv_obj_remove_style_all(colon);
    lv_obj_set_size(colon, 10, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(colon, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(colon, 20, 0);
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *dot = lv_obj_create(colon);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 10, 10);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(SAVER_TEXT), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    }
    mm = lv_label_create(clock);
    lv_obj_set_style_text_font(mm, &font_circle_100, 0);
    lv_obj_set_style_text_color(mm, lv_color_hex(SAVER_TEXT), 0);

    note = lv_label_create(root);
    lv_obj_set_style_text_font(note, &font_vn_22, 0);
    lv_obj_set_style_text_color(note, lv_color_hex(SAVER_DIM), 0);
    lv_label_set_text(note, "");

    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

void ui_saver_update(bool on, int hour, int minute, int idle_min)
{
    if (!root) return;
    if (on != shown_on) {
        shown_on = on;
        if (on) {
            lv_obj_remove_flag(root, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(root);
        } else {
            lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
        }
        shown_hour = shown_minute = -2;
        shown_idle = -1;
    }
    if (!on) return;

    if (hour != shown_hour || minute != shown_minute) {
        shown_hour = hour;
        shown_minute = minute;
        char buf[4];
        if (hour < 0 || minute < 0) {
            lv_label_set_text(hh, "--");
            lv_label_set_text(mm, "--");
        } else {
            snprintf(buf, sizeof(buf), "%02d", hour % 100);
            lv_label_set_text(hh, buf);
            snprintf(buf, sizeof(buf), "%02d", minute % 100);
            lv_label_set_text(mm, buf);
        }
    }
    if (idle_min != shown_idle) {
        shown_idle = idle_min;
        char buf[64];
        bool warn = idle_min >= UI_SAVER_WARN_MIN;
        if (warn)
            snprintf(buf, sizeof(buf), "Nguồn bật %d phút · kiểm tra OBD", idle_min);
        else
            snprintf(buf, sizeof(buf), "Không lái %d phút", idle_min);
        lv_label_set_text(note, buf);
        lv_obj_set_style_text_color(note, lv_color_hex(warn ? SAVER_WARN : SAVER_DIM), 0);
    }
}
