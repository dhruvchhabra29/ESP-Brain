#include "nim_bench.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>

#include "ai_json.h"
#include "brain_intelligence.h"
#include "brain_guard.h"
#include "brain_keeper.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mbedtls/x509.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "storage_provider.h"

#if !defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) || !defined(CONFIG_MBEDTLS_HAVE_TIME_DATE)
#error "The NIM probe requires the ESP-IDF certificate bundle and certificate validity date checks"
#endif

#define NIM_NAMESPACE "brain_ai"
#define NIM_STATE_KEY "probe_v1"
#define NIM_JOB_KEY "report_v1"
#define NIM_CONNECT_MS 12000
#define NIM_HTTP_MS 8000
#define NIM_GOT_IP BIT0
#define NIM_DISCONNECTED BIT1
#define NIM_SCAN_LIMIT 24
#define NIM_RETRY_WINDOW 120

static char frame[NIM_PROVISION_LIMIT + 1];
static atomic_bool busy;
static atomic_bool retrying, stop_retries;
static ai_workspace_t workspace;

// A probe without a source ID uses fixed synthetic evidence.
static const ai_input_t fixture = {
    .source_id = "0123456789abcdef0123456789abcdef",
    .evidence = "The synthetic ESP Brain fixture saved and restored a test note over USB.",
};

typedef struct {
    const char *ssid;
    const char *password;
    const char *job_binding;
    storage_provider_t *job;
    unsigned mock_outages;
    bool scan;
} bench_network_t;

typedef struct {
    ai_state_t state;
    char binding[STORE_HASH_LENGTH + 1];
} report_state_t;

typedef struct {
    EventGroupHandle_t events;
    atomic_uint disconnect_reason;
} wifi_probe_t;

static void wipe(void *data, size_t size)
{
    volatile unsigned char *byte = data;
    while (size--) {
        *byte++ = 0;
    }
}

static esp_err_t load_blob(const char *key, void *blob, size_t size)
{
    esp_err_t error = nvs_flash_init();
    if (error != ESP_OK) {
        return error;
    }
    nvs_handle_t handle;
    error = nvs_open(NIM_NAMESPACE, NVS_READONLY, &handle);
    if (error == ESP_OK) {
        size_t length = size;
        error = nvs_get_blob(handle, key, blob, &length);
        nvs_close(handle);
        if (error == ESP_OK && length != size) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    return error;
}

static esp_err_t load_state(ai_state_t *state)
{
    esp_err_t error = load_blob(NIM_STATE_KEY, state, sizeof(*state));
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        *state = (ai_state_t){.version = BRAIN_AI_STATE_VERSION};
        return ESP_OK;
    }
    return error == ESP_OK && !ai_state_valid(state) ? ESP_ERR_INVALID_STATE : error;
}

