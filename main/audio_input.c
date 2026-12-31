#include "audio_input.h"

#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "audio_decim.h"
#include "board_config.h"
#include "bsp/esp-bsp.h"
#include "korvo_audio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

static const char *TAG = "audio";
static korvo_audio_output_t *s_codec;
static audio_decim_state_t s_decim_state;
static int16_t s_raw_samples[1536];
static uint8_t s_dac_volume = 70;
static uint8_t s_headphone_volume = BOARD_AUDIO_OUTPUT_VOLUME;
static float s_input_gain_db = BOARD_AUDIO_INPUT_GAIN_DB;

#define AUDIO_INPUT_CAPTURE_MAX_SAMPLES (48000U * 40U)
static int16_t *s_capture;
static portMUX_TYPE s_capture_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile size_t s_capture_limit;
static volatile size_t s_capture_count;
static volatile bool s_capture_active;

void audio_input_capture_feed(const int16_t *samples, size_t count)
{
    if (!samples || count == 0) return;
    portENTER_CRITICAL(&s_capture_mux);
    if (s_capture_active) {
        const size_t remaining = s_capture_limit - s_capture_count;
        if (count > remaining) count = remaining;
        memcpy(s_capture + s_capture_count, samples, count * sizeof(*samples));
        s_capture_count += count;
        if (s_capture_count == s_capture_limit) s_capture_active = false;
    }
    portEXIT_CRITICAL(&s_capture_mux);
}

esp_err_t audio_input_init(void)
{
    audio_decim_init(&s_decim_state);

    const korvo_audio_output_config_t config = {
        .sample_rate_hz = BOARD_CODEC_SAMPLE_RATE_HZ,
        .volume_percent = s_headphone_volume,
        .i2c_port = CONFIG_TOUCH_I2C_PORT,
        .i2c_sda_gpio = CONFIG_FM_RECEIVER_AUDIO_I2C_SDA_GPIO,
        .i2c_scl_gpio = CONFIG_FM_RECEIVER_AUDIO_I2C_SCL_GPIO,
        .i2s_port = CONFIG_FM_RECEIVER_AUDIO_I2S_PORT,
        .i2s_bclk_gpio = CONFIG_FM_RECEIVER_AUDIO_I2S_BCLK_GPIO,
        .i2s_ws_gpio = CONFIG_FM_RECEIVER_AUDIO_I2S_WS_GPIO,
        .i2s_dout_gpio = CONFIG_FM_RECEIVER_AUDIO_I2S_DOUT_GPIO,
        .i2s_din_gpio = CONFIG_FM_RECEIVER_AUDIO_I2S_DIN_GPIO,
        .i2s_mclk_gpio = CONFIG_FM_RECEIVER_AUDIO_I2S_MCLK_GPIO,
        .pa_gpio = CONFIG_FM_RECEIVER_AUDIO_PA_GPIO,
    };
    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "i2c init");
    /* A reset in the middle of an I2C transfer can leave the ES8389 NACKing
     * its first write on the next boot; that used to abort app_main. Free
     * the bus with clock pulses and try again before giving up. */
    esp_err_t ret = ESP_FAIL;
    for (int attempt = 1; attempt <= 3; ++attempt) {
        ret = korvo_audio_output_create(&config, &s_codec);
        if (ret == ESP_OK) break;
        ESP_LOGW(TAG, "codec init attempt %d failed: %s", attempt, esp_err_to_name(ret));
        i2c_master_bus_handle_t bus;
        if (i2c_master_get_bus_handle(CONFIG_TOUCH_I2C_PORT, &bus) == ESP_OK) (void)i2c_master_bus_reset(bus);
        vTaskDelay(pdMS_TO_TICKS(100 * attempt));
    }
    ESP_RETURN_ON_ERROR(ret, TAG, "codec init");
    if (korvo_audio_set_input_gain(s_codec, s_input_gain_db) != ESP_OK) {
        ESP_LOGW(TAG, "set microphone gain failed");
    }

    ESP_LOGI(TAG, "Korvo-1 audio ready: codec %d Hz, modem %d Hz, input lane %d",
             BOARD_CODEC_SAMPLE_RATE_HZ, BOARD_MODEM_SAMPLE_RATE_HZ, BOARD_AUDIO_INPUT_CHANNEL);
    return ESP_OK;
}

esp_err_t audio_input_set_gain_db(float gain_db)
{
    if (gain_db < 0.0f) {
        gain_db = 0.0f;
    } else if (gain_db > 42.0f) {
        gain_db = 42.0f;
    }
    s_input_gain_db = gain_db;
    if (!s_codec) {
        return ESP_OK;
    }
    return korvo_audio_set_input_gain(s_codec, gain_db);
}

