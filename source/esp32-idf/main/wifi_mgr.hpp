#pragma once

#include <cstdint>
#include <string>

#include "clock_types.hpp"
#include "esp_err.h"

struct WifiStatus {
    bool sta_connected = false;
    bool ap_active = false;
    std::string sta_ip;
    std::string ap_ip;
    int8_t rssi = 0;
    uint8_t channel = 0;
    std::string active_country;
};

esp_err_t wifi_mgr_init(const ClockSettings &cfg);
void wifi_mgr_apply_sta(const ClockSettings &cfg);
void wifi_mgr_apply_ap(const ClockSettings &cfg);
void wifi_mgr_poll();
WifiStatus wifi_mgr_get_status();
