#include "clock_display.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "led_strip.h"
#include "sdkconfig.h"

static const char *TAG = "display";

static led_strip_handle_t s_strip = nullptr;
static constexpr int LED_COUNT = CONFIG_CLOCK_LED_COUNT;

#if CONFIG_CLOCK_LDR_ENABLE
static adc_oneshot_unit_handle_t s_adc = nullptr;
static adc_cali_handle_t s_adc_cali = nullptr;
static adc_channel_t s_adc_chan = ADC_CHANNEL_0;
static constexpr size_t LDR_WINDOW = 16;
static constexpr float LDR_FULL_SCALE_MV = 3100.0f;
static std::array<int, LDR_WINDOW> s_ldr_samples{};
static int s_ldr_sum = 0;
static size_t s_ldr_idx = 0;
static int s_ldr_last_raw = 4095;
static bool s_ldr_ready = false;

static void init_adc_calibration(adc_unit_t unit, adc_channel_t chan) {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_cfg = {};
    cali_cfg.unit_id = unit;
    cali_cfg.chan = chan;
    cali_cfg.atten = ADC_ATTEN_DB_12;
    cali_cfg.bitwidth = ADC_BITWIDTH_12;
    if (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_adc_cali) == ESP_OK) {
        ESP_LOGI(TAG, "ADC calibration: curve fitting");
        return;
    }
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cali_cfg = {};
    cali_cfg.unit_id = unit;
    cali_cfg.atten = ADC_ATTEN_DB_12;
    cali_cfg.bitwidth = ADC_BITWIDTH_12;
    if (adc_cali_create_scheme_line_fitting(&cali_cfg, &s_adc_cali) == ESP_OK) {
        ESP_LOGI(TAG, "ADC calibration: line fitting");
        return;
    }
#endif
    ESP_LOGW(TAG, "ADC calibration unavailable, falling back to raw 12-bit scale");
}

static float ldr_raw_to_brightness(int avg_raw) {
    if (s_adc_cali) {
        int mv = 0;
        if (adc_cali_raw_to_voltage(s_adc_cali, avg_raw, &mv) == ESP_OK) {
            return std::clamp(static_cast<float>(mv) / LDR_FULL_SCALE_MV, 0.0f, 1.0f);
        }
    }
    return std::clamp(static_cast<float>(avg_raw) / 4095.0f, 0.0f, 1.0f);
}
#endif

static float s_brightness = 1.0f;

esp_err_t clock_display_init() {
    led_strip_config_t strip_cfg = {};
    strip_cfg.strip_gpio_num = CONFIG_CLOCK_LED_GPIO;
    strip_cfg.max_leds = LED_COUNT;
    strip_cfg.led_model = LED_MODEL_WS2812;
    strip_cfg.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
    strip_cfg.flags.invert_out = false;

    led_strip_rmt_config_t rmt_cfg = {};
    rmt_cfg.clk_src = RMT_CLK_SRC_DEFAULT;
    rmt_cfg.resolution_hz = 10 * 1000 * 1000; // 10 MHz
    rmt_cfg.mem_block_symbols = 64;
    rmt_cfg.flags.with_dma = false;

    esp_err_t err = led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_strip);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "led_strip_new_rmt_device failed: %s", esp_err_to_name(err));
        return err;
    }
    led_strip_clear(s_strip);
    ESP_LOGI(TAG, "WS2812 initialized on GPIO%d (%d LEDs)", CONFIG_CLOCK_LED_GPIO, LED_COUNT);

#if CONFIG_CLOCK_LDR_ENABLE
    adc_unit_t unit = ADC_UNIT_1;
    err = adc_oneshot_io_to_channel(CONFIG_CLOCK_LDR_GPIO, &unit, &s_adc_chan);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "GPIO%d is not a valid ADC pin (%s), LDR disabled",
                 CONFIG_CLOCK_LDR_GPIO, esp_err_to_name(err));
    } else {
        adc_oneshot_unit_init_cfg_t init_cfg = {};
        init_cfg.unit_id = unit;
        if (adc_oneshot_new_unit(&init_cfg, &s_adc) == ESP_OK) {
            adc_oneshot_chan_cfg_t chan_cfg = {};
            chan_cfg.bitwidth = ADC_BITWIDTH_12;
            chan_cfg.atten = ADC_ATTEN_DB_12;
            if (adc_oneshot_config_channel(s_adc, s_adc_chan, &chan_cfg) == ESP_OK) {
                init_adc_calibration(unit, s_adc_chan);
                int raw = 4095;
                if (adc_oneshot_read(s_adc, s_adc_chan, &raw) == ESP_OK) {
                    s_ldr_samples.fill(raw);
                    s_ldr_sum = raw * static_cast<int>(LDR_WINDOW);
                    s_ldr_last_raw = raw;
                    s_brightness = ldr_raw_to_brightness(raw);
                    s_ldr_ready = true;
                    int mv = -1;
                    if (s_adc_cali) {
                        adc_cali_raw_to_voltage(s_adc_cali, raw, &mv);
                    }
                    ESP_LOGI(TAG, "LDR ADC initialized on GPIO%d (unit=%d, ch=%d, raw=%d, mv=%d)",
                             CONFIG_CLOCK_LDR_GPIO, static_cast<int>(unit), static_cast<int>(s_adc_chan), raw, mv);
                }
            }
        }
    }
#endif

    return ESP_OK;
}