size_t audio_input_read(int16_t *samples, size_t max_samples, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (!samples || max_samples == 0 || !s_codec) {
        return 0;
    }

    const size_t decim = BOARD_CODEC_SAMPLE_RATE_HZ / BOARD_MODEM_SAMPLE_RATE_HZ;
    if (decim == 0 || BOARD_CODEC_SAMPLE_RATE_HZ % BOARD_MODEM_SAMPLE_RATE_HZ != 0) {
        ESP_LOGE(TAG, "unsupported codec/modem sample rates");
        return 0;
    }

    if (max_samples > 512) {
        max_samples = 512;
    }

    const size_t raw_count = max_samples * decim;
    const size_t raw_limit = sizeof(s_raw_samples) / sizeof(s_raw_samples[0]);
    const size_t read_count = raw_count < raw_limit ? raw_count : raw_limit;
    if (korvo_audio_read_mono(s_codec, s_raw_samples, read_count, 1000) != read_count) {
        return 0;
    }

    const size_t got_samples = read_count;
    const size_t out_count = audio_decim_process(&s_decim_state, s_raw_samples,
                                                 got_samples, samples, (uint32_t)decim);
    audio_input_capture_feed(samples, out_count);

#if BOARD_AUDIO_DEBUG_LOGS
    static int64_t last_log_us;
    const int64_t now_us = esp_timer_get_time();
    if (now_us - last_log_us >= 1000000) {
        last_log_us = now_us;
        int16_t s_min = INT16_MAX;
        int16_t s_max = INT16_MIN;
        int64_t s_abs_sum = 0;
        int64_t s_sum_sq = 0;
        for (size_t i = 0; i < out_count; ++i) {
            const int16_t sample = samples[i];
            if (sample < s_min) {
                s_min = sample;
            }
            if (sample > s_max) {
                s_max = sample;
            }
            s_abs_sum += sample < 0 ? -(int32_t)sample : sample;
            s_sum_sq += (int32_t)sample * (int32_t)sample;
        }
        const int32_t rms = out_count ? (int32_t)sqrt((double)s_sum_sq / (double)out_count) : 0;
        ESP_LOGI(TAG, "rx raw=%u out=%u S[%d,%d] abs=%d rms=%d",
                 (unsigned)got_samples, (unsigned)out_count, s_min, s_max,
                 out_count ? (int)(s_abs_sum / (int64_t)out_count) : 0, (int)rms);
    }
#endif

    return out_count;
}

size_t audio_output_write(const int16_t *samples, size_t count)
{
    if (!samples || count == 0 || !s_codec) {
        return 0;
    }
    size_t written = 0;
    return korvo_audio_output_write_mono(s_codec, samples, count, 1000, &written) == ESP_OK ? count : 0;
}

size_t audio_output_queued(void)
{
    return 0;
}

void audio_output_clear(void)
{
}

esp_err_t audio_output_set_codec_gain(uint8_t dac_volume, uint8_t headphone_volume)
{
    s_dac_volume = dac_volume;
    s_headphone_volume = headphone_volume > 100 ? 100 : headphone_volume;
    if (!s_codec) {
        return ESP_OK;
    }
    return korvo_audio_output_set_volume(s_codec, s_headphone_volume);
}

esp_err_t audio_input_capture_start(size_t max_samples)
{
    if (max_samples == 0 || max_samples > AUDIO_INPUT_CAPTURE_MAX_SAMPLES) {
        return ESP_ERR_INVALID_SIZE;
    }

    int16_t *buffer = heap_caps_malloc(max_samples * sizeof(*buffer), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buffer) return ESP_ERR_NO_MEM;
    portENTER_CRITICAL(&s_capture_mux);
    int16_t *old = s_capture;
    s_capture = buffer;
    s_capture_count = 0;
    s_capture_limit = max_samples;
    s_capture_active = true;
    portEXIT_CRITICAL(&s_capture_mux);
    heap_caps_free(old);
    return ESP_OK;
}

void audio_input_capture_stop(void)
{
    portENTER_CRITICAL(&s_capture_mux);
    s_capture_active = false;
    portEXIT_CRITICAL(&s_capture_mux);
}

int audio_input_capture_active(void)
{
    return s_capture_active ? 1 : 0;
}

size_t audio_input_capture_count(void)
{
    return s_capture_count;
}

size_t audio_input_capture_copy(size_t offset, int16_t *samples, size_t max_samples)
{
    if (!samples || !max_samples) return 0;
    portENTER_CRITICAL(&s_capture_mux);
    const size_t count = s_capture_count;
    size_t copied = offset < count ? count - offset : 0;
    if (copied > max_samples) copied = max_samples;
    if (copied) memcpy(samples, &s_capture[offset], copied * sizeof(samples[0]));
    portEXIT_CRITICAL(&s_capture_mux);
    return copied;
}
