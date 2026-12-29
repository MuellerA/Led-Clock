#include "settings.hpp"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include "cJSON.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

static const char *TAG = "settings";

static ClockSettings s_settings;
static SemaphoreHandle_t s_mutex = nullptr;

static std::string default_device_name() {
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char buf[24];
    std::snprintf(buf, sizeof(buf), "Clock-%02x%02x%02x", mac[3], mac[4], mac[5]);
    return std::string(buf);
}

static void init_defaults(ClockSettings &cfg) {
    cfg = ClockSettings{};
    cfg.name = default_device_name();
    cfg.ap_psk = CONFIG_CLOCK_DEFAULT_PASSWORD;
    cfg.wifi_country = CONFIG_CLOCK_WIFI_COUNTRY;
}

static void load_tz_rule(const cJSON *obj, TzRule &rule) {
    if (!cJSON_IsObject(obj)) return;
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(obj, "month");
    const cJSON *w = cJSON_GetObjectItemCaseSensitive(obj, "week");
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(obj, "day");
    const cJSON *h = cJSON_GetObjectItemCaseSensitive(obj, "hour");
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(obj, "offsetMin");
    if (cJSON_IsNumber(m) && m->valueint >= 1 && m->valueint <= 12) rule.month = static_cast<uint8_t>(m->valueint);
    if (cJSON_IsNumber(w) && w->valueint >= 1 && w->valueint <= 5) rule.week = static_cast<uint8_t>(w->valueint);
    if (cJSON_IsNumber(d) && d->valueint >= 0 && d->valueint <= 6) rule.day = static_cast<uint8_t>(d->valueint);
    if (cJSON_IsNumber(h) && h->valueint >= 0 && h->valueint <= 23) rule.hour = static_cast<uint8_t>(h->valueint);
    if (cJSON_IsNumber(o) && o->valueint >= -840 && o->valueint <= 840) rule.offset_min = static_cast<int16_t>(o->valueint);
}

static cJSON *tz_rule_to_json(const TzRule &rule) {
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "month", rule.month);
    cJSON_AddNumberToObject(obj, "week", rule.week);
    cJSON_AddNumberToObject(obj, "day", rule.day);
    cJSON_AddNumberToObject(obj, "hour", rule.hour);
    cJSON_AddNumberToObject(obj, "offsetMin", rule.offset_min);
    return obj;
}

esp_err_t storage_init() {
    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutex();
    }

    esp_vfs_littlefs_conf_t conf = {};
    conf.base_path = STORAGE_BASE_PATH;
    conf.partition_label = "storage";
    conf.format_if_mount_failed = true;
    conf.dont_mount = false;

    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to mount LittleFS (%s)", esp_err_to_name(err));
        return err;
    }

    size_t total = 0, used = 0;
    if (esp_littlefs_info(conf.partition_label, &total, &used) == ESP_OK) {
        ESP_LOGI(TAG, "LittleFS mounted at %s: total=%u KB, used=%u KB",
                 STORAGE_BASE_PATH, static_cast<unsigned>(total / 1024), static_cast<unsigned>(used / 1024));
    }
    return ESP_OK;
}

