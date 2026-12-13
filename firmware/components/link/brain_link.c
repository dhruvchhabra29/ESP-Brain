#include "brain_link.h"

#include <errno.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ai_json.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "lwip/sockets.h"
#include "link_config.h"
#include "link_station.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#include "nim_bench.h"
#include "nvs.h"
#include "storage_access.h"

#define API_BODY_LIMIT (STORE_NOTE_LIMIT * 2 + 2048)
#define LINK_RATE_INTERVAL_US 200000
#define LINK_AP_IP UINT32_C(0xc0a80401)
#define LINK_AP_MASK UINT32_C(0xffffff00)

static httpd_handle_t server;
static esp_netif_t *ap;
static bool wifi_initialized;
static bool wifi_started;
static bool peer_audit;
static atomic_uint peer_context, peer_restore, peer_denied;
static int64_t next_request;
static const char *TAG = "brain_link";

extern const char dashboard_html[] asm("_binary_dashboard_html_start");
extern const char dashboard_js[] asm("_binary_dashboard_js_start");

static void wipe(void *data, size_t size)
{
    volatile unsigned char *cursor = data;
    while (size--) {
        *cursor++ = 0;
    }
}

static const cJSON *field(const cJSON *object, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(object, key);
}

static const char *string(const cJSON *object, const char *key)
{
    const cJSON *item = field(object, key);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

static bool unique_fields(const cJSON *object)
{
    const cJSON *field, *prior;
    if (!cJSON_IsObject(object) || cJSON_GetArraySize(object) > 16) {
        return false;
    }
    cJSON_ArrayForEach(field, object) {
        if (cJSON_IsObject(field) || cJSON_IsArray(field)) {
            return false;
        }
        for (prior = object->child; prior != field; prior = prior->next) {
            if (strcmp(prior->string, field->string) == 0) {
                return false;
            }
        }
    }
    return true;
}

static void response_headers(httpd_req_t *request)
{
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(request, "Content-Security-Policy",
                       "default-src 'none'; script-src 'self'; style-src 'unsafe-inline'; "
                       "connect-src 'self'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'");
}

static esp_err_t fail(httpd_req_t *request, int error)
{
    const char *status, *code;
    switch (error) {
    case EINVAL: status = "400 Bad Request"; code = "invalid-input"; break;
    case EBADF: status = "401 Unauthorized"; code = "credential-required"; break;
    case EACCES: status = "403 Forbidden"; code = "scope-denied"; break;
    case ENOENT: status = "404 Not Found"; code = "not-found"; break;
    case EEXIST: status = "409 Conflict"; code = "conflict"; break;
    case E2BIG: status = "413 Content Too Large"; code = "body-limit"; break;
    case EBUSY: status = "429 Too Many Requests"; code = "rate-limit"; break;
    case ENODEV:
    case EAGAIN:
    case ETIMEDOUT: status = "503 Service Unavailable"; code = "unavailable"; break;
    case ENOSPC: status = "507 Insufficient Storage"; code = "storage-full"; break;
    default: status = "500 Internal Server Error"; code = "internal"; break;
    }
    char body[96];
    snprintf(body, sizeof(body), "{\"error\":\"%s\"}", code);
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, body);
}

static int authenticate(httpd_req_t *request, guard_client_t *client)
{
    char bearer[7 + GUARD_CREDENTIAL_LENGTH + 1] = {0};
    if (httpd_req_get_hdr_value_str(request, "X-Brain-Client", client->client, sizeof(client->client)) != ESP_OK ||
        !contribution_valid_identifier(client->client) ||
        httpd_req_get_hdr_value_str(request, "Authorization", bearer, sizeof(bearer)) != ESP_OK) {
        wipe(bearer, sizeof(bearer));
        return EBADF;
    }
    int result = strncmp(bearer, "Bearer ", 7) == 0 ? guard_digest(bearer + 7, client->digest) : EINVAL;
    wipe(bearer, sizeof(bearer));
    return result ? EBADF : 0;
}

static bool copy_date(const cJSON *input, const char *key, char target[11])
{
    const cJSON *value = field(input, key);
    if (!value) {
        return true;
    }
    if (!cJSON_IsString(value) || strlen(value->valuestring) != 10 ||
        !contribution_valid_date(value->valuestring)) {
        return false;
    }
    strcpy(target, value->valuestring);
    return true;
}

