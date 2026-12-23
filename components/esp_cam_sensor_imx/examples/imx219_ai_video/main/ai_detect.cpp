#include "ai_detect.h"
#include "driver/ppa.h"
#include "esp_err.h"

#include <cstring>
#include <cstdio>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "pedestrian_detect.hpp"

static const char *TAG = "ai_detect";

static constexpr int AI_W = 224;
static constexpr int AI_H = 224;
static constexpr int AI_BYTES = AI_W * AI_H * 3;
static constexpr int BUFFER_COUNT = 2;

struct AiFrame {
    uint8_t *rgb;
    int64_t prep_us;
    bool used_ppa;
    int source_w;
    int source_h;
    int64_t submitted_us;
};

static QueueHandle_t free_queue = nullptr;
static QueueHandle_t ready_queue = nullptr;

static uint8_t *buffers[BUFFER_COUNT] = {};

static bool enabled = false;

static ppa_client_handle_t ppa_client = nullptr;
static bool ppa_available = false;

static inline uint8_t clip8(int value)
{
    if (value < 0) {
        return 0;
    }

    if (value > 255) {
        return 255;
    }

    return static_cast<uint8_t>(value);
}

/*
 * ESP32-P4 packed YUV420:
 *
 * Even zero-based row: U Y0 Y1 U Y2 Y3 ...
 * Odd  zero-based row: V Y0 Y1 V Y2 Y3 ...
 *
 * Resize directly into a 224x224 RGB image.
 * Preserve aspect ratio with letterbox padding.
 */

static void preprocess_cpu(
    const uint8_t *src,
    uint8_t *dst,
    int width,
    int height)
{
    /* FAST_CPU_PREPROCESS */

    static int cached_width = -1;

    static int y_offset[AI_W];
    static int uv_offset[AI_W];

    static int32_t y_lut[256];
    static int32_t rv_lut[256];
    static int32_t gu_lut[256];
    static int32_t gv_lut[256];
    static int32_t bu_lut[256];

    static bool lut_ready = false;

    if (!lut_ready) {

        for (int i = 0; i < 256; ++i) {

            int c = i > 16 ? i - 16 : 0;
            int d = i - 128;

            y_lut[i]  = 298 * c + 128;
            rv_lut[i] = 409 * d;
            gu_lut[i] = -100 * d;
            gv_lut[i] = -208 * d;
            bu_lut[i] = 516 * d;
        }

        lut_ready = true;
    }

    if (cached_width != width) {

        for (int dx = 0; dx < AI_W; ++dx) {

            int sx = dx * width / AI_W;

            uv_offset[dx] = (sx / 2) * 3;

            y_offset[dx] =
                uv_offset[dx] + 1 + (sx & 1);
        }

        cached_width = width;
    }

    const size_t stride = (size_t)width * 3 / 2;

    const int scaled_h = height * AI_W / width;

    const int top = (AI_H - scaled_h) / 2;

    // Only initialize the letterbox padding.
    memset(dst, 114, (size_t)top * AI_W * 3);

    memset(
        dst + (size_t)(top + scaled_h) * AI_W * 3,
        114,
        (size_t)(AI_H - top - scaled_h) * AI_W * 3
    );

    for (int dy = 0; dy < scaled_h; ++dy) {

        const int sy = dy * height / scaled_h;

        const uint8_t *y_row =
            src + (size_t)sy * stride;

        const uint8_t *u_row =
            src + (size_t)(sy & ~1) * stride;

        const uint8_t *v_row = u_row + stride;

        uint8_t *out =
            dst + (size_t)(dy + top) * AI_W * 3;

        for (int dx = 0; dx < AI_W; ++dx) {

            const int off = uv_offset[dx];

            const int y = y_lut[y_row[y_offset[dx]]];

            const int u = u_row[off];
            const int v = v_row[off];

            *out++ = clip8((y + rv_lut[v]) >> 8);

            *out++ = clip8(
                (y + gu_lut[u] + gv_lut[v]) >> 8
            );

            *out++ = clip8((y + bu_lut[u]) >> 8);
        }
    }
}



