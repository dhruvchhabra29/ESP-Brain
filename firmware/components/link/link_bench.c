#include "brain_link.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "ai_json.h"
#include "brain_guard.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define CHECK_LIMIT 4096

typedef struct {
    char body[CHECK_LIMIT + 1];
    size_t size;
} exchange_t;

static void wipe(void *data, size_t size)
{
    volatile unsigned char *cursor = data;
    while (size--) {
        *cursor++ = 0;
    }
}

static const char *text(const cJSON *root, const char *key)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, key);
    return cJSON_IsString(value) ? value->valuestring : NULL;
}

static int post(const char *certificate, const char *client_id, const char *token,
                const char *project, const char *source, exchange_t *reply)
{
    const esp_http_client_config_t config = {
        .url = "https://192.168.4.1/v1/context",
        .method = HTTP_METHOD_POST,
        .timeout_ms = 3000,
        .cert_pem = certificate,
        .disable_auto_redirect = true,
        .max_authorization_retries = -1,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        return -1;
    }
    char bearer[80], body[160];
    snprintf(bearer, sizeof(bearer), "Bearer %s", token);
    int size = source ? snprintf(body, sizeof(body), "{\"project\":\"%s\",\"budget\":512,\"source_id\":\"%s\"}",
                                 project, source)
                      : snprintf(body, sizeof(body), "{\"project\":\"%s\",\"budget\":512}", project);
    reply->size = 0;
    esp_err_t result = esp_http_client_set_header(client, "Authorization", bearer);
    wipe(bearer, sizeof(bearer));
    if (result == ESP_OK) {
        result = esp_http_client_set_header(client, "X-Brain-Client", client_id);
    }
    if (result == ESP_OK) {
        result = esp_http_client_set_header(client, "Content-Type", "application/json");
    }
    int status = -1;
    if (result == ESP_OK && esp_http_client_open(client, size) == ESP_OK &&
        esp_http_client_write(client, body, size) == size) {
        int64_t length = esp_http_client_fetch_headers(client);
        if (length >= 0) {
            status = esp_http_client_get_status_code(client);
        }
        if (status == 200) {
            if (length <= 0 || length > CHECK_LIMIT ||
                esp_http_client_read_response(client, reply->body, (int)length) != length ||
                !esp_http_client_is_complete_data_received(client)) {
                status = -1;
            } else {
                reply->size = (size_t)length;
                reply->body[reply->size] = 0;
            }
        }
    }
    esp_http_client_cleanup(client);
    return status;
}

esp_err_t brain_link_check(char *frame, size_t size)
{
    if (!brain_link_running()) {
        return ESP_ERR_INVALID_STATE;
    }
    cJSON *root = ai_parse_json(frame, size);
    wipe(frame, size);
    const char *certificate = text(root, "certificate"), *client = text(root, "client");
    const char *token = text(root, "token"), *project = text(root, "project");
    const char *source = text(root, "source");
    const cJSON *epoch = cJSON_GetObjectItemCaseSensitive(root, "utc");
    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (certificate && strncmp(certificate, "-----BEGIN CERTIFICATE-----", 27) == 0 &&
        contribution_valid_identifier(client) && guard_valid_hex(token) &&
        contribution_valid_identifier(project) && strcmp(project, "link-denied") &&
        (!cJSON_GetObjectItemCaseSensitive(root, "source") || store_valid_id(source)) &&
        cJSON_IsNumber(epoch) && epoch->valuedouble >= 1735689600 && epoch->valuedouble <= 4102444799) {
        struct timeval clock = {.tv_sec = (time_t)epoch->valuedouble};
        if (settimeofday(&clock, NULL) == 0) {
            exchange_t *reply = calloc(1, sizeof(*reply));
            if (reply) {
                int authorized = post(certificate, client, token, project, source, reply);
                char expected[96];
                snprintf(expected, sizeof(expected), "\"project\":\"%s\"", project);
                bool scoped = authorized == 200 && strstr(reply->body, expected) &&
                              (!source || strstr(reply->body, source));
                vTaskDelay(pdMS_TO_TICKS(250));
                int denied = post(certificate, client, token, "link-denied", source, reply);
                vTaskDelay(pdMS_TO_TICKS(250));
                static const char fixture_bad_token[] =
                    "0000000000000000000000000000000000000000000000000000000000000000";
                int rejected = post(certificate, client, fixture_bad_token, project, source, reply);
                printf("LINK_CHECK authorized=%d scoped=%d denied=%d rejected=%d\n",
                       authorized, scoped, denied, rejected);
                result = scoped && denied == 403 && rejected == 401 ? ESP_OK : ESP_FAIL;
                wipe(reply, sizeof(*reply));
                free(reply);
            } else {
                result = ESP_ERR_NO_MEM;
            }
        }
    }
    if (token) {
        wipe((void *)token, strlen(token));
    }
    cJSON_Delete(root);
    return result;
}
