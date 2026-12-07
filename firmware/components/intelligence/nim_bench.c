#include "nim_bench.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>

#include "ai_json.h"
#include "brain_intelligence.h"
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

#if !defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE) || !defined(CONFIG_MBEDTLS_HAVE_TIME_DATE)
#error "The NIM probe requires the ESP-IDF certificate bundle and certificate validity date checks"
#endif

#define NIM_NAMESPACE "brain_ai"
#define NIM_STATE_KEY "probe_v1"
#define NIM_CONNECT_MS 12000
#define NIM_HTTP_MS 8000
#define NIM_GOT_IP BIT0
#define NIM_DISCONNECTED BIT1

static char frame[NIM_PROVISION_LIMIT + 1];
static atomic_bool busy;
static ai_workspace_t workspace;

// M4 emits only this explicit synthetic probe, never stored memory.
static const ai_input_t fixture = {
    .source_id = "0123456789abcdef0123456789abcdef",
    .evidence = "The synthetic ESP Brain fixture saved and restored a test note over USB.",
};

typedef struct {
    const char *ssid;
    const char *password;
} bench_network_t;

static void wipe(void *data, size_t size)
{
    volatile unsigned char *byte = data;
    while (size--) {
        *byte++ = 0;
    }
}

static esp_err_t load_state(ai_state_t *state)
{
    esp_err_t error = nvs_flash_init();
    if (error != ESP_OK) {
        return error;
    }
    nvs_handle_t handle;
    error = nvs_open(NIM_NAMESPACE, NVS_READONLY, &handle);
    if (error == ESP_OK) {
        size_t size = sizeof(*state);
        error = nvs_get_blob(handle, NIM_STATE_KEY, state, &size);
        nvs_close(handle);
        if (error == ESP_OK && (size != sizeof(*state) || !ai_state_valid(state))) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        *state = (ai_state_t){.version = BRAIN_AI_STATE_VERSION};
        return ESP_OK;
    }
    return error;
}

