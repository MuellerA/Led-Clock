#include "time_sync.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <sys/time.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "esp_system.h"

static const char *TAG = "time_sync";

static constexpr int64_t WARN_SYNC_NTP_SEC = 6 * 3600;        // 6 hours
static constexpr int64_t WARN_SYNC_MANUAL_SEC = 7 * 24 * 3600; // 7 days
static constexpr uint32_t RTC_TIME_MAGIC = 0x434C4B54;         // "CLKT"
static constexpr time_t MIN_VALID_EPOCH = 1700000000;          // 2023-11-14

struct RtcTimeMeta {
    uint32_t magic;
    uint32_t flags; // bit 0: valid, bit 1: is_ntp
    int64_t last_sync_epoch;
    uint32_t checksum;
};

RTC_NOINIT_ATTR static RtcTimeMeta s_rtc_meta;

static std::atomic<bool> s_valid{false};
static std::atomic<bool> s_is_ntp{false};
static std::atomic<int64_t> s_last_sync_epoch{0};
static std::string s_current_server;
static std::string s_posix_tz;

static uint32_t calc_meta_checksum(const RtcTimeMeta &m) {
    uint32_t lo = static_cast<uint32_t>(m.last_sync_epoch & 0xFFFFFFFFULL);
    uint32_t hi = static_cast<uint32_t>(static_cast<uint64_t>(m.last_sync_epoch) >> 32);
    return (m.magic ^ 0xA5A55A5AU) + (m.flags * 2654435761U) + lo + (hi * 31U);
}

static void save_rtc_meta(bool valid, bool is_ntp, int64_t last_sync) {
    RtcTimeMeta m{};
    m.magic = RTC_TIME_MAGIC;
    m.flags = (valid ? 1U : 0U) | (is_ntp ? 2U : 0U);
    m.last_sync_epoch = last_sync;
    m.checksum = calc_meta_checksum(m);
    s_rtc_meta = m;
}

static std::string format_posix_offset(int16_t utc_offset_min) {
    // POSIX TZ offset sign is inverted: west of UTC is positive, east of UTC is negative
    int posix_min = -static_cast<int>(utc_offset_min);
    char sign = (posix_min < 0) ? '-' : '+';
    int abs_min = (posix_min < 0) ? -posix_min : posix_min;
    int h = abs_min / 60;
    int m = abs_min % 60;

    char buf[16];
    if (m == 0) {
        std::snprintf(buf, sizeof(buf), "%c%d", sign, h);
    } else {
        std::snprintf(buf, sizeof(buf), "%c%d:%02d", sign, h, m);
    }
    return std::string(buf);
}

std::string time_sync_build_posix_tz(const TzRule &std_rule, const TzRule &dst_rule) {
    std::string std_off = format_posix_offset(std_rule.offset_min);
    if (std_rule.offset_min == dst_rule.offset_min) {
        return "STD" + std_off;
    }

    std::string dst_off = format_posix_offset(dst_rule.offset_min);
    char buf[96];
    std::snprintf(buf, sizeof(buf), "STD%sDST%s,M%u.%u.%u/%u,M%u.%u.%u/%u",
                  std_off.c_str(), dst_off.c_str(),
                  dst_rule.month, dst_rule.week, dst_rule.day, dst_rule.hour,
                  std_rule.month, std_rule.week, std_rule.day, std_rule.hour);
    return std::string(buf);
}

static void on_sntp_sync(struct timeval *tv) {
    if (!tv) return;
    s_valid.store(true);
    s_is_ntp.store(true);
    s_last_sync_epoch.store(static_cast<int64_t>(tv->tv_sec));
    save_rtc_meta(true, true, static_cast<int64_t>(tv->tv_sec));

    struct tm local_tm{};
    time_t now = tv->tv_sec;
    localtime_r(&now, &local_tm);
    ESP_LOGI(TAG, "NTP synchronized: %04d-%02d-%02d %02d:%02d:%02d (TZ=%s)",
             local_tm.tm_year + 1900, local_tm.tm_mon + 1, local_tm.tm_mday,
             local_tm.tm_hour, local_tm.tm_min, local_tm.tm_sec, s_posix_tz.c_str());
}

static void apply_tz(const ClockSettings &cfg) {
    s_posix_tz = time_sync_build_posix_tz(cfg.tz_std, cfg.tz_dst);
    setenv("TZ", s_posix_tz.c_str(), 1);
    tzset();
    ESP_LOGI(TAG, "Applied POSIX TZ: %s", s_posix_tz.c_str());
}

