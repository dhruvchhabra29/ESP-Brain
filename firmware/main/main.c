#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "brain_cache.h"
#include "brain_health.h"
#include "brain_link.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "nim_bench.h"
#include "usb_storage.h"

#define LINK_ACTIVE "LINK active https://192.168.4.1/"

static bool input_desynchronized;
static char link_frame[LINK_FRAME_LIMIT + 1];

typedef enum { NIM_PROBE, NIM_SCHEDULE, NIM_UPLINK } nim_command_t;

static bool number(const char *text, unsigned long limit, unsigned long *value)
{
    if (!text || !text[0] || strspn(text, "0123456789") != strlen(text) || strlen(text) > 10) {
        return false;
    }
    char *end;
    errno = 0;
    *value = strtoul(text, &end, 10);
    return !errno && !*end && *value <= limit;
}

static bool copy_field(char *target, size_t capacity, const char *text, const char *unknown)
{
    if (!text || strlen(text) >= capacity) {
        return false;
    }
    if (!unknown || strcmp(text, unknown) != 0) {
        strcpy(target, text);
    }
    return true;
}

static bool copy_slug(char *target, const char *text, const char *wildcard)
{
    return copy_field(target, CONTRIBUTION_ID_LIMIT + 1, text, wildcard) &&
           (wildcard && strcmp(text, wildcard) == 0 ? true : contribution_valid_identifier(text));
}

static void report_submit_error(esp_err_t result)
{
    if (result == ESP_ERR_INVALID_ARG) {
        puts("ERR 400 invalid argument");
    } else if (result == ESP_ERR_TIMEOUT) {
        puts("ERR 429 command queue full");
    } else if (result != ESP_OK) {
        puts("ERR 503 storage unavailable");
    }
}

static void report_link_result(esp_err_t result, const char *success)
{
    if (result == ESP_OK) {
        puts(success);
    } else if (result == ESP_ERR_NOT_SUPPORTED) {
        puts("ERR 503 hotspot encryption key not provisioned");
    } else if (result == ESP_ERR_NOT_FOUND) {
        puts("ERR 404 no saved hotspot profile");
    } else if (result == ESP_ERR_INVALID_ARG) {
        puts("ERR 400 invalid hotspot request");
    } else {
        printf("ERR 503 hotspot operation failed (%s)\n", esp_err_to_name(result));
    }
}

static bool read_frame(void *data, size_t size)
{
    printf("BODY %zu\n", size);
    fflush(stdout);
    int64_t deadline = esp_timer_get_time() + 10 * 1000 * 1000LL;
    unsigned char *bytes = data;
    size_t used = 0;
    while (used < size && esp_timer_get_time() < deadline) {
        size_t left = size - used;
        int count = uart_read_bytes(UART_NUM_0, bytes + used, left > 256 ? 256 : left,
                                    pdMS_TO_TICKS(100));
        if (count > 0) {
            used += (size_t)count;
        }
    }
    if (used != size) {
        input_desynchronized = true;
        puts("ERR 408 incomplete body; reset serial session");
        return false;
    }
    return true;
}

static esp_err_t start_nim_probe(const char *size_text, nim_command_t command)
{
    unsigned long size = 0;
    if (size_text && (!number(size_text, NIM_PROVISION_LIMIT, &size) || !size)) {
        return ESP_ERR_INVALID_ARG;
    }
    char *frame = command == NIM_PROBE ? nim_bench_reserve() : nim_bench_reserve_shared();
    if (!frame) {
        return ESP_ERR_TIMEOUT;
    }
    if (size && !read_frame(frame, size)) {
        nim_bench_cancel();
        return ESP_OK;
    }
    switch (command) {
    case NIM_SCHEDULE: return nim_bench_schedule_start(size);
    case NIM_UPLINK: return nim_bench_uplink_start(size);
    case NIM_PROBE: return nim_bench_start(size, size_text != NULL);
    }
    return ESP_ERR_INVALID_ARG;
}