static void init_ppa()
{
    ppa_client_config_t config = {};

    config.oper_type = PPA_OPERATION_SRM;
    config.max_pending_trans_num = 1;

    esp_err_t err = ppa_register_client(
        &config,
        &ppa_client
    );

    if (err != ESP_OK) {

        ESP_LOGW(
            TAG,
            "PPA unavailable: %s",
            esp_err_to_name(err)
        );

        return;
    }

    ppa_available = true;

    ESP_LOGI(
        TAG,
        "Hardware PPA initialized"
    );
}

static bool preprocess_ppa(
    const uint8_t *src,
    uint8_t *dst,
    int width,
    int height)
{
    if (!ppa_available ||
        width != 1632 ||
        height != 1232) {

        return false;
    }

    ppa_srm_oper_config_t cfg = {};

    cfg.in.buffer = src;
    cfg.in.pic_w = width;
    cfg.in.pic_h = height;
    cfg.in.block_w = width;
    cfg.in.block_h = height;
    cfg.in.block_offset_x = 0;
    cfg.in.block_offset_y = 0;

    cfg.in.srm_cm = PPA_SRM_COLOR_MODE_YUV420;

    cfg.in.yuv_range = PPA_COLOR_RANGE_LIMIT;

    cfg.in.yuv_std =
        PPA_COLOR_CONV_STD_RGB_YUV_BT601;

    cfg.out.buffer = dst;
    cfg.out.buffer_size = AI_BYTES;
    cfg.out.pic_w = AI_W;
    cfg.out.pic_h = AI_H;

    cfg.out.block_offset_x = 10;
    cfg.out.block_offset_y = 35;

    cfg.out.srm_cm = PPA_SRM_COLOR_MODE_RGB888;

    cfg.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;

    cfg.scale_x = 0.125f;
    cfg.scale_y = 0.125f;

    cfg.mode = PPA_TRANS_MODE_BLOCKING;

    esp_err_t err =
        ppa_do_scale_rotate_mirror(
            ppa_client,
            &cfg
        );

    if (err != ESP_OK) {

        ESP_LOGW(
            TAG,
            "PPA failed: %s; using CPU fallback",
            esp_err_to_name(err)
        );

        ppa_available = false;

        return false;
    }

    /*
     * Draw letterbox padding after the blocking
     * PPA transaction has completed.
     */

    memset(dst, 114, 35 * AI_W * 3);

    memset(
        dst + 189 * AI_W * 3,
        114,
        35 * AI_W * 3
    );

    for (int y = 35; y < 189; ++y) {

        uint8_t *row = dst + y * AI_W * 3;

        memset(row, 114, 10 * 3);

        memset(
            row + 214 * 3,
            114,
            10 * 3
        );
    }

    return true;
}



static constexpr int MAX_WEB_BOXES = 16;

struct WebBox {
    int x1, y1, x2, y2;
    int score;
};

struct WebSnapshot {
    uint32_t seq;
    int count;
    int fps10;
    int inference_us;
    int resize_us;
    int64_t submitted_us;
    bool ppa;
    WebBox boxes[MAX_WEB_BOXES];
};

static WebSnapshot latest = {};

static portMUX_TYPE web_lock =
    portMUX_INITIALIZER_UNLOCKED;

static int clamp_coord(float n)
{
    if (n < 0.0f) n = 0.0f;
    if (n > 1.0f) n = 1.0f;

    return (int)(n * 10000.0f + 0.5f);
}

