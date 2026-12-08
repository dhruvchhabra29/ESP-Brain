#include "link_station.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "mbedtls/platform_util.h"

#define STATION_ONLINE BIT0
#define STATION_FAILED BIT1
#define STATION_STOPPED BIT2
#define STATION_TIMEOUT_MS 12000

static esp_netif_t *station;
static EventGroupHandle_t events;
static esp_event_handler_instance_t ip_event, wifi_event;
static const char *TAG = "link_station";

static void station_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const EventGroupHandle_t group = arg;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *lease = data;
        if (lease && lease->esp_netif == station) {
            xEventGroupSetBits(group, STATION_ONLINE);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(group, STATION_ONLINE);
        xEventGroupSetBits(group, STATION_FAILED);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_STOP) {
        xEventGroupClearBits(group, STATION_ONLINE);
        xEventGroupSetBits(group, STATION_STOPPED);
    }
}

void link_station_deinit(void)
{
    if (wifi_event) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event);
        wifi_event = NULL;
    }
    if (ip_event) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_event);
        ip_event = NULL;
    }
    if (station) {
        esp_netif_destroy_default_wifi(station);
        station = NULL;
    }
    if (events) {
        vEventGroupDelete(events);
        events = NULL;
    }
}

static esp_err_t station_init(void)
{
    const esp_netif_config_t config = ESP_NETIF_DEFAULT_WIFI_STA();
    station = esp_netif_new(&config);
    events = xEventGroupCreate();
    esp_err_t result = station && events ? esp_netif_attach_wifi_station(station) : ESP_ERR_NO_MEM;
    if (result == ESP_OK) {
        result = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, station_event,
                                                     events, &ip_event);
    }
    if (result == ESP_OK) {
        result = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, station_event,
                                                     events, &wifi_event);
    }
    if (result != ESP_OK) {
        link_station_deinit();
    }
    return result;
}

static bool usable_uplink(void)
{
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    esp_netif_ip_info_t local, upstream;
    if (!ap || esp_netif_get_default_netif() != station || esp_netif_get_ip_info(ap, &local) != ESP_OK ||
        esp_netif_get_ip_info(station, &upstream) != ESP_OK ||
        !local.ip.addr || !upstream.ip.addr || !upstream.netmask.addr || !upstream.gw.addr) {
        return false;
    }
    const uint32_t common = local.netmask.addr & upstream.netmask.addr;
    // An overlapping subnet makes routing ambiguous on this device.
    return (local.ip.addr & common) != (upstream.ip.addr & common);
}

esp_err_t link_station_acquire(const char *ssid, const char *password, bool scan)
{
    wifi_config_t config = {0};
    const size_t name_size = ssid ? strnlen(ssid, sizeof(config.sta.ssid) + 1) : 0;
    const size_t key_size = password ? strnlen(password, sizeof(config.sta.password)) : 0;
    if (!scan && (!name_size || name_size > sizeof(config.sta.ssid) ||
                  key_size < 8 || key_size >= sizeof(config.sta.password))) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t result = station ? ESP_OK : station_init();
    if (result != ESP_OK) {
        return result;
    }

    xEventGroupClearBits(events, STATION_ONLINE | STATION_FAILED | STATION_STOPPED);
    result = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (result != ESP_OK) {
        return result;
    }
    puts("LINK_UPLINK mode=apsta");
    if (scan) {
        return ESP_OK;
    }

    memcpy(config.sta.ssid, ssid, name_size);
    memcpy(config.sta.password, password, key_size);
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    result = esp_wifi_set_config(WIFI_IF_STA, &config);
    mbedtls_platform_zeroize(&config, sizeof(config));
    if (result == ESP_OK) {
        result = esp_wifi_connect();
    }
    if (result == ESP_OK) {
        const EventBits_t bits = xEventGroupWaitBits(events, STATION_ONLINE | STATION_FAILED, pdFALSE,
                                                    pdFALSE, pdMS_TO_TICKS(STATION_TIMEOUT_MS));
        if ((bits & STATION_ONLINE) && !(bits & STATION_FAILED) && usable_uplink()) {
            return ESP_OK;
        }
        result = bits & (STATION_ONLINE | STATION_FAILED) ? ESP_FAIL : ESP_ERR_TIMEOUT;
    }
    link_station_release();
    return result;
}

void link_station_release(void)
{
    if (!station) {
        return;
    }
    xEventGroupClearBits(events, STATION_STOPPED);
    esp_wifi_disconnect();
    wifi_config_t cleared = {0};
    const esp_err_t clear_result = esp_wifi_set_config(WIFI_IF_STA, &cleared);
    const esp_err_t mode_result = esp_wifi_set_mode(WIFI_MODE_AP);
    if (mode_result == ESP_OK) {
        xEventGroupWaitBits(events, STATION_STOPPED, pdFALSE, pdFALSE, pdMS_TO_TICKS(500));
        puts("LINK_UPLINK mode=ap");
    }
    if (clear_result != ESP_OK || mode_result != ESP_OK) {
        ESP_LOGW(TAG, "Uplink release failed: clear=%d mode=%d", clear_result, mode_result);
    }
}
