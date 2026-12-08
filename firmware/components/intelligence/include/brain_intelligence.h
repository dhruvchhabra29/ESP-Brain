#pragma once

#include <stddef.h>
#include <stdint.h>

#define BRAIN_NIM_ENDPOINT "https://integrate.api.nvidia.com/v1/chat/completions"
#define BRAIN_NIM_MODEL "nvidia/nemotron-3.5-lightning-30b-a3b"
#define BRAIN_AI_BODY_MAX 3072
#define BRAIN_AI_RESPONSE_MAX 8192
#define BRAIN_AI_FACTS_MAX 4
#define BRAIN_AI_ATTEMPTS_MAX 3
#define BRAIN_AI_TEXT_MAX 384
#define BRAIN_AI_TOKEN_MAX 8192
#define BRAIN_AI_STATE_VERSION 1

typedef enum {
    AI_IDLE, AI_PENDING, AI_IN_FLIGHT, AI_RETRY, AI_COMPLETE, AI_PAUSED, AI_FAILED,
} ai_phase_t;

typedef enum {
    AI_OK, AI_WAIT, AI_BUDGET, AI_AUTH, AI_TLS, AI_RATE, AI_NETWORK,
    AI_BAD_RESPONSE, AI_CONFIG, AI_PERSIST, AI_PERMANENT,
} ai_result_t;

typedef struct {
    const char *endpoint;
    const char *model;
    const char *key;
    uint32_t input_tokens;
    uint32_t output_tokens;
    uint32_t daily_requests;
    uint32_t daily_tokens;
    int disable_thinking;
} ai_config_t;

typedef struct {
    const char *source_id;
    const char *evidence;
} ai_input_t;

typedef struct {
    char summary[BRAIN_AI_TEXT_MAX + 1];
    char facts[BRAIN_AI_FACTS_MAX][BRAIN_AI_TEXT_MAX + 1];
    unsigned count;
    uint32_t prompt_tokens;
    uint32_t completion_tokens;
} ai_proposal_t;

typedef struct {
    uint32_t version;
    uint32_t phase;
    uint32_t attempts;
    uint32_t last_result;
    uint64_t utc_day;
    uint64_t requests;
    uint64_t reserved_tokens;
    uint64_t reported_tokens;
    uint64_t retry_at;
} ai_state_t;

typedef struct {
    char body[BRAIN_AI_RESPONSE_MAX + 1];
    size_t length;
    unsigned status;
    unsigned retry_after;
    unsigned elapsed_seconds;
    int json;
} ai_reply_t;

typedef struct {
    char request[BRAIN_AI_BODY_MAX];
    ai_reply_t reply;
    ai_proposal_t proposal;
} ai_workspace_t;

// One scheduler owns the state. A transport returns a network/TLS/payload outcome or AI_OK.
typedef ai_result_t (*ai_transport_t)(const ai_config_t *config, const char *body,
                                     size_t size, ai_reply_t *reply, void *context);
typedef int (*ai_persist_t)(const ai_state_t *state, void *context);
typedef ai_result_t (*ai_accept_t)(const ai_proposal_t *proposal, void *context);

int ai_config_valid(const ai_config_t *config);
int ai_state_valid(const ai_state_t *state);
const char *ai_result_name(ai_result_t result);
ai_result_t ai_start(ai_state_t *state, ai_persist_t persist, void *context);
ai_result_t ai_step(const ai_config_t *config, const ai_input_t *input, uint64_t now,
                    ai_state_t *state, ai_workspace_t *work, ai_transport_t transport,
                    ai_accept_t accept, ai_persist_t persist, void *context);
// Call only after verifying that this job's proposal was durably staged.
ai_result_t ai_finish_recovered(ai_state_t *state, ai_persist_t persist, void *context);
// The same fixture exercises host and firmware adapters without Wi-Fi or credentials.
int ai_mock_check(ai_workspace_t *work);