static int save_state(const ai_state_t *state, void *context)
{
    const bench_network_t *network = context;
    nvs_handle_t handle;
    esp_err_t error = nvs_open(NIM_NAMESPACE, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        if (network && network->job_binding) {
            report_state_t job = {.state = *state};
            strcpy(job.binding, network->job_binding);
            error = nvs_set_blob(handle, NIM_JOB_KEY, &job, sizeof(job));
        } else {
            error = nvs_set_blob(handle, NIM_STATE_KEY, state, sizeof(*state));
        }
        if (error == ESP_OK) {
            error = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return error == ESP_OK ? 0 : -1;
}

static esp_err_t load_report_state(ai_state_t *state, const char *binding, bool *same_job)
{
    report_state_t previous;
    esp_err_t error = load_blob(NIM_JOB_KEY, &previous, sizeof(previous));
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        *state = (ai_state_t){.version = BRAIN_AI_STATE_VERSION};
        return ESP_OK;
    }
    if (error != ESP_OK || !ai_state_valid(&previous.state) ||
        previous.binding[STORE_HASH_LENGTH] != 0 ||
        !guard_valid_hex(previous.binding)) {
        return ESP_ERR_INVALID_STATE;
    }
    *state = previous.state;
    *same_job = strcmp(binding, previous.binding) == 0;
    bool pending = state->phase == AI_PENDING || state->phase == AI_RETRY || state->phase == AI_IN_FLIGHT;
    return pending && !*same_job ? ESP_ERR_INVALID_ARG : ESP_OK;
}

static void status_line(ai_result_t result, const ai_state_t *state)
{
    printf("NIM result=%s phase=%lu attempts=%lu requests=%llu reserved=%llu reported=%llu retry_at=%llu\n",
           ai_result_name(result), (unsigned long)state->phase, (unsigned long)state->attempts,
           (unsigned long long)state->requests, (unsigned long long)state->reserved_tokens,
           (unsigned long long)state->reported_tokens, (unsigned long long)state->retry_at);
}

void nim_bench_status(void)
{
    ai_state_t state = {0};
    esp_err_t error = load_state(&state);
    status_line(error == ESP_OK ? (ai_result_t)state.last_result : AI_PERSIST, &state);
}

static void on_wifi(void *arg, esp_event_base_t event, int32_t id, void *data)
{
    wifi_probe_t *probe = arg;
    if (event == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(probe->events, NIM_GOT_IP);
    } else if (event == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *disconnected = data;
        atomic_store(&probe->disconnect_reason, disconnected ? disconnected->reason : 0);
        xEventGroupSetBits(probe->events, NIM_DISCONNECTED);
    }
}

static esp_err_t http_header(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_HEADER) {
        return ESP_OK;
    }
    ai_reply_t *reply = event->user_data;
    if (strcasecmp(event->header_key, "Content-Type") == 0) {
        const char *value = event->header_value;
        const size_t size = sizeof("application/json") - 1;
        reply->json = strncasecmp(value, "application/json", size) == 0 &&
                      (!value[size] || value[size] == ';' || value[size] == ' ');
    } else if (strcasecmp(event->header_key, "Retry-After") == 0) {
        const char *value = event->header_value;
        if (*value && strspn(value, "0123456789") == strlen(value)) {
            unsigned long seconds = strtoul(value, NULL, 10);
            reply->retry_after = seconds > 3600 ? 3600 : (unsigned)seconds;
        }
    }
    return ESP_OK;
}

static bool remaining(esp_http_client_handle_t client, int64_t deadline)
{
    int64_t milliseconds = (deadline - esp_timer_get_time()) / 1000;
    return milliseconds > 0 && esp_http_client_set_timeout_ms(client, (int)milliseconds) == ESP_OK;
}

static ai_result_t https_exchange(const ai_config_t *config, const char *body,
                                  size_t size, ai_reply_t *reply)
{
    const esp_http_client_config_t options = {
        .url = config->endpoint, .method = HTTP_METHOD_POST, .timeout_ms = NIM_HTTP_MS,
        .transport_type = HTTP_TRANSPORT_OVER_SSL, .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true, .max_authorization_retries = -1,
        .event_handler = http_header, .user_data = reply, .buffer_size = 1024, .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&options);
    if (!client) {
        return AI_NETWORK;
    }
    char bearer[200];
    snprintf(bearer, sizeof(bearer), "Bearer %s", config->key);
    esp_err_t error = esp_http_client_set_header(client, "Authorization", bearer);
    wipe(bearer, sizeof(bearer));
    if (error == ESP_OK) {
        error = esp_http_client_set_header(client, "Content-Type", "application/json");
    }
    if (error == ESP_OK) {
        error = esp_http_client_set_header(client, "Accept", "application/json");
    }
    int64_t deadline = esp_timer_get_time() + NIM_HTTP_MS * 1000LL;
    ai_result_t result = AI_NETWORK;
    const char *stage = "https-open";
    if (error == ESP_OK) {
        error = esp_http_client_open(client, (int)size);
    }
    if (error != ESP_OK) {
        int tls_error = 0, tls_flags = 0;
        esp_http_client_get_and_clear_last_tls_error(client, &tls_error, &tls_flags);
        printf("NIM_DIAG transport=%s esp=%d tls=%d verify=%d\n", stage, error, tls_error, tls_flags);
        if (tls_flags || tls_error == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            result = AI_TLS;
        }
        goto done;
    }
    stage = "https-write";
    size_t sent = 0;
    while (sent < size && remaining(client, deadline)) {
        int bytes = esp_http_client_write(client, body + sent, (int)(size - sent));
        if (bytes <= 0) {
            goto done;
        }
        sent += (size_t)bytes;
    }
    if (sent != size || !remaining(client, deadline)) {
        goto done;
    }
    stage = "https-headers";
    int64_t expected = esp_http_client_fetch_headers(client);
    if (expected < 0 || esp_timer_get_time() >= deadline) {
        goto done;
    }
    reply->status = esp_http_client_get_status_code(client);
    printf("NIM_DIAG http=%u\n", reply->status);
    if (reply->status != 200) {
        result = AI_OK;
        goto done;
    }
    if (expected > BRAIN_AI_RESPONSE_MAX || !reply->json) {
        result = AI_BAD_RESPONSE;
        goto done;
    }
    stage = "https-read";
    while (remaining(client, deadline)) {
        size_t room = sizeof(reply->body) - reply->length;
        int bytes = esp_http_client_read(client, reply->body + reply->length,
                                         (int)(room > 512 ? 512 : room));
        if (bytes < 0) {
            goto done;
        }
        reply->length += (size_t)bytes;
        if (reply->length > BRAIN_AI_RESPONSE_MAX) {
            result = AI_BAD_RESPONSE;
            goto done;
        }
        if (esp_http_client_is_complete_data_received(client)) {
            result = AI_OK;
            break;
        }
        if (!bytes) {
            break;
        }
    }

done:
    if (result == AI_NETWORK && error == ESP_OK) {
        printf("NIM_DIAG transport=%s\n", stage);
    }
    esp_http_client_cleanup(client);
    return result;
}

