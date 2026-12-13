#include "usb_storage.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "brain_cache.h"
#include "brain_health.h"
#include "brain_keeper.h"
#include "contribution.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "guard_nvs.h"
#include "led_strip.h"
#include "sdkconfig.h"
#include "storage_access.h"
#include "storage_provider.h"
#include "usb/msc_host_vfs.h"
#include "usb/usb_host.h"
#include "vault.h"

#define MOUNT_PATH "/usb"
#define COMMAND_QUEUE_SIZE 8
#define USB_QUEUE_SIZE 8
#define STORAGE_STACK_BYTES (16 * 1024)
#define COMMAND_EXPIRY_US (10 * 1000 * 1000LL)
#define KEEPER_INTERVAL_US (15 * 1000 * 1000LL)
// Bound a single keeper maintenance slice so it cannot monopolize the storage
// worker and delay foreground UART requests past their 10s deadline (observed
// 57-62s slices caused ERR 408 request expirations and host-perceived UART
// timeouts starting mid-soak). A slice stops after this budget and resumes
// mid-scan on the next keeper tick via the recovery-style cursor.
#define KEEPER_SLICE_BUDGET_US (1 * 1000 * 1000LL)

static const char *TAG = "usb_storage";

typedef enum {
    DISCONNECTED, ENUMERATING, MOUNTING, READY, DRAINING, UNMOUNTED, LOCKED, ERROR,
} storage_state_t;

typedef struct {
    storage_command_t command;
    unsigned generation;
    unsigned offset;
    int64_t expires;
    uint32_t auth_us;
    char id[STORE_ID_LENGTH + 1];
    storage_scope_t scope;
    guard_client_t client;
    char digest[STORE_HASH_LENGTH + 1];
    storage_access_t *access;
    storage_provider_t *provider;
    const unsigned char *unlock_key;
    int *unlock_result;
    SemaphoreHandle_t completion;
} request_t;

static const char *const state_names[] = {
    [DISCONNECTED] = "DISCONNECTED", [ENUMERATING] = "ENUMERATING",
    [MOUNTING] = "MOUNTING", [READY] = "READY", [DRAINING] = "DRAINING",
    [UNMOUNTED] = "UNMOUNTED", [LOCKED] = "LOCKED", [ERROR] = "ERROR",
};

typedef struct {
    uint8_t red, green, blue;
} rgb_color_t;

static const rgb_color_t state_colors[] = {
    [DISCONNECTED] = {0, 0, 24},
    [ENUMERATING] = {0, 16, 16},
    [MOUNTING] = {24, 12, 0},
    [READY] = {0, 24, 0},
    [DRAINING] = {16, 0, 16},
    [UNMOUNTED] = {0, 0, 24}, [LOCKED] = {24, 0, 24},
    [ERROR] = {24, 0, 0},
};

static led_strip_handle_t status_led;
static QueueHandle_t usb_events, requests;
static TaskHandle_t storage_task;
static atomic_uint generation, detach_epoch;
static atomic_bool event_overflow;
static msc_host_device_handle_t device;
static msc_host_vfs_handle_t volume;
static storage_state_t state;
static unsigned mounted_epoch;
static unsigned char vault_key[VAULT_KEY_SIZE];
static bool encrypted_volume;
static bool require_sealed;
static record_store_t store, inbox, wiki, checkpoints;
static record_store_t keeper_jobs;
static record_store_t cache;
static char context_output[CONTEXT_MAX_BUDGET + 1];
static vault_index_t source_index;
static store_search_rebuild_t search_rebuild;
static int search_rebuild_error;
static int64_t search_rebuild_at;

// Incremental recovery state for each collection (parallel to search rebuild).
static store_recovery_t store_recovery;
static store_recovery_t inbox_recovery;
static store_recovery_t wiki_recovery;
static store_recovery_t checkpoints_recovery;
static store_recovery_t keeper_jobs_recovery;
static store_recovery_t cache_recovery;
static int64_t recovery_at;

static guard_db_t clients;
static bool clients_ready;
static storage_upload_t upload;
static atomic_bool upload_busy;
static unsigned upload_generation;
static bool keeper_ready;
static bool cache_ready;
static int64_t keeper_at;
static int64_t keeper_slice_start;
static unsigned keeper_cursor;

static void show_color(rgb_color_t color)
{
    if (!status_led) {
        return;
    }
    esp_err_t error = led_strip_set_pixel(status_led, 0, color.red, color.green, color.blue);
    if (error == ESP_OK) {
        error = led_strip_refresh(status_led);
    }
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Status LED update failed: %s", esp_err_to_name(error));
    }
}

static void start_status_led(void)
{
    if (CONFIG_ESP_BRAIN_STATUS_LED_GPIO < 0) {
        return;
    }
    const led_strip_config_t strip = {
        .strip_gpio_num = CONFIG_ESP_BRAIN_STATUS_LED_GPIO,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    const led_strip_rmt_config_t rmt = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
    };
    esp_err_t error = led_strip_new_rmt_device(&strip, &rmt, &status_led);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Status LED initialization failed: %s", esp_err_to_name(error));
        return;
    }
    ESP_LOGI(TAG, "RGB status LED initialized on GPIO%d", CONFIG_ESP_BRAIN_STATUS_LED_GPIO);
    show_color((rgb_color_t){12, 12, 12});
}

static void transition(storage_state_t next)
{
    state = next;
    show_color(state_colors[next]);
    ESP_LOGI(TAG, "%s", state_names[next]);
}

static void usb_event(const msc_host_event_t *event, void *arg)
{
    (void)arg;
    if (event->event == MSC_DEVICE_DISCONNECTED) {
        atomic_fetch_add(&detach_epoch, 1);
    }
    if (xQueueSend(usb_events, event, 0) != pdTRUE) {
        atomic_store(&event_overflow, true);
    }
}

static void host_events(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t flags;
        esp_err_t error = usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "USB host event processing: %s", esp_err_to_name(error));
            atomic_store(&event_overflow, true);
            vTaskDelete(NULL);
        }
    }
}

static bool unmount_volume(void)
{
    atomic_fetch_add(&generation, 1);
    source_index.valid = 0;
    store_search_rebuild_close(&search_rebuild);
    keeper_ready = false;
    cache_ready = false;
    encrypted_volume = false;
    vault_wipe(vault_key, sizeof(vault_key));
    vault_wipe(context_output, sizeof(context_output));
    record_store_t *collections[] = {&store, &inbox, &wiki, &checkpoints, &keeper_jobs, &cache};
    for (size_t i = 0; i < sizeof(collections) / sizeof(collections[0]); ++i) {
        vault_wipe(collections[i]->scratch, sizeof(collections[i]->scratch));
        vault_wipe(collections[i]->provenance, sizeof(collections[i]->provenance));
    }
    if (volume) {
        esp_err_t error = msc_host_vfs_unregister(volume);
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "Unmount failed: %s", esp_err_to_name(error));
            return false;
        }
        volume = NULL;
    }
    return true;
}

static bool release_device(void)
{
    if (!unmount_volume()) {
        return false;
    }
    if (device) {
        esp_err_t error = msc_host_uninstall_device(device);
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "MSC release failed: %s", esp_err_to_name(error));
            return false;
        }
        device = NULL;
    }
    return true;
}

