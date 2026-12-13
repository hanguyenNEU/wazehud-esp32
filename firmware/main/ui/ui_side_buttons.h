#pragma once

/* Hai nút cạnh màn thay cho vuốt — cho board cảm ứng điện trở (CYD) vuốt kém.
 * Trái: luôn về MENU. Phải: luôn về dẫn đường (NAV). Nằm trên status_root nên
 * system_root (hiệu chỉnh/OTA) vẫn phủ lên trên; tự ẩn khi mode khác NORMAL.
 * Gọi trong LVGL context, sau ui_create(). */
void ui_side_buttons_create(void);
