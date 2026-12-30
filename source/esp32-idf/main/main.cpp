#include <cstdint>

#include "clock_display.hpp"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "settings.hpp"
#include "time_sync.hpp"
#include "web_server.hpp"
#include "wifi_mgr.hpp"

static const char *TAG = "main";

// Check if target_sec falls in the half-open interval (prev_sec, curr_sec] modulo 86400
static bool crossed_time_of_day(uint32_t prev_sec, uint32_t curr_sec, uint32_t target_sec) {
    if (prev_sec == curr_sec) return false;
    if (prev_sec < curr_sec) {
        return (target_sec > prev_sec) && (target_sec <= curr_sec);
    }
    // Midnight wraparound
    return (target_sec > prev_sec) || (target_sec <= curr_sec);
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "LED Clock starting (target=%s, LED GPIO=%d, LDR GPIO=%d)",
             CONFIG_IDF_TARGET, CONFIG_CLOCK_LED_GPIO,
#if CONFIG_CLOCK_LDR_ENABLE
             CONFIG_CLOCK_LDR_GPIO
#else
             -1
#endif
    );

    // Initialize NVS (used by WiFi PHY/RF calibration)
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);

    // Mount LittleFS storage partition and load settings.json
    ESP_ERROR_CHECK(storage_init());
    ESP_ERROR_CHECK(settings_load());

    ClockSettings cfg = settings_copy();
    ESP_LOGI(TAG, "AP: SSID=%s / PSK=%s / Channel=%u", cfg.name.c_str(), cfg.ap_psk.c_str(), cfg.ap_channel);

    // Initialize subsystems (wifi_mgr initializes esp_netif/lwIP before SNTP)
    ESP_ERROR_CHECK(clock_display_init());
    ESP_ERROR_CHECK(wifi_mgr_init(cfg));
    time_sync_init(cfg);
    ESP_ERROR_CHECK(web_server_start());

    // Confirm OTA image is working properly (cancels rollback)
    esp_ota_mark_app_valid_cancel_rollback();

    int64_t last_ldr_us = 0;
    int64_t last_wait_anim_us = 0;
    int last_rendered_sec = -1;
    int32_t prev_sec_of_day = -1;
    bool ota_rendered = false;

    while (true) {
        int64_t now_us = esp_timer_get_time();

        if (g_reboot_requested.load()) {
            ESP_LOGI(TAG, "Reboot requested, playing shutdown animation...");
            for (uint8_t step = 0; step <= (CONFIG_CLOCK_LED_COUNT / 2); ++step) {
                clock_display_render_shutdown(step);
                vTaskDelay(pdMS_TO_TICKS(25));
            }
            clock_display_clear();
            vTaskDelay(pdMS_TO_TICKS(100));
            esp_restart();
        }

        if (g_ota_in_progress.load()) {
            if (!ota_rendered) {
                clock_display_render_ota(settings_copy());
                ota_rendered = true;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (ota_rendered) {
            ota_rendered = false;
            last_rendered_sec = -1;
        }

        wifi_mgr_poll();

        if ((now_us - last_ldr_us) >= 333000LL) {
            clock_display_sample_brightness();
            last_ldr_us = now_us;
        }

        TimeStatus ts = time_sync_get_status();
        ClockSettings cur = settings_copy();

        if (ts.valid) {
            uint32_t sec_of_day = static_cast<uint32_t>(
                ts.local_tm.tm_hour * 3600 + ts.local_tm.tm_min * 60 + ts.local_tm.tm_sec);

            if (cur.auto_onoff_enable && prev_sec_of_day >= 0) {
                uint32_t prev = static_cast<uint32_t>(prev_sec_of_day);
                if (crossed_time_of_day(prev, sec_of_day, cur.auto_off_sec)) {
                    settings_set_power(false);
                    cur.power_on = false;
                    ESP_LOGI(TAG, "Auto-Off triggered");
                }
                if (crossed_time_of_day(prev, sec_of_day, cur.auto_on_sec)) {
                    settings_set_power(true);
                    cur.power_on = true;
                    ESP_LOGI(TAG, "Auto-On triggered");
                }
            }
            prev_sec_of_day = static_cast<int32_t>(sec_of_day);

            if (ts.local_tm.tm_sec != last_rendered_sec || !cur.power_on) {
                clock_display_render_time(ts.local_tm, ts.sync_fresh, cur);
                last_rendered_sec = ts.local_tm.tm_sec;
            }
        } else {
            if ((now_us - last_wait_anim_us) >= 1000000LL) {
                clock_display_render_waiting(cur);
                last_wait_anim_us = now_us;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
