#include "web_server.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "cJSON.h"
#include "clock_display.hpp"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "sdkconfig.h"
#include "settings.hpp"
#include "time_sync.hpp"
#include "wifi_mgr.hpp"

#if CONFIG_CLOCK_USE_HTTPS
#include "esp_https_server.h"
#endif

static const char *TAG = "web_server";

std::atomic<bool> g_reboot_requested{false};
std::atomic<bool> g_ota_in_progress{false};

#if CONFIG_CLOCK_USE_HTTPS
extern const uint8_t default_cert_pem_start[] asm("_binary_default_cert_pem_start");
extern const uint8_t default_cert_pem_end[] asm("_binary_default_cert_pem_end");
extern const uint8_t default_key_pem_start[] asm("_binary_default_key_pem_start");
extern const uint8_t default_key_pem_end[] asm("_binary_default_key_pem_end");

static std::vector<uint8_t> s_custom_cert;
static std::vector<uint8_t> s_custom_key;
static bool s_using_custom_cert = false;
#endif

static httpd_handle_t s_server = nullptr;
#if CONFIG_CLOCK_USE_HTTPS
static httpd_handle_t s_redirect_server = nullptr;
#endif

static bool parse_hms(const char *str, int &h, int &m, int &s) {
    if (!str) return false;
    h = 0;
    m = 0;
    s = 0;
    int n = std::sscanf(str, "%d:%d:%d", &h, &m, &s);
    if (n < 2) return false;
    return (h >= 0 && h <= 23 && m >= 0 && m <= 59 && s >= 0 && s <= 59);
}

static std::string format_hms(uint32_t sec_of_day) {
    char buf[12];
    std::snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu",
                  static_cast<unsigned long>((sec_of_day / 3600) % 24),
                  static_cast<unsigned long>((sec_of_day / 60) % 60),
                  static_cast<unsigned long>(sec_of_day % 60));
    return std::string(buf);
}

static esp_err_t send_json(httpd_req_t *req, cJSON *obj, const char *status = "200 OK") {
    char *str = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!str) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_ERR_NO_MEM;
    }
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, str, HTTPD_RESP_USE_STRLEN);
    cJSON_free(str);
    return err;
}

static bool read_req_body(httpd_req_t *req, std::string &out, size_t max_len = 8192) {
    if (req->content_len <= 0 || static_cast<size_t>(req->content_len) > max_len) {
        return false;
    }
    out.resize(static_cast<size_t>(req->content_len));
    size_t received = 0;
    while (received < out.size()) {
        int r = httpd_req_recv(req, out.data() + received, out.size() - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            return false;
        }
        received += static_cast<size_t>(r);
    }
    return true;
}

static bool check_basic_auth(httpd_req_t *req, const std::string &user, const std::string &pass) {
    size_t hdr_len = httpd_req_get_hdr_value_len(req, "Authorization");
    if (hdr_len == 0 || hdr_len > 256) return false;

    std::string hdr(hdr_len + 1, '\0');
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr.data(), hdr.size()) != ESP_OK) {
        return false;
    }
    hdr.resize(hdr_len);

    constexpr const char *PREFIX = "Basic ";
    if (hdr.rfind(PREFIX, 0) != 0) return false;

    std::string b64 = hdr.substr(std::strlen(PREFIX));
    unsigned char decoded[192] = {};
    size_t decoded_len = 0;
    if (mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &decoded_len,
                              reinterpret_cast<const unsigned char *>(b64.c_str()), b64.size()) != 0) {
        return false;
    }
    std::string expected = user + ":" + pass;
    return (decoded_len == expected.size() && std::memcmp(decoded, expected.data(), decoded_len) == 0);
}

