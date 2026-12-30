#pragma once

#include <ctime>
#include "clock_types.hpp"
#include "esp_err.h"

esp_err_t clock_display_init();
void clock_display_sample_brightness();
float clock_display_get_brightness();
int clock_display_get_ldr_raw();

void clock_display_render_time(const struct tm &local_tm, bool sync_ok, const ClockSettings &cfg);
void clock_display_render_waiting(const ClockSettings &cfg);
void clock_display_render_ota(const ClockSettings &cfg);
void clock_display_render_shutdown(uint8_t step);
void clock_display_clear();
