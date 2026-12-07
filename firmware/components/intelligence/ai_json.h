#pragma once

#include <stddef.h>

#include "cJSON.h"

// Input must provide a trailing NUL at body[size].
cJSON *ai_parse_json(const char *body, size_t size);
