#include "bg_store.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if CONFIG_SPIRAM
#include "jpeg_decoder.h"
#else
#if CONFIG_JD_USE_ROM
#include "rom/tjpgd.h"
typedef unsigned int jpeg_decode_out_t;
#else
#include "tjpgd.h"
typedef int jpeg_decode_out_t;
#endif
#endif

#include <stdatomic.h>
#include <string.h>

#define MAGIC 0x31424443u      /* "CDB1" */
#define PIXEL_OFFSET 0x1000
#define PIXEL_BYTES (BG_W * BG_H * 2)
#define JPEG_STAGE_OFFSET 0x27000
#define JPEG_MAX (200 * 1024)  /* app nén còn ~20–40 KB, chừa rộng */
#define TJPGD_WORKBUF_SIZE 4096
#define BAND_MAX_LINES 16

typedef struct {
    uint32_t magic;
    uint16_t w, h;
    uint32_t size;
    uint32_t crc;
} bg_header_t;

static const char *TAG = "bg_store";
static const esp_partition_t *part;
static esp_partition_mmap_handle_t mmap_handle;
static const uint16_t *mmap_ptr;
static _Atomic bool has_custom;
static _Atomic bool updated;

/* Phiên nhận (task NimBLE) → giao cho worker khi đủ. */
#if CONFIG_SPIRAM
static uint8_t *jpeg;
#else
static uint32_t stage_crc, stage_erased;
static bool staged;
#endif
static uint32_t jpeg_total, jpeg_received;
static _Atomic bool busy;            /* worker đang giải mã/ghi flash */
static bg_store_reply_cb_t reply_cb;
static TaskHandle_t worker;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool read_header(bg_header_t *h)
{
    if (!part || esp_partition_read(part, 0, h, sizeof(*h)) != ESP_OK) return false;
    return h->magic == MAGIC && h->w == BG_W && h->h == BG_H && h->size == PIXEL_BYTES;
}

bool bg_store_has_custom(void) { return has_custom; }

bool bg_store_take_updated(void) { return atomic_exchange(&updated, false); }

bool bg_store_load(uint16_t *dst)
{
    bg_header_t h;
    if (!dst || !read_header(&h)) return false;
    if (esp_partition_read(part, PIXEL_OFFSET, dst, PIXEL_BYTES) != ESP_OK) return false;
    if (esp_rom_crc32_le(0, (const uint8_t *)dst, PIXEL_BYTES) != h.crc) {
        ESP_LOGW(TAG, "ảnh nền hỏng (CRC sai) — bỏ qua");
        return false;
    }
    return true;
}

/* Map cố định một lần, không bao giờ unmap: LVGL có thể đang vẽ ảnh nền từ
   con trỏ này ở bất kỳ lúc nào. Ghi flash vào vùng đang map vẫn an toàn —
   esp_partition_write tự làm mới cache cho đoạn đã ghi, cùng lắm màn hiện ảnh
   lẫn cũ/mới trong lúc đang lưu. */
const uint16_t *bg_store_map(void)
{
    if (!mmap_ptr) {
        const void *ptr = NULL;
        if (esp_partition_mmap(part, PIXEL_OFFSET, PIXEL_BYTES, ESP_PARTITION_MMAP_DATA,
                               &ptr, &mmap_handle) != ESP_OK) {
            ESP_LOGE(TAG, "không mmap được phân vùng storage");
            return NULL;
        }
        mmap_ptr = (const uint16_t *)ptr;
    }
    bg_header_t h;
    if (!read_header(&h)) return NULL;
    if (esp_rom_crc32_le(0, (const uint8_t *)mmap_ptr, PIXEL_BYTES) != h.crc) {
        ESP_LOGW(TAG, "ảnh nền hỏng (CRC sai) — bỏ qua");
        return NULL;
    }
    return mmap_ptr;
}

static void reply(const char *msg)
{
    ESP_LOGI(TAG, "%s", msg);
    if (reply_cb) reply_cb(msg);
}

#if !CONFIG_SPIRAM
typedef struct {
    uint32_t read;
    uint16_t *band;
    uint32_t crc;
    uint32_t band_y;
    bool flash_err;
} tjpgd_ctx_t;

static unsigned int tjpgd_in_cb(JDEC *jd, uint8_t *buff, unsigned int nbyte)
{
    tjpgd_ctx_t *ctx = (tjpgd_ctx_t *)jd->device;
    uint32_t remain = jpeg_total - ctx->read;
    uint32_t to_read = nbyte < remain ? nbyte : remain;
    if (buff && to_read > 0
        && esp_partition_read(part, JPEG_STAGE_OFFSET + ctx->read, buff, to_read) != ESP_OK) {
        return 0;
    }
    ctx->read += to_read;
    return to_read;
}

