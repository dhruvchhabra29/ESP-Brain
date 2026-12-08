#include "vpn_wireguard.h"

#include <string.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include "esp_log.h"
#include "esp_timer.h"

#define TAG "vpn_wg"

#define WG_LABEL_MAC1 "mac1----"
#define WG_LABEL_COOKIE "cookie--"
#define WG_LABEL_KEY "key------"
#define WG_LABEL_PSK "psk------"

static int b64_decode(const uint8_t *in, uint8_t *out, size_t out_len)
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

int vpn_wg_init(vpn_wg_state_t *state, const vpn_wg_config_t *config)
{
    if (!state || !config) return -1;
    memset(state, 0, sizeof(vpn_wg_state_t));

    int ret = b64_decode(config->private_key, state->peer.private_key, WG_KEY_LEN);
    if (ret != WG_KEY_LEN) return -1;

    ret = b64_decode(config->public_key, state->peer.public_key, WG_KEY_LEN);
    if (ret != WG_KEY_LEN) return -1;

    if (config->preshared_key[0]) {
        ret = b64_decode(config->preshared_key, state->peer.preshared_key, WG_KEY_LEN);
        if (ret != WG_KEY_LEN) return -1;
    }

    strncpy(state->peer.peer_endpoint, config->endpoint, sizeof(state->peer.peer_endpoint) - 1);
    state->peer.peer_endpoint[sizeof(state->peer.peer_endpoint) - 1] = 0;

    state->peer.peer_port = config->endpoint_port;
    state->peer.listen_port = config->listen_port ? config->listen_port : 51820;
    state->peer.mtu = config->mtu ? config->mtu : 1420;
    state->peer.keepalive = config->keepalive ? config->keepalive : 25;

    state->peer.sockfd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (state->peer.sockfd < 0) return -1;

    struct sockaddr_in bind_addr = {0};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_addr.s_addr = INADDR_ANY;
    bind_addr.sin_port = htons(state->peer.listen_port);
    if (bind(state->peer.sockfd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        close(state->peer.sockfd);
        return -1;
    }

    state->peer.peer_addr.sin_family = AF_INET;
    state->peer.peer_addr.sin_port = htons(state->peer.peer_port);
    inet_pton(AF_INET, state->peer.peer_endpoint, &state->peer.peer_addr.sin_addr);

    int flags = fcntl(state->peer.sockfd, F_GETFL, 0);
    fcntl(state->peer.sockfd, F_SETFL, flags | O_NONBLOCK);

    return 0;
}

int vpn_wg_connect(vpn_wg_state_t *state)
{
    if (!state || state->peer.sockfd < 0) return -1;
    ESP_LOGI(TAG, "VPN connect stub - not fully implemented");
    return -1;
}

void vpn_wg_disconnect(vpn_wg_state_t *state)
{
    if (!state || state->peer.sockfd < 0) return;
    close(state->peer.sockfd);
    state->peer.sockfd = -1;
    state->peer.established = false;
}

void vpn_wg_deinit(vpn_wg_state_t *state)
{
    if (!state) return;
    if (state->peer.sockfd >= 0) {
        close(state->peer.sockfd);
        state->peer.sockfd = -1;
    }
    memset(state, 0, sizeof(vpn_wg_state_t));
}

void vpn_wg_get_stats(vpn_wg_state_t *state, uint64_t *sent, uint64_t *received, uint64_t *last_handshake)
{
    *sent = 0;
    *received = 0;
    *last_handshake = 0;
}