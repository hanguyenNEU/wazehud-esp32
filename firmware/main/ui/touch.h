#pragma once

/* Cảm ứng của board đang build — đăng ký pointer indev cho LVGL + nguồn mẫu
 * cho gesture classifier (ui_input). Phần chung nằm ở touch_core.c, phần đọc
 * chip ở touch_<chip>.c (xem touch_hw.h). */
void touch_init(void);

/* Nạp phép hiệu chỉnh đã lưu trong NVS (nếu hợp lệ) và tạo task hiệu chỉnh
   nền. PHẢI gọi SAU khi đã unlock lvgl_port ở app_main — hàm này tự khoá/mở
   lvgl_port theo từng bước, gọi từ trong 1 khối lock() đang giữ sẵn sẽ làm
   treo tác vụ vẽ nền. */
void touch_calibrate_if_needed(void);

/* Yêu cầu hiệu chỉnh lại — an toàn gọi từ bất kỳ đâu (chỉ set 1 cờ, một
   task nền riêng sẽ chạy hiệu chỉnh). Tự động kích hoạt khi giữ tay chạm
   liên tục ≥3s ở bất kỳ đâu trên màn (classifier của ui_input quyết) — cố
   tình dùng THỜI GIAN giữ tay thay vì vị trí, vì lúc cần hiệu chỉnh lại thì
   toạ độ đang tính ra có thể sai hoàn toàn, không thể dựa vào nó để bấm nút. */
void touch_request_recalibrate(void);