static jpeg_decode_out_t tjpgd_out_cb(JDEC *jd, void *bitmap, JRECT *rect)
{
    tjpgd_ctx_t *ctx = (tjpgd_ctx_t *)jd->device;
    uint32_t band_h = (uint32_t)(rect->bottom - rect->top + 1);
    if (rect->top != ctx->band_y || band_h > BAND_MAX_LINES || rect->right >= BG_W) {
        return 0;
    }

    const uint8_t *in = (const uint8_t *)bitmap;
    for (uint32_t y = rect->top; y <= rect->bottom; y++) {
        for (uint32_t x = rect->left; x <= rect->right; x++) {
            uint8_t *dst = (uint8_t *)&ctx->band[(y - rect->top) * BG_W + x];
#if JD_FORMAT == 1
            dst[0] = in[0];
            dst[1] = in[1];
            in += 2;
#else
            /* Đổi RGB888 → RGB565 giống hệt nhánh JD_FORMAT == 0 && RGB565
               (swap_color_bytes = 0) của esp_jpeg/jpeg_decoder.c. */
            uint16_t color = ((uint16_t)(in[0] & 0xF8) << 8)
                           | ((uint16_t)(in[1] & 0xFC) << 3)
                           | (in[2] >> 3);
            dst[0] = (uint8_t)(color & 0xFF);
            dst[1] = (uint8_t)((color >> 8) & 0xFF);
            in += 3;
#endif
        }
    }

    if (rect->right == BG_W - 1) {
        size_t bytes = band_h * BG_W * sizeof(uint16_t);
        size_t offset = PIXEL_OFFSET + (size_t)rect->top * BG_W * sizeof(uint16_t);
        if (esp_partition_write(part, offset, ctx->band, bytes) != ESP_OK) {
            ctx->flash_err = true;
            return 0;
        }
        ctx->crc = esp_rom_crc32_le(ctx->crc, (const uint8_t *)ctx->band, bytes);
        ctx->band_y = (uint32_t)rect->bottom + 1;
    }
    return 1;
}

/* Giải JPEG theo dải bằng TJpgDec khi không có PSRAM (không tốn buffer 150 KB). */
static const char *decode_and_write_banded(void)
{
    void *workbuf = heap_caps_malloc(TJPGD_WORKBUF_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint16_t *band = heap_caps_malloc(BG_W * BAND_MAX_LINES * sizeof(uint16_t),
                                      MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const char *result = "ok";
    if (!workbuf || !band) {
        result = "err:hết bộ nhớ";
        goto out;
    }

    tjpgd_ctx_t ctx = {.band = band};
    JDEC jd;
    if (jd_prepare(&jd, tjpgd_in_cb, workbuf, TJPGD_WORKBUF_SIZE, &ctx) != JDR_OK
        || jd.width != BG_W || jd.height != BG_H) {
        result = "err:ảnh phải là JPEG 320x240";
        goto out;
    }

    has_custom = false; /* đang ghi đè — tạm coi như không có */
    if (esp_partition_erase_range(part, 0, PIXEL_OFFSET) != ESP_OK
        || esp_partition_erase_range(part, PIXEL_OFFSET,
                                     (PIXEL_BYTES + 0xFFF) & ~0xFFFu) != ESP_OK) {
        result = "err:ghi flash lỗi";
        goto out;
    }

    if (jd_decomp(&jd, tjpgd_out_cb, 0) != JDR_OK || ctx.band_y != BG_H) {
        result = ctx.flash_err ? "err:ghi flash lỗi" : "err:giải JPEG lỗi";
        goto out;
    }

    bg_header_t h = {.magic = MAGIC, .w = BG_W, .h = BG_H, .size = PIXEL_BYTES,
                     .crc = ctx.crc};
    if (esp_partition_write(part, 0, &h, sizeof(h)) != ESP_OK) {
        result = "err:ghi flash lỗi";
        goto out;
    }
    has_custom = true;
    updated = true;

out:
    heap_caps_free(band);
    heap_caps_free(workbuf);
    staged = false;
    return result;
}
#endif

/* Giải JPEG → RGB565 → flash. Chạy ở task riêng: xoá/ghi ~40 sector mất
   cỡ 1 giây, không được chặn task NimBLE. */
static void worker_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#if CONFIG_SPIRAM
        uint16_t *pixels = heap_caps_malloc(PIXEL_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        const char *result = "ok";
        if (!pixels) {
            result = "err:hết bộ nhớ";
            goto done;
        }

        esp_jpeg_image_cfg_t cfg = {
            .indata = jpeg,
            .indata_size = jpeg_total,
            .outbuf = (uint8_t *)pixels,
            .outbuf_size = PIXEL_BYTES,
            .out_format = JPEG_IMAGE_FORMAT_RGB565,
            .out_scale = JPEG_IMAGE_SCALE_0,
        };
        esp_jpeg_image_output_t info;
        if (esp_jpeg_get_image_info(&cfg, &info) != ESP_OK || info.width != BG_W
            || info.height != BG_H) {
            result = "err:ảnh phải là JPEG 320x240";
            goto done;
        }
        if (esp_jpeg_decode(&cfg, &info) != ESP_OK) {
            result = "err:giải JPEG lỗi";
            goto done;
        }

        bg_header_t h = {.magic = MAGIC, .w = BG_W, .h = BG_H, .size = PIXEL_BYTES,
                         .crc = esp_rom_crc32_le(0, (const uint8_t *)pixels, PIXEL_BYTES)};
        has_custom = false; /* đang ghi đè — tạm coi như không có */
        if (esp_partition_erase_range(part, 0, PIXEL_OFFSET) != ESP_OK
            || esp_partition_erase_range(part, PIXEL_OFFSET,
                                         (PIXEL_BYTES + 0xFFF) & ~0xFFFu) != ESP_OK
            || esp_partition_write(part, PIXEL_OFFSET, pixels, PIXEL_BYTES) != ESP_OK
            || esp_partition_write(part, 0, &h, sizeof(h)) != ESP_OK) {
            result = "err:ghi flash lỗi";
            goto done;
        }
        has_custom = true;
        updated = true;

    done:
        heap_caps_free(pixels);
        heap_caps_free(jpeg);
        jpeg = NULL;
        busy = false;
        reply(result);
#else
        const char *result = decode_and_write_banded();
        busy = false;
        reply(result);
#endif
    }
}

void bg_store_init(void)
{
    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "storage");
    if (!part || part->size < PIXEL_OFFSET + PIXEL_BYTES) {
        ESP_LOGE(TAG, "không có phân vùng storage đủ chỗ");
        part = NULL;
        return;
    }
    bg_header_t h;
    has_custom = read_header(&h);
    ESP_LOGI(TAG, "ảnh nền tự chọn: %s", has_custom ? "có" : "chưa có");
    if (xTaskCreate(worker_task, "bg_store", 4096, NULL, 3, &worker) != pdPASS)
        ESP_LOGE(TAG, "không tạo được task lưu ảnh nền");
}

