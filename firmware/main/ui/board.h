#pragma once

/* Chọn header board theo macro BOARD_<TEN> (firmware: CMakeLists theo
 * CONFIG_HUD_BOARD_*; simulator: make BOARD=<TEN>).
 *
 * Chỉ chứa độ phân giải, hướng xoay và vài hằng phần cứng, không kéo theo
 * header nào của ESP-IDF — nhờ vậy simulator SDL trên máy tính dùng chung
 * được file này.
 */

#if defined(BOARD_CYD_2432S028)
#include "board_cyd_2432s028.h"
#else /* ES3C28P mặc định */
#include "board_es3c28p.h"
#endif
