# Thêm board mới

Hiện firmware hỗ trợ hai board: **LCDwiki ES3C28P** (ESP32-S3, ILI9341 320×240 SPI,
cảm ứng FT6336G) và **ESP32-2432S028R / CYD** (ESP32, ILI9341, cảm ứng XPT2046).
Tài liệu này mô tả phần nào phụ thuộc phần cứng và cách thêm board.

## Yêu cầu tối thiểu

- ESP32 có BLE + NimBLE. Chip khác ESP32-S3 thêm `sdkconfig.defaults.<target>`
  (IDF tự nạp sau `sdkconfig.defaults`), xem `sdkconfig.defaults.esp32`.
- Flash ≥ 8 MB để có 2 vùng OTA (`firmware/partitions.csv`). Flash 4 MB chỉ vừa
  một vùng factory (`firmware/partitions_4mb.csv`) — mất cập nhật qua SoftAP.
- PSRAM khuyến nghị (ảnh nền động, TLS). Thiếu PSRAM thì `anim_bg` tự lùi về ảnh tĩnh.
- Màn có driver `esp_lcd` (ILI9341, ST7789, GC9A01, ST7701 RGB…). Cảm ứng không bắt buộc
  nhưng UI hiện dùng vuốt/chạm để chuyển màn.

## Phần phụ thuộc phần cứng

| File | Nội dung |
|---|---|
| `firmware/main/ui/board.h` → `board_<ten>.h` | `DISPLAY_W/H`, kích thước vật lý (mm), hướng xoay `BOARD_LCD_*`, số dòng buffer LVGL, GPIO nút. Không include header IDF — sim dùng chung. |
| `firmware/main/ui/board_<ten>.c` | Chân SPI/BL, khởi tạo panel, đèn nền LEDC. Triển khai `display.h`. |
| `firmware/main/ui/touch_<chip>.c` | Driver chip cảm ứng, triển khai `touch_hw.h` (FT6336, XPT2046 đã có). |
| `firmware/main/ui/touch_core.c` | Chung mọi board: indev LVGL, gesture, hiệu chỉnh 2 điểm lưu NVS. |
| `firmware/main/idf_component.yml` | Driver panel (`esp_lcd_ili9341`). |
| `firmware/sdkconfig.defaults` | Flash/PSRAM, console USB. |
| `firmware/main/ui/ui_navigator.c` … | Bố cục đang canh cho 320×240. |

## Các bước

1. **Header board** — tạo `firmware/main/ui/board_<ten>.h` với `DISPLAY_W/H`, `DISPLAY_MM_W/H`;
   cho `board.h` chọn theo macro:
   ```c
   #if defined(BOARD_<TEN>)
   #include "board_<ten>.h"
   #else /* ES3C28P mặc định */
   ...
   #endif
   ```
2. **Driver màn** — `board_<ten>.c` triển khai đủ hàm trong `display.h`
   (`display_init`, `display_io`, `display_panel`, `display_set_backlight`, `display_fill*`,
   `display_selftest`). Thêm driver panel vào `idf_component.yml`.
3. **Cảm ứng** — chip đã có driver thì dùng lại; chip mới viết `touch_<chip>.c` triển
   khai `touch_hw.h`: đọc mẫu thô (u, v), hệ số hiệu chỉnh mặc định và ngưỡng hợp lệ.
   `touch_core.c` lo phần còn lại.
4. **Chọn board khi build** — thêm lựa chọn vào `choice HUD_BOARD` trong
   `firmware/main/Kconfig.projbuild`, rồi nhánh trong `firmware/main/CMakeLists.txt` chọn
   `board_*.c` / `touch_*.c` và macro `BOARD_<TEN>`. Board khác chip thì thêm
   `sdkconfig.defaults.<target>`; build trong thư mục riêng, ví dụ CYD:
   `idf.py -B build_cyd -D SDKCONFIG=sdkconfig.cyd set-target esp32 build`.
5. **Rotation & màu** — `BOARD_LCD_SWAP_XY/MIRROR_X/MIRROR_Y/INVERT` trong header board,
   dùng chung cho driver panel và `lvgl_port_add_disp`. Dùng `display_selftest()` để kiểm
   offset: thiếu một dấu góc nghĩa là offset cột/hàng sai.
6. **Bố cục** — nếu độ phân giải khác 320×240, kiểm tra từng màn trong simulator:
   ```bash
   cd sim && make BOARD=<TEN> run
   ```
   Ưu tiên tính toạ độ theo `DISPLAY_W/H` thay vì thêm `#if BOARD_…` vào file UI.
7. **CI** — thêm board vào ma trận build trong `.github/workflows/ci.yml`.
8. **README** — thêm dòng vào bảng "Phần cứng hỗ trợ", kèm link mua / schematic và ảnh thực tế.

## Checklist PR board mới

- [ ] `idf.py build` sạch cho board mới **và** ES3C28P
- [ ] `test/host/run.sh` pass
- [ ] Ảnh chụp: màn dẫn đường, cảnh báo, đồng hồ, cài đặt trên phần cứng thật
- [ ] Chạm / vuốt / hiệu chỉnh hoạt động
- [ ] Đèn nền điều chỉnh được, màn tắt khi idle
- [ ] OTA qua SoftAP thành công (bảng phân vùng hợp lệ)
