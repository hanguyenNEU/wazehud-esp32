#pragma once

/* ESP32-2432S028R ("Cheap Yellow Display") — ESP32-WROOM-32 4 MB flash, không
 * PSRAM, màn 2.8" SPI (HSPI) ILI9341 hoặc ST7789, cảm ứng điện trở XPT2046 (VSPI riêng).
 * Panel gốc 240×320 dựng đứng, xoay ngang thành 320×240.
 */

#define DISPLAY_W 320
#define DISPLAY_H 240
#define DISPLAY_MM_W 57.6f
#define DISPLAY_MM_H 43.2f

/* Hướng xoay/đảo màu phụ thuộc chip màn (ILI9341 hay ST7789 tuỳ lô hàng) —
   board_cyd_2432s028.c đọc ID lúc khởi động rồi chọn, xem display_rotation(). */

/* Không PSRAM, SRAM trong eo hẹp (BLE + WiFi + LVGL): băng vẽ 10 dòng,
   2 buffer × 6,4 KB. */
#define BOARD_LVGL_BUF_LINES 10

/* Board chỉ có nút BOOT (GPIO0, kéo lên sẵn) — sau khi boot dùng như nút KEY. */
#define BOARD_BTN_GPIO 0

/* Cảm ứng điện trở vuốt kém: thêm 2 nút cạnh (trái → MENU, phải → dẫn đường),
   xem ui_side_buttons.h. */
#define BOARD_SIDE_BUTTONS 1