static const char *mime_type_for(const std::string &path) {
    auto ends_with = [&](const char *suffix) {
        size_t slen = std::strlen(suffix);
        return path.size() >= slen && path.compare(path.size() - slen, slen, suffix) == 0;
    };
    if (ends_with(".html")) return "text/html; charset=utf-8";
    if (ends_with(".css")) return "text/css; charset=utf-8";
    if (ends_with(".js")) return "application/javascript; charset=utf-8";
    if (ends_with(".svg")) return "image/svg+xml";
    if (ends_with(".ico")) return "image/x-icon";
    if (ends_with(".png")) return "image/png";
    if (ends_with(".json")) return "application/json";
    return "application/octet-stream";
}

// ---------- API Handlers ----------

static esp_err_t api_get_status(httpd_req_t *req) {
    ClockSettings cfg = settings_copy();
    TimeStatus ts = time_sync_get_status();
    WifiStatus ws = wifi_mgr_get_status();
    const esp_app_desc_t *app = esp_app_get_description();

    char time_buf[16];
    std::snprintf(time_buf, sizeof(time_buf), "%02d:%02d:%02d",
                  ts.local_tm.tm_hour, ts.local_tm.tm_min, ts.local_tm.tm_sec);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "name", cfg.name.c_str());
    cJSON_AddStringToObject(root, "lang", cfg.lang.c_str());
    cJSON_AddBoolToObject(root, "powerOn", cfg.power_on);
    cJSON_AddBoolToObject(root, "timeValid", ts.valid);
    cJSON_AddStringToObject(root, "timeStr", time_buf);
    cJSON_AddNumberToObject(root, "hour", ts.local_tm.tm_hour);
    cJSON_AddNumberToObject(root, "minute", ts.local_tm.tm_min);
    cJSON_AddNumberToObject(root, "second", ts.local_tm.tm_sec);
    cJSON_AddBoolToObject(root, "isNtp", ts.is_ntp);
    cJSON_AddBoolToObject(root, "syncFresh", ts.sync_fresh);
    cJSON_AddNumberToObject(root, "lastSyncAgeSec", static_cast<double>(ts.last_sync_age_sec));
    cJSON_AddStringToObject(root, "posixTz", ts.posix_tz.c_str());
    cJSON_AddNumberToObject(root, "brightness", clock_display_get_brightness());
    cJSON_AddNumberToObject(root, "ldrRaw", clock_display_get_ldr_raw());

    cJSON_AddBoolToObject(root, "wifiConnected", ws.sta_connected);
    cJSON_AddStringToObject(root, "staIp", ws.sta_ip.c_str());
    cJSON_AddNumberToObject(root, "rssi", ws.rssi);
    cJSON_AddNumberToObject(root, "wifiChannel", ws.channel);
    cJSON_AddStringToObject(root, "wifiCountry", ws.active_country.c_str());
    cJSON_AddBoolToObject(root, "apActive", ws.ap_active);
    cJSON_AddStringToObject(root, "apIp", ws.ap_ip.c_str());

#if CONFIG_CLOCK_USE_HTTPS
    cJSON_AddBoolToObject(root, "https", true);
    cJSON_AddBoolToObject(root, "customCert", s_using_custom_cert);
#else
    cJSON_AddBoolToObject(root, "https", false);
    cJSON_AddBoolToObject(root, "customCert", false);
#endif
    cJSON_AddStringToObject(root, "fwVersion", app->version);
    cJSON_AddStringToObject(root, "fwDate", app->date);
    cJSON_AddStringToObject(root, "idfVersion", esp_get_idf_version());
    cJSON_AddStringToObject(root, "target", CONFIG_IDF_TARGET);

    return send_json(req, root);
}

static cJSON *tz_to_json(const TzRule &r) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "month", r.month);
    cJSON_AddNumberToObject(o, "week", r.week);
    cJSON_AddNumberToObject(o, "day", r.day);
    cJSON_AddNumberToObject(o, "hour", r.hour);
    cJSON_AddNumberToObject(o, "offsetMin", r.offset_min);
    return o;
}