static int parse_request(storage_access_t *access, const cJSON *input, const char **type)
{
    const char *project = string(input, "project");
    const char *topic = string(input, "topic");
    const char *kind = string(input, "kind");
    if (!unique_fields(input) || !contribution_valid_identifier(project) ||
        (field(input, "topic") && !contribution_valid_identifier(topic)) ||
        (field(input, "kind") && (!kind || (strcmp(kind, "inbox") && strcmp(kind, "wiki"))))) {
        return EINVAL;
    }
    strcpy(access->scope.project, project);
    if (topic) {
        strcpy(access->scope.topic, topic);
    }
    access->scope.wiki = kind && strcmp(kind, "wiki") == 0;
    *type = "application/json";
    switch (access->operation) {
    case ACCESS_STATUS:
        return 0;
    case ACCESS_CONTEXT:
    case ACCESS_CHECKPOINT: {
        if (access->operation == ACCESS_CHECKPOINT && !topic) {
            return EINVAL;
        }
        const cJSON *hybrid = field(input, "hybrid");
        if (hybrid && !cJSON_IsBool(hybrid)) {
            return EINVAL;
        }
        access->scope.hybrid = cJSON_IsTrue(hybrid);
        if (field(input, "source_id")) {
            access->selector = string(input, "source_id");
            if (!store_valid_id(access->selector) || field(input, "keyword") || access->scope.hybrid) {
                return EINVAL;
            }
            access->scope.exact_source = 1;
        } else {
            access->selector = string(input, "keyword");
        }
        if (!access->scope.exact_source && (access->scope.hybrid ? !context_valid_hybrid_query(access->selector) :
            (field(input, "keyword") && !store_valid_keyword(access->selector)))) {
            return EINVAL;
        }
        const cJSON *budget = field(input, "budget");
        access->scope.budget = 2048;
        if (budget) {
            if (!cJSON_IsNumber(budget) ||
                !(budget->valuedouble >= CONTEXT_MIN_BUDGET && budget->valuedouble <= CONTEXT_MAX_BUDGET) ||
                budget->valuedouble != budget->valueint) {
                return EINVAL;
            }
            access->scope.budget = budget->valueint;
        }
        const cJSON *history = field(input, "history"), *json = field(input, "json");
        if ((history && !cJSON_IsBool(history)) || (json && !cJSON_IsBool(json)) ||
            !copy_date(input, "from", access->scope.from_date) || !copy_date(input, "to", access->scope.to_date)) {
            return EINVAL;
        }
        access->scope.history = cJSON_IsTrue(history);
        access->scope.json = !json || cJSON_IsTrue(json);
        if (access->operation == ACCESS_CONTEXT && !access->scope.json) {
            *type = "text/plain; charset=utf-8";
        }
        return 0;
    }
    case ACCESS_SEARCH:
        access->selector = string(input, "keyword");
        return field(input, "keyword") && !store_valid_keyword(access->selector) ? EINVAL : 0;
    case ACCESS_CONTRIBUTE:
        access->report.source_id = string(input, "source_id");
        access->report.title = string(input, "title");
        access->report.created_at = string(input, "created_at");
        access->report.evidence_date = string(input, "evidence_date");
        access->report.source = string(input, "body");
        access->report.source_size = access->report.source ? strlen(access->report.source) : 0;
        if (!topic || !access->report.source_size || access->report.source_size > STORE_NOTE_LIMIT ||
            (field(input, "created_at") && !access->report.created_at) ||
            (field(input, "evidence_date") && !access->report.evidence_date)) {
            return EINVAL;
        }
        return 0;
    case ACCESS_RESTORE:
        if (!topic) {
            return EINVAL;
        }
        *type = "application/octet-stream";
        access->selector = string(input, "id");
        return field(input, "id") && !store_valid_id(access->selector) ? EINVAL : 0;
    case ACCESS_READ:
    case ACCESS_CACHE:
        *type = "application/octet-stream";
        // Byte-exact payloads are displayed as text by the dashboard.
        __attribute__((fallthrough));
    case ACCESS_META:
        access->selector = string(input, "id");
        return store_valid_id(access->selector) ? 0 : EINVAL;
    }
    return EINVAL;
}

static uint32_t ipv4_address(const struct sockaddr_storage *address)
{
    if (address->ss_family == AF_INET) {
        return ntohl(((const struct sockaddr_in *)address)->sin_addr.s_addr);
    }
    if (address->ss_family == AF_INET6) {
        const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)address;
        if (IN6_IS_ADDR_V4MAPPED(&v6->sin6_addr)) {
            uint32_t ip;
            memcpy(&ip, v6->sin6_addr.s6_addr + 12, sizeof(ip));
            return ntohl(ip);
        }
    }
    return 0;
}

