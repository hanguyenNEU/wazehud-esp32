#pragma once

/* LCDwiki ES3C28P — ILI9341V 2.8", SPI 4 dây, cảm ứng FT6336G.
 * Panel gốc 240×320 dựng đứng, xoay sang nằm ngang thành 320×240.
 */

#define DISPLAY_W 320
#define DISPLAY_H 240
/* Vùng hiển thị hiệu quả theo tài liệu: 43,20 x 57,60 mm ở chiều dọc,
   xoay ngang thành 57,60 x 43,20. Bước điểm ảnh 0,18 mm → 141 PPI. */
#define DISPLAY_MM_W 57.6f
#define DISPLAY_MM_H 43.2f

/* Native theo BSP: 240×320, inverted, mirror_x=true. Landscape 90° theo
   esp_lvgl_port từ base đó là swap_xy=true + mirror cả hai trục. Driver
   panel và lvgl_port_add_disp phải dùng cùng bộ giá trị này. */
#define BOARD_LCD_SWAP_XY  1
#define BOARD_LCD_MIRROR_X 1
#define BOARD_LCD_MIRROR_Y 1
#define BOARD_LCD_INVERT   1

/* Băng vẽ LVGL (dòng): 320×40×2 = 25 KB mỗi buffer, nằm gọn SRAM trong. */
#define BOARD_LVGL_BUF_LINES 40

/* Nút KEY của board; GPIO0 để dành cho chế độ nạp. */
#define BOARD_BTN_GPIO 14
