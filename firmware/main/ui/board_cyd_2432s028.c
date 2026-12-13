/* ESP32-2432S028R ("Cheap Yellow Display") — 2.8" 240×320, ILI9341 qua SPI.
 *
 * Sơ đồ chân theo schematic của nhà sản xuất (cộng đồng witnessmenow/
 * ESP32-Cheap-Yellow-Display đối chiếu lại): màn nằm trên HSPI đúng các chân
 * IOMUX nên chạy được 40 MHz. MISO (IO12) chỉ dùng để đọc ID chip màn lúc
 * khởi động: cùng mã board, lô cũ dùng ILI9341, lô cổng USB-C hay gặp ST7789
 * (trục X ngược) — init sai chip thì màn âm bản, lật gương, sọc.
 */

#include "display.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "display";

#define PIN_TFT_CS   15
#define PIN_TFT_DC   2
#define PIN_TFT_SCK  14
#define PIN_TFT_MOSI 13
#define PIN_TFT_MISO 12
#define PIN_TFT_BL   21

/* Không có chân reset riêng — màn reset chung EN của module. */
#define PIN_TFT_RST  (-1)

/* LED RGB trên lưng board, kích mức thấp. Để thả nổi thì sáng mờ — tắt hẳn. */
#define PIN_LED_R 4
#define PIN_LED_G 16
#define PIN_LED_B 17

#define LCD_HOST     SPI2_HOST
#define LCD_PCLK_HZ  (40 * 1000 * 1000)
#define LCD_PROBE_HZ (4 * 1000 * 1000) /* đọc thanh ghi phải chậm */
#define CHUNK_ROWS   16

#define BL_TIMER    LEDC_TIMER_0
#define BL_CHANNEL  LEDC_CHANNEL_0
#define BL_DUTY_RES LEDC_TIMER_10_BIT

static esp_lcd_panel_handle_t panel;
static esp_lcd_panel_io_handle_t panel_io;
static uint16_t *chunk;
static bool is_st7789;
static display_rotation_t rotation; /* hướng gốc của chip, chưa tính lật */
static bool flipped;

static void backlight_init(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = BL_TIMER,
        .duty_resolution = BL_DUTY_RES,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t channel = {
        .gpio_num = PIN_TFT_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = BL_CHANNEL,
        .timer_sel = BL_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
}

void display_set_backlight(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    uint32_t max_duty = (1u << BL_DUTY_RES) - 1;
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_CHANNEL,
                                  max_duty * percent / 100));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_CHANNEL));
}

static void rgb_led_off(void)
{
    const gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_LED_R) | (1ULL << PIN_LED_G) | (1ULL << PIN_LED_B),
        .mode = GPIO_MODE_OUTPUT,
    };
    if (gpio_config(&io) != ESP_OK) return;
    gpio_set_level(PIN_LED_R, 1);
    gpio_set_level(PIN_LED_G, 1);
    gpio_set_level(PIN_LED_B, 1);
}

static esp_lcd_panel_io_handle_t new_io(int pclk_hz)
{
    const esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = PIN_TFT_CS,
        .dc_gpio_num = PIN_TFT_DC,
        .spi_mode = 0,
        .pclk_hz = pclk_hz,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io = NULL;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST,
                                             &io_config, &io));
    return io;
}

/* ILI9341 trả 0x93 0x41 ở RDID4 (0xD3) — có thì là ILI9341. ST7789 không có
   lệnh này (đọc ra 0), còn RDDID (0x04) của nó lệch bit vì chu kỳ dummy và
   không ổn định giữa các lô, nên chỉ log để chẩn đoán. Mặc định ST7789: lô
   CYD cổng USB-C (kính TPM408-2.8) đo thực tế là ST7789. */
static bool probe_st7789(void)
{
    esp_lcd_panel_io_handle_t io = new_io(LCD_PROBE_HZ);
    uint8_t id[4] = {0}, id4[4] = {0};
    esp_lcd_panel_io_tx_param(io, 0x01, NULL, 0); /* SWRESET */
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_lcd_panel_io_rx_param(io, 0x04, id, sizeof(id));
    esp_lcd_panel_io_rx_param(io, 0xD3, id4, sizeof(id4));
    esp_lcd_panel_io_del(io);

    ESP_LOGI(TAG, "RDDID %02x %02x %02x %02x, RDID4 %02x %02x %02x %02x",
             id[0], id[1], id[2], id[3], id4[0], id4[1], id4[2], id4[3]);
    bool ili = (id4[1] == 0x93 && id4[2] == 0x41) || (id4[2] == 0x93 && id4[3] == 0x41);
    return !ili;
}

