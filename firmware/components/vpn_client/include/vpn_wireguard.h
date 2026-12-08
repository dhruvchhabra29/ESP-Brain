#pragma once

#include <stdint.h>
#include <stddef.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "vpn_client.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WG_KEY_LEN 32
#define WG_HASH_LEN 32
#define WG_MAC_LEN 16
#define WG_NONCE_LEN 12
#define WG_TIMESTAMP_LEN 12
#define WG_KEEPALIVE 25

#define WG_HANDSHAKE_INIT 1
#define WG_HANDSHAKE_RESP 2
#define WG_HANDSHAKE_COOKIE 3
#define WG_DATA 4

#define WG_LABEL_MAC1 "mac1----"
#define WG_LABEL_COOKIE "cookie--"
#define WG_LABEL_KEY "key------"
#define WG_LABEL_PSK "psk------"

typedef struct {
    uint8_t private_key[WG_KEY_LEN];
    uint8_t public_key[WG_KEY_LEN];
    uint8_t preshared_key[WG_KEY_LEN];
    char peer_endpoint[64];
    uint16_t peer_port;
    uint16_t listen_port;
    uint16_t mtu;
    uint16_t keepalive;
    uint8_t peer_public_key[WG_KEY_LEN];
    bool established;
    bool initiating;
    uint32_t local_index;
    uint32_t peer_index;
    uint64_t last_handshake;
    struct sockaddr_in peer_addr;
    int sockfd;
} vpn_wg_peer_t;

typedef struct {
    vpn_wg_peer_t peer;
} vpn_wg_state_t;

int vpn_wg_init(vpn_wg_state_t *state, const vpn_wg_config_t *config);
int vpn_wg_connect(vpn_wg_state_t *state);
void vpn_wg_disconnect(vpn_wg_state_t *state);
void vpn_wg_deinit(vpn_wg_state_t *state);
void vpn_wg_get_stats(vpn_wg_state_t *state, uint64_t *sent, uint64_t *received, uint64_t *last_handshake);

#ifdef __cplusplus
}
#endif