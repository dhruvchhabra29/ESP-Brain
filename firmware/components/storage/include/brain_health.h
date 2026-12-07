#pragma once

#include "brain_keeper.h"

#define BRAIN_DEFAULT_STALE_DAYS 60

typedef struct {
    unsigned checked, corrupt, broken, historical, stale, unknown_time;
    unsigned queued, review, approved, archived, duplicate, job_errors;
    unsigned next;
    int more;
} brain_health_t;

int brain_health_scan(keeper_t *keeper, int wiki, unsigned offset, const char *as_of,
                      unsigned stale_days, brain_health_t *health);