static bool direct_link(httpd_req_t *request)
{
    struct sockaddr_storage local = {0}, peer = {0};
    socklen_t local_size = sizeof(local), peer_size = sizeof(peer);
    int socket = httpd_req_to_sockfd(request);
    if (getsockname(socket, (struct sockaddr *)&local, &local_size) != 0 ||
        getpeername(socket, (struct sockaddr *)&peer, &peer_size) != 0) {
        return false;
    }
    const uint32_t remote = ipv4_address(&peer);
    return ipv4_address(&local) == LINK_AP_IP && (remote & LINK_AP_MASK) == (LINK_AP_IP & LINK_AP_MASK);
}

static bool external_peer(httpd_req_t *request)
{
    struct sockaddr_storage address = {0};
    socklen_t length = sizeof(address);
    if (getpeername(httpd_req_to_sockfd(request), (struct sockaddr *)&address, &length) != 0) {
        return false;
    }
    // The private AP is 192.168.4.1/24. Exclude its own loopback traffic.
    const uint32_t ip = ipv4_address(&address);
    return (ip & LINK_AP_MASK) == (LINK_AP_IP & LINK_AP_MASK) && (ip & 255u) >= 2 && (ip & 255u) <= 254;
}

static void count_peer_result(httpd_req_t *request, access_operation_t operation, int error)
{
    if (!peer_audit || (operation != ACCESS_CONTEXT && operation != ACCESS_RESTORE) || !external_peer(request)) {
        return;
    }
    if (error == EBADF) {
        atomic_fetch_add(&peer_denied, 1);
    } else if (!error) {
        atomic_fetch_add(operation == ACCESS_CONTEXT ? &peer_context : &peer_restore, 1);
    }
}

