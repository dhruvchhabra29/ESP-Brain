#include "vpn_client.h"
#include "vpn_wireguard.h"

#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <lwip/netif.h>
#include <lwip/ip_addr.h>
#include <lwip/inet.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/chachapoly.h"
#include "mbedtls/hkdf.h"
#include "vpn_wireguard.h"

#define TAG "vpn_client"

static vpn_wg_config_t s_config = {0};
static vpn_wg_state_t s_wg_state = {0};
static vpn_status_t s_status = {.state = VPN_STATE_DISCONNECTED};
static bool s_initialized = false;

static void set_error(const char *error)
{
    if (error) {
        strncpy(s_status.error, error, sizeof(s_status.error) - 1);
        s_status.error[sizeof(s_status.error) - 1] = 0;
    } else {
        s_status.error[0] = 0;
    }
}

static void update_state(vpn_state_t state)
{
    s_status.state = state;
}

esp_err_t vpn_client_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    memset(&s_config, 0, sizeof(s_config));
    memset(&s_wg_state, 0, sizeof(s_wg_state));
    memset(&s_status, 0, sizeof(s_status));
    s_status.state = VPN_STATE_DISCONNECTED;
    s_initialized = true;
    ESP_LOGI(TAG, "VPN client initialized");
    return ESP_OK;
}

esp_err_t vpn_client_deinit(void)
{
    if (!s_initialized) {
        return ESP_OK;
    }
    vpn_client_disconnect();
    memset(&s_config, 0, sizeof(s_config));
    memset(&s_wg_state, 0, sizeof(s_wg_state));
    s_initialized = false;
    ESP_LOGI(TAG, "VPN client deinitialized");
    return ESP_OK;
}

static int b64_decode(const char *in, unsigned char *out, size_t out_len)
{
    static const int8_t dec[256] = {
        ['A'] = 0, ['B'] = 1, ['C'] = 2, ['D'] = 3, ['E'] = 4, ['F'] = 5, ['G'] = 6, ['H'] = 7,
        ['I'] = 8, ['J'] = 9, ['K'] = 10, ['L'] = 11, ['M'] = 12, ['N'] = 13, ['O'] = 14, ['P'] = 15,
        ['Q'] = 16, ['R'] = 17, ['S'] = 18, ['T'] = 19, ['U'] = 20, ['V'] = 21, ['W'] = 22, ['X'] = 23,
        ['Y'] = 24, ['Z'] = 25, ['a'] = 26, ['b'] = 27, ['c'] = 28, ['d'] = 29, ['e'] = 30, ['f'] = 31,
        ['g'] = 32, ['h'] = 33, ['i'] = 34, ['j'] = 35, ['k'] = 36, ['l'] = 37, ['m'] = 38, ['n'] = 39,
        ['o'] = 40, ['p'] = 41, ['q'] = 42, ['r'] = 43, ['s'] = 44, ['t'] = 45, ['u'] = 46, ['v'] = 47,
        ['w'] = 48, ['x'] = 49, ['y'] = 50, ['z'] = 51, ['0'] = 52, ['1'] = 53, ['2'] = 54, ['3'] = 55,
        ['4'] = 56, ['5'] = 57, ['6'] = 58, ['7'] = 59, ['8'] = 60, ['9'] = 61, ['+'] = 62, ['/'] = 63
    };
    size_t i = 0, j = 0;
    while (in[i] && j < out_len) {
        uint32_t v = 0;
        int count = 0;
        for (int k = 0; k < 4 && in[i] && j < out_len; k++, i++) {
            if (in[i] == '=') break;
            int8_t d = dec[(uint8_t)in[i]];
            if (d < 0) return -1;
            v = (v << 6) | d;
            count++;
        }
        if (count < 2) return -1;
        int shift = (4 - count) * 6;
        v <<= shift;
        for (int k = 0; k < count - 1 && j < out_len; k++, j++) {
            out[j] = (v >> (16 - k * 8)) & 0xFF;
        }
    }
    return j;
}

static bool config_valid(const vpn_wg_config_t *config)
{
    if (!config || !config->enabled) {
        return false;
    }
    if (config->private_key[0] == 0 || config->public_key[0] == 0 || config->endpoint[0] == 0) {
        return false;
    }
    if (config->endpoint_port == 0 || config->allowed_ips_count == 0) {
        return false;
    }
    return true;
}

esp_err_t vpn_client_configure(const vpn_wg_config_t *config)
{
    if (!config || !config_valid(config)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_status.state == VPN_STATE_CONNECTED) {
        return ESP_ERR_INVALID_STATE;
    }
    memcpy(&s_config, config, sizeof(vpn_wg_config_t));
    ESP_LOGI(TAG, "VPN configuration loaded: endpoint=%s:%u", s_config.endpoint, s_config.endpoint_port);
    return ESP_OK;
}

esp_err_t vpn_client_connect(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!config_valid(&s_config)) {
        set_error("Invalid configuration");
        return ESP_ERR_INVALID_ARG;
    }
    if (s_status.state == VPN_STATE_CONNECTED) {
        return ESP_OK;
    }
    if (s_status.state == VPN_STATE_CONNECTING) {
        return ESP_ERR_INVALID_STATE;
    }

    update_state(VPN_STATE_CONNECTING);
    set_error(NULL);

    int ret = vpn_wg_init(&s_wg_state, &s_config);
    if (ret != 0) {
        char err[64];
        snprintf(err, sizeof(err), "WireGuard init failed: %d", ret);
        set_error(err);
        update_state(VPN_STATE_ERROR);
        return ESP_FAIL;
    }

    ret = vpn_wg_connect(&s_wg_state);
    if (ret != 0) {
        char err[64];
        snprintf(err, sizeof(err), "WireGuard connect failed: %d", ret);
        set_error(err);
        vpn_wg_deinit(&s_wg_state);
        update_state(VPN_STATE_ERROR);
        return ESP_FAIL;
    }

    update_state(VPN_STATE_CONNECTED);
    s_status.last_handshake = esp_timer_get_time() / 1000000;
    ESP_LOGI(TAG, "VPN connected to %s:%u", s_config.endpoint, s_config.endpoint_port);
    return ESP_OK;
}

esp_err_t vpn_client_disconnect(void)
{
    if (!s_initialized || s_status.state == VPN_STATE_DISCONNECTED) {
        return ESP_OK;
    }
    if (s_status.state == VPN_STATE_CONNECTED || s_status.state == VPN_STATE_CONNECTING) {
        vpn_wg_disconnect(&s_wg_state);
    }
    vpn_wg_deinit(&s_wg_state);
    memset(&s_wg_state, 0, sizeof(s_wg_state));
    update_state(VPN_STATE_DISCONNECTED);
    set_error(NULL);
    ESP_LOGI(TAG, "VPN disconnected");
    return ESP_OK;
}

esp_err_t vpn_client_get_status(vpn_status_t *status)
{
    if (!status) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_status.state == VPN_STATE_CONNECTED) {
        vpn_wg_get_stats(&s_wg_state, &s_status.bytes_sent, &s_status.bytes_received, &s_status.last_handshake);
    }
    *status = s_status;
    return ESP_OK;
}

bool vpn_client_is_connected(void)
{
    return s_status.state == VPN_STATE_CONNECTED;
}

esp_err_t vpn_client_get_config(vpn_wg_config_t *config)
{
    if (!config) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(config, &s_config, sizeof(vpn_wg_config_t));
    return ESP_OK;
}