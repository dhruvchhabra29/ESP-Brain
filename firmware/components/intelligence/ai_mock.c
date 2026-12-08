#include "brain_intelligence.h"

#include <stdbool.h>
#include <string.h>

#define MOCK_NOW UINT64_C(1796601600)

static const ai_input_t input = {
    .source_id = "0123456789abcdef0123456789abcdef",
    .evidence = "The synthetic note was saved over USB.",
};

static const ai_config_t config = {
    .endpoint = BRAIN_NIM_ENDPOINT, .model = BRAIN_NIM_MODEL, .key = "mock-only",
    .input_tokens = 1024, .output_tokens = 128, .daily_requests = 3, .daily_tokens = 4096,
    .disable_thinking = 1,
};

static const char good[] =
    "{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"content\":"
    "\"{\\\"schema_version\\\":1,\\\"summary\\\":\\\"Synthetic result\\\",\\\"facts\\\":["
    "{\\\"text\\\":\\\"USB save passed\\\",\\\"source_id\\\":\\\"0123456789abcdef0123456789abcdef\\\"}]}\"}}],"
    "\"usage\":{\"prompt_tokens\":83,\"completion_tokens\":42,\"total_tokens\":125}}";

typedef struct {
    unsigned status;
    unsigned delay;
    unsigned elapsed;
    unsigned calls;
    ai_result_t transport_result;
    const char *response;
    ai_state_t disk;
    unsigned commits;
    unsigned fail_commit;
    bool staged;
    bool fail_stage;
} fixture_t;

static ai_result_t transport(const ai_config_t *selected, const char *body, size_t size,
                             ai_reply_t *reply, void *context)
{
    fixture_t *mock = context;
    ++mock->calls;
    if (selected != &config || size >= BRAIN_AI_BODY_MAX || mock->disk.phase != AI_IN_FLIGHT ||
        !strstr(body, "\"stream\":false") || !strstr(body, "\"enable_thinking\":false") ||
        !strstr(body, input.source_id) || strstr(body, "mock-only")) {
        return AI_PERMANENT;
    }
    reply->status = mock->status;
    reply->retry_after = mock->delay;
    reply->elapsed_seconds = mock->elapsed;
    reply->json = 1;
    if (mock->response) {
        reply->length = strlen(mock->response);
        memcpy(reply->body, mock->response, reply->length);
    }
    return mock->transport_result;
}

static int persist(const ai_state_t *state, void *context)
{
    fixture_t *mock = context;
    if (++mock->commits == mock->fail_commit) {
        return -1;
    }
    mock->disk = *state;
    return 0;
}

static ai_result_t accept(const ai_proposal_t *proposal, void *context)
{
    fixture_t *mock = context;
    if (mock->fail_stage || mock->disk.phase != AI_IN_FLIGHT ||
        strcmp(proposal->summary, "Synthetic result") != 0) {
        return AI_PERSIST;
    }
    mock->staged = true;
    return AI_OK;
}

static ai_result_t step(ai_state_t *state, ai_workspace_t *work, fixture_t *mock, uint64_t now)
{
    return ai_step(&config, &input, now, state, work, transport, NULL, persist, mock);
}

static int basic_cases(ai_workspace_t *work)
{
    fixture_t mock = {.status = 429, .delay = 18, .elapsed = 2, .response = good};
    ai_state_t state = {.version = BRAIN_AI_STATE_VERSION};
    if (ai_start(&state, persist, &mock) != AI_OK ||
        step(&state, work, &mock, MOCK_NOW) != AI_RATE ||
        state.retry_at != MOCK_NOW + 20 || state.phase != AI_RETRY) {
        return 0;
    }
    state = mock.disk;
    if (step(&state, work, &mock, MOCK_NOW + 19) != AI_WAIT || mock.calls != 1) {
        return 0;
    }
    mock.status = 503;
    mock.delay = 0;
    mock.elapsed = 10;
    if (step(&state, work, &mock, MOCK_NOW + 20) != AI_NETWORK || state.retry_at != MOCK_NOW + 40) {
        return 0;
    }
    mock.status = 200;
    if (step(&state, work, &mock, MOCK_NOW + 40) != AI_OK || state.phase != AI_COMPLETE ||
        state.requests != 3 || state.reported_tokens != 125 || work->proposal.count != 1 ||
        strcmp(work->proposal.summary, "Synthetic result") != 0) {
        return 0;
    }
    return ai_start(&state, persist, &mock) == AI_OK &&
           step(&state, work, &mock, MOCK_NOW + 41) == AI_BUDGET && mock.calls == 3 &&
           step(&state, work, &mock, MOCK_NOW + 86400) == AI_OK && state.requests == 1;
}