static esp_err_t api_request(httpd_req_t *request)
{
    response_headers(request);
    if (!direct_link(request)) {
        return fail(request, ENOENT);
    }
    const int64_t now = esp_timer_get_time();
    if (now < next_request) {
        httpd_resp_set_hdr(request, "Retry-After", "1");
        return fail(request, EBUSY);
    }
    next_request = now + LINK_RATE_INTERVAL_US;
    if (!request->content_len || request->content_len > API_BODY_LIMIT) {
        return fail(request, E2BIG);
    }
    char content_type[32];
    if (httpd_req_get_hdr_value_str(request, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        strcmp(content_type, "application/json") != 0) {
        return fail(request, EINVAL);
    }
    storage_access_t access = {.operation = (access_operation_t)(uintptr_t)request->user_ctx};
    int error = authenticate(request, &access.client);
    if (error) {
        return fail(request, error);
    }

    const size_t input_size = request->content_len;
    char *body = heap_caps_malloc(input_size + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) {
        return fail(request, ENOMEM);
    }
    size_t received = 0;
    const int64_t deadline = now + 5 * 1000 * 1000LL;
    while (received < input_size && esp_timer_get_time() < deadline) {
        int count = httpd_req_recv(request, body + received, input_size - received);
        if (count <= 0) {
            break;
        }
        received += (size_t)count;
    }
    body[received] = 0;
    cJSON *input = received == input_size ? ai_parse_json(body, received) : NULL;
    wipe(body, received);
    free(body);

    const char *type;
    error = parse_request(&access, input, &type);
    if (!error) {
        access.capacity = STORE_NOTE_LIMIT + 1;
        access.output = heap_caps_malloc(access.capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        error = access.output ? usb_storage_access(&access) : ENOMEM;
    }
    cJSON_Delete(input);
    wipe(&access.client, sizeof(access.client));
    esp_err_t sent;
    if (error) {
        sent = fail(request, error);
    } else {
        httpd_resp_set_type(request, type);
        sent = httpd_resp_send(request, access.output, access.length);
    }
    if (access.output) {
        wipe(access.output, access.length);
        free(access.output);
    }
    if (sent == ESP_OK) {
        count_peer_result(request, access.operation, error);
    }
    return sent;
}

static esp_err_t asset(httpd_req_t *request)
{
    response_headers(request);
    if (!direct_link(request)) {
        return fail(request, ENOENT);
    }
    bool script = strcmp(request->uri, "/dashboard.js") == 0;
    httpd_resp_set_type(request, script ? "text/javascript" : "text/html");
    return httpd_resp_sendstr(request, script ? dashboard_js : dashboard_html);
}

static esp_err_t register_handlers(void)
{
    static const char *const paths[] = {
        [ACCESS_STATUS] = "/v1/status", [ACCESS_CONTEXT] = "/v1/context", [ACCESS_SEARCH] = "/v1/search",
        [ACCESS_READ] = "/v1/read", [ACCESS_META] = "/v1/meta", [ACCESS_CONTRIBUTE] = "/v1/contribute",
        [ACCESS_CHECKPOINT] = "/v1/checkpoint", [ACCESS_RESTORE] = "/v1/restore", [ACCESS_CACHE] = "/v1/cache",
    };
    const httpd_uri_t home = {.uri = "/", .method = HTTP_GET, .handler = asset};
    const httpd_uri_t script = {.uri = "/dashboard.js", .method = HTTP_GET, .handler = asset};
    esp_err_t error = httpd_register_uri_handler(server, &home);
    if (error == ESP_OK) {
        error = httpd_register_uri_handler(server, &script);
    }
    for (size_t i = 0; error == ESP_OK && i < sizeof(paths) / sizeof(paths[0]); ++i) {
        const httpd_uri_t operation = {
            .uri = paths[i], .method = HTTP_POST, .handler = api_request, .user_ctx = (void *)(uintptr_t)i,
        };
        error = httpd_register_uri_handler(server, &operation);
    }
    return error;
}

static esp_err_t start_network(const char *ssid, const char *password)
{
    esp_err_t error = esp_netif_init();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) {
        return error;
    }
    error = esp_event_loop_create_default();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) {
        return error;
    }
    ap = esp_netif_create_default_wifi_ap();
    wifi_init_config_t defaults = WIFI_INIT_CONFIG_DEFAULT();
    defaults.nvs_enable = false;
    esp_log_level_set("wifi", ESP_LOG_WARN);
    error = ap ? esp_wifi_init(&defaults) : ESP_ERR_NO_MEM;
    if (error != ESP_OK) {
        return error;
    }
    wifi_initialized = true;
    wifi_config_t config = {0};
    config.ap.ssid_len = (uint8_t)strlen(ssid);
    memcpy(config.ap.ssid, ssid, config.ap.ssid_len);
    memcpy(config.ap.password, password, strlen(password));
    config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    config.ap.max_connection = 3;
    config.ap.channel = 1;
    config.ap.pmf_cfg.capable = true;

    // Enable mbedTLS debug logging
    esp_log_level_set("mbedtls", ESP_LOG_DEBUG);
    esp_log_level_set("esp-tls", ESP_LOG_DEBUG);
    esp_log_level_set("esp_https_server", ESP_LOG_DEBUG);

    error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error == ESP_OK) {
        // lwIP loops traffic to the local AP address back inside the device.
        // Enable the station only when an upstream operation leases the radio.
        error = esp_wifi_set_mode(WIFI_MODE_AP);
    }
    if (error == ESP_OK) {
        error = esp_wifi_set_config(WIFI_IF_AP, &config);
    }
    wipe(&config, sizeof(config));
    if (error == ESP_OK) {
        error = esp_wifi_start();
        wifi_started = error == ESP_OK;
    }
    return error;
}

static void stop_network(void)
{
    if (wifi_started) {
        esp_wifi_stop();
        wifi_started = false;
    }
    link_station_deinit();
    if (wifi_initialized) {
        esp_wifi_deinit();
        wifi_initialized = false;
    }
    if (ap) {
        esp_netif_destroy_default_wifi(ap);
        ap = NULL;
    }
}

static int random_for_key_check(void *unused, unsigned char *output, size_t size)
{
    (void)unused;
    esp_fill_random(output, size);
    return 0;
}

static bool matching_certificate(const char *certificate, const char *key)
{
    mbedtls_x509_crt leaf;
    mbedtls_pk_context private_key;
    mbedtls_x509_crt_init(&leaf);
    mbedtls_pk_init(&private_key);
    const bool match =
        mbedtls_x509_crt_parse(&leaf, (const unsigned char *)certificate, strlen(certificate) + 1) == 0 &&
        mbedtls_pk_parse_key(&private_key, (const unsigned char *)key, strlen(key) + 1,
                             NULL, 0, random_for_key_check, NULL) == 0 &&
        mbedtls_pk_check_pair(&leaf.pk, &private_key, random_for_key_check, NULL) == 0;
    mbedtls_pk_free(&private_key);
    mbedtls_x509_crt_free(&leaf);
    return match;
}