static esp_err_t api_get_settings(httpd_req_t *req) {
    ClockSettings cfg = settings_copy();
    cJSON *root = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "lang", cfg.lang.c_str());
    cJSON_AddStringToObject(root, "name", cfg.name.c_str());
    cJSON_AddNumberToObject(root, "apChannel", cfg.ap_channel);
    cJSON_AddStringToObject(root, "wifiSsid", cfg.wifi_ssid.c_str());
    cJSON_AddBoolToObject(root, "wifiPskSet", !cfg.wifi_psk.empty());
    cJSON_AddStringToObject(root, "wifiCountry", cfg.wifi_country.c_str());
    cJSON_AddStringToObject(root, "ntpServer", cfg.ntp_server.c_str());
    cJSON_AddBoolToObject(root, "autoOnOffEnable", cfg.auto_onoff_enable);
    cJSON_AddStringToObject(root, "autoOnTime", format_hms(cfg.auto_on_sec).c_str());
    cJSON_AddStringToObject(root, "autoOffTime", format_hms(cfg.auto_off_sec).c_str());
    cJSON_AddStringToObject(root, "colHour", cfg.col_hour.to_hex().c_str());
    cJSON_AddStringToObject(root, "colMinute", cfg.col_minute.to_hex().c_str());
    cJSON_AddStringToObject(root, "colSecond", cfg.col_second.to_hex().c_str());
    cJSON_AddItemToObject(root, "tzDst", tz_to_json(cfg.tz_dst));
    cJSON_AddItemToObject(root, "tzStd", tz_to_json(cfg.tz_std));
    cJSON_AddNumberToObject(root, "minBrightness", cfg.min_brightness);
    cJSON_AddNumberToObject(root, "maxBrightness", cfg.max_brightness);

    return send_json(req, root);
}

static void parse_tz_from_json(const cJSON *obj, TzRule &r) {
    if (!cJSON_IsObject(obj)) return;
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, "month"); cJSON_IsNumber(v) && v->valueint >= 1 && v->valueint <= 12)
        r.month = static_cast<uint8_t>(v->valueint);
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, "week"); cJSON_IsNumber(v) && v->valueint >= 1 && v->valueint <= 5)
        r.week = static_cast<uint8_t>(v->valueint);
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, "day"); cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint <= 6)
        r.day = static_cast<uint8_t>(v->valueint);
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, "hour"); cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint <= 23)
        r.hour = static_cast<uint8_t>(v->valueint);
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, "offsetMin"); cJSON_IsNumber(v) && v->valueint >= -840 && v->valueint <= 840)
        r.offset_min = static_cast<int16_t>(v->valueint);
}

