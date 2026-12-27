#include "wifi_mgr.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "sdkconfig.h"
#include "settings.hpp"
#include "time_sync.hpp"

static const char *TAG = "wifi_mgr";

static esp_netif_t *s_sta_netif = nullptr;
static esp_netif_t *s_ap_netif = nullptr;

static std::atomic<bool> s_sta_connected{false};
static std::atomic<bool> s_ap_active{false};
static std::atomic<int> s_ap_clients{0};
static std::atomic<int64_t> s_disconnect_us{0};
static std::atomic<int64_t> s_next_retry_us{0};
static std::atomic<int> s_sta_retries{0};
static std::atomic<bool> s_sta_paused_auth{false};
static std::atomic<bool> s_want_sta{false};

static constexpr int MAX_FAST_RETRIES = 3;
static constexpr int64_t AP_FALLBACK_DELAY_US = 5 * 1000 * 1000LL;   // 5 s
static constexpr int64_t FAST_RETRY_DELAY_US = 2 * 1000 * 1000LL;    // 2 s
static constexpr int64_t SLOW_RETRY_DELAY_US = 30 * 1000 * 1000LL;   // 30 s

static bool is_auth_failure(uint8_t reason) {
    switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_AKMP_INVALID:
    case WIFI_REASON_PAIRWISE_CIPHER_INVALID:
    case WIFI_REASON_GROUP_CIPHER_INVALID:
        return true;
    default:
        return false;
    }
}

static std::string ip4_to_str(const esp_ip4_addr_t &ip) {
    char buf[16];
    esp_ip4addr_ntoa(&ip, buf, sizeof(buf));
    return std::string(buf);
}

static void configure_ap_params(const ClockSettings &cfg) {
    wifi_config_t ap_cfg = {};
    std::strncpy(reinterpret_cast<char *>(ap_cfg.ap.ssid), cfg.name.c_str(), sizeof(ap_cfg.ap.ssid) - 1);
    ap_cfg.ap.ssid_len = static_cast<uint8_t>(std::min(cfg.name.size(), sizeof(ap_cfg.ap.ssid) - 1));
    std::strncpy(reinterpret_cast<char *>(ap_cfg.ap.password), cfg.ap_psk.c_str(), sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.channel = cfg.ap_channel;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = (cfg.ap_psk.size() >= 8) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
}

static void configure_sta_params(const ClockSettings &cfg) {
    wifi_config_t sta_cfg = {};
    std::strncpy(reinterpret_cast<char *>(sta_cfg.sta.ssid), cfg.wifi_ssid.c_str(), sizeof(sta_cfg.sta.ssid) - 1);
    std::strncpy(reinterpret_cast<char *>(sta_cfg.sta.password), cfg.wifi_psk.c_str(), sizeof(sta_cfg.sta.password) - 1);
    sta_cfg.sta.threshold.authmode = cfg.wifi_psk.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    sta_cfg.sta.pmf_cfg.capable = true;
    sta_cfg.sta.pmf_cfg.required = false;

    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
}

static void enable_ap_mode(bool enable) {
    wifi_mode_t desired = enable ? WIFI_MODE_APSTA : WIFI_MODE_STA;
    wifi_mode_t current = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&current) == ESP_OK && current == desired) {
        s_ap_active.store(enable);
        return;
    }

    if (esp_wifi_set_mode(desired) == ESP_OK) {
        if (enable) {
            configure_ap_params(settings_copy());
        } else {
            s_ap_clients.store(0);
        }
        s_ap_active.store(enable);
        ESP_LOGI(TAG, "SoftAP %s", enable ? "enabled" : "disabled");
    }
}

static void wifi_event_handler(void *, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            if (s_want_sta.load()) {
                esp_wifi_connect();
            }
            break;

        case WIFI_EVENT_STA_CONNECTED:
            ESP_LOGI(TAG, "Station connected to AP");
            break;

        case WIFI_EVENT_STA_DISCONNECTED: {
            auto *ev = static_cast<wifi_event_sta_disconnected_t *>(data);
            uint8_t reason = ev ? ev->reason : 0;
            int retries = s_sta_retries.fetch_add(1) + 1;
            int64_t now = esp_timer_get_time();

            ESP_LOGW(TAG, "Station disconnected (reason=%u, attempt=%d)", reason, retries);
            s_sta_connected.store(false);
            if (s_disconnect_us.load() == 0) {
                s_disconnect_us.store(now);
            }

            if (!s_want_sta.load()) {
                s_next_retry_us.store(0);
                break;
            }

            if (is_auth_failure(reason) && retries >= MAX_FAST_RETRIES) {
                s_sta_paused_auth.store(true);
                s_next_retry_us.store(0);
                ESP_LOGW(TAG, "WiFi auth failed %d times — pausing STA reconnects so SoftAP stays stable", retries);
                break;
            }

            int64_t delay = (retries < MAX_FAST_RETRIES) ? FAST_RETRY_DELAY_US : SLOW_RETRY_DELAY_US;
            s_next_retry_us.store(now + delay);
            break;
        }

        case WIFI_EVENT_AP_STACONNECTED: {
            int n = s_ap_clients.fetch_add(1) + 1;
            ESP_LOGI(TAG, "SoftAP client connected (clients=%d)", n);
            break;
        }

        case WIFI_EVENT_AP_STADISCONNECTED: {
            int n = s_ap_clients.fetch_sub(1) - 1;
            if (n < 0) {
                s_ap_clients.store(0);
                n = 0;
            }
            ESP_LOGI(TAG, "SoftAP client disconnected (clients=%d)", n);
            break;
        }

        default:
            break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto *ev = static_cast<ip_event_got_ip_t *>(data);
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&ev->ip_info.ip));
        s_sta_connected.store(true);
        s_sta_retries.store(0);
        s_sta_paused_auth.store(false);
        s_disconnect_us.store(0);
        s_next_retry_us.store(0);
        enable_ap_mode(false);
        time_sync_on_wifi_connected();
    }
}