static int media_guard(void *context)
{
    (void)context;
    // Only check actual media detachment (epoch mismatch), not transient USB
    // event queue overflow. event_overflow is handled separately: the storage
    // worker releases the device and transitions to ERROR on persistent
    // overflow, so individual requests don't need to block on it. A transient
    // overflow should not prevent a write that can still complete.
    return atomic_load(&detach_epoch) != mounted_epoch ? ENODEV : 0;
}

static int reset_inbox_backfill(void)
{
    if (encrypted_volume) {
        return 0;
    }
    search_rebuild_error = store_search_rebuild_restart(&inbox, &search_rebuild);
    search_rebuild_at = esp_timer_get_time() + 2000000;
    return search_rebuild_error;
}

static int recover_collection(record_store_t *collection, const char *label)
{
    unsigned recovered, retained;
    int result = store_recover(collection, media_guard, NULL, &recovered, &retained);
    ESP_LOGI(TAG, "%s recovery promoted=%u retained=%u", label, recovered, retained);
    if (collection == &inbox && recovered) {
        int reset = reset_inbox_backfill();
        if (reset) {
            return reset;
        }
    }
    if (result == EAGAIN) {
        ESP_LOGW(TAG, "Recovery scan limit reached; pending records remain on disk");
        return 0;
    }
    return result;
}

static int unlock_volume(const unsigned char *key)
{
    FILE *marker = fopen(MOUNT_PATH "/" VAULT_MARKER, "rb");
    if (!marker) {
        if (errno != ENOENT) {
            return errno;
        }
        return key || require_sealed ? EACCES : 0;
    }
    unsigned char sealed[sizeof(VAULT_MARKER_TEXT) - 1 + VAULT_FILE_OVERHEAD + 1];
    unsigned char plain[sizeof(VAULT_MARKER_TEXT) - 1];
    const size_t size = fread(sealed, 1, sizeof(sealed), marker);
    int result = ferror(marker) ? EIO : 0;
    if (fclose(marker) != 0 && !result) {
        result = EIO;
    }
    if (result) {
        return result;
    }
    if (!key || size != sizeof(sealed) - 1 ||
        vault_decrypt(key, VAULT_MARKER_LABEL, sealed, size, plain) ||
        memcmp(plain, VAULT_MARKER_TEXT, sizeof(plain)) != 0) {
        vault_wipe(plain, sizeof(plain));
        return EACCES;
    }
    vault_wipe(plain, sizeof(plain));
    memcpy(vault_key, key, sizeof(vault_key));
    encrypted_volume = true;
    return 0;
}

static int open_and_recover(record_store_t *collection, int (*open)(record_store_t *, const char *),
                            const char *name, store_recovery_t *recovery)
{
    int result = open(collection, MOUNT_PATH);
    if (!result) {
        collection->vault_key = encrypted_volume ? vault_key : NULL;
        collection->rename_noreplace = 1;
        // Initialize incremental recovery state (clears any stale checkpoint).
        store_recovery_restart(collection, recovery);
    }
    return result;
}

static void mount_volume(const unsigned char *key)
{
    transition(MOUNTING);
    const esp_vfs_fat_mount_config_t config = {
        .format_if_mount_failed = false,
        .max_files = 128,
    };
    esp_err_t error = msc_host_vfs_register(device, MOUNT_PATH, &config, &volume);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "Existing FAT mount failed: %s", esp_err_to_name(error));
        unmount_volume();
        transition(ERROR);
        return;
    }

    int result = media_guard(NULL);
    if (!result) {
        result = unlock_volume(key);
    }
    if (!result) {
        result = open_and_recover(&store, store_open, "records", &store_recovery);
    }
    if (!result) {
        result = open_and_recover(&inbox, store_open_inbox, "inbox", &inbox_recovery);
    }
    if (!result) {
        result = open_and_recover(&wiki, store_open_wiki, "wiki", &wiki_recovery);
    }
    if (!result) {
        result = open_and_recover(&checkpoints, store_open_checkpoints, "checkpoints", &checkpoints_recovery);
    }
    if (result) {
        ESP_LOGE(TAG, "Storage initialization failed: errno=%d", result);
        bool unmounted = unmount_volume();
        transition(result == EACCES && unmounted ? LOCKED : ERROR);
        return;
    }

    result = open_and_recover(&keeper_jobs, store_open_jobs, "jobs", &keeper_jobs_recovery);
    keeper_ready = !result;
    keeper_cursor = 0;
    keeper_at = esp_timer_get_time() + KEEPER_INTERVAL_US;
    if (result) {
        ESP_LOGW(TAG, "BrainKeeper journal unavailable: errno=%d", result);
    }
    result = open_and_recover(&cache, store_open_cache, "cache", &cache_recovery);
    cache_ready = !result;

    atomic_fetch_add(&generation, 1);
    search_rebuild_error = 0;
    search_rebuild_at = esp_timer_get_time() + 2000000;
    recovery_at = esp_timer_get_time() + 20000;
    transition(READY);
}

static void mount_device(uint8_t address)
{
    if (device || volume || atomic_load(&event_overflow)) {
        return;
    }
    mounted_epoch = atomic_load(&detach_epoch);
    transition(ENUMERATING);
    esp_err_t error = msc_host_install_device(address, &device);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "MSC initialization failed: %s", esp_err_to_name(error));
        transition(ERROR);
        return;
    }
    mount_volume(NULL);
}

static int available_bytes(uint64_t *available, void *context)
{
    int error = media_guard(context);
    if (error) {
        return error;
    }
    return esp_vfs_fat_info(MOUNT_PATH, NULL, available) == ESP_OK ? 0 : EIO;
}

static void demo_id(char id[STORE_ID_LENGTH + 1])
{
    static const char hex[] = "0123456789abcdef";
    unsigned char random[STORE_ID_LENGTH / 2];
    // Record IDs use collision checks. Client credentials use host-generated entropy.
    esp_fill_random(random, sizeof(random));
    for (size_t i = 0; i < sizeof(random); ++i) {
        id[i * 2] = hex[random[i] >> 4];
        id[i * 2 + 1] = hex[random[i] & 15];
    }
    id[STORE_ID_LENGTH] = 0;
}

static int request_guard(void *context)
{
    const request_t *request = context;
    // media_guard is already checked at the top of run_request() before
    // dispatching to the command handler. Re-checking it here is redundant
    // and can spuriously fail if a transient USB event re-sets event_overflow
    // between the initial check and the guard call inside store_save_bundle.
    return esp_timer_get_time() > request->expires ? ETIMEDOUT : 0;
}
static int uart_sink(const void *data, size_t size, void *context)
{
    int error = request_guard(context);
    if (error) {
        return error;
    }
    if (fflush(stdout) != 0) {
        return EIO;
    }
    return uart_write_bytes(UART_NUM_0, data, size) == (int)size ? 0 : EIO;
}

static int client_sink(const void *data, size_t size, void *context)
{
    int error = request_guard(context);
    if (error) {
        return error;
    }
    printf("CLIENT_BODY %zu\n", size);
    return uart_sink(data, size, context);
}

static int uart_match(const store_record_t *record, void *context)
{
    int error = request_guard(context);
    if (error) {
        return error;
    }
    return printf("MATCH %s %s %zu\n", record->id, record->sha256, record->size) < 0 ? EIO : 0;
}