static esp_err_t api_post_settings(httpd_req_t *req) {
    std::string body;
    if (!read_req_body(req, body)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
        return ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(body.c_str());
    if (!root || !cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    ClockSettings cfg = settings_copy();
    bool ap_changed = false;
    bool sta_changed = false;
    bool time_changed = false;

    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "lang"); cJSON_IsString(v) && v->valuestring) {
        std::string l = v->valuestring;
        if (l == "de" || l == "en") cfg.lang = l;
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "name"); cJSON_IsString(v) && v->valuestring) {
        std::string n = v->valuestring;
        if (n.size() >= 3 && n.size() <= 32 && n != cfg.name) {
            cfg.name = n;
            ap_changed = true;
        }
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "wifiSsid"); cJSON_IsString(v) && v->valuestring) {
        std::string ssid = v->valuestring;
        if (ssid.size() <= 32 && ssid != cfg.wifi_ssid) {
            cfg.wifi_ssid = ssid;
            sta_changed = true;
        }
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "wifiPsk"); cJSON_IsString(v) && v->valuestring) {
        std::string psk = v->valuestring;
        if (psk.size() <= 63 && (!psk.empty() || sta_changed)) {
            cfg.wifi_psk = psk;
            sta_changed = true;
        }
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "wifiCountry"); cJSON_IsString(v) && v->valuestring) {
        std::string cc = v->valuestring;
        if (cc.size() == 2 && cc != cfg.wifi_country) {
            cfg.wifi_country = cc;
            sta_changed = true;
        }
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "ntpServer"); cJSON_IsString(v) && v->valuestring) {
        std::string ntp = v->valuestring;
        if (ntp.size() <= 64 && ntp != cfg.ntp_server) {
            cfg.ntp_server = ntp;
            time_changed = true;
        }
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "autoOnOffEnable"); cJSON_IsBool(v)) {
        cfg.auto_onoff_enable = cJSON_IsTrue(v);
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "autoOnTime"); cJSON_IsString(v) && v->valuestring) {
        int h, m, s;
        if (parse_hms(v->valuestring, h, m, s)) {
            cfg.auto_on_sec = static_cast<uint32_t>(h * 3600 + m * 60 + s);
        }
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "autoOffTime"); cJSON_IsString(v) && v->valuestring) {
        int h, m, s;
        if (parse_hms(v->valuestring, h, m, s)) {
            cfg.auto_off_sec = static_cast<uint32_t>(h * 3600 + m * 60 + s);
        }
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "colHour"); cJSON_IsString(v) && v->valuestring) {
        Color::from_hex(v->valuestring, cfg.col_hour);
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "colMinute"); cJSON_IsString(v) && v->valuestring) {
        Color::from_hex(v->valuestring, cfg.col_minute);
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "colSecond"); cJSON_IsString(v) && v->valuestring) {
        Color::from_hex(v->valuestring, cfg.col_second);
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "tzDst"); cJSON_IsObject(v)) {
        parse_tz_from_json(v, cfg.tz_dst);
        time_changed = true;
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "tzStd"); cJSON_IsObject(v)) {
        parse_tz_from_json(v, cfg.tz_std);
        time_changed = true;
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "minBrightness"); cJSON_IsNumber(v)) {
        if (v->valuedouble >= 0.02 && v->valuedouble <= 1.0) cfg.min_brightness = static_cast<float>(v->valuedouble);
    }
    if (const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "maxBrightness"); cJSON_IsNumber(v)) {
        if (v->valuedouble >= 0.05 && v->valuedouble <= 1.0) cfg.max_brightness = static_cast<float>(v->valuedouble);
    }
    if (cfg.min_brightness > cfg.max_brightness) {
        cfg.min_brightness = cfg.max_brightness;
    }

    cJSON_Delete(root);

    settings_set(cfg);
    esp_err_t save_err = settings_save();

    if (ap_changed) wifi_mgr_apply_ap(cfg);
    if (time_changed) time_sync_apply_settings(cfg);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", save_err == ESP_OK);
    esp_err_t send_err = send_json(req, resp);

    if (sta_changed) wifi_mgr_apply_sta(cfg);
    return send_err;
}

static esp_err_t api_post_power(httpd_req_t *req) {
    std::string body;
    if (!read_req_body(req, body)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(body.c_str());
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "powerOn");
    if (cJSON_IsBool(v)) {
        settings_set_power(cJSON_IsTrue(v));
    }
    cJSON_Delete(root);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    cJSON_AddBoolToObject(resp, "powerOn", settings_get_power());
    return send_json(req, resp);
}

static esp_err_t api_post_time(httpd_req_t *req) {
    std::string body;
    if (!read_req_body(req, body)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(body.c_str());
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }
    bool ok = false;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, "time");
    if (cJSON_IsString(v) && v->valuestring) {
        int h, m, s;
        if (parse_hms(v->valuestring, h, m, s)) {
            time_sync_set_manual_hms(h, m, s);
            ok = true;
        }
    }
    cJSON_Delete(root);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", ok);
    return send_json(req, resp, ok ? "200 OK" : "400 Bad Request");
}

static esp_err_t api_post_reboot(httpd_req_t *req) {
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    esp_err_t err = send_json(req, resp);
    g_reboot_requested.store(true);
    return err;
}