static esp_err_t scan_networks(void)
{
    const wifi_scan_config_t config = {
        .scan_type = WIFI_SCAN_TYPE_ACTIVE, .scan_time.active = {.min = 75, .max = 150},
    };
    esp_err_t error = esp_wifi_scan_start(&config, true);
    if (error != ESP_OK) {
        return error;
    }
    wifi_ap_record_t *records = calloc(NIM_SCAN_LIMIT, sizeof(*records));
    if (!records) {
        esp_wifi_clear_ap_list();
        return ESP_ERR_NO_MEM;
    }
    uint16_t count = NIM_SCAN_LIMIT;
    error = esp_wifi_scan_get_ap_records(&count, records);
    if (error != ESP_OK) {
        esp_wifi_clear_ap_list();
        free(records);
        return error;
    }
    for (unsigned i = 0; i < count; ++i) {
        size_t length = strnlen((const char *)records[i].ssid, 32);
        if (!length) {
            continue;
        }
        // Hex framing prevents control characters in network names from reaching UART or the terminal.
        char encoded[65];
        static const char hex[] = "0123456789abcdef";
        for (size_t j = 0; j < length; ++j) {
            encoded[j * 2] = hex[records[i].ssid[j] >> 4];
            encoded[j * 2 + 1] = hex[records[i].ssid[j] & 15];
        }
        encoded[length * 2] = 0;
        printf("NIM_AP ssid=%s rssi=%d channel=%u auth=%u\n", encoded,
               records[i].rssi, records[i].primary, (unsigned)records[i].authmode);
    }
    free(records);
    return ESP_OK;
}

