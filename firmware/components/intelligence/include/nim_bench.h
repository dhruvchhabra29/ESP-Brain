#pragma once

#include <stddef.h>

#include "esp_err.h"

#define NIM_PROVISION_LIMIT 1024

char *nim_bench_reserve(void);
void nim_bench_cancel(void);
esp_err_t nim_bench_start(size_t size, int live);
void nim_bench_status(void);