static int select_scope(const store_record_t *record, const unsigned char *metadata,
                        size_t size, void *context)
{
    (void)record;
    const request_t *request = context;
    char project[CONTRIBUTION_ID_LIMIT + 1], topic[CONTRIBUTION_ID_LIMIT + 1];
    int error = vault_record_scope(metadata, size, project, topic);
    if (error) {
        return -error;
    }
    return (!request->scope.project[0] || strcmp(project, request->scope.project) == 0) &&
           (!request->scope.topic[0] || strcmp(topic, request->scope.topic) == 0);
}

static int save_report(const contribution_t *report, request_t *request)
{
    // A failed receipt can still leave a committed bundle.
    source_index.valid = 0;
    store_record_t record;
    int replayed = 0;
    int64_t started = esp_timer_get_time();
    store_io_stats_reset();
    int result = contribution_save(&inbox, report, available_bytes, request_guard,
                                   request, &record, &replayed);
    int64_t ready = esp_timer_get_time();
    store_io_stats_t io;
    store_io_stats_read(&io);
    ESP_LOGI(TAG, "INTAKE_IO lookup_us=%llu validation_us=%llu space_us=%llu read_us=%llu write_us=%llu sync_us=%llu index_us=%llu index_sync_us=%llu crypto_us=%llu provenance_us=%llu reads=%u writes=%u syncs=%u index_syncs=%u",
             (unsigned long long)io.lookup_us, (unsigned long long)io.validation_us,
             (unsigned long long)io.space_us, (unsigned long long)io.read_us,
             (unsigned long long)io.write_us, (unsigned long long)io.sync_us,
             (unsigned long long)io.index_us, (unsigned long long)io.index_sync_us,
             (unsigned long long)io.crypto_us, (unsigned long long)io.provenance_us,
             io.file_opens, io.write_opens, io.sync_calls, io.index_sync_calls);
    ESP_LOGI(TAG, "INTAKE_JOURNAL create_us=%llu promote_us=%llu verify_us=%llu index_flush_us=%llu available_bytes=%llu",
             (unsigned long long)io.create_us, (unsigned long long)io.promote_us,
             (unsigned long long)io.verify_us, (unsigned long long)io.index_flush_us,
             (unsigned long long)io.available_bytes);
    ESP_LOGI(TAG, "INTAKE result=%d replay=%d parse_us=%lu frame_us=%lu auth_us=%lu queue_us=%lld reset_us=%lld service_us=%lld queue=%u heap=%u heap_min=%u heap_largest=%u psram=%u psram_min=%u psram_largest=%u",
             result, replayed, (unsigned long)upload.parse_us, (unsigned long)upload.frame_us,
             (unsigned long)request->auth_us,
             (long long)(started - request->expires + COMMAND_EXPIRY_US - request->auth_us),
             (long long)(ready - started), (long long)(esp_timer_get_time() - started),
             (unsigned)uxQueueMessagesWaiting(requests),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    // Handle replay case: contribution_save may return EEXIST from index add
    // but the record was already committed (replayed=1). This is a successful
    // replay, not an error.
    if (!result || (replayed && result == EEXIST)) {
        // contribution_save succeeded: data is durably committed to flash.
        // Print INBOX_SAVED/INBOX_REPLAY regardless of media_guard state —
        // the write is complete even if the media becomes inaccessible
        // immediately after (e.g. USB disconnect). media_guard failure after
        // a successful write means future operations are blocked, not that
        // this write failed. Never acknowledge an unverified write as
        // successful: result != 0 and not a replay falls through to error reporting below.
        printf("%s %s %s %zu\n", replayed ? "INBOX_REPLAY" : "INBOX_SAVED",
               record.id, record.sha256, record.size);
        if (media_guard(NULL)) {
            ESP_LOGW(TAG, "Media inaccessible after successful write");
        }
        // For replay with EEXIST, return 0 to indicate success to caller
        if (replayed && result == EEXIST) {
            result = 0;
        }
    } else if (media_guard(NULL)) {
        puts("ERR 503 storage disconnected");
    } else {
        int code = 500;
        switch (result) {
        case ENOSPC: code = 507; break;
        case ENOENT: code = 404; break;
        case EEXIST: code = 409; break;
        case EACCES: code = 403; break;
        case EINVAL: code = 400; break;
        case ETIMEDOUT: code = 408; break;
        case EAGAIN: code = 503; break;
        }
        printf("ERR %d storage operation failed (errno=%d)\n", code, result);
    }
    return result;
}

static int save_wiki_revision(void)
{
    if (strncmp(upload.scope.page, KEEPER_PAGE_PREFIX, sizeof(KEEPER_PAGE_PREFIX) - 1) == 0) {
        return EACCES;
    }
    const vault_revision_t revision = {
        .page = {upload.scope.project, upload.scope.topic, upload.scope.page},
        .parent = upload.parent[0] ? upload.parent : NULL,
        .source_id = upload.source, .body = upload.body, .size = upload.size,
    };
    store_record_t record;
    int replayed;
    int result = vault_wiki_save(&wiki, &inbox, &revision, available_bytes, media_guard,
                                 NULL, &record, &replayed);
    if (!result && !media_guard(NULL)) {
        printf("%s %s %s %zu\n", replayed ? "WIKI_REPLAY" : "WIKI_SAVED",
               record.id, record.sha256, record.size);
    }
    return result;
}

static int maintain_report(const store_record_t *record, void *context)
{
    keeper_t *keeper = context;
    keeper_status_t status;
    int result = keeper_prepare(keeper, record->id, &status);
    if (!result && status.phase == KEEPER_APPROVED) {
        result = keeper_apply(keeper, record->id, &status);
    }
    if (result && result != ENODEV) {
        ESP_LOGW(TAG, "BrainKeeper deferred a report: errno=%d", result);
        return 0;
    }
    return result;
}

static keeper_t keeper_on_volume(void)
{
    return (keeper_t){&inbox, &wiki, &keeper_jobs, available_bytes, media_guard, NULL};
}

// Guard for keeper maintenance scans: aborts the slice once the time budget is
// exhausted so a single slice cannot block foreground UART requests past their
// 10s deadline. store_list_ids closes the directory on guard error (see the
// closedir fix in record_store.c), so a timed-out slice leaks no file handle.
static int keeper_time_guard(void *context)
{
    (void)context;
    if (media_guard(NULL)) {
        return ENODEV;
    }
    if (esp_timer_get_time() - keeper_slice_start >= KEEPER_SLICE_BUDGET_US) {
        return ETIMEDOUT;
    }
    return 0;
}

static void maintain_queue(void)
{
    keeper_t keeper = keeper_on_volume();
    unsigned next;
    int more;
    int result;
    keeper_slice_start = esp_timer_get_time();
    result = store_list_ids(&inbox, keeper_cursor, 4, maintain_report, keeper_time_guard,
                            &keeper, &next, &more);
    if (result == 0) {
        keeper_cursor = more ? next : 0;
    } else if (result == ETIMEDOUT) {
        // Slice budget exhausted before the scan finished: resume mid-scan on
        // the next keeper tick instead of restarting, so large inboxes are
        // maintained incrementally without ever monopolizing the worker.
        keeper_cursor = next;
    } else {
        ESP_LOGE(TAG, "Keeper maintenance scan failed: errno=%d", result);
        keeper_cursor = 0;
    }
}

static int run_keeper(request_t *request)
{
    if (!keeper_ready) {
        return EAGAIN;
    }
    keeper_t keeper = keeper_on_volume();
    keeper_status_t status;
    int error;
    switch (request->command) {
    case STORAGE_KEEPER_REVIEW:
        error = keeper_review(&keeper, request->id, client_sink, request);
        if (!error) {
            printf("\nKEEPER_REVIEW %s\n", request->id);
        }
        return error;
    case STORAGE_KEEPER_PREPARE:
        error = keeper_prepare(&keeper, request->id, &status);
        break;
    case STORAGE_KEEPER_APPROVE:
        error = keeper_approve(&keeper, request->id, request->digest, &status);
        break;
    case STORAGE_KEEPER_APPLY:
        error = keeper_apply(&keeper, request->id, &status);
        break;
    default:
        error = keeper_status(&keeper, request->id, &status);
        break;
    }
    if (!error && !media_guard(NULL)) {
        printf("KEEPER %s %s %s %s\n", request->id, keeper_phase_name(status.phase),
               status.draft_hash[0] ? status.draft_hash : "-", status.revision[0] ? status.revision : "-");
    }
    return error;
}

static int run_health(request_t *request)
{
    keeper_t keeper = keeper_on_volume();
    keeper.guard = request_guard;
    keeper.context = request;
    if (!keeper_ready) {
        keeper.jobs = NULL;
    }
    brain_health_t report;
    int result = brain_health_scan(&keeper, request->scope.wiki, request->offset,
                                   request->scope.from_date[0] ? request->scope.from_date : NULL,
                                   request->scope.budget, &report);
    uint64_t capacity, available;
    if (!result && esp_vfs_fat_info(MOUNT_PATH, &capacity, &available) != ESP_OK) {
        result = EIO;
    }
    if (!result && !media_guard(NULL)) {
        printf("HEALTH checked=%u corrupt=%u broken=%u historical=%u stale=%u unknown=%u "
               "queued=%u review=%u approved=%u archived=%u duplicate=%u job_errors=%u "
               "free=%llu capacity=%llu next=%u more=%d\n", report.checked, report.corrupt,
               report.broken, report.historical, report.stale, report.unknown_time, report.queued,
               report.review, report.approved, report.archived, report.duplicate, report.job_errors,
               (unsigned long long)available, (unsigned long long)capacity, report.next, report.more);
    }
    return result;
}

static int save_cache(void)
{
    if (!cache_ready) {
        return EAGAIN;
    }
    const cache_answer_t answer = {
        .project = upload.scope.project, .revision = upload.source, .provider = upload.scope.page,
        .model = upload.model, .generated = upload.evidence[0] ? upload.evidence : NULL,
        .body = upload.body, .size = upload.size,
    };
    store_record_t record;
    int replayed;
    int result = brain_cache_save(&cache, &wiki, &inbox, &answer, available_bytes,
                                  media_guard, NULL, &record, &replayed);
    if (!result && !media_guard(NULL)) {
        printf("CACHE_%s %s %s %zu\n", replayed ? "REPLAY" : "SAVED", record.id,
               record.sha256, record.size);
    }
    return result;
}

static void update_client(const request_t *request)
{
    if (!clients_ready) {
        puts("ERR 503 client registry unavailable");
        return;
    }
    guard_db_t updated = clients;
    bool grant = request->command == STORAGE_CLIENT_GRANT;
    int result = grant ? guard_grant(&updated, &request->client)
                       : guard_revoke(&updated, request->client.client);
    if (result) {
        int code = result == ENOENT ? 404 : result == EEXIST ? 409 : result == ENOSPC ? 507 : 400;
        printf("ERR %d client registry update rejected\n", code);
        return;
    }
    if (guard_nvs_save(&updated) != ESP_OK) {
        clients_ready = false;
        puts("ERR 503 client registry commit failed");
        return;
    }
    clients = updated;
    printf("%s %s\n", grant ? "CLIENT_GRANTED" : "CLIENT_REVOKED", request->client.client);
}

static bool authorized_client(const request_t *request)
{
    if (!clients_ready) {
        puts("ERR 503 client registry unavailable");
        return false;
    }
    guard_permission_t action = GUARD_READ;
    if (request->command == STORAGE_CLIENT_ADD) {
        action = GUARD_CONTRIBUTE;
    } else if (request->command == STORAGE_CLIENT_CHECKPOINT) {
        action = GUARD_READ | GUARD_CONTRIBUTE;
    }
    int result = guard_authorize(&clients, request->client.client, request->client.digest,
                                 request->scope.project, action);
    if (result == EBADF) {
        puts("ERR 401 invalid client credential");
    } else if (result) {
        puts("ERR 403 project scope or permission denied");
    }
    return result == 0;
}

static int compile_client_context(request_t *request)
{
    const context_query_t query = {
        .project = request->scope.project,
        .topic = request->scope.topic[0] ? request->scope.topic : NULL,
        .keyword = !request->scope.exact_source && request->id[0] ? request->id : NULL,
        .source_id = request->scope.exact_source ? request->id : NULL,
        .budget = request->scope.budget,
        .json = request->scope.json,
        .history = request->scope.history,
        .rank_mode = request->scope.vector ? CONTEXT_RANK_HYBRID_VECTOR :
                     request->scope.hybrid ? CONTEXT_RANK_HYBRID_TRIGRAM :
                     CONTEXT_RANK_KEYWORD,
        .vector_fallback = request->scope.hybrid,
        .from_date = request->scope.from_date[0] ? request->scope.from_date : NULL,
        .to_date = request->scope.to_date[0] ? request->scope.to_date : NULL,
    };
    size_t size;
    int result = context_compile(&inbox, &wiki, &query, request_guard, request,
                                 context_output, sizeof(context_output), &size);
    if (result) {
        return result;
    }
    if (request->command == STORAGE_CLIENT_CONTEXT) {
        result = client_sink(context_output, size, request);
        if (!result && !media_guard(NULL)) {
            puts("\nCONTEXT");
        }
        return result;
    }
    result = request_guard(request);
    if (result) {
        return result;
    }
    store_record_t record;
    int replayed;
    result = context_checkpoint_save(&checkpoints, &query, context_output, size,
                                     available_bytes, request_guard, request, &record, &replayed);
    if (!result && !media_guard(NULL)) {
        printf("%s %s %s %zu\n", replayed ? "CHECKPOINT_REPLAY" : "CHECKPOINT_SAVED",
               record.id, record.sha256, record.size);
    }
    return result;
}

static int restore_client_context(request_t *request)
{
    const char *id = request->id;
    store_record_t head;
    if (!id[0]) {
        int error = context_checkpoint_latest(&checkpoints, request->scope.project,
                                              request->scope.topic, request_guard, request, &head);
        if (error) {
            return error;
        }
        id = head.id;
    }
    int result = store_read_visible(&checkpoints, id, 0, select_scope, client_sink, request);
    if (!result && !media_guard(NULL)) {
        printf("\nCHECKPOINT_READ %s\n", id);
    }
    return result;
}

static bool is_client_request(storage_command_t command)
{
    return command == STORAGE_CLIENT_READ || command == STORAGE_CLIENT_META ||
           command == STORAGE_CLIENT_FIND || command == STORAGE_CLIENT_CONTEXT ||
           command == STORAGE_CLIENT_CHECKPOINT || command == STORAGE_CLIENT_RESTORE ||
           command == STORAGE_CLIENT_ADD || command == STORAGE_CLIENT_CACHE;
}

typedef struct {
    request_t *request;
    storage_access_t *access;
    unsigned matches;
} access_io_t;

static int access_guard(void *context)
{
    return request_guard(((access_io_t *)context)->request);
}

static int access_sink(const void *data, size_t size, void *context)
{
    access_io_t *io = context;
    storage_access_t *access = io->access;
    int error = access_guard(context);
    if (error) {
        return error;
    }
    if (size >= access->capacity - access->length) {
        return ENOBUFS;
    }
    memcpy(access->output + access->length, data, size);
    access->length += size;
    access->output[access->length] = 0;
    return 0;
}

static int access_scope(const store_record_t *record, const unsigned char *metadata,
                         size_t size, void *context)
{
    return select_scope(record, metadata, size, ((access_io_t *)context)->request);
}

static int access_match(const store_record_t *record, void *context)
{
    access_io_t *io = context;
    char item[160];
    int size = snprintf(item, sizeof(item), "%s{\"id\":\"%s\",\"sha256\":\"%s\",\"size\":%zu}",
                        io->matches++ ? "," : "", record->id, record->sha256, record->size);
    return access_sink(item, (size_t)size, context);
}

static int access_receipt(access_io_t *io, const store_record_t *record, int replayed)
{
    char receipt[192];
    int size = snprintf(receipt, sizeof(receipt),
        "{\"id\":\"%s\",\"sha256\":\"%s\",\"size\":%zu,\"replayed\":%s}",
        record->id, record->sha256, record->size, replayed ? "true" : "false");
    return access_sink(receipt, (size_t)size, io);
}

static int storage_exchange(request_t *request)
{
    storage_access_t *access = request->access;
    const storage_scope_t *scope = &access->scope;
    access_io_t io = {request, access, 0};
    access->length = 0;
    if (!clients_ready) {
        return EAGAIN;
    }
    guard_permission_t permission = GUARD_READ;
    if (access->operation == ACCESS_CONTRIBUTE) {
        permission = GUARD_CONTRIBUTE;
    } else if (access->operation == ACCESS_CHECKPOINT) {
        permission = GUARD_READ | GUARD_CONTRIBUTE;
    }
    int result = guard_authorize(&clients, access->client.client, access->client.digest,
                                 scope->project, permission);
    if (result) {
        return result;
    }
    if (access->operation == ACCESS_STATUS) {
        int size = snprintf(access->output, access->capacity, "{\"storage\":\"%s\",\"api\":1}", state_names[state]);
        if (size < 0 || (size_t)size >= access->capacity) {
            return ENOBUFS;
        }
        access->length = (size_t)size;
        return 0;
    }
    if (state != READY || request->generation != atomic_load(&generation)) {
        return ENODEV;
    }
    result = request_guard(request);
    if (result) {
        return result;
    }

    store_record_t record;
    int replayed;
    record_store_t *collection = scope->wiki ? &wiki : &inbox;
    const char *selector = access->selector;
    const context_query_t query = {
        .project = scope->project, .topic = scope->topic[0] ? scope->topic : NULL,
        .keyword = scope->exact_source ? NULL : selector,
        .source_id = scope->exact_source ? selector : NULL,
        .budget = scope->budget, .json = scope->json, .history = scope->history,
        .rank_mode = scope->vector ? CONTEXT_RANK_HYBRID_VECTOR :
                     scope->hybrid ? CONTEXT_RANK_HYBRID_TRIGRAM :
                     CONTEXT_RANK_KEYWORD,
        .vector_fallback = scope->hybrid,
        .from_date = scope->from_date[0] ? scope->from_date : NULL,
        .to_date = scope->to_date[0] ? scope->to_date : NULL,
    };
    switch (access->operation) {
    case ACCESS_STATUS:
        return 0;
    case ACCESS_CONTEXT:
        return context_compile(&inbox, &wiki, &query, access_guard, &io,
                               access->output, access->capacity, &access->length);
    case ACCESS_CHECKPOINT: {
        size_t size;
        if (!query.topic) {
            return EINVAL;
        }
        result = context_compile(&inbox, &wiki, &query, access_guard, &io,
                                 context_output, sizeof(context_output), &size);
        if (!result) {
            result = context_checkpoint_save(&checkpoints, &query, context_output, size,
                                              available_bytes, request_guard, request, &record, &replayed);
        }
        return result ? result : access_receipt(&io, &record, replayed);
    }
    case ACCESS_RESTORE:
        if (!query.topic) {
            return EINVAL;
        }
        if (!selector) {
            result = context_checkpoint_latest(&checkpoints, query.project, query.topic,
                                                request_guard, request, &record);
            if (result) {
                return result;
            }
            selector = record.id;
        }
        return store_read_visible(&checkpoints, selector, 0, access_scope, access_sink, &io);
    case ACCESS_CONTRIBUTE: {
        contribution_t report = access->report;
        report.project_id = scope->project;
        report.contributor = access->client.client;
        report.topic = query.topic;
        source_index.valid = 0;
        result = search_rebuild.complete ? 0 : reset_inbox_backfill();
        if (!result) {
            result = contribution_save(&inbox, &report, available_bytes, request_guard,
                                       request, &record, &replayed);
        }
        return result ? result : access_receipt(&io, &record, replayed);
    }
    case ACCESS_READ:
    case ACCESS_META:
        return store_read_visible(collection, selector, access->operation == ACCESS_META,
                                  access_scope, access_sink, &io);
    case ACCESS_CACHE:
        return cache_ready ? brain_cache_read(&cache, &wiki, &inbox, selector, scope->project,
                                              access_sink, &io) : EAGAIN;
    case ACCESS_SEARCH: {
        static const char prefix[] = "{\"results\":[";
        static const char suffix[] = "],\"max_matches\":8,\"scan_limit\":32}";
        result = access_sink(prefix, sizeof(prefix) - 1, &io);
        if (!result) {
            result = store_find_visible(collection, selector, access_scope, access_match,
                                        access_guard, &io);
        }
        return result ? result : access_sink(suffix, sizeof(suffix) - 1, &io);
    }
    }
    return EINVAL;
}

static void run_request(request_t *request)
{
    if (request->command == STORAGE_ACCESS) {
        request->access->result = storage_exchange(request);
        xSemaphoreGive(request->completion);
        return;
    }
    if (request->command == STORAGE_PROVIDER) {
        storage_provider_t *job = request->provider;
        keeper_t keeper = keeper_on_volume();
        keeper.guard = request_guard;
        keeper.context = request;
        int error = state == READY && keeper_ready &&
                    request->generation == atomic_load(&generation) ? request_guard(request) : ENODEV;
        if (!error && job->draft) {
            error = keeper_stage_semantic(&keeper, job->id, job->source_hash, job->binding,
                                          job->draft, job->draft_size);
        } else if (!error) {
            error = keeper_evidence(&keeper, job->id, job->source_hash, job->binding,
                                    job->evidence, job->capacity);
            job->generation = request->generation;
        }
        job->result = error;
        xSemaphoreGive(request->completion);
        return;
    }
    if (request->command == STORAGE_STATUS) {
        if (state == READY) {
            printf("SEARCH_INDEX status=%s scanned=%lu indexed=%lu rejected=%lu error=%d\n",
                   encrypted_volume ? "sealed" : search_rebuild_error ? "partial-error" :
                   search_rebuild.complete ? (search_rebuild.rejected ? "rebuilt-with-rejections" : "rebuilt") :
                   "backfilling", (unsigned long)search_rebuild.offset,
                   (unsigned long)search_rebuild.indexed, (unsigned long)search_rebuild.rejected,
                   search_rebuild_error);
        }
        printf("STATE %s\n", state_names[state]);
        return;
    }
    if (request->command == STORAGE_VAULT_POLICY) {
        if (request->offset != VAULT_POLICY_STATUS) {
            if (volume) {
                puts("ERR 409 eject storage before changing vault policy");
                return;
            }
            bool sealed = request->offset == VAULT_POLICY_REQUIRE_SEALED;
            if (guard_nvs_save_vault_policy(sealed) != ESP_OK) {
                puts("ERR 503 vault policy could not be saved");
                return;
            }
            require_sealed = sealed;
        }
        printf("VAULT policy=%s\n", require_sealed ? "require-sealed" : "allow-plaintext");
        return;
    }
    if (request->command == STORAGE_UNLOCK) {
        int error = state == LOCKED && device && !volume &&
                    request->generation == atomic_load(&generation) ? request_guard(request) : EINVAL;
        if (!error) {
            mount_volume(request->unlock_key);
            error = state == READY && encrypted_volume ? 0 : state == LOCKED ? EACCES : EIO;
        }
        *request->unlock_result = error;
        xSemaphoreGive(request->completion);
        return;
    }
    if (request->command == STORAGE_CLIENT_GRANT || request->command == STORAGE_CLIENT_REVOKE) {
        update_client(request);
        return;
    }
    if (is_client_request(request->command)) {
        int64_t started = esp_timer_get_time();
        if (!authorized_client(request)) {
            return;
        }
        request->auth_us = (uint32_t)(esp_timer_get_time() - started);
    }
    // Check storage availability. The device state and epoch are checked
    // here; transient event_overflow is handled by the storage worker which
    // releases the device on persistent overflow. media_guard() only checks
    // the detach epoch, so a transient USB event overflow won't block writes.
    if (request->generation != atomic_load(&generation) || media_guard(NULL) ||
        (state != READY && request->command != STORAGE_MOUNT)) {
        puts("ERR 503 storage unavailable");
        return;
    }
    if (esp_timer_get_time() > request->expires) {
        puts("ERR 408 request expired");
        return;
    }

    int result = 0;
    store_record_t record;
    switch (request->command) {
    case STORAGE_SAVE_DEMO: {
        static const char demo[] = "# ESP Brain M1\nSynthetic USB storage test.\n";
        int replayed;
        if (request->id[0] == 0) {
            demo_id(request->id);
        }
        printf("REQUEST %s\n", request->id);
        result = store_save(&store, request->id, demo, sizeof(demo) - 1,
                            available_bytes, media_guard, NULL, &record, &replayed);
        if (!result && !media_guard(NULL)) {
            printf("%s %s %s %zu\n", replayed ? "REPLAY" : "SAVED", record.id,
                   record.sha256, record.size);
        }
        break;
    }
    case STORAGE_READ:
        result = store_read(&store, request->id, &record, uart_sink, request);
        if (!result && !media_guard(NULL)) {
            printf("\nREAD %s %s %zu\n", record.id, record.sha256, record.size);
        }
        break;
    case STORAGE_EXPORT: {
        unsigned next;
        int more;
        result = store_export(&store, request->offset, uart_sink, request_guard, request, &next, &more);
        if (!result && !media_guard(NULL)) {
            printf("EXPORT next=%u more=%d\n", next, more);
        }
        break;
    }
    case STORAGE_MOUNT:
        if (!device) {
            puts("ERR 503 no attached USB drive");
        } else if (volume && state != READY) {
            puts("ERR 500 volume cleanup required");
        } else {
            if (!volume) {
                mount_volume(NULL);
            }
            if (state == READY) {
                puts("MOUNTED");
            } else {
                puts("ERR 503 mount failed");
            }
        }
        break;
    case STORAGE_INBOX_DEMO: {
        static const char source[] = "# Synthetic development report\nVerified storage readback on the bench.\n";
        const contribution_t report = {
            .project_id = "demo-project",
            .contributor = "uart-bench",
            .source_id = "storage-bench-report-1",
            .title = "Storage bench report",
            .source = source,
            .source_size = sizeof(source) - 1,
        };
        result = save_report(&report, request);
        break;
    }
    case STORAGE_INBOX_ADD:
    case STORAGE_CLIENT_ADD: {
        const contribution_t report = {
            .project_id = upload.scope.project, .topic = upload.scope.topic,
            .contributor = upload.contributor, .source_id = upload.source,
            .title = upload.title, .source = upload.body, .source_size = upload.size,
            .created_at = upload.created[0] ? upload.created : NULL,
            .evidence_date = upload.evidence[0] ? upload.evidence : NULL,
        };
        result = save_report(&report, request);
        break;
    }
    case STORAGE_WIKI_ADD:
        result = save_wiki_revision();
        break;
    case STORAGE_INBOX_READ:
    case STORAGE_INBOX_PROVENANCE:
    case STORAGE_WIKI_READ:
    case STORAGE_WIKI_PROVENANCE: {
        bool use_wiki = request->command == STORAGE_WIKI_READ ||
                        request->command == STORAGE_WIKI_PROVENANCE;
        record_store_t *collection = use_wiki ? &wiki : &inbox;
        if (request->command == STORAGE_INBOX_READ || request->command == STORAGE_WIKI_READ) {
            result = store_read(collection, request->id, &record, uart_sink, request);
        } else {
            result = store_read_provenance(collection, request->id, &record, uart_sink, request);
        }
        if (!result && !media_guard(NULL)) {
            printf("\n%s_READ %s\n", use_wiki ? "WIKI" : "INBOX", record.id);
        }
        break;
    }
    case STORAGE_INBOX_FIND:
    case STORAGE_VAULT_FIND: {
        unsigned next;
        int more;
        result = store_find_filtered(request->scope.wiki ? &wiki : &inbox,
                                     request->id[0] ? request->id : NULL, request->offset,
                                     request->command == STORAGE_VAULT_FIND ? select_scope : NULL,
                                     uart_match, request_guard, request, &next, &more);
        if (!result && !media_guard(NULL)) {
            printf("FIND next=%u more=%d\n", next, more);
        }
        break;
    }
    case STORAGE_WIKI_HEAD: {
        const vault_page_t page = {request->scope.project, request->scope.topic, request->scope.page};
        char head[STORE_ID_LENGTH + 1];
        int more;
        result = vault_wiki_head(&wiki, &page, request->id[0] ? request->id : NULL,
                                 request_guard, request, head, &more);
        if (!result && !media_guard(NULL)) {
            printf("HEAD %s more=%d\n", head[0] ? head : "-", more);
        }
        break;
    }
    case STORAGE_INDEX:
        result = vault_index_rebuild(&source_index, &inbox, request_guard, request);
        if (!result && !media_guard(NULL)) {
            printf("INDEX records=%u partial=%d\n", source_index.count, source_index.partial);
        }
        break;
    case STORAGE_DUPLICATE: {
        if (!source_index.valid) {
            result = vault_index_rebuild(&source_index, &inbox, request_guard, request);
        }
        char duplicate[STORE_ID_LENGTH + 1];
        if (!result) {
            result = vault_index_duplicate_lookup(&source_index, &inbox, request->id,
                                                  request_guard, request, duplicate);
        }
        if (!result && !media_guard(NULL)) {
            printf("DUPLICATE %s\n", duplicate[0] ? duplicate : "-");
        }
        break;
    }
    case STORAGE_CLIENT_READ:
    case STORAGE_CLIENT_META:
        result = store_read_visible(request->scope.wiki ? &wiki : &inbox, request->id,
                                    request->command == STORAGE_CLIENT_META, select_scope,
                                    client_sink, request);
        if (!result && !media_guard(NULL)) {
            printf("\nCLIENT_READ %s\n", request->id);
        }
        break;
    case STORAGE_CLIENT_FIND:
        result = store_find_visible(request->scope.wiki ? &wiki : &inbox,
                                    request->id[0] ? request->id : NULL, select_scope,
                                    uart_match, request_guard, request);
        if (!result && !media_guard(NULL)) {
            puts("CLIENT_FIND_END");
        }
        break;
    case STORAGE_CLIENT_CONTEXT:
    case STORAGE_CLIENT_CHECKPOINT:
        result = compile_client_context(request);
        break;
    case STORAGE_CLIENT_RESTORE:
        result = restore_client_context(request);
        break;
    case STORAGE_KEEPER_STATUS:
    case STORAGE_KEEPER_PREPARE:
    case STORAGE_KEEPER_REVIEW:
    case STORAGE_KEEPER_APPROVE:
    case STORAGE_KEEPER_APPLY:
        result = run_keeper(request);
        break;
    case STORAGE_HEALTH:
        result = run_health(request);
        break;
    case STORAGE_CACHE_ADD:
        result = save_cache();
        break;
    case STORAGE_CLIENT_CACHE:
        result = cache_ready ? brain_cache_read(&cache, &wiki, &inbox, request->id,
                                                  request->scope.project, client_sink, request) : EAGAIN;
        if (!result && !media_guard(NULL)) {
            printf("\nCLIENT_READ %s\n", request->id);
        }
        break;
    case STORAGE_EJECT:
        transition(DRAINING);
        if (unmount_volume()) {
            transition(UNMOUNTED);
            puts("EJECTED safe to remove");
        } else {
            transition(ERROR);
            result = EIO;
        }
        break;
    case STORAGE_CLIENT_GRANT:
    case STORAGE_CLIENT_REVOKE:
    case STORAGE_STATUS:
    case STORAGE_ACCESS:
    case STORAGE_PROVIDER:
    case STORAGE_UNLOCK:
    case STORAGE_VAULT_POLICY:
        break;
    }

    // save_report() (STORAGE_INBOX_ADD / STORAGE_CLIENT_ADD) prints its own
    // terminal receipt on both success and failure. Do not let the catch-all
    // below double-report (duplicate ERR codes) or contradict a successful
    // receipt with ERR 503 when the media becomes inaccessible after the write
    // already committed. Other commands rely on this handler for error output.
    bool self_reported = (request->command == STORAGE_INBOX_ADD ||
                          request->command == STORAGE_CLIENT_ADD);
    if (media_guard(NULL) && !self_reported) {
        puts("ERR 503 storage disconnected");
    } else if (result && !self_reported) {
        int code = 500;
        switch (result) {
        case ENOSPC: code = 507; break;
        case ENOENT: code = 404; break;
        case EEXIST: code = 409; break;
        case EACCES: code = 403; break;
        case EINVAL: code = 400; break;
        case ETIMEDOUT: code = 408; break;
        case EAGAIN: code = 503; break;
        }
        printf("ERR %d storage operation failed (errno=%d)\n", code, result);
    }
}

static void storage_worker(void *arg)
{
    (void)arg;
    for (;;) {
        if (atomic_load(&event_overflow) && state != ERROR) {
            release_device();
            transition(ERROR);
            ESP_LOGE(TAG, "USB event processing lost; reboot required");
        }
        msc_host_event_t event;
        while (xQueueReceive(usb_events, &event, 0) == pdTRUE) {
            if (event.event == MSC_DEVICE_CONNECTED) {
                mount_device(event.device.address);
            } else if (event.event == MSC_DEVICE_DISCONNECTED && event.device.handle == device) {
                ESP_LOGW(TAG, "USB drive removed");
                transition(release_device() ? DISCONNECTED : ERROR);
            }
        }
        request_t request;
        if (xQueueReceive(requests, &request, pdMS_TO_TICKS(20)) == pdTRUE) {
            run_request(&request);
            if (request.command == STORAGE_INBOX_ADD || request.command == STORAGE_WIKI_ADD ||
                request.command == STORAGE_CLIENT_ADD || request.command == STORAGE_CACHE_ADD) {
                atomic_store(&upload_busy, false);
            }
        }
        if (state == READY && search_rebuild.complete && inbox.search_needs_rebuild) {
            (void)reset_inbox_backfill();
        }
        if (state == READY && !encrypted_volume && !search_rebuild.complete &&
            !uxQueueMessagesWaiting(requests) && esp_timer_get_time() >= search_rebuild_at) {
            search_rebuild_error = store_search_rebuild_step(&inbox, &search_rebuild, media_guard, NULL);
            search_rebuild_at = esp_timer_get_time() + (search_rebuild_error ? 5000000 : 20000);
        }
        // Incremental, resumable cold-cache recovery: promote interrupted .pending writes
        // one bounded batch per tick, cursor-checkpointed so a reboot resumes where it
        // left off instead of rescanning (and timing out) from scratch every mount.
        // Runs on a fixed timer even when foreground requests are pending, so recovery
        // cannot be indefinitely starved by sustained request load.
        if (state == READY && !encrypted_volume &&
            esp_timer_get_time() >= recovery_at) {
            static record_store_t *recovery_collections[] = {
                &store, &inbox, &wiki, &checkpoints, &keeper_jobs, &cache,
            };
            static store_recovery_t *recovery_jobs[] = {
                &store_recovery, &inbox_recovery, &wiki_recovery,
                &checkpoints_recovery, &keeper_jobs_recovery, &cache_recovery,
            };
            static unsigned recovery_next = 0;
            int error = store_recovery_step(recovery_collections[recovery_next],
                                            recovery_jobs[recovery_next], media_guard, NULL);
            if (error && error != ENOTSUP) {
                ESP_LOGE(TAG, "Collection recovery failed: errno=%d", error);
            }
            if (++recovery_next >= sizeof(recovery_collections) / sizeof(recovery_collections[0])) {
                recovery_next = 0;
            }
            recovery_at = esp_timer_get_time() + 20000;
        }
        /* Defer keeper maintenance while foreground UART requests are pending so
           a maintenance slice can never delay request handling past its deadline.
           Keeper only runs on a quiet worker, bounded by KEEPER_SLICE_BUDGET_US. */
        if (state == READY && keeper_ready && uxQueueMessagesWaiting(requests) == 0 &&
            esp_timer_get_time() >= keeper_at) {
            int64_t started = esp_timer_get_time();
            maintain_queue();
            int64_t duration = esp_timer_get_time() - started;
            if (duration >= 500000) {
                ESP_LOGI(TAG, "KEEPER_SLICE elapsed_us=%lld queue=%u", (long long)duration,
                         (unsigned)uxQueueMessagesWaiting(requests));
            }
            keeper_at = esp_timer_get_time() + KEEPER_INTERVAL_US;
        }
    }
}

static esp_err_t start_storage(void)
{
    usb_events = xQueueCreate(USB_QUEUE_SIZE, sizeof(msc_host_event_t));
    requests = xQueueCreate(COMMAND_QUEUE_SIZE, sizeof(request_t));
    if (!usb_events || !requests) {
        return ESP_ERR_NO_MEM;
    }
    const usb_host_config_t host = {.intr_flags = ESP_INTR_FLAG_LEVEL1};
    esp_err_t error = usb_host_install(&host);
    if (error != ESP_OK) {
        return error;
    }
    if (xTaskCreate(host_events, "usb_host", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    const msc_host_driver_config_t msc = {
        .create_backround_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = tskNO_AFFINITY,
        .callback = usb_event,
    };
    error = msc_host_install(&msc);
    if (error != ESP_OK) {
        return error;
    }
    transition(DISCONNECTED);
    if (xTaskCreate(storage_worker, "usb_storage", STORAGE_STACK_BYTES, NULL, 4, &storage_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Waiting for a USB drive. Free heap=%zu PSRAM=%zu",
             heap_caps_get_free_size(MALLOC_CAP_8BIT), heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    return ESP_OK;
}

unsigned usb_storage_stack_free(void)
{
    return storage_task ? (unsigned)uxTaskGetStackHighWaterMark(storage_task) : 0;
}

esp_err_t usb_storage_start(void)
{
    start_status_led();
    clients_ready = guard_nvs_load(&clients) == ESP_OK;
    if (!clients_ready) {
        ESP_LOGW(TAG, "Client registry unavailable; client commands disabled");
    }
    if (guard_nvs_load_vault_policy(&require_sealed) != ESP_OK) {
        ESP_LOGW(TAG, "Vault policy unreadable; only sealed media allowed");
    }
    esp_err_t error = start_storage();
    if (error != ESP_OK) {
        transition(ERROR);
    }
    return error;
}

static esp_err_t enqueue(request_t *request)
{
    // Clear any stale event_overflow so a transient USB event doesn't
    // permanently block command submission. If the underlying USB fault
    // persists, host_events() will re-set it.
    atomic_store(&event_overflow, false);
    request->expires = esp_timer_get_time() + COMMAND_EXPIRY_US;
    // Block briefly (bounded) to let the storage worker drain the queue instead of
    // failing immediately when it is temporarily full. 500ms is enough for one FS
    // operation to complete. The caller's COMMAND_EXPIRY_US deadline still applies.
    return xQueueSend(requests, request, pdMS_TO_TICKS(500)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

static int wait_for_storage(request_t *request, int *result)
{
    if (!requests) {
        return EINVAL;
    }
    SemaphoreHandle_t completion = xSemaphoreCreateBinary();
    if (!completion) {
        return ENOMEM;
    }
    request->completion = completion;
    int error = EAGAIN;
    if (enqueue(request) == ESP_OK) {
        xSemaphoreTake(completion, portMAX_DELAY);
        error = *result;
    }
    vSemaphoreDelete(completion);
    return error;
}

int usb_storage_access(storage_access_t *access)
{
    if (!access || !access->output || !access->capacity) {
        return EINVAL;
    }
    request_t request = {
        .command = STORAGE_ACCESS, .generation = atomic_load(&generation),
        .access = access, .scope = access->scope,
    };
    return wait_for_storage(&request, &access->result);
}

int usb_storage_unlock(const unsigned char key[VAULT_KEY_SIZE])
{
    int result;
    request_t request = {.command = STORAGE_UNLOCK, .generation = atomic_load(&generation),
                         .unlock_key = key, .unlock_result = &result};
    return wait_for_storage(&request, &result);
}

int usb_storage_provider(storage_provider_t *job)
{
    if (!job || !store_valid_id(job->id) || !guard_valid_hex(job->source_hash) ||
        (job->binding && !guard_valid_hex(job->binding)) ||
        (!job->draft && (!job->evidence || !job->capacity))) {
        return EINVAL;
    }
    request_t request = {
        .command = STORAGE_PROVIDER, .provider = job,
        .generation = job->draft ? job->generation : atomic_load(&generation),
    };
    return wait_for_storage(&request, &job->result);
}

esp_err_t usb_storage_submit_scoped(storage_command_t command, const char *value, unsigned offset,
                                   const storage_scope_t *scope)
{
    bool keyword = command == STORAGE_INBOX_FIND || command == STORAGE_VAULT_FIND;
    if (value && !(keyword ? store_valid_keyword(value) : store_valid_id(value))) {
        return ESP_ERR_INVALID_ARG;
    }
    request_t request = {
        .command = command, .offset = offset, .generation = atomic_load(&generation),
    };
    if (scope) {
        request.scope = *scope;
    }
    if (value) {
        strcpy(request.id, value);
    }
    return enqueue(&request);
}

esp_err_t usb_storage_submit(storage_command_t command, const char *id, unsigned offset)
{
    return usb_storage_submit_scoped(command, id, offset, NULL);
}

esp_err_t usb_storage_approve(const char *id, const char *digest)
{
    if (!store_valid_id(id) || !guard_valid_hex(digest)) {
        return ESP_ERR_INVALID_ARG;
    }
    request_t request = {.command = STORAGE_KEEPER_APPROVE, .generation = atomic_load(&generation)};
    strcpy(request.id, id);
    strcpy(request.digest, digest);
    return enqueue(&request);
}

storage_upload_t *usb_storage_begin_upload(void)
{
    if (atomic_load(&event_overflow) || atomic_exchange(&upload_busy, true)) {
        return NULL;
    }
    upload_generation = atomic_load(&generation);
    memset(&upload, 0, sizeof(upload));
    return &upload;
}

void usb_storage_cancel_upload(void)
{
    atomic_store(&upload_busy, false);
}

esp_err_t usb_storage_finish_upload(storage_command_t command)
{
    request_t request = {.command = command, .generation = upload_generation};
    if (command == STORAGE_CLIENT_ADD) {
        request.client = upload.client;
        request.scope = upload.scope;
    }
    esp_err_t error = enqueue(&request);
    if (error != ESP_OK) {
        usb_storage_cancel_upload();
    }
    return error;
}


esp_err_t usb_storage_submit_client(storage_command_t command, const guard_client_t *client,
                                    const storage_scope_t *scope, const char *value)
{
    request_t request = {
        .command = command, .generation = atomic_load(&generation), .client = *client,
    };
    if (scope) {
        request.scope = *scope;
    }
    if (value) {
        bool keyword = command == STORAGE_CLIENT_FIND || command == STORAGE_CLIENT_CONTEXT ||
                       command == STORAGE_CLIENT_CHECKPOINT;
        keyword = keyword && !request.scope.exact_source;
        bool valid = keyword ? store_valid_keyword(value) : store_valid_id(value);
        if (keyword && request.scope.hybrid) {
            valid = context_valid_hybrid_query(value);
        }
        if (keyword && request.scope.vector) {
            valid = context_valid_vector_query(value);
        }
        if (!valid) {
            return ESP_ERR_INVALID_ARG;
        }
        strcpy(request.id, value);
    }
    return enqueue(&request);
}
