/* Cảm ứng điện trở XPT2046 của ESP32-2432S028 ("Cheap Yellow Display").
 *
 *   - Bus SPI riêng (VSPI), không chung với màn: CLK 25, MOSI 32, MISO 39,
 *     CS 33, IRQ 36 (chân chỉ-vào, kéo lên sẵn trên board).
 *   - Mỗi mẫu: đo áp lực Z1/Z2 trước; dưới ngưỡng là không chạm. Toạ độ lấy
 *     trung vị 3 lần đo mỗi trục (lần đầu sau khi đổi kênh nhiễu nên bỏ).
 *   - Lệnh cuối mỗi lượt đưa chip về power-down có PENIRQ để chân IRQ báo chạm.
 *   - Màng điện trở hay hụt áp lực một nhịp khi trượt tay: chỉ báo RELEASE
 *     sau RELEASE_SAMPLES mẫu nhả liên tiếp, giữa chừng trả lại điểm cuối.
 */

#include "touch_hw.h"

#include "board.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"

#define TOUCH_HOST SPI3_HOST
#define TOUCH_CLK  25
#define TOUCH_MOSI 32
#define TOUCH_MISO 39
#define TOUCH_CS   33
#define TOUCH_IRQ  36
#define TOUCH_SPI_HZ (2 * 1000 * 1000)

/* Lệnh: S | A2..A0 | MODE=0 (12-bit) | SER/DFR=0 | PD1..PD0.
   PD=01: ADC bật, PENIRQ tắt — dùng khi đang đo. PD=00: power-down có PENIRQ. */
#define CMD_Z1 0xB1
#define CMD_Z2 0xC1
#define CMD_X  0xD1 /* kênh "X" theo datasheet → trục dọc khi màn nằm ngang */
#define CMD_Y  0x91 /* kênh "Y" theo datasheet → trục ngang khi màn nằm ngang */
#define CMD_SLEEP 0xD0

#define Z_THRESHOLD 350
#define RELEASE_SAMPLES 2
#define TOUCH_IDLE_POLL_TICKS 6 /* IRQ không dùng được: vẫn đọc dự phòng mỗi ~90ms */

static const char *TAG = "xpt2046";
static spi_device_handle_t dev;
static bool irq_ok;

/* u = kênh 0x90, v = kênh 0xD0. Mặc định theo bản đo phổ biến của CYD với
   màn ILI9341 xoay ngang (MADCTL MV|BGR): u 200..3700 → x 0..319,
   v 240..3800 → y 0..239. Hiệu chỉnh 2 điểm sẽ thay nếu lệch. */
static const touch_hw_info_t info = {
    .name = "XPT2046",
    .cal_default = {
        (float)DISPLAY_W / 3500.0f, -200.0f * (float)DISPLAY_W / 3500.0f,
        (float)DISPLAY_H / 3560.0f, -240.0f * (float)DISPLAY_H / 3560.0f,
    },
    .scale_min = 0.03f,
    .scale_max = 0.3f,
    .cal_min_span = 400,
};

const touch_hw_info_t *touch_hw_info(void) { return &info; }

static bool xfer(uint8_t cmd, int *out)
{
    spi_transaction_t t = {
        .length = 24,
        .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA,
        .tx_data = {cmd, 0, 0},
    };
    if (spi_device_polling_transmit(dev, &t) != ESP_OK) return false;
    /* Kết quả 12-bit nằm ở bit 14..3 của 16 bit sau byte lệnh. */
    *out = (((int)t.rx_data[1] << 8) | t.rx_data[2]) >> 3 & 0x0FFF;
    return true;
}

static int median3(int a, int b, int c)
{
    if (a > b) { int t = a; a = b; b = t; }
    if (b > c) b = c;
    return a > b ? a : b;
}