void bg_store_feed(const uint8_t *data, size_t length, bg_store_reply_cb_t reply_fn)
{
    if (!part || !worker || length < 1) return;
    reply_cb = reply_fn;

    switch (data[0]) {
    case 0x01: { /* BEGIN */
        if (length < 5) return;
        if (busy) { reply("err:đang lưu ảnh trước"); return; }
        uint32_t total = rd32(data + 1);
#if CONFIG_SPIRAM
        heap_caps_free(jpeg);
        jpeg = NULL;
        if (total == 0 || total > JPEG_MAX) { reply("err:ảnh quá lớn"); return; }
        jpeg = heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!jpeg) { reply("err:hết bộ nhớ"); return; }
        jpeg_total = total;
        jpeg_received = 0;
#else
        staged = false;
        if (part->size < JPEG_STAGE_OFFSET + 4096
            || total == 0 || total > part->size - JPEG_STAGE_OFFSET) {
            reply("err:ảnh quá lớn");
            return;
        }
        jpeg_total = total;
        jpeg_received = 0;
        stage_crc = 0;
        stage_erased = 0;
        staged = true;
#endif
        ESP_LOGI(TAG, "bắt đầu nhận ảnh nền %u byte", (unsigned)total);
        break;
    }
    case 0x02: { /* DATA */
#if CONFIG_SPIRAM
        if (!jpeg || length < 5) return;
        uint32_t offset = rd32(data + 1);
        size_t n = length - 5;
        if (offset != jpeg_received || offset + n > jpeg_total) {
            heap_caps_free(jpeg);
            jpeg = NULL;
            reply("err:mất gói, gửi lại");
            return;
        }
        memcpy(jpeg + offset, data + 5, n);
        jpeg_received += n;
#else
        if (!staged || length < 5) return;
        uint32_t offset = rd32(data + 1);
        size_t n = length - 5;
        if (offset != jpeg_received || offset + n > jpeg_total) {
            staged = false;
            reply("err:mất gói, gửi lại");
            return;
        }
        while (stage_erased < offset + n) {
            if (esp_partition_erase_range(part, JPEG_STAGE_OFFSET + stage_erased, 4096) != ESP_OK) {
                staged = false;
                reply("err:ghi flash lỗi");
                return;
            }
            stage_erased += 4096;
        }
        if (esp_partition_write(part, JPEG_STAGE_OFFSET + offset, data + 5, n) != ESP_OK) {
            staged = false;
            reply("err:ghi flash lỗi");
            return;
        }
        stage_crc = esp_rom_crc32_le(stage_crc, data + 5, n);
        jpeg_received += n;
#endif
        break;
    }
    case 0x03: { /* END */
#if CONFIG_SPIRAM
        if (!jpeg || length < 5) return;
        if (jpeg_received != jpeg_total
            || esp_rom_crc32_le(0, jpeg, jpeg_total) != rd32(data + 1)) {
            heap_caps_free(jpeg);
            jpeg = NULL;
            reply("err:dữ liệu hỏng, gửi lại");
            return;
        }
        busy = true;
        xTaskNotifyGive(worker); /* worker giữ `jpeg` tới khi xong */
#else
        if (!staged || length < 5) return;
        if (jpeg_received != jpeg_total || stage_crc != rd32(data + 1)) {
            staged = false;
            reply("err:dữ liệu hỏng, gửi lại");
            return;
        }
        busy = true;
        xTaskNotifyGive(worker);
#endif
        break;
    }
    default:
        break;
    }
}