static ai_result_t wifi_transport(const ai_config_t *config, const char *body,
                                   size_t size, ai_reply_t *reply, void *context)
{
    const bench_network_t *network = context;
    int64_t started_at = esp_timer_get_time();
    esp_err_t error = esp_netif_init();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) {
        return AI_NETWORK;
    }
    error = esp_event_loop_create_default();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) {
        return AI_NETWORK;
    }

    EventGroupHandle_t events = xEventGroupCreate();
    wifi_probe_t probe = {.events = events};
    esp_netif_t *netif = events ? esp_netif_create_default_wifi_sta() : NULL;
    esp_event_handler_instance_t ip_hook = NULL, wifi_hook = NULL;
    wifi_init_config_t defaults = WIFI_INIT_CONFIG_DEFAULT();
    defaults.nvs_enable = false;
    bool initialized = false, started = false;
    ai_result_t result = AI_NETWORK;
    esp_log_level_set("wifi", ESP_LOG_WARN);
    error = netif ? esp_wifi_init(&defaults) : ESP_ERR_NO_MEM;
    if (error != ESP_OK) {
        goto done;
    }
    initialized = true;
    error = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi,
                                                &probe, &ip_hook);
    if (error == ESP_OK) {
        error = esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_wifi,
                                                    &probe, &wifi_hook);
    }
    if (error != ESP_OK) {
        goto done;
    }
    wifi_config_t sta = {0};
    error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error == ESP_OK) {
        error = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (error == ESP_OK && !network->scan) {
        memcpy(sta.sta.ssid, network->ssid, strlen(network->ssid));
        memcpy(sta.sta.password, network->password, strlen(network->password));
        sta.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        error = esp_wifi_set_config(WIFI_IF_STA, &sta);
    }
    wipe(&sta, sizeof(sta));
    if (error == ESP_OK) {
        error = esp_wifi_start();
    }
    if (error != ESP_OK) {
        goto done;
    }
    started = true;
    if (network->scan) {
        error = scan_networks();
        result = error == ESP_OK ? AI_OK : AI_NETWORK;
        goto done;
    }
    error = esp_wifi_connect();
    if (error == ESP_OK) {
        EventBits_t bits = xEventGroupWaitBits(events, NIM_GOT_IP | NIM_DISCONNECTED, pdTRUE, pdFALSE,
                                               pdMS_TO_TICKS(NIM_CONNECT_MS));
        if (bits & NIM_GOT_IP) {
            puts("NIM_DIAG wifi=connected");
            result = config ? https_exchange(config, body, size, reply) : AI_OK;
        } else if (bits & NIM_DISCONNECTED) {
            printf("NIM_DIAG wifi=disconnected reason=%u\n", atomic_load(&probe.disconnect_reason));
        } else {
            puts("NIM_DIAG wifi=timeout");
        }
    }

done:
    if (error != ESP_OK) {
        printf("NIM_DIAG wifi=driver esp=%d\n", error);
    }
    if (started) {
        esp_wifi_disconnect();
        esp_wifi_stop();
    }
    if (ip_hook) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_hook);
    }
    if (wifi_hook) {
        esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, wifi_hook);
    }
    if (initialized) {
        esp_wifi_deinit();
    }
    if (netif) {
        esp_netif_destroy_default_wifi(netif);
    }
    if (events) {
        vEventGroupDelete(events);
    }
    if (reply) {
        reply->elapsed_seconds = (unsigned)((esp_timer_get_time() - started_at + 999999) / 1000000);
    }
    return result;
}

static const char *string_field(const cJSON *object, const char *name, const char *fallback)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    return item ? cJSON_IsString(item) ? item->valuestring : NULL : fallback;
}

static unsigned number_field(const cJSON *object, const char *name, unsigned fallback)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!item) {
        return fallback;
    }
    if (!cJSON_IsNumber(item) || !(item->valuedouble > 0 && item->valuedouble <= 10000000) ||
        (double)(unsigned)item->valuedouble != item->valuedouble) {
        return 0;
    }
    return (unsigned)item->valuedouble;
}

static ai_result_t report_fixture(const ai_config_t *config, const char *request, size_t size,
                                  ai_reply_t *reply, void *context)
{
    (void)config;
    (void)size;
    bench_network_t *network = context;
    const char *source = network->job->id;
    if (!strstr(request, source)) {
        return AI_BAD_RESPONSE;
    }
    if (network->mock_outages) {
        --network->mock_outages;
        reply->status = 503;
        return AI_OK;
    }
    const char envelope[] =
        "{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"content\":\""
        "{\\\"schema_version\\\":1,\\\"summary\\\":\\\"Synthetic provider proposal\\\",\\\"facts\\\":["
        "{\\\"text\\\":\\\"Synthetic report received\\\",\\\"source_id\\\":\\\"%s\\\"}]}\"}}],"
        "\"usage\":{\"prompt_tokens\":100,\"completion_tokens\":45,\"total_tokens\":145}}";
    reply->length = (size_t)snprintf(reply->body, sizeof(reply->body), envelope, source);
    reply->status = 200;
    reply->json = 1;
    return AI_OK;
}

static int ephemeral_state(const ai_state_t *state, void *context)
{
    (void)state;
    (void)context;
    return 0;
}

static ai_result_t stage_proposal(const ai_proposal_t *proposal, void *context)
{
    const bench_network_t *network = context;
    storage_provider_t *job = network->job;
    char *draft = workspace.reply.body;
    size_t used = (size_t)snprintf(draft, KEEPER_DRAFT_LIMIT,
        "# Semantic proposal for review\n\nSource: %s\nSHA-256: %s\n\n"
        "Model inference. Verify against original evidence.\n\n    %s\n",
        job->id, job->source_hash, proposal->summary);
    for (unsigned i = 0; i < proposal->count; ++i) {
        int size = snprintf(draft + used, KEEPER_DRAFT_LIMIT - used, "    - %s\n", proposal->facts[i]);
        if (size < 0 || (size_t)size >= KEEPER_DRAFT_LIMIT - used) {
            return AI_BAD_RESPONSE;
        }
        used += (size_t)size;
    }
    job->draft = draft;
    job->draft_size = used;
    return usb_storage_provider(job) ? AI_PERSIST : AI_OK;
}

