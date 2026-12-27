#pragma once

#include "clock_types.hpp"
#include "esp_err.h"

constexpr const char *STORAGE_BASE_PATH = "/storage";
constexpr const char *SETTINGS_FILE_PATH = "/storage/settings.json";
constexpr const char *WWW_BASE_PATH = "/storage/www";
constexpr const char *CERT_FILE_PATH = "/storage/certs/cert.pem";
constexpr const char *KEY_FILE_PATH = "/storage/certs/key.pem";

esp_err_t storage_init();
esp_err_t settings_load();
esp_err_t settings_save();

ClockSettings settings_copy();
void settings_set(const ClockSettings &updated);
void settings_set_power(bool on);
bool settings_get_power();