static esp_err_t upload_report(char *line)
{
    int64_t parse_started = esp_timer_get_time();
    char *cursor;
    const char *command = strtok_r(line, " ", &cursor);
    bool wiki = strcmp(command, "wiki-add") == 0;
    bool client = strcmp(command, "client-add") == 0;
    storage_upload_t *frame = usb_storage_begin_upload();
    if (!frame) {
        return ESP_ERR_TIMEOUT;
    }

    if (client) {
        const char *name = strtok_r(NULL, " ", &cursor);
        const char *token = strtok_r(NULL, " ", &cursor);
        if (!copy_slug(frame->client.client, name, NULL) || guard_digest(token, frame->client.digest)) {
            usb_storage_cancel_upload();
            puts("ERR 401 invalid client credential");
            return ESP_OK;
        }
    }
    const char *project = strtok_r(NULL, " ", &cursor);
    const char *topic = strtok_r(NULL, " ", &cursor);
    bool valid = copy_slug(frame->scope.project, project, NULL) &&
                 copy_slug(frame->scope.topic, topic, NULL);
    if (wiki) {
        const char *page = strtok_r(NULL, " ", &cursor);
        const char *parent = strtok_r(NULL, " ", &cursor);
        const char *source = strtok_r(NULL, " ", &cursor);
        valid = valid && copy_slug(frame->scope.page, page, NULL) &&
                copy_field(frame->parent, sizeof(frame->parent), parent, "-") &&
                (strcmp(parent, "-") == 0 || store_valid_id(parent)) &&
                store_valid_id(source) && copy_field(frame->source, sizeof(frame->source), source, NULL);
    } else {
        const char *contributor = client ? frame->client.client : strtok_r(NULL, " ", &cursor);
        const char *source = strtok_r(NULL, " ", &cursor);
        const char *created = strtok_r(NULL, " ", &cursor);
        const char *evidence = strtok_r(NULL, " ", &cursor);
        valid = valid && copy_slug(frame->contributor, contributor, NULL) &&
                copy_slug(frame->source, source, NULL) &&
                copy_field(frame->created, sizeof(frame->created), created, "-") &&
                copy_field(frame->evidence, sizeof(frame->evidence), evidence, "-");
    }

    unsigned long size;
    const char *size_text = strtok_r(NULL, " ", &cursor);
    if (!valid || !number(size_text, STORE_NOTE_LIMIT, &size) || size == 0 ||
        (wiki && cursor && *cursor) ||
        (!wiki && cursor && *cursor && !copy_field(frame->title, sizeof(frame->title), cursor, NULL))) {
        usb_storage_cancel_upload();
        return ESP_ERR_INVALID_ARG;
    }

    frame->size = size;
    int64_t frame_started = esp_timer_get_time();
    frame->parse_us = (uint32_t)(frame_started - parse_started);
    if (!read_frame(frame->body, size)) {
        usb_storage_cancel_upload();
        return ESP_OK;
    }
    frame->frame_us = (uint32_t)(esp_timer_get_time() - frame_started);
    storage_command_t operation = wiki ? STORAGE_WIKI_ADD :
        client ? STORAGE_CLIENT_ADD : STORAGE_INBOX_ADD;
    return usb_storage_finish_upload(operation);
}

static esp_err_t upload_cache(char *arguments)
{
    char *cursor;
    const char *project = strtok_r(arguments, " ", &cursor);
    const char *revision = strtok_r(NULL, " ", &cursor);
    const char *provider = strtok_r(NULL, " ", &cursor);
    const char *model = strtok_r(NULL, " ", &cursor);
    const char *generated = strtok_r(NULL, " ", &cursor);
    const char *length = strtok_r(NULL, " ", &cursor);
    unsigned long size;
    if (!contribution_valid_identifier(project) || !store_valid_id(revision) ||
        !contribution_valid_identifier(provider) || !model || strlen(model) >= 96 ||
        !generated || (strcmp(generated, "-") && !contribution_valid_date(generated)) ||
        !number(length, CACHE_ANSWER_LIMIT, &size) || !size || strtok_r(NULL, " ", &cursor)) {
        return ESP_ERR_INVALID_ARG;
    }
    storage_upload_t *frame = usb_storage_begin_upload();
    if (!frame) {
        return ESP_ERR_TIMEOUT;
    }
    strcpy(frame->scope.project, project);
    strcpy(frame->source, revision);
    strcpy(frame->scope.page, provider);
    strcpy(frame->model, model);
    if (strcmp(generated, "-") != 0) {
        strcpy(frame->evidence, generated);
    }
    frame->size = size;
    if (!read_frame(frame->body, size)) {
        usb_storage_cancel_upload();
        return ESP_OK;
    }
    return usb_storage_finish_upload(STORAGE_CACHE_ADD);
}