static void configure_sntp(const std::string &server) {
    if (esp_sntp_enabled()) {
        esp_sntp_stop();
    }
    s_current_server = server;
    if (s_current_server.empty()) {
        ESP_LOGI(TAG, "NTP disabled (empty server)");
        return;
    }

    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, s_current_server.c_str());
    esp_sntp_set_time_sync_notification_cb(on_sntp_sync);
    esp_sntp_init();
    ESP_LOGI(TAG, "SNTP started with server: %s", s_current_server.c_str());
}

void time_sync_init(const ClockSettings &cfg) {
    apply_tz(cfg);

    esp_reset_reason_t reason = esp_reset_reason();
    time_t now = std::time(nullptr);
    if (reason != ESP_RST_POWERON && reason != ESP_RST_BROWNOUT &&
        s_rtc_meta.magic == RTC_TIME_MAGIC &&
        s_rtc_meta.checksum == calc_meta_checksum(s_rtc_meta) &&
        (s_rtc_meta.flags & 1U) != 0 &&
        now >= MIN_VALID_EPOCH) {
        bool was_ntp = (s_rtc_meta.flags & 2U) != 0;
        s_valid.store(true);
        s_is_ntp.store(was_ntp);
        s_last_sync_epoch.store(s_rtc_meta.last_sync_epoch);

        struct tm local_tm{};
        localtime_r(&now, &local_tm);
        ESP_LOGI(TAG, "Restored time across soft reboot: %04d-%02d-%02d %02d:%02d:%02d (%s)",
                 local_tm.tm_year + 1900, local_tm.tm_mon + 1, local_tm.tm_mday,
                 local_tm.tm_hour, local_tm.tm_min, local_tm.tm_sec,
                 was_ntp ? "NTP" : "manual");
    } else {
        s_rtc_meta.magic = 0;
    }

    configure_sntp(cfg.ntp_server);
}

void time_sync_apply_settings(const ClockSettings &cfg) {
    apply_tz(cfg);
    if (cfg.ntp_server != s_current_server) {
        configure_sntp(cfg.ntp_server);
    }
}

void time_sync_on_wifi_connected() {
    if (!s_current_server.empty() && esp_sntp_enabled()) {
        esp_sntp_restart();
    }
}

void time_sync_set_manual_hms(int hour, int minute, int second) {
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return;
    }

    time_t now = std::time(nullptr);
    struct tm tm_val{};
    if (s_valid.load()) {
        localtime_r(&now, &tm_val);
    } else {
        // Default to 2026-01-01 when setting time manually before any NTP sync
        tm_val.tm_year = 2026 - 1900;
        tm_val.tm_mon = 0;
        tm_val.tm_mday = 1;
        tm_val.tm_isdst = -1;
    }
    tm_val.tm_hour = hour;
    tm_val.tm_min = minute;
    tm_val.tm_sec = second;

    time_t new_epoch = mktime(&tm_val);
    if (new_epoch != static_cast<time_t>(-1)) {
        struct timeval tv{};
        tv.tv_sec = new_epoch;
        tv.tv_usec = 0;
        settimeofday(&tv, nullptr);

        s_valid.store(true);
        s_is_ntp.store(false);
        s_last_sync_epoch.store(static_cast<int64_t>(new_epoch));
        save_rtc_meta(true, false, static_cast<int64_t>(new_epoch));
        ESP_LOGI(TAG, "Manual time set: %02d:%02d:%02d", hour, minute, second);
    }
}

TimeStatus time_sync_get_status() {
    TimeStatus st;
    st.valid = s_valid.load();
    st.is_ntp = s_is_ntp.load();
    st.posix_tz = s_posix_tz;

    time_t now = std::time(nullptr);
    localtime_r(&now, &st.local_tm);

    if (st.valid) {
        int64_t diff = static_cast<int64_t>(now) - s_last_sync_epoch.load();
        if (diff < 0) diff = 0;
        st.last_sync_age_sec = diff;
        int64_t limit = st.is_ntp ? WARN_SYNC_NTP_SEC : WARN_SYNC_MANUAL_SEC;
        st.sync_fresh = (diff < limit);
    } else {
        st.last_sync_age_sec = 0;
        st.sync_fresh = true;
    }
    return st;
}
