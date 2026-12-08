#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VPN_MAX_SSID 32
#define VPN_MAX_PASSWORD 64
#define VPN_MAX_ENDPOINT 64
#define VPN_KEY_LEN 32
#define VPN_MAX_ALLOWED_IPS 8

typedef enum {
    VPN_STATE_DISCONNECTED = 0,
    VPN_STATE_CONNECTING,
    VPN_STATE_CONNECTED,
    VPN_STATE_ERROR
} vpn_state_t;

typedef struct {
    char endpoint[VPN_MAX_ENDPOINT];
    uint16_t endpoint_port;
    uint8_t private_key[VPN_KEY_LEN];
    uint8_t public_key[VPN_KEY_LEN];
    uint8_t preshared_key[VPN_KEY_LEN];
    char allowed_ips[VPN_MAX_ALLOWED_IPS][VPN_MAX_ENDPOINT];
    uint8_t allowed_ips_count;
    uint16_t listen_port;
    uint16_t mtu;
    uint16_t keepalive;
    bool enabled;
} vpn_wg_config_t;

typedef struct {
    vpn_state_t state;
    uint64_t bytes_sent;
    uint64_t bytes_received;
    uint64_t last_handshake;
    char error[128];
} vpn_status_t;

esp_err_t vpn_client_init(void);
esp_err_t vpn_client_deinit(void);
esp_err_t vpn_client_configure(const vpn_wg_config_t *config);
esp_err_t vpn_client_connect(void);
esp_err_t vpn_client_disconnect(void);
esp_err_t vpn_client_get_status(vpn_status_t *status);
bool vpn_client_is_connected(void);
esp_err_t vpn_client_get_config(vpn_wg_config_t *config);

#ifdef __cplusplus
}
#endif