static bool parse_settings_json(const std::string &json_str, ClockSettings &cfg) {
    cJSON *root = cJSON_Parse(json_str.c_str());
    if (!root || !cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        return false;
    }

    auto get_str = [&](const char *key, std::string &dst) {
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
        if (cJSON_IsString(item) && item->valuestring) dst = item->valuestring;
    };
    auto get_bool = [&](const char *key, bool &dst) {
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
        if (cJSON_IsBool(item)) dst = cJSON_IsTrue(item);
    };

    get_str("lang", cfg.lang);
    if (cfg.lang != "de" && cfg.lang != "en") cfg.lang = "de";

    get_str("name", cfg.name);
    if (cfg.name.size() < 3 || cfg.name.size() > 32) cfg.name = default_device_name();

    const cJSON *ap_ch = cJSON_GetObjectItemCaseSensitive(root, "apChannel");
    if (cJSON_IsNumber(ap_ch) && ap_ch->valueint >= 1 && ap_ch->valueint <= 13) {
        cfg.ap_channel = static_cast<uint8_t>(ap_ch->valueint);
    }

    get_str("wifiSsid", cfg.wifi_ssid);
    get_str("wifiPsk", cfg.wifi_psk);
    get_str("wifiCountry", cfg.wifi_country);
    if (cfg.wifi_country.size() != 2) cfg.wifi_country = CONFIG_CLOCK_WIFI_COUNTRY;
    get_str("ntpServer", cfg.ntp_server);

    get_bool("autoOnOffEnable", cfg.auto_onoff_enable);
    const cJSON *on_s = cJSON_GetObjectItemCaseSensitive(root, "autoOnSec");
    if (cJSON_IsNumber(on_s) && on_s->valueint >= 0 && on_s->valueint < 86400) {
        cfg.auto_on_sec = static_cast<uint32_t>(on_s->valueint);
    }
    const cJSON *off_s = cJSON_GetObjectItemCaseSensitive(root, "autoOffSec");
    if (cJSON_IsNumber(off_s) && off_s->valueint >= 0 && off_s->valueint < 86400) {
        cfg.auto_off_sec = static_cast<uint32_t>(off_s->valueint);
    }

    if (const cJSON *c = cJSON_GetObjectItemCaseSensitive(root, "colHour"); cJSON_IsString(c) && c->valuestring) {
        Color::from_hex(c->valuestring, cfg.col_hour);
    }
    if (const cJSON *c = cJSON_GetObjectItemCaseSensitive(root, "colMinute"); cJSON_IsString(c) && c->valuestring) {
        Color::from_hex(c->valuestring, cfg.col_minute);
    }
    if (const cJSON *c = cJSON_GetObjectItemCaseSensitive(root, "colSecond"); cJSON_IsString(c) && c->valuestring) {
        Color::from_hex(c->valuestring, cfg.col_second);
    }

    load_tz_rule(cJSON_GetObjectItemCaseSensitive(root, "tzDst"), cfg.tz_dst);
    load_tz_rule(cJSON_GetObjectItemCaseSensitive(root, "tzStd"), cfg.tz_std);

    const cJSON *min_b = cJSON_GetObjectItemCaseSensitive(root, "minBrightness");
    if (cJSON_IsNumber(min_b) && min_b->valuedouble >= 0.02 && min_b->valuedouble <= 1.0) {
        cfg.min_brightness = static_cast<float>(min_b->valuedouble);
    }
    const cJSON *max_b = cJSON_GetObjectItemCaseSensitive(root, "maxBrightness");
    if (cJSON_IsNumber(max_b) && max_b->valuedouble >= 0.05 && max_b->valuedouble <= 1.0) {
        cfg.max_brightness = static_cast<float>(max_b->valuedouble);
    }
    if (cfg.min_brightness > cfg.max_brightness) {
        cfg.min_brightness = cfg.max_brightness;
    }

    cJSON_Delete(root);
    return true;
}