static esp_err_t api_post_ota(httpd_req_t *req) {
    ClockSettings cfg = settings_copy();
    if (!check_basic_auth(req, cfg.name, cfg.ap_psk)) {
        httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"LED Clock OTA\"");
        httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
        return ESP_FAIL;
    }

    if (req->content_len <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty firmware image");
        return ESP_FAIL;
    }

    const esp_partition_t *update_part = esp_ota_get_next_update_partition(nullptr);
    if (!update_part) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No OTA partition");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Starting OTA update to partition '%s' (%d bytes)", update_part->label, req->content_len);

    // Pause normal LED updates during flash writes to avoid WS2812 RMT timing glitches
    struct OtaGuard {
        bool keep_active = false;
        OtaGuard() { g_ota_in_progress.store(true); }
        ~OtaGuard() {
            if (!keep_active) {
                g_ota_in_progress.store(false);
            }
        }
    } ota_guard;
    vTaskDelay(pdMS_TO_TICKS(100));

    esp_ota_handle_t ota_handle = 0;
    esp_err_t err = esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA begin failed");
        return ESP_FAIL;
    }

    std::vector<char> buf(4096);
    int remaining = req->content_len;
    while (remaining > 0) {
        int to_read = std::min(remaining, static_cast<int>(buf.size()));
        int r = httpd_req_recv(req, buf.data(), to_read);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            ESP_LOGE(TAG, "OTA receive error");
            esp_ota_abort(ota_handle);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Receive error");
            return ESP_FAIL;
        }
        err = esp_ota_write(ota_handle, buf.data(), static_cast<size_t>(r));
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(err));
            esp_ota_abort(ota_handle);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Write error");
            return ESP_FAIL;
        }
        remaining -= r;
    }

    err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end failed: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid firmware image");
        return ESP_FAIL;
    }

    err = esp_ota_set_boot_partition(update_part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Set boot partition failed");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "OTA update complete, scheduling reboot");
    ota_guard.keep_active = true;
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    esp_err_t send_err = send_json(req, resp);
    g_reboot_requested.store(true);
    return send_err;
}

static bool require_admin_auth(httpd_req_t *req, const char *realm) {
    ClockSettings cfg = settings_copy();
    if (!check_basic_auth(req, cfg.name, cfg.ap_psk)) {
        std::string hdr = std::string("Basic realm=\"") + realm + "\"";
        httpd_resp_set_hdr(req, "WWW-Authenticate", hdr.c_str());
        httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
        return false;
    }
    return true;
}

static esp_err_t api_get_backup(httpd_req_t *req) {
    if (!require_admin_auth(req, "LED Clock Backup")) {
        return ESP_FAIL;
    }
    std::string json = settings_export_json();
    if (json.empty()) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Export failed");
        return ESP_FAIL;
    }
    ClockSettings cfg = settings_copy();
    std::string safe_name;
    for (char c : cfg.name) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_') {
            safe_name.push_back(c);
        } else {
            safe_name.push_back('_');
        }
    }
    if (safe_name.empty()) safe_name = "clock";
    std::string disp = "attachment; filename=\"" + safe_name + "-settings.json\"";

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Disposition", disp.c_str());
    return httpd_resp_send(req, json.data(), static_cast<ssize_t>(json.size()));
}

static esp_err_t api_post_backup(httpd_req_t *req) {
    if (!require_admin_auth(req, "LED Clock Restore")) {
        return ESP_FAIL;
    }
    std::string body;
    if (!read_req_body(req, body, 16384)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
        return ESP_FAIL;
    }
    ClockSettings prev = settings_copy();
    esp_err_t err = settings_import_json(body);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid settings JSON");
        return ESP_FAIL;
    }
    ClockSettings cfg = settings_copy();
    const bool ap_changed = (cfg.name != prev.name || cfg.ap_channel != prev.ap_channel);
    const bool sta_changed = (cfg.wifi_ssid != prev.wifi_ssid ||
                              cfg.wifi_psk != prev.wifi_psk ||
                              cfg.wifi_country != prev.wifi_country);

    time_sync_apply_settings(cfg);
    if (ap_changed) wifi_mgr_apply_ap(cfg);

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    esp_err_t send_err = send_json(req, resp);

    if (sta_changed) wifi_mgr_apply_sta(cfg);
    return send_err;
}