template<typename Results>
static void publish_web(
    const Results &results,
    const AiFrame &frame,
    int64_t begin,
    int64_t finish)
{
    static uint32_t seq = 0;
    static int64_t previous_finish = 0;
    static float fps = 0;

    if (previous_finish > 0 && finish > previous_finish) {
        float instant =
            1000000.0f / (finish - previous_finish);
        fps = fps == 0 ? instant : fps * 0.8f + instant * 0.2f;
    }

    previous_finish = finish;

    WebSnapshot snap = {};

    snap.seq = ++seq;
    snap.fps10 = (int)(fps * 10.0f);
    snap.inference_us = (int)(finish - begin);
    snap.resize_us = (int)frame.prep_us;
    snap.submitted_us = frame.submitted_us;
    snap.ppa = frame.used_ppa;

    int image_w = frame.used_ppa ? 204 : 224;

    int image_h = frame.used_ppa
        ? 154
        : frame.source_h * 224 / frame.source_w;

    int pad_x = (224 - image_w) / 2;
    int pad_y = (224 - image_h) / 2;

    if (image_h <= 0) return;

    for (const auto &r : results) {

        if (snap.count >= MAX_WEB_BOXES) break;

        WebBox box;

        box.x1 = clamp_coord(
            (r.box[0] - pad_x) / (float)image_w
        );

        box.y1 = clamp_coord(
            (r.box[1] - pad_y) / (float)image_h
        );

        box.x2 = clamp_coord(
            (r.box[2] - pad_x) / (float)image_w
        );

        box.y2 = clamp_coord(
            (r.box[3] - pad_y) / (float)image_h
        );

        box.score = (int)(r.score * 100.0f);

        if (box.x2 <= box.x1 ||
            box.y2 <= box.y1) continue;

        snap.boxes[snap.count++] = box;
    }

    portENTER_CRITICAL(&web_lock);
    latest = snap;
    portEXIT_CRITICAL(&web_lock);
}

extern "C" int ai_make_json(char *out, size_t cap)
{
    WebSnapshot snap;

    portENTER_CRITICAL(&web_lock);
    snap = latest;
    portEXIT_CRITICAL(&web_lock);

    long long age_ms = snap.submitted_us > 0
        ? (esp_timer_get_time() - snap.submitted_us) / 1000
        : -1;

    int n = snprintf(
        out, cap,
        "{\"seq\":%u,\"people\":%d,"
        "\"fps\":%.1f,\"inference_ms\":%.2f,"
        "\"resize_ms\":%.2f,\"age_ms\":%lld,"
        "\"backend\":\"%s\",\"boxes\":[",
        (unsigned)snap.seq,
        snap.count,
        snap.fps10 / 10.0,
        snap.inference_us / 1000.0,
        snap.resize_us / 1000.0,
        age_ms,
        snap.ppa ? "PPA" : "CPU"
    );

    if (n < 0 || (size_t)n >= cap) return -1;

    for (int i = 0; i < snap.count; ++i) {

        const WebBox &b = snap.boxes[i];

        int k = snprintf(
            out + n, cap - n,
            "%s{\"x1\":%d,\"y1\":%d,"
            "\"x2\":%d,\"y2\":%d,\"score\":%d}",
            i ? "," : "",
            b.x1, b.y1, b.x2, b.y2, b.score
        );

        if (k < 0 || (size_t)k >= cap - n)
            return -1;

        n += k;
    }

    if (cap - n < 3) return -1;

    out[n++] = ']';
    out[n++] = '}';
    out[n] = '\0';

    return n;
}

