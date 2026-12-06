#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "usb_storage.h"

static void submit_line(const char *line)
{
    esp_err_t result;
    if (strcmp(line, "status") == 0) {
        result = usb_storage_submit(STORAGE_STATUS, NULL, 0);
    } else if (strcmp(line, "mount") == 0) {
        result = usb_storage_submit(STORAGE_MOUNT, NULL, 0);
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
             "inbox-demo, inbox-read <id>, inbox-meta <id>, inbox-find [offset] <word>");
        return;
    }

    if (result == ESP_ERR_INVALID_ARG) {
        puts("ERR 400 invalid argument");
    } else if (result == ESP_ERR_TIMEOUT) {
        puts("ERR 429 command queue full");
    } else if (result != ESP_OK) {
        puts("ERR 503 storage unavailable");
    }
}

void app_main(void)
{
    ESP_LOGI("esp_brain", "USB storage bench firmware");
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0));
    esp_err_t error = usb_storage_start();
    if (error != ESP_OK) {
        ESP_LOGE("esp_brain", "USB storage startup failed: %s", esp_err_to_name(error));
        return;
    }

    char line[80];
    size_t used = 0;
    bool overflow = false;
    for (;;) {
        unsigned char byte;
        if (uart_read_bytes(UART_NUM_0, &byte, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (byte == '\n' || byte == '\r') {
            if (overflow) {
                puts("ERR 413 command too long");
            } else if (used) {
                line[used] = 0;
                submit_line(line);
            }
            used = 0;
            overflow = false;
        } else if (used == sizeof(line) - 1 || byte < 32 || byte > 126) {
            overflow = true;
        } else if (!overflow) {
            line[used++] = (char)byte;
        }
    }
}
