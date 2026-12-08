#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#define NIM_PROVISION_LIMIT 1024

typedef esp_err_t (*nim_station_acquire_t)(const char *ssid, const char *password, bool scan);
typedef void (*nim_station_release_t)(void);

char *nim_bench_reserve(void);
char *nim_bench_reserve_shared(void);
void nim_bench_cancel(void);
bool nim_bench_stop_retries(void);
esp_err_t nim_bench_start(size_t size, int live);
void nim_bench_status(void);
esp_err_t nim_bench_schedule_start(size_t size);
esp_err_t nim_bench_uplink_start(size_t size);
void nim_bench_schedule_status(void);
esp_err_t nim_bench_schedule_clear(void);

void auto_rearm_schedules(void);

esp_err_t nim_bench_hotspot_reserve(nim_station_acquire_t acquire, nim_station_release_t release);
bool nim_bench_hotspot_release(void);
