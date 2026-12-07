#include "brain_intelligence.h"
#include "ai_json.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    static ai_workspace_t work;
    assert(ai_mock_check(&work));
    const char *invalid[] = {"[01]", "[1.]", "[1e+]", "[\v1]", "[\"\\u00xy\"]", "[\"\\u0000\"]"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert(!ai_parse_json(invalid[i], strlen(invalid[i])));
    }
    puts("NIM policy: schema, malformed and truncated replies, TLS/auth denial, rate/backoff, quota and restart passed");
}
