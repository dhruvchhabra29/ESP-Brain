#include "usb_storage.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "bootloader_random.h"
#include "contribution.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "sdkconfig.h"
#include "usb/msc_host_vfs.h"
#include "usb/usb_host.h"

#define MOUNT_PATH "/usb"
#define COMMAND_QUEUE_SIZE 4
#define USB_QUEUE_SIZE 8
#define COMMAND_EXPIRY_US (10 * 1000 * 1000LL)

static const char *TAG = "usb_storage";

typedef enum {
    DISCONNECTED, ENUMERATING, MOUNTING, READY, DRAINING, UNMOUNTED, ERROR,
} storage_state_t;

typedef struct {
    storage_command_t command;
    unsigned generation;
    unsigned offset;
    int64_t expires;
    char id[STORE_ID_LENGTH + 1];
} request_t;

static const char *const state_names[] = {
    [DISCONNECTED] = "DISCONNECTED", [ENUMERATING] = "ENUMERATING",
    [MOUNTING] = "MOUNTING", [READY] = "READY", [DRAINING] = "DRAINING",
    [UNMOUNTED] = "UNMOUNTED", [ERROR] = "ERROR",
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
    [UNMOUNTED] = {0, 0, 24},
    [ERROR] = {24, 0, 0},
};

static led_strip_handle_t status_led;
static QueueHandle_t usb_events, requests;
static atomic_uint generation, detach_epoch;
static atomic_bool event_overflow;
static msc_host_device_handle_t device;
static msc_host_vfs_handle_t volume;
static storage_state_t state;
static unsigned mounted_epoch;
static record_store_t store, inbox;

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
    return atomic_load(&event_overflow) || atomic_load(&detach_epoch) != mounted_epoch
        ? ENODEV : 0;
}

static int recover_collection(record_store_t *collection, const char *label)
{
    unsigned recovered, retained;
    int result = store_recover(collection, media_guard, NULL, &recovered, &retained);
    ESP_LOGI(TAG, "%s recovery promoted=%u retained=%u", label, recovered, retained);
    if (result == EAGAIN) {
        ESP_LOGW(TAG, "Recovery scan limit reached; pending records remain on disk");
        return 0;
    }
    return result;
}

static void mount_volume(void)
{
    transition(MOUNTING);
    const esp_vfs_fat_mount_config_t config = {
        .format_if_mount_failed = false,
        .max_files = 4,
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
        result = store_open(&store, MOUNT_PATH);
    }
    if (!result) {
        result = recover_collection(&store, "records");
    }
    if (!result) {
        result = store_open_inbox(&inbox, MOUNT_PATH);
    }
    if (!result) {
        result = recover_collection(&inbox, "inbox");
    }
    if (result) {
        ESP_LOGE(TAG, "Storage initialization failed: errno=%d", result);
        unmount_volume();
        transition(ERROR);
        return;
    }

    atomic_fetch_add(&generation, 1);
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
    mount_volume();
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
    // The bench has no ADC, Wi-Fi or Bluetooth users.
    bootloader_random_enable();
    esp_fill_random(random, sizeof(random));
    bootloader_random_disable();
    for (size_t i = 0; i < sizeof(random); ++i) {
        id[i * 2] = hex[random[i] >> 4];
        id[i * 2 + 1] = hex[random[i] & 15];
    }
    id[STORE_ID_LENGTH] = 0;
}

static int request_guard(void *context)
{
    const request_t *request = context;
    int error = media_guard(NULL);
    if (error) {
        return error;
    }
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

static int uart_match(const store_record_t *record, void *context)
{
    int error = request_guard(context);
    if (error) {
        return error;
    }
    return printf("MATCH %s %s %zu\n", record->id, record->sha256, record->size) < 0 ? EIO : 0;
}

static void run_request(request_t *request)
{
    if (request->command == STORAGE_STATUS) {
        printf("STATE %s\n", state_names[state]);
        return;
    }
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
                mount_volume();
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
        int replayed;
        result = contribution_save(&inbox, &report, available_bytes, media_guard, NULL, &record, &replayed);
        if (!result && !media_guard(NULL)) {
            printf("%s %s %s %zu\n", replayed ? "INBOX_REPLAY" : "INBOX_SAVED",
                   record.id, record.sha256, record.size);
        }
        break;
    }
    case STORAGE_INBOX_READ:
    case STORAGE_INBOX_PROVENANCE:
        if (request->command == STORAGE_INBOX_READ) {
            result = store_read(&inbox, request->id, &record, uart_sink, request);
        } else {
            result = store_read_provenance(&inbox, request->id, &record, uart_sink, request);
        }
        if (!result && !media_guard(NULL)) {
            printf("\nINBOX_READ %s\n", record.id);
        }
        break;
    case STORAGE_INBOX_FIND: {
        unsigned next;
        int more;
        result = store_find_keyword(&inbox, request->id, request->offset, uart_match,
                                    request_guard, request, &next, &more);
        if (!result && !media_guard(NULL)) {
            printf("FIND next=%u more=%d\n", next, more);
        }
        break;
    }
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
    case STORAGE_STATUS:
        break;
    }

    if (media_guard(NULL)) {
        puts("ERR 503 storage disconnected");
    } else if (result) {
        int code = 500;
        switch (result) {
        case ENOSPC: code = 507; break;
        case ENOENT: code = 404; break;
        case EEXIST: code = 409; break;
        case EINVAL: code = 400; break;
        case ETIMEDOUT: code = 408; break;
        }
        printf("ERR %d storage operation failed (errno=%d)\n", code, result);
    }
}

static void storage_worker(void *arg)
{
    (void)arg;
    for (;;) {
        if (atomic_load(&event_overflow)) {
            release_device();
            transition(ERROR);
            ESP_LOGE(TAG, "USB event processing lost; reboot required");
            vTaskDelete(NULL);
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
    if (xTaskCreate(storage_worker, "usb_storage", 8192, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Waiting for a USB drive. Free heap=%zu PSRAM=%zu",
             heap_caps_get_free_size(MALLOC_CAP_8BIT), heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
    return ESP_OK;
}

esp_err_t usb_storage_start(void)
{
    start_status_led();
    esp_err_t error = start_storage();
    if (error != ESP_OK) {
        transition(ERROR);
    }
    return error;
}

esp_err_t usb_storage_submit(storage_command_t command, const char *id, unsigned offset)
{
    if (command == STORAGE_INBOX_FIND ? !store_valid_keyword(id) : (id && !store_valid_id(id))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (atomic_load(&event_overflow)) {
        return ESP_ERR_INVALID_STATE;
    }
    request_t request = {
        .command = command, .offset = offset,
        .generation = atomic_load(&generation),
        .expires = esp_timer_get_time() + COMMAND_EXPIRY_US,
    };
    if (id) {
        strcpy(request.id, id);
    }
    return xQueueSend(requests, &request, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}
