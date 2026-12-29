#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

struct Color {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;

    bool is_black() const { return r == 0 && g == 0 && b == 0; }

    void mix(const Color &other) {
        uint16_t sr = static_cast<uint16_t>(r) + other.r;
        uint16_t sg = static_cast<uint16_t>(g) + other.g;
        uint16_t sb = static_cast<uint16_t>(b) + other.b;
        r = (sr > 255) ? 255 : static_cast<uint8_t>(sr);
        g = (sg > 255) ? 255 : static_cast<uint8_t>(sg);
        b = (sb > 255) ? 255 : static_cast<uint8_t>(sb);
    }

    Color scaled(float factor, bool keep_visible = false) const {
        if (factor < 0.0f) factor = 0.0f;
        if (factor > 1.0f) factor = 1.0f;
        Color out{
            static_cast<uint8_t>(std::lround(r * factor)),
            static_cast<uint8_t>(std::lround(g * factor)),
            static_cast<uint8_t>(std::lround(b * factor)),
        };
        if (keep_visible && factor > 0.0f && !is_black() && out.is_black()) {
            uint8_t m = r;
            if (g > m) m = g;
            if (b > m) m = b;
            if (r == m) out.r = 1;
            if (g == m) out.g = 1;
            if (b == m) out.b = 1;
        }
        return out;
    }

    std::string to_hex() const {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
        return std::string(buf);
    }

    static bool from_hex(const std::string &hex, Color &out) {
        if (hex.size() != 7 || hex[0] != '#') return false;
        unsigned int rv = 0, gv = 0, bv = 0;
        if (std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &rv, &gv, &bv) != 3) {
            return false;
        }
        out = Color{static_cast<uint8_t>(rv), static_cast<uint8_t>(gv), static_cast<uint8_t>(bv)};
        return true;
    }
};

struct TzRule {
    uint8_t month = 3;       // 1..12
    uint8_t week = 5;        // 1..5 (5 = last occurrence in month)
    uint8_t day = 0;         // 0=Sun .. 6=Sat
    uint8_t hour = 2;        // 0..23
    int16_t offset_min = 60; // minutes east of UTC (-840..+840)
};

struct ClockSettings {
    std::string lang = "de"; // "de" or "en"

    bool power_on = true;
    bool auto_onoff_enable = false;
    uint32_t auto_on_sec = 6 * 3600;
    uint32_t auto_off_sec = 0;

    std::string name;
    std::string ap_psk;
    uint8_t ap_channel = 8;

    std::string wifi_ssid;
    std::string wifi_psk;
    std::string wifi_country;

    std::string ntp_server = "pool.ntp.org";
    TzRule tz_dst{3, 5, 0, 2, 120};  // Mar, Last, Sun, 02:00, UTC+2
    TzRule tz_std{10, 5, 0, 3, 60};  // Oct, Last, Sun, 03:00, UTC+1

    Color col_hour{0xff, 0x00, 0x00};
    Color col_minute{0x00, 0xff, 0x00};
    Color col_second{0x00, 0x00, 0xff};

    float min_brightness = 0.10f;
    float max_brightness = 1.00f;
};