static ai_result_t run_attempts(const ai_config_t *config, const ai_input_t *input, uint64_t epoch,
                                ai_state_t *state, bench_network_t *network, bool mock, bool retry)
{
    ai_transport_t transport = mock ? report_fixture : wifi_transport;
    ai_persist_t persist = mock ? ephemeral_state : save_state;
    ai_accept_t accept = network->job ? stage_proposal : NULL;
    int64_t started = esp_timer_get_time();
    uint64_t now = epoch;
    ai_result_t result = ai_step(config, input, now, state, &workspace, transport, accept, persist, network);
    while (retry && !atomic_load(&stop_retries) && state->phase == AI_RETRY &&
           state->retry_at <= epoch + NIM_RETRY_WINDOW &&
           (result == AI_NETWORK || result == AI_RATE || result == AI_WAIT)) {
        printf("NIM_RETRY next_utc=%llu\n", (unsigned long long)state->retry_at);
        now = epoch + (esp_timer_get_time() - started) / 1000000;
        while (now < state->retry_at && !atomic_load(&stop_retries)) {
            vTaskDelay(pdMS_TO_TICKS(250));
            now = epoch + (esp_timer_get_time() - started) / 1000000;
        }
        if (atomic_load(&stop_retries) || now > epoch + NIM_RETRY_WINDOW) {
            return AI_WAIT;
        }
        unsigned generation = network->job->generation;
        if (usb_storage_provider(network->job) || network->job->generation != generation) {
            return AI_PERSIST;
        }
        result = ai_step(config, input, now, state, &workspace, transport, accept, persist, network);
    }
    return result;
}