static bool measure(uint8_t cmd, int *out)
{
    int s[4];
    for (int i = 0; i < 4; ++i)
        if (!xfer(cmd, &s[i])) return false;
    *out = median3(s[1], s[2], s[3]); /* s[0]: lần đầu sau khi đổi kênh — bỏ */
    return true;
}

static struct {
    bool touching;
    int miss;
    int u, v;
} st;

touch_sample_t touch_hw_read(int *u, int *v)
{
    int z1, z2, mu = 0, mv = 0, dummy;
    if (!dev || !xfer(CMD_Z1, &z1) || !xfer(CMD_Z2, &z2)) return TOUCH_SAMPLE_ERROR;
    int z = z1 + 4095 - z2;
    bool pressed = z >= Z_THRESHOLD;
    if (pressed && (!measure(CMD_Y, &mu) || !measure(CMD_X, &mv)))
        return TOUCH_SAMPLE_ERROR;
    /* Về power-down có PENIRQ để chân IRQ báo lần chạm sau. */
    xfer(CMD_SLEEP, &dummy);

    /* Áp lực đủ nhưng đọc ra mép ADC: thường là lúc vừa nhấc tay. */
    if (pressed && (mu < 50 || mu > 4045 || mv < 50 || mv > 4045)) pressed = false;

    if (pressed) {
        st.touching = true;
        st.miss = 0;
        st.u = mu;
        st.v = mv;
    } else if (st.touching && ++st.miss < RELEASE_SAMPLES) {
        /* Hụt một nhịp: giữ contact ở điểm cuối. */
    } else {
        st.touching = false;
        return TOUCH_SAMPLE_RELEASE;
    }
    *u = st.u;
    *v = st.v;
    return TOUCH_SAMPLE_TOUCH;
}

bool touch_hw_should_read(bool pressed)
{
    static int idle_ticks;
    if (!irq_ok || pressed || st.touching) { idle_ticks = 0; return true; }
    if (gpio_get_level(TOUCH_IRQ) == 0 || ++idle_ticks >= TOUCH_IDLE_POLL_TICKS) {
        idle_ticks = 0;
        return true;
    }
    return false;
}

bool touch_hw_init(void)
{
    const spi_bus_config_t bus = {
        .sclk_io_num = TOUCH_CLK,
        .mosi_io_num = TOUCH_MOSI,
        .miso_io_num = TOUCH_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4,
    };
    esp_err_t err = spi_bus_initialize(TOUCH_HOST, &bus, SPI_DMA_DISABLED);
    if (err == ESP_OK) {
        const spi_device_interface_config_t dev_cfg = {
            .clock_speed_hz = TOUCH_SPI_HZ,
            .mode = 0,
            .spics_io_num = TOUCH_CS,
            .queue_size = 1,
        };
        err = spi_bus_add_device(TOUCH_HOST, &dev_cfg, &dev);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI touch init lỗi: %s", esp_err_to_name(err));
        dev = NULL;
        return false;
    }

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << TOUCH_IRQ,
        .mode = GPIO_MODE_INPUT,
    };
    gpio_config(&io);

    /* XPT2046 không có thanh ghi ID — kiểm tra bằng 1 lượt đo Z: bus treo
       hoặc chưa hàn chip thường đọc ra toàn 0 hoặc toàn 1. */
    int z1 = 0, z2 = 0, dummy;
    bool ok = xfer(CMD_Z1, &z1) && xfer(CMD_Z2, &z2) && xfer(CMD_SLEEP, &dummy);
    if (ok && z1 == 0x0FFF && z2 == 0x0FFF) ok = false;

    /* Đang không chạm mà IRQ vẫn thấp thì chân không dùng được: quét định kỳ. */
    irq_ok = ok && z1 + 4095 - z2 < Z_THRESHOLD && gpio_get_level(TOUCH_IRQ) == 1;
    ESP_LOGI(TAG, "z1=%d z2=%d, IRQ IO%d %s", z1, z2, TOUCH_IRQ,
             irq_ok ? "bật" : "không dùng — chỉ polling");
    return ok;
}