esp_err_t settings_load() {
    ClockSettings cfg;
    init_defaults(cfg);

    FILE *f = std::fopen(SETTINGS_FILE_PATH, "rb");
    if (!f) {
        ESP_LOGI(TAG, "No %s found, using defaults (AP=%s)", SETTINGS_FILE_PATH, cfg.name.c_str());
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_settings = cfg;
        xSemaphoreGive(s_mutex);
        return ESP_OK;
    }

    std::fseek(f, 0, SEEK_END);
    long len = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 16384) {
        std::fclose(f);
        ESP_LOGW(TAG, "Invalid settings file size (%ld), using defaults", len);
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_settings = cfg;
        xSemaphoreGive(s_mutex);
        return ESP_OK;
    }

    std::string buf(static_cast<size_t>(len), '\0');
    size_t read_n = std::fread(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    buf.resize(read_n);

    if (!parse_settings_json(buf, cfg)) {
        ESP_LOGW(TAG, "Failed to parse settings JSON, using defaults");
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_settings = cfg;
        xSemaphoreGive(s_mutex);
        return ESP_OK;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_settings = cfg;
    xSemaphoreGive(s_mutex);

    ESP_LOGI(TAG, "Settings loaded (name=%s, ssid=%s, ntp=%s)",
             cfg.name.c_str(), cfg.wifi_ssid.c_str(), cfg.ntp_server.c_str());
    return ESP_OK;
}

std::string settings_export_json() {
    ClockSettings cfg = settings_copy();

    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "version", 1);
    cJSON_AddStringToObject(root, "lang", cfg.lang.c_str());
    cJSON_AddStringToObject(root, "name", cfg.name.c_str());
    cJSON_AddNumberToObject(root, "apChannel", cfg.ap_channel);
    cJSON_AddStringToObject(root, "wifiSsid", cfg.wifi_ssid.c_str());
    cJSON_AddStringToObject(root, "wifiPsk", cfg.wifi_psk.c_str());
    cJSON_AddStringToObject(root, "wifiCountry", cfg.wifi_country.c_str());
    cJSON_AddStringToObject(root, "ntpServer", cfg.ntp_server.c_str());
    cJSON_AddBoolToObject(root, "autoOnOffEnable", cfg.auto_onoff_enable);
    cJSON_AddNumberToObject(root, "autoOnSec", cfg.auto_on_sec);
    cJSON_AddNumberToObject(root, "autoOffSec", cfg.auto_off_sec);
    cJSON_AddStringToObject(root, "colHour", cfg.col_hour.to_hex().c_str());
    cJSON_AddStringToObject(root, "colMinute", cfg.col_minute.to_hex().c_str());
    cJSON_AddStringToObject(root, "colSecond", cfg.col_second.to_hex().c_str());
    cJSON_AddItemToObject(root, "tzDst", tz_rule_to_json(cfg.tz_dst));
    cJSON_AddItemToObject(root, "tzStd", tz_rule_to_json(cfg.tz_std));
    cJSON_AddNumberToObject(root, "minBrightness", cfg.min_brightness);
    cJSON_AddNumberToObject(root, "maxBrightness", cfg.max_brightness);

    char *json_str = cJSON_Print(root);
    cJSON_Delete(root);
    if (!json_str) return {};
    std::string out(json_str);
    cJSON_free(json_str);
    return out;
}

esp_err_t settings_import_json(const std::string &json_str) {
    ClockSettings cfg;
    init_defaults(cfg);
    cfg.power_on = settings_get_power();
    if (!parse_settings_json(json_str, cfg)) {
        return ESP_ERR_INVALID_ARG;
    }
    settings_set(cfg);
    return settings_save();
}

esp_err_t settings_save() {
    std::string json_str = settings_export_json();
    if (json_str.empty()) return ESP_ERR_NO_MEM;

    constexpr const char *TMP_PATH = "/storage/settings.tmp";
    FILE *f = std::fopen(TMP_PATH, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s for writing", TMP_PATH);
        return ESP_FAIL;
    }

    size_t len = json_str.size();
    size_t written = std::fwrite(json_str.data(), 1, len, f);
    std::fflush(f);
    std::fclose(f);

    if (written != len) {
        ESP_LOGE(TAG, "Short write to %s", TMP_PATH);
        return ESP_FAIL;
    }

    std::remove(SETTINGS_FILE_PATH);
    if (std::rename(TMP_PATH, SETTINGS_FILE_PATH) != 0) {
        ESP_LOGE(TAG, "Failed to rename %s -> %s", TMP_PATH, SETTINGS_FILE_PATH);
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Settings saved to %s", SETTINGS_FILE_PATH);
    return ESP_OK;
}

ClockSettings settings_copy() {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    ClockSettings copy = s_settings;
    xSemaphoreGive(s_mutex);
    return copy;
}

void settings_set(const ClockSettings &updated) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_settings = updated;
    xSemaphoreGive(s_mutex);
}

void settings_set_power(bool on) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_settings.power_on = on;
    xSemaphoreGive(s_mutex);
}

bool settings_get_power() {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool on = s_settings.power_on;
    xSemaphoreGive(s_mutex);
    return on;
}