int brain_link_running(void)
{
    return server != NULL;
}

void brain_link_peer_status(void)
{
    wifi_sta_list_t stations = {0};
    unsigned count = wifi_started && esp_wifi_ap_get_sta_list(&stations) == ESP_OK ? stations.num : 0;
    printf("LINK_PEERS stations=%u context=%u restore=%u denied=%u\n", count,
           atomic_load(&peer_context), atomic_load(&peer_restore), atomic_load(&peer_denied));
}

static esp_err_t stop_server(void)
{
    esp_err_t error = httpd_ssl_stop(server);
    if (error == ESP_OK) {
        server = NULL;
    }
    return error;
}

esp_err_t brain_link_stop(void)
{
    if (!server || !nim_bench_hotspot_release()) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t error = stop_server();
    if (error == ESP_OK) {
        stop_network();
        nim_bench_cancel();
    } else {
        nim_bench_hotspot_reserve(link_station_acquire, link_station_release);
    }
    return error;
}

esp_err_t brain_link_forget(void)
{
    esp_err_t result = server ? brain_link_stop() : ESP_OK;
    return result == ESP_OK ? link_config_forget() : result;
}

esp_err_t brain_link_start_saved(char *frame)
{
    size_t size = LINK_FRAME_LIMIT;
    esp_err_t result = link_config_read(frame, &size);
    if (result == ESP_OK) {
        return brain_link_start(frame, size, false);
    }
    wipe(frame, LINK_FRAME_LIMIT);
    return result == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_NOT_FOUND : result;
}

esp_err_t brain_link_start(char *frame, size_t size, bool save)
{
    if (!size || size > LINK_FRAME_LIMIT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!nim_bench_reserve()) {
        wipe(frame, size);
        return ESP_ERR_INVALID_STATE;
    }
    cJSON *root = ai_parse_json(frame, size);
    const char *ssid = string(root, "ssid"), *password = string(root, "password");
    const char *certificate = string(root, "certificate"), *key = string(root, "key");
    const cJSON *audit = field(root, "peer_audit");
    esp_err_t error = ESP_ERR_INVALID_ARG;
    if (unique_fields(root) && (!audit || cJSON_IsBool(audit)) && ssid && strlen(ssid) > 0 && strlen(ssid) <= 32 &&
        password && strlen(password) >= 12 && strlen(password) <= 63 &&
        certificate && strncmp(certificate, "-----BEGIN CERTIFICATE-----", 27) == 0 &&
        key && strncmp(key, "-----BEGIN ", 11) == 0) {
        error = start_network(ssid, password);
        if (error == ESP_OK && save && !matching_certificate(certificate, key)) {
            error = ESP_ERR_INVALID_ARG;
        }
        if (error == ESP_OK) {
            peer_audit = cJSON_IsTrue(audit);
            atomic_store(&peer_context, 0);
            atomic_store(&peer_restore, 0);
            atomic_store(&peer_denied, 0);
            httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
            config.servercert = (const unsigned char *)certificate;
            config.servercert_len = strlen(certificate) + 1;
            config.prvtkey_pem = (const unsigned char *)key;
            config.prvtkey_len = strlen(key) + 1;
            config.httpd.stack_size = 16384;
            config.httpd.max_open_sockets = 2;
            config.httpd.max_uri_handlers = 12;
            config.httpd.recv_wait_timeout = config.httpd.send_wait_timeout = 10;
            config.httpd.lru_purge_enable = true;
            config.tls_handshake_timeout_ms = 15000;
            error = httpd_ssl_start(&server, &config);
        }
        if (error == ESP_OK) {
            next_request = 0;
            error = register_handlers();
        }
        if (error == ESP_OK && save) {
            error = link_config_save(frame, size);
        }
    }
    wipe(frame, size);
    if (password) {
        wipe((void *)password, strlen(password));
    }
    if (key) {
        wipe((void *)key, strlen(key));
    }
    cJSON_Delete(root);
    if (error == ESP_OK) {
        error = nim_bench_hotspot_reserve(link_station_acquire, link_station_release);
    }
    if (error != ESP_OK) {
        if (server && stop_server() != ESP_OK) {
            nim_bench_hotspot_reserve(link_station_acquire, link_station_release);
        } else {
            stop_network();
            nim_bench_cancel();
        }
        ESP_LOGW(TAG, "Hotspot start failed: %s", esp_err_to_name(error));
    }
    return error;
}
