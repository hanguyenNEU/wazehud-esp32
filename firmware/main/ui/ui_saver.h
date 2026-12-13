#pragma once

#include <stdbool.h>

/* Màn chờ khi hết "Tắt màn" (screen_power dim): thay vì tắt hẳn đèn nền, màn
 * để rất tối và chỉ hiện đồng hồ + số phút đã chờ — nhìn là biết HUD vẫn còn
 * nguồn. HUD lẽ ra mất điện ~20 phút sau tắt máy; quá UI_SAVER_WARN_MIN phút
 * vẫn sáng thì dòng chữ chuyển đỏ (nguồn OBD có thể lỗi, hao ắc quy).
 * Con của screen, đưa lên trên cùng khi bật nên che mọi màn. Gọi trong LVGL context. */

#define UI_SAVER_WARN_MIN 30

void ui_saver_create(void);

/* on: đang dim. hour/minute < 0: chưa biết giờ. idle_min: số phút từ lần lái
   cuối (mốc dim). Gọi mỗi tick; chỉ vẽ lại khi giá trị đổi. */
void ui_saver_update(bool on, int hour, int minute, int idle_min);
