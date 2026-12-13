#pragma once

/* Giao diện giữa touch_core.c (state machine indev, hiệu chỉnh, NVS) và
 * driver chip cảm ứng của từng board (touch_ft6336.c, touch_xpt2046.c).
 *
 * Driver trả toạ độ thô (u, v) đã chọn trục: screen_x = a*u + b,
 * screen_y = c*v + d. Hệ số mặc định và ngưỡng hợp lệ do driver cung cấp vì
 * mỗi chip có thang đo khác nhau (FT6336 ra pixel, XPT2046 ra ADC 12-bit).
 */

#include <stdbool.h>

typedef enum {
    TOUCH_SAMPLE_TOUCH = 0,
    TOUCH_SAMPLE_RELEASE,
    TOUCH_SAMPLE_ERROR,
} touch_sample_t;

typedef struct {
    float a, b, c, d;
} touch_cal_t;

typedef struct {
    const char *name;
    touch_cal_t cal_default;
    /* |a|, |c| hợp lệ trong [scale_min, scale_max] — ngoài khoảng là bản
       hiệu chỉnh hỏng/cũ hoặc của board khác. */
    float scale_min, scale_max;
    /* Hai điểm hiệu chỉnh phải cách nhau ít nhất bấy nhiêu đơn vị thô. */
    int cal_min_span;
} touch_hw_info_t;

/* Khởi tạo bus + chip. false = không có cảm ứng (UI vẫn chạy). */
bool touch_hw_init(void);
const touch_hw_info_t *touch_hw_info(void);

/* Đọc 1 mẫu. Không sleep, chạy được trong LVGL task. */
touch_sample_t touch_hw_read(int *u, int *v);

/* Có cần đọc bus ở lượt này không (theo chân ngắt). Đang giữ tay luôn đọc. */
bool touch_hw_should_read(bool pressed);
