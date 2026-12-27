#pragma once

#include <atomic>
#include "esp_err.h"

extern std::atomic<bool> g_reboot_requested;

esp_err_t web_server_start();