void display_init(void)
{
    rgb_led_off();
    backlight_init();

    const spi_bus_config_t bus = {
        .sclk_io_num = PIN_TFT_SCK,
        .mosi_io_num = PIN_TFT_MOSI,
        .miso_io_num = PIN_TFT_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = DISPLAY_W * CHUNK_ROWS * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));

    is_st7789 = probe_st7789();
    panel_io = new_io(LCD_PCLK_HZ);

    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = PIN_TFT_RST,
        .rgb_ele_order = is_st7789 ? LCD_RGB_ELEMENT_ORDER_RGB : LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    if (is_st7789) {
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));
        /* Landscape = MADCTL MV|MX (rotation 1 của TFT_eSPI với ST7789). */
        rotation = (display_rotation_t){.swap_xy = true, .mirror_x = true, .mirror_y = false};
    } else {
        ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(panel_io, &panel_config, &panel));
        /* Landscape = MADCTL MV|BGR (rotation 1 của TFT_eSPI với ILI9341). */
        rotation = (display_rotation_t){.swap_xy = true, .mirror_x = false, .mirror_y = false};
    }

    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    /* Cả hai chip trên CYD đều KHÔNG đảo màu (đo trên lô ST7789 USB-C: bật
       đảo là âm bản). */
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, false));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, rotation.swap_xy));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, rotation.mirror_x ^ flipped,
                                         rotation.mirror_y ^ flipped));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    chunk = heap_caps_malloc(DISPLAY_W * CHUNK_ROWS * sizeof(uint16_t),
                             MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(chunk ? ESP_OK : ESP_ERR_NO_MEM);

    ESP_LOGI(TAG, "%s %dx%d sẵn sàng (SPI %d MHz)", is_st7789 ? "ST7789" : "ILI9341", DISPLAY_W, DISPLAY_H,
             LCD_PCLK_HZ / 1000000);
}

void display_fill_rect(int x, int y, int w, int h, uint16_t color)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > DISPLAY_W) w = DISPLAY_W - x;
    if (y + h > DISPLAY_H) h = DISPLAY_H - y;
    if (w <= 0 || h <= 0) return;

    /* ILI9341 nhận RGB565 byte cao trước. LVGL tự swap qua esp_lvgl_port;
       đường self-test đi thẳng qua esp_lcd nên phải swap ở đây. */
    uint16_t bus_color = __builtin_bswap16(color);
    for (int i = 0; i < w * CHUNK_ROWS; ++i) chunk[i] = bus_color;

    for (int row = 0; row < h; row += CHUNK_ROWS) {
        int rows = (h - row < CHUNK_ROWS) ? h - row : CHUNK_ROWS;
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(
            panel, x, y + row, x + w, y + row + rows, chunk));
    }
}

void display_fill(uint16_t color)
{
    display_fill_rect(0, 0, DISPLAY_W, DISPLAY_H, color);
}

void display_selftest(void)
{
    static const uint16_t bars[] = {
        COLOR_RED, COLOR_GREEN, COLOR_BLUE,
        COLOR_YELLOW, COLOR_WHITE, COLOR_GREY,
    };
    const int count = sizeof(bars) / sizeof(bars[0]);
    const int bar_w = DISPLAY_W / count;

    for (int i = 0; i < count; ++i) {
        int w = (i == count - 1) ? DISPLAY_W - i * bar_w : bar_w;
        display_fill_rect(i * bar_w, 0, w, DISPLAY_H, bars[i]);
    }

    display_fill_rect(0, 0, DISPLAY_W, 2, COLOR_BLACK);
    display_fill_rect(0, DISPLAY_H - 2, DISPLAY_W, 2, COLOR_BLACK);
    display_fill_rect(0, 0, 2, DISPLAY_H, COLOR_BLACK);
    display_fill_rect(DISPLAY_W - 2, 0, 2, DISPLAY_H, COLOR_BLACK);

    const int m = 12;
    display_fill_rect(2, 2, m, m, COLOR_WHITE);
    display_fill_rect(DISPLAY_W - m - 2, 2, m, m, COLOR_WHITE);
    display_fill_rect(2, DISPLAY_H - m - 2, m, m, COLOR_WHITE);
    display_fill_rect(DISPLAY_W - m - 2, DISPLAY_H - m - 2, m, m, COLOR_WHITE);

    ESP_LOGI(TAG, "selftest: 6 dải màu, viền 2px, 4 dấu góc trắng");
}

display_rotation_t display_rotation(void)
{
    display_rotation_t r = rotation;
    r.mirror_x ^= flipped;
    r.mirror_y ^= flipped;
    return r;
}

void display_set_flipped(bool on)
{
    flipped = on;
    if (panel)
        esp_lcd_panel_mirror(panel, rotation.mirror_x ^ flipped, rotation.mirror_y ^ flipped);
}

bool display_flipped(void) { return flipped; }

esp_lcd_panel_io_handle_t display_io(void) { return panel_io; }
esp_lcd_panel_handle_t display_panel(void) { return panel; }