static void inference_task(void *arg)
{
    (void)arg;

    ESP_LOGI(TAG, "Loading ESPDet-Pico");

    PedestrianDetect detector;

    ESP_LOGI(TAG, "ESPDet-Pico ready: 224x224 RGB888");

    ESP_LOGI(
        TAG,
        "Free PSRAM: %u bytes",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM)
    );

    ESP_LOGI(
        TAG,
        "Free internal RAM: %u bytes",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL)
    );

    uint32_t frames = 0;

    int64_t inference_total = 0;
    int64_t preprocess_total = 0;
    int64_t window_start = esp_timer_get_time();

    while (true) {

        AiFrame frame;

        if (xQueueReceive(
                ready_queue,
                &frame,
                portMAX_DELAY) != pdTRUE) {
            continue;
        }

        dl::image::img_t image = {};

        image.data = frame.rgb;
        image.width = AI_W;
        image.height = AI_H;
        image.pix_type =
            dl::image::DL_IMAGE_PIX_TYPE_RGB888;

        const int64_t begin = esp_timer_get_time();

        auto &results = detector.run(image);

        const int64_t finish = esp_timer_get_time();

        publish_web(results, frame, begin, finish);

        inference_total += finish - begin;
        preprocess_total += frame.prep_us;

        frames++;

        const int64_t elapsed = finish - window_start;

        if (elapsed >= 1000000) {

            const double fps =
                frames * 1000000.0 / elapsed;

            const double inference_ms =
                inference_total / (1000.0 * frames);

            const double preprocess_ms =
                preprocess_total / (1000.0 * frames);

            ESP_LOGI(
                TAG,
                "AI_FPS=%.2f inference=%.2f ms "
                "resize=%.2f ms people=%u prep=%s",
                fps,
                inference_ms,
                preprocess_ms,
                (unsigned)results.size(),
                frame.used_ppa ? "PPA" : "CPU"
            );

            for (const auto &res : results) {

                ESP_LOGI(
                    TAG,
                    "PERSON score=%.2f box=[%d,%d,%d,%d]",
                    (double)res.score,
                    res.box[0],
                    res.box[1],
                    res.box[2],
                    res.box[3]
                );
            }

            frames = 0;
            inference_total = 0;
            preprocess_total = 0;
            window_start = finish;
        }

        xQueueSend(free_queue, &frame.rgb, portMAX_DELAY);

        vTaskDelay(2);
    }
}

extern "C" void ai_start(void)
{
    if (enabled) {
        return;
    }

    init_ppa();
    ppa_available = false;

    free_queue = xQueueCreate(
        BUFFER_COUNT,
        sizeof(uint8_t *)
    );

    ready_queue = xQueueCreate(
        1,
        sizeof(AiFrame)
    );

    if (!free_queue || !ready_queue) {

        ESP_LOGE(TAG, "Unable to create AI queues");
        return;
    }

    for (int i = 0; i < BUFFER_COUNT; ++i) {

        buffers[i] = static_cast<uint8_t *>(
            heap_caps_aligned_alloc(
                128,
                AI_BYTES,
                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
            )
        );

        if (!buffers[i]) {

            ESP_LOGE(TAG, "AI buffer allocation failed");
            return;
        }

        xQueueSend(free_queue, &buffers[i], 0);
    }

    BaseType_t ret = xTaskCreatePinnedToCore(
        inference_task,
        "pedestrian_ai",
        12288,
        nullptr,
        5,
        nullptr,
        1
    );

    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Unable to start inference task");
        return;
    }

    enabled = true;

    ESP_LOGI(
        TAG,
        "AI initialized: %u bytes RGB buffers",
        (unsigned)(BUFFER_COUNT * AI_BYTES)
    );
}

extern "C" void ai_submit(
    const uint8_t *frame,
    size_t frame_bytes,
    int width,
    int height)
{
    if (!enabled || !frame) {
        return;
    }

    if (width <= 0 || height <= 0 ||
        width < height ||
        (width & 1) || (height & 1)) {
        return;
    }

    size_t required =
        (size_t)width * height * 3 / 2;

    if (frame_bytes < required) {
        return;
    }

    uint8_t *rgb = nullptr;

    /*
     * Never wait for inference.
     * Skip this submission if no buffer is available.
     */
    if (xQueueReceive(free_queue, &rgb, 0) != pdTRUE) {
        return;
    }

    const int64_t start = esp_timer_get_time();

    bool used_ppa = preprocess_ppa(
        frame, rgb, width, height
    );

    if (!used_ppa) {
        preprocess_cpu(frame, rgb, width, height);
    }

    AiFrame job = {
        rgb,
        esp_timer_get_time() - start,
        used_ppa,
        width,
        height,
        start
    };

    if (xQueueSend(ready_queue, &job, 0) != pdTRUE) {
        xQueueSend(free_queue, &rgb, 0);
    }
}