static int response_cases(ai_workspace_t *work)
{
    static const struct {
        unsigned status;
        ai_result_t failure;
        const char *body;
        ai_result_t expected;
    } cases[] = {
        {401, AI_OK, NULL, AI_AUTH},
        {403, AI_OK, NULL, AI_AUTH},
        {307, AI_OK, NULL, AI_PERMANENT},
        {422, AI_OK, NULL, AI_PERMANENT},
        {0, AI_TLS, NULL, AI_TLS},
        {200, AI_OK, "{\"choices\":[", AI_BAD_RESPONSE},
        {200, AI_OK, "{\"choices\":[],\"choices\":[]}", AI_BAD_RESPONSE},
        {200, AI_OK, "{\"choices\":[{\"finish_reason\":\"length\",\"message\":{\"content\":\"{}\"}}]}", AI_BAD_RESPONSE},
        {200, AI_OK, "{\"choices\":[{\"finish_reason\":\"stop\",\"message\":"
            "{\"content\":\"{\\\"schema_version\\\":1,\\\"summary\\\":\\\"x\\\","
            "\\\"facts\\\":[{\\\"text\\\":\\\"x\\\",\\\"source_id\\\":\\\"foreign\\\"}]}\"}}],"
            "\"usage\":{\"prompt_tokens\":83,\"completion_tokens\":42,\"total_tokens\":125}}", AI_BAD_RESPONSE},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        fixture_t mock = {.status = cases[i].status, .transport_result = cases[i].failure,
                          .response = cases[i].body};
        ai_state_t state = {.version = BRAIN_AI_STATE_VERSION};
        if (ai_start(&state, persist, &mock) != AI_OK ||
            step(&state, work, &mock, MOCK_NOW) != cases[i].expected ||
            work->proposal.summary[0] || step(&state, work, &mock, MOCK_NOW + 300) != AI_WAIT ||
            mock.calls != 1) {
            return 0;
        }
    }
    return 1;
}

static int persistence_cases(ai_workspace_t *work)
{
    fixture_t mock = {.status = 200, .response = good, .fail_commit = 2};
    ai_state_t state = {.version = BRAIN_AI_STATE_VERSION};
    if (ai_start(&state, persist, &mock) != AI_OK ||
        step(&state, work, &mock, MOCK_NOW) != AI_PERSIST || mock.calls) {
        return 0;
    }
    mock.fail_commit = 4;
    if (step(&state, work, &mock, MOCK_NOW) != AI_PERSIST || mock.calls != 1 ||
        mock.disk.phase != AI_IN_FLIGHT || work->proposal.summary[0]) {
        return 0;
    }
    state = mock.disk;
    return step(&state, work, &mock, MOCK_NOW + 4) == AI_WAIT &&
           state.phase == AI_RETRY && state.retry_at == MOCK_NOW + 34 &&
           step(&state, work, &mock, MOCK_NOW + 34) == AI_OK && state.requests == 2;
}

static int staging_cases(ai_workspace_t *work)
{
    fixture_t mock = {.status = 200, .response = good, .fail_stage = true};
    ai_state_t state = {.version = BRAIN_AI_STATE_VERSION};
    if (ai_start(&state, persist, &mock) != AI_OK ||
        ai_step(&config, &input, MOCK_NOW, &state, work, transport, accept, persist, &mock) != AI_PERSIST ||
        state.phase != AI_FAILED || state.reported_tokens != 125 || mock.staged || mock.calls != 1) {
        return 0;
    }
    mock.fail_stage = false;
    if (ai_start(&state, persist, &mock) != AI_OK) {
        return 0;
    }
    mock.fail_commit = mock.commits + 2;
    if (ai_step(&config, &input, MOCK_NOW + 1, &state, work, transport, accept, persist, &mock) != AI_PERSIST ||
        !mock.staged || mock.disk.phase != AI_IN_FLIGHT || mock.calls != 2) {
        return 0;
    }
    state = mock.disk;
    return ai_finish_recovered(&state, persist, &mock) == AI_OK && state.phase == AI_COMPLETE &&
           state.requests == 2 && state.reported_tokens == 125 && mock.calls == 2;
}

int ai_mock_check(ai_workspace_t *work)
{
    ai_config_t invalid = config;
    invalid.endpoint = "http://example.test/v1/chat/completions";
    if (ai_config_valid(&invalid)) {
        return 0;
    }
    invalid.endpoint = "https://name@example.test/v1/chat/completions";
    return !ai_config_valid(&invalid) && basic_cases(work) &&
           response_cases(work) && persistence_cases(work) && staging_cases(work);
}