static esp_err_t submit_health(char *arguments)
{
    char *cursor;
    const char *kind = strtok_r(arguments, " ", &cursor);
    const char *position = strtok_r(NULL, " ", &cursor);
    const char *date = strtok_r(NULL, " ", &cursor);
    const char *days = strtok_r(NULL, " ", &cursor);
    unsigned long offset, stale = BRAIN_DEFAULT_STALE_DAYS;
    if (!kind || (strcmp(kind, "wiki") && strcmp(kind, "inbox")) ||
        !number(position, UINT_MAX - STORE_SEARCH_SCAN, &offset) ||
        (date && strcmp(date, "-") && !contribution_valid_date(date)) ||
        (days && (!number(days, 3650, &stale) || !stale)) || strtok_r(NULL, " ", &cursor)) {
        return ESP_ERR_INVALID_ARG;
    }
    storage_scope_t scope = {.wiki = strcmp(kind, "wiki") == 0, .budget = (unsigned)stale};
    if (date && strcmp(date, "-")) {
        strcpy(scope.from_date, date);
    }
    return usb_storage_submit_scoped(STORAGE_HEALTH, NULL, (unsigned)offset, &scope);
}

static esp_err_t submit_scoped(char *line)
{
    storage_scope_t scope = {0};
    char *cursor;
    const char *command = strtok_r(line, " ", &cursor);
    bool find = strcmp(command, "vault-find") == 0;
    if (find) {
        const char *kind = strtok_r(NULL, " ", &cursor);
        if (!kind || (strcmp(kind, "wiki") != 0 && strcmp(kind, "inbox") != 0)) {
            return ESP_ERR_INVALID_ARG;
        }
        scope.wiki = strcmp(kind, "wiki") == 0;
    }
    const char *project = strtok_r(NULL, " ", &cursor);
    const char *topic = strtok_r(NULL, " ", &cursor);
    if (!copy_slug(scope.project, project, find ? "*" : NULL) ||
        !copy_slug(scope.topic, topic, find ? "*" : NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (find) {
        const char *position = strtok_r(NULL, " ", &cursor);
        const char *keyword = strtok_r(NULL, " ", &cursor);
        unsigned long offset;
        if (!number(position, UINT_MAX - STORE_SEARCH_SCAN, &offset) || !keyword ||
            strtok_r(NULL, " ", &cursor)) {
            return ESP_ERR_INVALID_ARG;
        }
        return usb_storage_submit_scoped(STORAGE_VAULT_FIND, strcmp(keyword, "*") == 0 ? NULL : keyword,
                                         (unsigned)offset, &scope);
    }

    const char *page = strtok_r(NULL, " ", &cursor);
    const char *after = strtok_r(NULL, " ", &cursor);
    if (!copy_slug(scope.page, page, NULL) || (after && strtok_r(NULL, " ", &cursor))) {
        return ESP_ERR_INVALID_ARG;
    }
    return usb_storage_submit_scoped(STORAGE_WIKI_HEAD, after, 0, &scope);
}

static esp_err_t submit_context(char *line)
{
    char *cursor;
    const char *command = strtok_r(line, " ", &cursor);
    bool hybrid = strcmp(command, "client-hybrid") == 0;
    bool vector = strcmp(command, "client-vector") == 0;
    bool compile = hybrid || vector || strcmp(command, "client-context") == 0;
    bool restore = strcmp(command, "client-restore") == 0;
    const char *name = strtok_r(NULL, " ", &cursor);
    const char *token = strtok_r(NULL, " ", &cursor);
    const char *project = strtok_r(NULL, " ", &cursor);
    const char *topic = strtok_r(NULL, " ", &cursor);
    storage_scope_t scope = {0};
    guard_client_t client = {0};
    if (!copy_slug(client.client, name, NULL) || !copy_slug(scope.project, project, NULL) ||
        !copy_slug(scope.topic, topic, compile ? "*" : NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (guard_digest(token, client.digest)) {
        puts("ERR 401 invalid client credential");
        return ESP_OK;
    }
    if (restore) {
        const char *record = strtok_r(NULL, " ", &cursor);
        if (!record || strtok_r(NULL, " ", &cursor)) {
            return ESP_ERR_INVALID_ARG;
        }
        return usb_storage_submit_client(STORAGE_CLIENT_RESTORE, &client, &scope,
                                         strcmp(record, "latest") == 0 ? NULL : record);
    }
    char *keyword = strtok_r(NULL, " ", &cursor);
    const char *format = strtok_r(NULL, " ", &cursor);
    const char *limit = strtok_r(NULL, " ", &cursor);
    const char *mode = strtok_r(NULL, " ", &cursor);
    const char *from = strtok_r(NULL, " ", &cursor);
    const char *to = strtok_r(NULL, " ", &cursor);
    unsigned long budget;
    if (!keyword || !format || (strcmp(format, "json") != 0 && strcmp(format, "md") != 0) ||
        !mode || (strcmp(mode, "current") != 0 && strcmp(mode, "history") != 0) ||
        !number(limit, CONTEXT_MAX_BUDGET, &budget) || budget < CONTEXT_MIN_BUDGET ||
        (from && (!copy_field(scope.from_date, sizeof(scope.from_date), from, "-") ||
                  !copy_field(scope.to_date, sizeof(scope.to_date), to, "-"))) ||
        !contribution_valid_date(scope.from_date[0] ? scope.from_date : NULL) ||
        !contribution_valid_date(scope.to_date[0] ? scope.to_date : NULL) ||
        strtok_r(NULL, " ", &cursor)) {
        return ESP_ERR_INVALID_ARG;
    }
    scope.budget = (unsigned)budget;
    scope.json = strcmp(format, "json") == 0;
    scope.history = strcmp(mode, "history") == 0;
    scope.hybrid = hybrid;
    scope.vector = vector;
    if (keyword[0] == '@') {
        if (hybrid || vector || !store_valid_id(keyword + 1)) {
            return ESP_ERR_INVALID_ARG;
        }
        scope.exact_source = 1;
        ++keyword;
    }
    if (hybrid || vector) {
        for (char *at = keyword; *at; ++at) {
            if (*at == '+') {
                *at = ' ';
            }
        }
        if (hybrid && !context_valid_hybrid_query(keyword)) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (vector) {
        if (!context_valid_vector_query(keyword)) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return usb_storage_submit_client(compile ? STORAGE_CLIENT_CONTEXT : STORAGE_CLIENT_CHECKPOINT,
                                     &client, &scope, strcmp(keyword, "*") == 0 ? NULL : keyword);
}

static esp_err_t submit_client(char *line)
{
    guard_client_t client = {0};
    storage_scope_t scope = {0};
    char *cursor;
    const char *command = strtok_r(line, " ", &cursor);
    const char *name = strtok_r(NULL, " ", &cursor);
    if (!copy_slug(client.client, name, NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (strcmp(command, "client-revoke") == 0) {
        return strtok_r(NULL, " ", &cursor) ? ESP_ERR_INVALID_ARG :
            usb_storage_submit_client(STORAGE_CLIENT_REVOKE, &client, NULL, NULL);
    }
    if (strcmp(command, "client-grant") == 0) {
        const char *project = strtok_r(NULL, " ", &cursor);
        const char *role = strtok_r(NULL, " ", &cursor);
        const char *digest = strtok_r(NULL, " ", &cursor);
        client.permissions = guard_role(role);
        if (!copy_slug(client.project, project, NULL) ||
            !client.permissions || !guard_valid_hex(digest) ||
            strtok_r(NULL, " ", &cursor)) {
            return ESP_ERR_INVALID_ARG;
        }
        strcpy(client.digest, digest);
        return usb_storage_submit_client(STORAGE_CLIENT_GRANT, &client, NULL, NULL);
    }

    const char *token = strtok_r(NULL, " ", &cursor);
    const char *kind = strtok_r(NULL, " ", &cursor);
    const char *project = strtok_r(NULL, " ", &cursor);
    bool cached = kind && strcmp(command, "client-read") == 0 && strcmp(kind, "cache") == 0;
    if (!kind || (!cached && strcmp(kind, "inbox") != 0 && strcmp(kind, "wiki") != 0) ||
        !copy_slug(scope.project, project, NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (guard_digest(token, client.digest) != 0) {
        puts("ERR 401 invalid client credential");
        return ESP_OK;
    }
    scope.wiki = strcmp(kind, "wiki") == 0;
    if (strcmp(command, "client-find") == 0) {
        const char *topic = strtok_r(NULL, " ", &cursor);
        const char *keyword = strtok_r(NULL, " ", &cursor);
        if (!copy_slug(scope.topic, topic, "*") || !keyword || strtok_r(NULL, " ", &cursor)) {
            return ESP_ERR_INVALID_ARG;
        }
        return usb_storage_submit_client(STORAGE_CLIENT_FIND, &client, &scope,
                                         strcmp(keyword, "*") == 0 ? NULL : keyword);
    }

    const char *record = strtok_r(NULL, " ", &cursor);
    if (!store_valid_id(record) || strtok_r(NULL, " ", &cursor)) {
        return ESP_ERR_INVALID_ARG;
    }
    storage_command_t operation = strcmp(command, "client-meta") == 0
        ? STORAGE_CLIENT_META : cached ? STORAGE_CLIENT_CACHE : STORAGE_CLIENT_READ;
    return usb_storage_submit_client(operation, &client, &scope, record);
}

static void submit_line(char *line)
{
    esp_err_t result;
    if (strcmp(line, "nim-status") == 0) {
        nim_bench_status();
        return;
    } else if (strcmp(line, "metrics") == 0) {
        printf("METRICS uptime_ms=%lld internal_free=%zu internal_min=%zu psram_free=%zu psram_min=%zu storage_stack_free=%u\n",
               (long long)(esp_timer_get_time() / 1000),
               heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
               heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
               heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
               heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), usb_storage_stack_free());
        return;
    } else if (strcmp(line, "nim-mock") == 0) {
        result = start_nim_probe(NULL, NIM_PROBE);
    } else if (strcmp(line, "nim-schedule-status") == 0) {
        nim_bench_schedule_status();
        return;
    } else if (strcmp(line, "nim-schedule-clear") == 0) {
        result = nim_bench_schedule_clear();
        if (result == ESP_OK) {
            puts("NIM schedule cleared");
        }
    } else if (strncmp(line, "nim-schedule ", 13) == 0) {
        result = start_nim_probe(line + 13, NIM_SCHEDULE);
    } else if (strncmp(line, "nim-uplink ", 11) == 0) {
        result = start_nim_probe(line + 11, NIM_UPLINK);
    } else if (strcmp(line, "nim-stop-retries") == 0) {
        puts(nim_bench_stop_retries() ? "NIM retries stopping" : "NIM no automatic retries");
        return;
    } else if (strcmp(line, "vault-policy") == 0) {
        result = usb_storage_submit(STORAGE_VAULT_POLICY, NULL, VAULT_POLICY_STATUS);
    } else if (strcmp(line, "vault-policy require-sealed") == 0) {
        result = usb_storage_submit(STORAGE_VAULT_POLICY, NULL, VAULT_POLICY_REQUIRE_SEALED);
    } else if (strcmp(line, "vault-policy allow-plaintext") == 0) {
        result = usb_storage_submit(STORAGE_VAULT_POLICY, NULL, VAULT_POLICY_ALLOW_PLAINTEXT);
    } else if (strcmp(line, "vault-unlock") == 0) {
        unsigned char key[VAULT_KEY_SIZE];
        if (read_frame(key, sizeof(key))) {
            int unlock = usb_storage_unlock(key);
            puts(unlock == 0 ? "VAULT unlocked" : unlock == EACCES ? "ERR 403 vault key rejected" :
                 "ERR 503 encrypted vault unavailable");
        }
        vault_wipe(key, sizeof(key));
        return;
    } else if (strncmp(line, "nim-live ", 9) == 0) {
        result = start_nim_probe(line + 9, NIM_PROBE);
    } else if (strcmp(line, "link-status") == 0) {
        puts(brain_link_running() ? LINK_ACTIVE : "LINK inactive");
        return;
    } else if (strcmp(line, "link-peers") == 0) {
        brain_link_peer_status();
        return;
    } else if (strcmp(line, "link-stop") == 0) {
        result = brain_link_stop();
        if (result == ESP_OK) {
            puts("LINK inactive");
        }
    } else if (strcmp(line, "link-resume") == 0) {
        report_link_result(brain_link_start_saved(link_frame), LINK_ACTIVE);
        return;
    } else if (strcmp(line, "link-forget") == 0) {
        report_link_result(brain_link_forget(), "LINK profile cleared");
        return;
    } else if (strncmp(line, "link-start ", 11) == 0 || strncmp(line, "link-check ", 11) == 0 ||
               strncmp(line, "link-store ", 11) == 0) {
        unsigned long size;
        result = ESP_ERR_INVALID_ARG;
        if (number(line + 11, LINK_FRAME_LIMIT, &size) && size) {
            if (read_frame(link_frame, size)) {
                link_frame[size] = 0;
                if (line[5] == 'c') {
                    result = brain_link_check(link_frame, size);
                    if (result == ESP_ERR_INVALID_ARG) {
                        puts("ERR 400 invalid HTTPS self-check request");
                    } else if (result != ESP_OK) {
                        printf("ERR 503 hotspot HTTPS self-check failed (%s)\n", esp_err_to_name(result));
                    }
                } else {
                    const bool save = strncmp(line, "link-store ", 11) == 0;
                    report_link_result(brain_link_start(link_frame, size, save),
                                       save ? "LINK profile saved" : LINK_ACTIVE);
                }
            }
            volatile char *clear = link_frame;
            for (size_t i = 0; i < size; ++i) {
                clear[i] = 0;
            }
            return;
        }
    } else if (strncmp(line, "keeper-status ", 14) == 0) {
        result = usb_storage_submit(STORAGE_KEEPER_STATUS, line + 14, 0);
    } else if (strncmp(line, "keeper-prepare ", 15) == 0) {
        result = usb_storage_submit(STORAGE_KEEPER_PREPARE, line + 15, 0);
    } else if (strncmp(line, "keeper-review ", 14) == 0) {
        result = usb_storage_submit(STORAGE_KEEPER_REVIEW, line + 14, 0);
    } else if (strncmp(line, "keeper-apply ", 13) == 0) {
        result = usb_storage_submit(STORAGE_KEEPER_APPLY, line + 13, 0);
    } else if (strncmp(line, "keeper-approve ", 15) == 0) {
        char *id = line + 15;
        char *digest = strchr(id, ' ');
        if (digest) {
            *digest++ = 0;
        }
        result = usb_storage_approve(id, digest);
    } else if (strncmp(line, "health ", 7) == 0) {
        result = submit_health(line + 7);
    } else if (strncmp(line, "cache-add ", 10) == 0) {
        result = upload_cache(line + 10);
    } else if (strcmp(line, "status") == 0) {
        result = usb_storage_submit(STORAGE_STATUS, NULL, 0);
    } else if (strncmp(line, "client-grant ", 13) == 0 || strncmp(line, "client-revoke ", 14) == 0 ||
               strncmp(line, "client-read ", 12) == 0 || strncmp(line, "client-meta ", 12) == 0 ||
               strncmp(line, "client-find ", 12) == 0) {
        result = submit_client(line);
    } else if (strcmp(line, "mount") == 0) {
        result = usb_storage_submit(STORAGE_MOUNT, NULL, 0);
    } else if (strncmp(line, "client-context ", 15) == 0 || strncmp(line, "client-hybrid ", 14) == 0 ||
               strncmp(line, "client-vector ", 14) == 0 ||
               strncmp(line, "client-checkpoint ", 18) == 0 || strncmp(line, "client-restore ", 15) == 0) {
        result = submit_context(line);
    } else if (strncmp(line, "inbox-add ", 10) == 0 || strncmp(line, "wiki-add ", 9) == 0 ||
               strncmp(line, "client-add ", 11) == 0) {
        result = upload_report(line);
    } else if (strncmp(line, "vault-find ", 11) == 0 || strncmp(line, "wiki-head ", 10) == 0) {
        result = submit_scoped(line);
    } else if (strncmp(line, "wiki-read ", 10) == 0) {
        result = usb_storage_submit(STORAGE_WIKI_READ, line + 10, 0);
    } else if (strncmp(line, "wiki-meta ", 10) == 0) {
        result = usb_storage_submit(STORAGE_WIKI_PROVENANCE, line + 10, 0);
    } else if (strncmp(line, "inbox-duplicate ", 16) == 0) {
        result = usb_storage_submit(STORAGE_DUPLICATE, line + 16, 0);
    } else if (strcmp(line, "vault-index") == 0) {
        result = usb_storage_submit(STORAGE_INDEX, NULL, 0);
    } else if (strcmp(line, "inbox-demo") == 0) {
        result = usb_storage_submit(STORAGE_INBOX_DEMO, NULL, 0);
    } else if (strncmp(line, "inbox-read ", 11) == 0) {
        result = usb_storage_submit(STORAGE_INBOX_READ, line + 11, 0);
    } else if (strncmp(line, "inbox-meta ", 11) == 0) {
        result = usb_storage_submit(STORAGE_INBOX_PROVENANCE, line + 11, 0);
    } else if (strncmp(line, "inbox-find ", 11) == 0) {
        const char *term = line + 11;
        unsigned long offset = 0;
        const char *separator = strchr(term, ' ');
        if (separator && separator != term &&
            strspn(term, "0123456789") == (size_t)(separator - term)) {
            offset = strtoul(term, NULL, 10);
            term = separator + 1;
        }
        result = offset <= UINT_MAX - STORE_SEARCH_SCAN
            ? usb_storage_submit(STORAGE_INBOX_FIND, term, offset) : ESP_ERR_INVALID_ARG;
    } else if (strcmp(line, "eject") == 0) {
        result = usb_storage_submit(STORAGE_EJECT, NULL, 0);
    } else if (strcmp(line, "save-demo") == 0) {
        result = usb_storage_submit(STORAGE_SAVE_DEMO, NULL, 0);
    } else if (strncmp(line, "save-demo ", 10) == 0) {
        result = usb_storage_submit(STORAGE_SAVE_DEMO, line + 10, 0);
    } else if (strncmp(line, "read ", 5) == 0) {
        result = usb_storage_submit(STORAGE_READ, line + 5, 0);
    } else if (strcmp(line, "export") == 0) {
        result = usb_storage_submit(STORAGE_EXPORT, NULL, 0);
    } else if (strncmp(line, "export ", 7) == 0 &&
               line[7] && strspn(line + 7, "0123456789") == strlen(line + 7)) {
        unsigned long offset = strtoul(line + 7, NULL, 10);
        result = offset <= UINT_MAX - STORE_EXPORT_PAGE ? usb_storage_submit(STORAGE_EXPORT, NULL, offset)
                                : ESP_ERR_INVALID_ARG;
    } else {
        puts("Commands: status, mount, eject, save-demo [id], read <id>, export [offset], "
             "inbox-demo, inbox-add, inbox-read, inbox-meta, inbox-find, inbox-duplicate, "
             "vault-find, vault-index, wiki-add, wiki-head, wiki-read, wiki-meta, "
             "client-grant, client-revoke, client-find, client-read, client-meta, "
             "client-add, client-context, client-hybrid, client-vector, client-checkpoint, client-restore, nim-status, nim-mock, nim-live, "
             "nim-schedule, nim-schedule-status, nim-schedule-clear, nim-uplink, nim-stop-retries, "
             "keeper-status, keeper-prepare, keeper-review, keeper-approve, keeper-apply, health, cache-add, vault-unlock, vault-policy, "
             "link-start, link-store, link-resume, link-forget, link-check, link-peers, link-stop, link-status, metrics");
        return;
    }

    report_submit_error(result);
}

void app_main(void)
{
    esp_reset_reason_t reset_reason = esp_reset_reason();
    ESP_LOGI("esp_brain", "USB storage bench firmware");
    ESP_LOGI("esp_brain", "Reset reason: %s (0x%x)",
             reset_reason == ESP_RST_POWERON ? "POWERON" :
             reset_reason == ESP_RST_EXT ? "EXTERNAL" :
             reset_reason == ESP_RST_SW ? "SOFTWARE" :
             reset_reason == ESP_RST_PANIC ? "PANIC" :
             reset_reason == ESP_RST_INT_WDT ? "INT_WDT" :
             reset_reason == ESP_RST_TASK_WDT ? "TASK_WDT" :
             reset_reason == ESP_RST_WDT ? "WDT" :
             reset_reason == ESP_RST_DEEPSLEEP ? "DEEPSLEEP" :
             reset_reason == ESP_RST_BROWNOUT ? "BROWNOUT" :
             reset_reason == ESP_RST_SDIO ? "SDIO" :
             "UNKNOWN", reset_reason);
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0));
    esp_err_t error = usb_storage_start();
    if (error != ESP_OK) {
        ESP_LOGE("esp_brain", "USB storage startup failed: %s", esp_err_to_name(error));
        return;
    }
    error = brain_link_start_saved(link_frame);
    if (error == ESP_OK) {
        puts(LINK_ACTIVE);
    } else if (error != ESP_ERR_NOT_FOUND && error != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW("esp_brain", "Saved hotspot startup failed: %s", esp_err_to_name(error));
    }

    auto_rearm_schedules();

    char line[400];
    size_t used = 0;
    bool overflow = false;
    for (;;) {
        unsigned char byte;
        if (uart_read_bytes(UART_NUM_0, &byte, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (input_desynchronized) {
            continue;
        }
        if (byte == '\r' && !overflow &&
            ((used >= 10 && memcmp(line, "inbox-add ", 10) == 0) ||
             (used >= 9 && memcmp(line, "wiki-add ", 9) == 0) ||
             (used >= 11 && memcmp(line, "client-add ", 11) == 0) ||
             (used >= 10 && memcmp(line, "cache-add ", 10) == 0) ||
             (used >= 9 && memcmp(line, "nim-live ", 9) == 0) ||
             (used >= 13 && memcmp(line, "nim-schedule ", 13) == 0) ||
             (used >= 11 && memcmp(line, "nim-uplink ", 11) == 0) ||
             (used == 12 && memcmp(line, "vault-unlock", 12) == 0) ||
             (used >= 11 && (memcmp(line, "link-start ", 11) == 0 ||
                             memcmp(line, "link-store ", 11) == 0 ||
                             memcmp(line, "link-check ", 11) == 0)))) {
            // Consume the LF before switching from the command header to its raw body.
            continue;
        }
        if (byte == '\n' || byte == '\r') {
            if (overflow) {
                puts("ERR 413 command too long");
            } else if (used) {
                line[used] = 0;
                submit_line(line);
            }
            // Credentials are never printed or copied into queued UART requests.
            volatile char *clear = line;
            for (size_t i = 0; i < used; ++i) {
                clear[i] = 0;
            }
            used = 0;
            overflow = false;
        } else if (used == sizeof(line) - 1 || byte < 32 || byte == 127) {
            overflow = true;
        } else if (!overflow) {
            line[used++] = (char)byte;
        }
    }
}