void clock_display_sample_brightness() {
#if CONFIG_CLOCK_LDR_ENABLE
    if (s_ldr_ready && s_adc) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, s_adc_chan, &raw) == ESP_OK) {
            s_ldr_last_raw = raw;
            s_ldr_sum -= s_ldr_samples[s_ldr_idx];
            s_ldr_samples[s_ldr_idx] = raw;
            s_ldr_sum += raw;
            s_ldr_idx = (s_ldr_idx + 1) % LDR_WINDOW;
            const int avg_raw = s_ldr_sum / static_cast<int>(LDR_WINDOW);
            s_brightness = ldr_raw_to_brightness(avg_raw);
        }
    }
#endif
}

float clock_display_get_brightness() {
    return s_brightness;
}

int clock_display_get_ldr_raw() {
#if CONFIG_CLOCK_LDR_ENABLE
    return s_ldr_ready ? s_ldr_last_raw : -1;
#else
    return -1;
#endif
}

static float effective_brightness(const ClockSettings &cfg, float gamma = 2.2f) {
#if CONFIG_CLOCK_LDR_ENABLE
    float b = s_ldr_ready ? s_brightness : cfg.max_brightness;
#else
    float b = cfg.max_brightness;
#endif
    b = std::clamp(b, cfg.min_brightness, cfg.max_brightness);
    // Perceptual gamma correction so dimming feels linear to the human eye
    return std::pow(b, gamma);
}

void clock_display_clear() {
    if (s_strip) {
        led_strip_clear(s_strip);
    }
}

void clock_display_render_time(const struct tm &local_tm, bool sync_ok, const ClockSettings &cfg) {
    if (!s_strip) return;

    if (!cfg.power_on) {
        led_strip_clear(s_strip);
        return;
    }

    static constexpr Color C15{0x1e, 0x1e, 0x1e};
    static constexpr Color C05{0x0a, 0x0a, 0x0a};
    static constexpr Color C15_WARN{0x24, 0x00, 0x00};
    static constexpr Color C05_WARN{0x0c, 0x00, 0x00};

    const float b = effective_brightness(cfg, 2.2f);
    // Flatter gamma for dial marks so 5-min marks stay visible down to ~14% brightness
    const float b_mark = effective_brightness(cfg, 1.5f);
    const Color c15 = (sync_ok ? C15 : C15_WARN).scaled(b_mark, true);
    const Color c05 = (sync_ok ? C05 : C05_WARN).scaled(b_mark);
    const Color hb = cfg.col_hour.scaled(b, true);
    const Color mb = cfg.col_minute.scaled(b, true);
    const Color sb = cfg.col_second.scaled(b, true);

    const int sec = local_tm.tm_sec % 60;
    const int min = local_tm.tm_min % 60;
    const int hour12 = local_tm.tm_hour % 12;

    const int hour_led = ((hour12 * 5 + (min + 6) / 12) % 60) * LED_COUNT / 60;
    const int min_led = (min * LED_COUNT) / 60;
    const int sec_led = (sec * LED_COUNT) / 60;

    for (int i = 0; i < LED_COUNT; ++i) {
        Color c{};
        if (i == hour_led) c = hb;
        if (i == min_led) c.mix(mb);
        if (i == sec_led) c.mix(sb);

        if (c.is_black() && LED_COUNT == 60) {
            if ((i % 15) == 0) c = c15;
            else if ((i % 5) == 0) c = c05;
        }
        led_strip_set_pixel(s_strip, i, c.r, c.g, c.b);
    }
    led_strip_refresh(s_strip);
}

void clock_display_render_waiting(const ClockSettings &cfg) {
    if (!s_strip) return;

    if (!cfg.power_on) {
        led_strip_clear(s_strip);
        return;
    }

    static uint8_t color_idx = 0;
    static uint8_t phase = 0;

    const float b = effective_brightness(cfg);
    Color base = (color_idx == 0) ? cfg.col_hour : (color_idx == 1 ? cfg.col_minute : cfg.col_second);
    Color c = base.scaled(b, true);

    for (int i = 0; i < LED_COUNT; ++i) {
        if ((i % 5) == phase) {
            led_strip_set_pixel(s_strip, i, c.r, c.g, c.b);
        } else {
            led_strip_set_pixel(s_strip, i, 0, 0, 0);
        }
    }
    led_strip_refresh(s_strip);

    color_idx = (color_idx + 1) % 3;
    phase = (phase + 1) % 5;
}

void clock_display_render_ota(const ClockSettings &cfg) {
    if (!s_strip) return;

    const float b_mark = effective_brightness(cfg, 1.5f);
    const Color c = Color{0x40, 0x00, 0x00}.scaled(b_mark, true);

    for (int i = 0; i < LED_COUNT; ++i) {
        if (LED_COUNT == 60 && (i % 15) == 0) {
            led_strip_set_pixel(s_strip, i, c.r, c.g, c.b);
        } else {
            led_strip_set_pixel(s_strip, i, 0, 0, 0);
        }
    }
    led_strip_refresh(s_strip);
}

void clock_display_render_shutdown(uint8_t step) {
    if (!s_strip) return;

    for (int i = 0; i < LED_COUNT; ++i) {
        if (i <= step || i >= (LED_COUNT - step)) {
            led_strip_set_pixel(s_strip, i, 0x0f, 0x00, 0x00);
        } else {
            led_strip_set_pixel(s_strip, i, 0, 0, 0);
        }
    }
    led_strip_refresh(s_strip);
}