static esp_err_t api_post_www(httpd_req_t *req) {
    if (!require_admin_auth(req, "LED Clock WebUI")) {
        return ESP_FAIL;
    }
    char query[128] = {};
    char filename[64] = {};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "file", filename, sizeof(filename)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing file parameter");
        return ESP_FAIL;
    }
    const bool allowed = (std::strcmp(filename, "index.html") == 0 ||
                          std::strcmp(filename, "system.html") == 0 ||
                          std::strcmp(filename, "style.css") == 0 ||
                          std::strcmp(filename, "app.js") == 0 ||
                          std::strcmp(filename, "favicon.svg") == 0);
    if (!allowed) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unsupported filename");
        return ESP_FAIL;
    }
    if (req->content_len <= 0 || req->content_len > 131072) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid content length");
        return ESP_FAIL;
    }

    mkdir(WWW_BASE_PATH, 0755);
    std::string dst_path = std::string(WWW_BASE_PATH) + "/" + filename;
    std::string tmp_path = dst_path + ".tmp";

    FILE *f = std::fopen(tmp_path.c_str(), "wb");
    if (!f) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to open file");
        return ESP_FAIL;
    }

    char buf[2048];
    int remaining = req->content_len;
    while (remaining > 0) {
        int to_read = remaining < static_cast<int>(sizeof(buf)) ? remaining : static_cast<int>(sizeof(buf));
        int r = httpd_req_recv(req, buf, to_read);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            std::fclose(f);
            std::remove(tmp_path.c_str());
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Receive failed");
            return ESP_FAIL;
        }
        if (std::fwrite(buf, 1, static_cast<size_t>(r), f) != static_cast<size_t>(r)) {
            std::fclose(f);
            std::remove(tmp_path.c_str());
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Write failed");
            return ESP_FAIL;
        }
        remaining -= r;
    }
    std::fflush(f);
    std::fclose(f);

    std::remove(dst_path.c_str());
    if (std::rename(tmp_path.c_str(), dst_path.c_str()) != 0) {
        std::remove(tmp_path.c_str());
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Rename failed");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Updated Web-UI asset %s (%d bytes)", dst_path.c_str(), req->content_len);
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    cJSON_AddStringToObject(resp, "file", filename);
    return send_json(req, resp);
}

#if CONFIG_CLOCK_USE_HTTPS
static bool write_file_atomic(const char *path, const char *tmp_path, const std::string &data) {
    FILE *f = std::fopen(tmp_path, "wb");
    if (!f) return false;
    size_t written = std::fwrite(data.data(), 1, data.size(), f);
    std::fflush(f);
    std::fclose(f);
    if (written != data.size()) {
        std::remove(tmp_path);
        return false;
    }
    std::remove(path);
    if (std::rename(tmp_path, path) != 0) {
        std::remove(tmp_path);
        return false;
    }
    return true;
}

static esp_err_t api_post_cert(httpd_req_t *req) {
    if (!require_admin_auth(req, "LED Clock Certificate")) {
        return ESP_FAIL;
    }
    std::string body;
    if (!read_req_body(req, body, 24576)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body");
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(body.c_str());
    if (!root || !cJSON_IsObject(root)) {
        if (root) cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }
    const cJSON *cj = cJSON_GetObjectItemCaseSensitive(root, "cert");
    const cJSON *kj = cJSON_GetObjectItemCaseSensitive(root, "key");
    if (!cJSON_IsString(cj) || !cj->valuestring || !cJSON_IsString(kj) || !kj->valuestring) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing cert or key");
        return ESP_FAIL;
    }
    std::string cert = cj->valuestring;
    std::string key = kj->valuestring;
    cJSON_Delete(root);

    const bool cert_ok = cert.size() <= 16384 &&
                         cert.find("-----BEGIN CERTIFICATE-----") != std::string::npos &&
                         cert.find("-----END CERTIFICATE-----") != std::string::npos;
    const bool key_ok = key.size() <= 16384 &&
                        key.find("-----BEGIN ") != std::string::npos &&
                        key.find("PRIVATE KEY-----") != std::string::npos &&
                        key.find("-----END ") != std::string::npos;
    if (!cert_ok || !key_ok) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid PEM format");
        return ESP_FAIL;
    }

    mkdir(CERT_DIR_PATH, 0755);
    if (!write_file_atomic(CERT_FILE_PATH, "/storage/certs/cert.tmp", cert) ||
        !write_file_atomic(KEY_FILE_PATH, "/storage/certs/key.tmp", key)) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to write cert");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Custom HTTPS certificate uploaded, scheduling reboot");
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    esp_err_t send_err = send_json(req, resp);
    g_reboot_requested.store(true);
    return send_err;
}