static int save_state(const ai_state_t *state, void *context)
{
    (void)context;
    nvs_handle_t handle;
    esp_err_t error = nvs_open(NIM_NAMESPACE, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = nvs_set_blob(handle, NIM_STATE_KEY, state, sizeof(*state));
        if (error == ESP_OK) {
            error = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    return error == ESP_OK ? 0 : -1;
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
    (void)data;
    if (event == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(arg, NIM_GOT_IP);
    } else if (event == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupSetBits(arg, NIM_DISCONNECTED);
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
    if (error != ESP_OK || esp_http_client_open(client, (int)size) != ESP_OK) {
        int tls_error = 0, tls_flags = 0;
        esp_http_client_get_and_clear_last_tls_error(client, &tls_error, &tls_flags);
        if (tls_flags || tls_error == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            result = AI_TLS;
        }
        goto done;
    }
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
    int64_t expected = esp_http_client_fetch_headers(client);
    if (expected < 0 || esp_timer_get_time() >= deadline) {
        goto done;
    }
    reply->status = esp_http_client_get_status_code(client);
    if (reply->status != 200) {
        result = AI_OK;
        goto done;
    }
    if (expected > BRAIN_AI_RESPONSE_MAX || !reply->json) {
        result = AI_BAD_RESPONSE;
        goto done;
    }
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
    esp_http_client_cleanup(client);
    return result;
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
    esp_netif_t *netif = events ? esp_netif_create_default_wifi_sta() : NULL;
    esp_event_handler_instance_t ip_hook = NULL, wifi_hook = NULL;
    wifi_init_config_t defaults = WIFI_INIT_CONFIG_DEFAULT();
    defaults.nvs_enable = false;
    bool initialized = false, started = false;
    ai_result_t result = AI_NETWORK;
    esp_log_level_set("wifi", ESP_LOG_WARN);
    if (!netif || esp_wifi_init(&defaults) != ESP_OK) {
        goto done;
    }
    initialized = true;
    if (esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi,
                                            events, &ip_hook) != ESP_OK ||
        esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_wifi,
                                            events, &wifi_hook) != ESP_OK) {
        goto done;
    }
    wifi_config_t sta = {0};
    memcpy(sta.sta.ssid, network->ssid, strlen(network->ssid));
    memcpy(sta.sta.password, network->password, strlen(network->password));
    sta.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error == ESP_OK) {
        error = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (error == ESP_OK) {
        error = esp_wifi_set_config(WIFI_IF_STA, &sta);
    }
    wipe(&sta, sizeof(sta));
    if (error != ESP_OK || esp_wifi_start() != ESP_OK) {
        goto done;
    }
    started = true;
    if (esp_wifi_connect() == ESP_OK &&
        (xEventGroupWaitBits(events, NIM_GOT_IP | NIM_DISCONNECTED, pdTRUE, pdFALSE,
                             pdMS_TO_TICKS(NIM_CONNECT_MS)) & NIM_GOT_IP)) {
        result = https_exchange(config, body, size, reply);
    }

done:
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
    reply->elapsed_seconds = (unsigned)((esp_timer_get_time() - started_at + 999999) / 1000000);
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

static void live_probe(size_t size)
{
    ai_state_t state = {0};
    if (load_state(&state) != ESP_OK) {
        wipe(frame, sizeof(frame));
        status_line(AI_PERSIST, &state);
        return;
    }
    cJSON *root = ai_parse_json(frame, size);
    wipe(frame, sizeof(frame));
    const bench_network_t network = {
        .ssid = string_field(root, "ssid", NULL), .password = string_field(root, "wifi_password", NULL),
    };
    const ai_config_t config = {
        .endpoint = string_field(root, "endpoint", BRAIN_NIM_ENDPOINT),
        .model = string_field(root, "model", BRAIN_NIM_MODEL),
        .key = string_field(root, "key", NULL),
        .input_tokens = number_field(root, "input_limit", 1024),
        .output_tokens = number_field(root, "output_limit", 384),
        .daily_requests = number_field(root, "daily_requests", 5),
        .daily_tokens = number_field(root, "daily_tokens", 10000),
        .disable_thinking = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "disable_thinking")),
    };
    const cJSON *epoch = cJSON_GetObjectItemCaseSensitive(root, "utc");
    ai_result_t result = AI_CONFIG;
    if (ai_config_valid(&config) && network.ssid && strlen(network.ssid) > 0 &&
        strlen(network.ssid) <= 32 && network.password && strlen(network.password) >= 8 &&
        strlen(network.password) <= 63 && cJSON_IsNumber(epoch) &&
        epoch->valuedouble >= 1735689600.0 && epoch->valuedouble <= 4102444799.0 &&
        (double)(uint64_t)epoch->valuedouble == epoch->valuedouble &&
        (uint64_t)(epoch->valuedouble) / 86400 >= state.utc_day) {
        const struct timeval clock = {.tv_sec = (time_t)epoch->valuedouble};
        if (settimeofday(&clock, NULL) == 0) {
            result = AI_OK;
            if (state.phase != AI_PENDING && state.phase != AI_RETRY && state.phase != AI_IN_FLIGHT) {
                result = ai_start(&state, save_state, NULL);
            }
            if (result == AI_OK) {
                result = ai_step(&config, &fixture, (uint64_t)clock.tv_sec, &state, &workspace,
                                 wifi_transport, save_state, (void *)&network);
            }
        }
    }
    if (config.key) {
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

esp_err_t nim_bench_start(size_t size, int live)
{
    if ((live && (!size || size > NIM_PROVISION_LIMIT)) || (!live && size)) {
        nim_bench_cancel();
        return ESP_ERR_INVALID_ARG;
    }
    frame[size] = 0;
    if (xTaskCreate(probe_task, "nim_probe", 10240, (void *)(uintptr_t)size, 3, NULL) != pdPASS) {
        nim_bench_cancel();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