static void live_probe(size_t size)
{
    ai_state_t state = {0};
    cJSON *root = ai_parse_json(frame, size);
    wipe(frame, sizeof(frame));
    bench_network_t network = {
        .ssid = string_field(root, "ssid", NULL), .password = string_field(root, "wifi_password", NULL),
    };
    const char *source = string_field(root, "source", NULL), *hash = string_field(root, "source_hash", NULL);
    bool mocked = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "mock_report"));
    const cJSON *retry_field = cJSON_GetObjectItemCaseSensitive(root, "retry");
    const bool retry = cJSON_IsTrue(retry_field);
    const ai_config_t config = {
        .endpoint = string_field(root, "endpoint", BRAIN_NIM_ENDPOINT),
        .model = string_field(root, "model", BRAIN_NIM_MODEL),
        .key = mocked ? "mock-report" : string_field(root, "key", NULL),
        .input_tokens = number_field(root, "input_limit", 1024),
        .output_tokens = number_field(root, "output_limit", 384),
        .daily_requests = number_field(root, "daily_requests", 5),
        .daily_tokens = number_field(root, "daily_tokens", 10000),
        .disable_thinking = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "disable_thinking")),
    };
    const cJSON *epoch = cJSON_GetObjectItemCaseSensitive(root, "utc");
    ai_result_t result = AI_CONFIG;
    bool wifi = network.ssid && strlen(network.ssid) > 0 &&
        strlen(network.ssid) <= 32 && network.password && strlen(network.password) >= 8 &&
        strlen(network.password) <= 63;
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "wifi_scan"))) {
        if (!network.ssid && !network.password && !config.key && !source && !hash) {
            network.scan = true;
            result = wifi_transport(NULL, NULL, 0, NULL, &network);
        }
    } else if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "wifi_only"))) {
        if (wifi && !config.key && !source && !hash) {
            result = wifi_transport(NULL, NULL, 0, NULL, &network);
        }
    } else if (ai_config_valid(&config) && (mocked ? source != NULL : wifi) &&
        (!retry_field || (cJSON_IsBool(retry_field) && (!retry || source))) && cJSON_IsNumber(epoch) &&
        epoch->valuedouble >= 1735689600.0 && epoch->valuedouble <= 4102444799.0 &&
        (double)(uint64_t)epoch->valuedouble == epoch->valuedouble) {
        const struct timeval clock = {.tv_sec = (time_t)epoch->valuedouble};
        if (mocked || settimeofday(&clock, NULL) == 0) {
            ai_input_t input = fixture;
            // Keep authorized evidence outside the adapter workspace, which the exchange reuses.
            char evidence[1601], binding[STORE_HASH_LENGTH + 1];
            storage_provider_t job = {.id = source, .source_hash = hash,
                                       .evidence = evidence, .capacity = sizeof(evidence)};
            bool already_staged = false, same_job = false;
            result = AI_OK;
            if (!mocked && source && hash) {
                char tuple[416];
                int length = snprintf(tuple, sizeof(tuple), "%s\n%s\n%s\n%s",
                                      source, hash, config.endpoint, config.model);
                if (length < 0 || (size_t)length >= sizeof(tuple) ||
                    store_sha256(tuple, (size_t)length, binding)) {
                    result = AI_CONFIG;
                } else {
                    job.binding = binding;
                    network.job_binding = binding;
                }
            }
            if (result == AI_OK && (source || hash)) {
                int storage = usb_storage_provider(&job);
                if (storage == EALREADY && !mocked) {
                    already_staged = true;
                } else if (storage) {
                    result = storage == ENODEV || storage == EAGAIN ? AI_PERSIST : AI_CONFIG;
                } else {
                    input = (ai_input_t){source, evidence};
                }
                network.job = &job;
            }
            if (result == AI_OK && mocked) {
                state.version = BRAIN_AI_STATE_VERSION;
                network.mock_outages = retry ? 1 : 0;
            } else if (result == AI_OK && source) {
                if (load_report_state(&state, binding, &same_job) != ESP_OK) {
                    result = AI_PERSIST;
                }
            } else if (result == AI_OK && load_state(&state) != ESP_OK) {
                result = AI_PERSIST;
            }
            if (result == AI_OK && (uint64_t)clock.tv_sec / 86400 < state.utc_day) {
                result = AI_CONFIG;
            }
            ai_persist_t persist = mocked ? ephemeral_state : save_state;
            if (result == AI_OK && already_staged) {
                if (!same_job) {
                    result = AI_CONFIG;
                } else if (state.phase != AI_COMPLETE) {
                    result = ai_finish_recovered(&state, persist, &network);
                }
            } else if (result == AI_OK) {
                if (state.phase != AI_PENDING && state.phase != AI_RETRY && state.phase != AI_IN_FLIGHT) {
                    result = ai_start(&state, persist, &network);
                }
                if (result == AI_OK) {
                    atomic_store(&retrying, retry);
                    result = run_attempts(&config, &input, (uint64_t)clock.tv_sec, &state, &network, mocked, retry);
                    atomic_store(&retrying, false);
                }
            }
            wipe(evidence, sizeof(evidence));
        }
    }
    if (config.key && !mocked) {
        wipe((void *)config.key, strlen(config.key));
    }
    if (network.password) {
        wipe((void *)network.password, strlen(network.password));
    }
    cJSON_Delete(root);
    wipe(&workspace, sizeof(workspace));
    status_line(result, &state);
}

static void probe_task(void *arg)
{
    size_t size = (size_t)(uintptr_t)arg;
    int64_t started = esp_timer_get_time();
    if (size) {
        live_probe(size);
    } else {
        puts(ai_mock_check(&workspace) ? "NIM_MOCK passed" : "NIM_MOCK failed");
        wipe(&workspace, sizeof(workspace));
    }
    printf("NIM_HEAP minimum_internal=%zu free_internal=%zu elapsed_ms=%lld\n",
           heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
           (long long)((esp_timer_get_time() - started) / 1000));
    nim_bench_cancel();
    vTaskDelete(NULL);
}

char *nim_bench_reserve(void)
{
    return atomic_exchange(&busy, true) ? NULL : frame;
}

void nim_bench_cancel(void)
{
    wipe(frame, sizeof(frame));
    atomic_store(&busy, false);
}

bool nim_bench_stop_retries(void)
{
    if (!atomic_load(&retrying)) {
        return false;
    }
    atomic_store(&stop_retries, true);
    return true;
}

esp_err_t nim_bench_start(size_t size, int live)
{
    if ((live && (!size || size > NIM_PROVISION_LIMIT)) || (!live && size)) {
        nim_bench_cancel();
        return ESP_ERR_INVALID_ARG;
    }
    frame[size] = 0;
    atomic_store(&stop_retries, false);
    if (xTaskCreate(probe_task, "nim_probe", 10240, (void *)(uintptr_t)size, 3, NULL) != pdPASS) {
        nim_bench_cancel();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