static esp_err_t api_delete_cert(httpd_req_t *req) {
    if (!require_admin_auth(req, "LED Clock Certificate")) {
        return ESP_FAIL;
    }
    std::remove(CERT_FILE_PATH);
    std::remove(KEY_FILE_PATH);

    ESP_LOGI(TAG, "Custom HTTPS certificate removed, scheduling reboot");
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    esp_err_t send_err = send_json(req, resp);
    g_reboot_requested.store(true);
    return send_err;
}
#endif

// ---------- Static File Handler ----------

static esp_err_t static_file_handler(httpd_req_t *req) {
    std::string uri = req->uri;
    size_t qpos = uri.find('?');
    if (qpos != std::string::npos) uri.resize(qpos);

    if (uri == "/" || uri.empty()) {
        uri = "/index.html";
    }
    if (uri.find("..") != std::string::npos) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Forbidden");
        return ESP_FAIL;
    }

    std::string full_path = std::string(WWW_BASE_PATH) + uri;
    FILE *f = std::fopen(full_path.c_str(), "rb");
    if (!f) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not Found");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, mime_type_for(full_path));
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");

    char chunk[2048];
    size_t n = 0;
    while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (httpd_resp_send_chunk(req, chunk, static_cast<ssize_t>(n)) != ESP_OK) {
            std::fclose(f);
            httpd_resp_sendstr_chunk(req, nullptr);
            return ESP_FAIL;
        }
    }
    std::fclose(f);
    return httpd_resp_send_chunk(req, nullptr, 0);
}

#if CONFIG_CLOCK_USE_HTTPS
static bool read_pem_file(const char *path, std::vector<uint8_t> &out) {
    FILE *f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long len = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 16384) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(len) + 1);
    size_t n = std::fread(out.data(), 1, static_cast<size_t>(len), f);
    std::fclose(f);
    if (n != static_cast<size_t>(len)) {
        out.clear();
        return false;
    }
    out[static_cast<size_t>(len)] = '\0';
    return true;
}

static esp_err_t http_redirect_handler(httpd_req_t *req) {
    char host[128] = "192.168.4.1";
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) == ESP_OK) {
        // Strip :80 if present
        char *colon = std::strchr(host, ':');
        if (colon) *colon = '\0';
    }
    std::string location = std::string("https://") + host + req->uri;
    httpd_resp_set_status(req, "301 Moved Permanently");
    httpd_resp_set_hdr(req, "Location", location.c_str());
    return httpd_resp_send(req, nullptr, 0);
}
#endif

static void register_routes(httpd_handle_t server) {
    const httpd_uri_t routes[] = {
        {"/api/status", HTTP_GET, api_get_status, nullptr},
        {"/api/settings", HTTP_GET, api_get_settings, nullptr},
        {"/api/settings", HTTP_POST, api_post_settings, nullptr},
        {"/api/power", HTTP_POST, api_post_power, nullptr},
        {"/api/time", HTTP_POST, api_post_time, nullptr},
        {"/api/reboot", HTTP_POST, api_post_reboot, nullptr},
        {"/api/ota", HTTP_POST, api_post_ota, nullptr},
        {"/api/backup", HTTP_GET, api_get_backup, nullptr},
        {"/api/backup", HTTP_POST, api_post_backup, nullptr},
        {"/api/www", HTTP_POST, api_post_www, nullptr},
#if CONFIG_CLOCK_USE_HTTPS
        {"/api/cert", HTTP_POST, api_post_cert, nullptr},
        {"/api/cert", HTTP_DELETE, api_delete_cert, nullptr},
#endif
        {"/*", HTTP_GET, static_file_handler, nullptr},
    };
    for (const auto &r : routes) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &r));
    }
}