esp_err_t wifi_mgr_init(const ClockSettings &cfg) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();

    esp_netif_set_hostname(s_sta_netif, cfg.name.c_str());

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_country_code(cfg.wifi_country.c_str(), true));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, nullptr, nullptr));

    s_want_sta.store(!cfg.wifi_ssid.empty());
    s_sta_retries.store(0);
    s_sta_paused_auth.store(false);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    configure_ap_params(cfg);
    if (!cfg.wifi_ssid.empty()) {
        configure_sta_params(cfg);
    }

    ESP_ERROR_CHECK(esp_wifi_start());
    s_ap_active.store(true);
    s_disconnect_us.store(esp_timer_get_time());

    ESP_LOGI(TAG, "WiFi started (country=%s, AP SSID=%s, ch=%u, STA=%s)",
             cfg.wifi_country.c_str(), cfg.name.c_str(), cfg.ap_channel,
             cfg.wifi_ssid.empty() ? "<not set>" : cfg.wifi_ssid.c_str());
    return ESP_OK;
}

void wifi_mgr_apply_sta(const ClockSettings &cfg) {
    s_want_sta.store(!cfg.wifi_ssid.empty());
    s_sta_retries.store(0);
    s_sta_paused_auth.store(false);
    s_next_retry_us.store(0);
    s_disconnect_us.store(esp_timer_get_time());

    esp_wifi_disconnect();
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_country_code(cfg.wifi_country.c_str(), true));
    if (!cfg.wifi_ssid.empty()) {
        configure_sta_params(cfg);
        esp_wifi_connect();
        ESP_LOGI(TAG, "Connecting to WiFi SSID: %s", cfg.wifi_ssid.c_str());
    } else {
        s_sta_connected.store(false);
        enable_ap_mode(true);
        ESP_LOGI(TAG, "STA disabled, AP active");
    }
}

void wifi_mgr_apply_ap(const ClockSettings &cfg) {
    if (s_sta_netif) {
        esp_netif_set_hostname(s_sta_netif, cfg.name.c_str());
    }
    if (s_ap_active.load()) {
        configure_ap_params(cfg);
        ESP_LOGI(TAG, "Updated SoftAP SSID: %s", cfg.name.c_str());
    }
}

void wifi_mgr_poll() {
    int64_t now = esp_timer_get_time();

    // Start SoftAP fallback 5s after losing STA connection (or immediately if auth paused)
    if (!s_sta_connected.load() && !s_ap_active.load()) {
        int64_t disc = s_disconnect_us.load();
        if (s_sta_paused_auth.load() || (disc > 0 && (now - disc) > AP_FALLBACK_DELAY_US)) {
            enable_ap_mode(true);
        }
    }

    // Controlled STA reconnects: never disrupt an active SoftAP client session
    if (s_want_sta.load() && !s_sta_connected.load() && !s_sta_paused_auth.load()) {
        int64_t next_try = s_next_retry_us.load();
        if (next_try > 0 && now >= next_try) {
            if (s_ap_active.load() && s_ap_clients.load() > 0 && s_sta_retries.load() >= MAX_FAST_RETRIES) {
                // Defer STA scan while someone is configuring the clock over SoftAP
                s_next_retry_us.store(now + SLOW_RETRY_DELAY_US);
            } else {
                s_next_retry_us.store(0);
                ESP_LOGI(TAG, "Retrying WiFi STA connection...");
                esp_wifi_connect();
            }
        }
    }
}

WifiStatus wifi_mgr_get_status() {
    WifiStatus st;
    st.sta_connected = s_sta_connected.load();
    st.ap_active = s_ap_active.load();

    if (st.sta_connected && s_sta_netif) {
        esp_netif_ip_info_t info{};
        if (esp_netif_get_ip_info(s_sta_netif, &info) == ESP_OK) {
            st.sta_ip = ip4_to_str(info.ip);
        }
        wifi_ap_record_t ap{};
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            st.rssi = ap.rssi;
            st.channel = ap.primary;
        }
    }
    char cc[3] = {};
    if (esp_wifi_get_country_code(cc) == ESP_OK) {
        st.active_country = std::string(cc, 2);
    }
    if (st.ap_active && s_ap_netif) {
        esp_netif_ip_info_t info{};
        if (esp_netif_get_ip_info(s_ap_netif, &info) == ESP_OK) {
            st.ap_ip = ip4_to_str(info.ip);
        }
    }
    return st;
}
