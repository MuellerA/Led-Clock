#pragma once

#include <cstdint>
#include <ctime>
#include <string>

#include "clock_types.hpp"

struct TimeStatus {
    bool valid = false;
    bool is_ntp = false;
    bool sync_fresh = true;
    int64_t last_sync_age_sec = 0;
    struct tm local_tm{};
    std::string posix_tz;
};

void time_sync_init(const ClockSettings &cfg);
void time_sync_apply_settings(const ClockSettings &cfg);
void time_sync_set_manual_hms(int hour, int minute, int second);
void time_sync_on_wifi_connected();
TimeStatus time_sync_get_status();
std::string time_sync_build_posix_tz(const TzRule &std_rule, const TzRule &dst_rule);