esp_err_t web_server_start() {
#if CONFIG_CLOCK_USE_HTTPS
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
    httpd_ssl_config_t conf = HTTPD_SSL_CONFIG_DEFAULT();
#pragma GCC diagnostic pop
    conf.httpd.uri_match_fn = httpd_uri_match_wildcard;
    conf.httpd.max_uri_handlers = 16;
    conf.httpd.stack_size = 10240;

    if (read_pem_file(CERT_FILE_PATH, s_custom_cert) && read_pem_file(KEY_FILE_PATH, s_custom_key)) {
        conf.servercert = s_custom_cert.data();
        conf.servercert_len = s_custom_cert.size();
        conf.prvtkey_pem = s_custom_key.data();
        conf.prvtkey_len = s_custom_key.size();
        s_using_custom_cert = true;
        ESP_LOGI(TAG, "Using custom HTTPS certificate from %s", CERT_FILE_PATH);
    } else {
        conf.servercert = default_cert_pem_start;
        conf.servercert_len = static_cast<size_t>(default_cert_pem_end - default_cert_pem_start);
        conf.prvtkey_pem = default_key_pem_start;
        conf.prvtkey_len = static_cast<size_t>(default_key_pem_end - default_key_pem_start);
        s_using_custom_cert = false;
        ESP_LOGI(TAG, "Using embedded fallback ECDSA HTTPS certificate");
    }

    esp_err_t err = httpd_ssl_start(&s_server, &conf);
    if (err != ESP_OK && s_using_custom_cert) {
        ESP_LOGE(TAG, "Custom cert failed (%s), falling back to embedded certificate", esp_err_to_name(err));
        conf.servercert = default_cert_pem_start;
        conf.servercert_len = static_cast<size_t>(default_cert_pem_end - default_cert_pem_start);
        conf.prvtkey_pem = default_key_pem_start;
        conf.prvtkey_len = static_cast<size_t>(default_key_pem_end - default_key_pem_start);
        s_using_custom_cert = false;
        err = httpd_ssl_start(&s_server, &conf);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_ssl_start failed: %s", esp_err_to_name(err));
        return err;
    }
    register_routes(s_server);
    ESP_LOGI(TAG, "HTTPS server started on port 443");

    // Lightweight HTTP -> HTTPS redirect on port 80
    httpd_config_t redir_cfg = HTTPD_DEFAULT_CONFIG();
    redir_cfg.server_port = 80;
    redir_cfg.ctrl_port = 32770;
    redir_cfg.uri_match_fn = httpd_uri_match_wildcard;
    redir_cfg.max_uri_handlers = 2;
    redir_cfg.stack_size = 4096;
    if (httpd_start(&s_redirect_server, &redir_cfg) == ESP_OK) {
        httpd_uri_t any_get = {"/*", HTTP_GET, http_redirect_handler, nullptr};
        httpd_register_uri_handler(s_redirect_server, &any_get);
        ESP_LOGI(TAG, "HTTP->HTTPS redirect started on port 80");
    }
    return ESP_OK;
#else
    httpd_config_t conf = HTTPD_DEFAULT_CONFIG();
    conf.uri_match_fn = httpd_uri_match_wildcard;
    conf.max_uri_handlers = 16;
    conf.stack_size = 8192;

    esp_err_t err = httpd_start(&s_server, &conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }
    register_routes(s_server);
    ESP_LOGI(TAG, "HTTP server started on port 80");
    return ESP_OK;
#endif
}
