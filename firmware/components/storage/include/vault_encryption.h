#pragma once

#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VAULT_ENC_KEY_LEN 32
#define VAULT_ENC_SALT_LEN 16
#define VAULT_ENC_NONCE_LEN 12
#define VAULT_ENC_TAG_LEN 16
#define VAULT_ENC_MAGIC "ESPBRAIN-VAULT-ENC-1\n"
#define VAULT_ENC_MAGIC_LEN 21
#define VAULT_ENC_VERSION 1
#define VAULT_MAX_PASSPHRASE 128
#define VAULT_MIN_PASSPHRASE 16

typedef enum {
    VAULT_ENC_ALGO_AES256_GCM = 1,
    VAULT_ENC_ALGO_AES256_XTS = 2
} vault_enc_algo_t;

typedef struct {
    uint8_t salt[VAULT_ENC_SALT_LEN];
    uint8_t key_check[VAULT_ENC_TAG_LEN];
    vault_enc_algo_t algo;
    uint32_t version;
    uint32_t flags;
} vault_enc_header_t;

typedef struct {
    vault_enc_header_t header;
    uint8_t *key;
    size_t key_len;
    bool initialized;
} vault_enc_context_t;

esp_err_t vault_enc_init(vault_enc_context_t *ctx);
void vault_enc_deinit(vault_enc_context_t *ctx);

esp_err_t vault_enc_derive_key(const char *passphrase, size_t passphrase_len,
                               const uint8_t *salt, size_t salt_len,
                               uint8_t *key, size_t key_len);

esp_err_t vault_enc_generate_salt(uint8_t *salt, size_t salt_len);

esp_err_t vault_enc_encrypt(vault_enc_context_t *ctx, const void *plaintext, size_t plaintext_len,
                            void *ciphertext, size_t *ciphertext_len);

esp_err_t vault_enc_decrypt(vault_enc_context_t *ctx, const void *ciphertext, size_t ciphertext_len,
                            void *plaintext, size_t *plaintext_len);

esp_err_t vault_enc_write_header(vault_enc_context_t *ctx, const char *passphrase, size_t passphrase_len);
esp_err_t vault_enc_read_header(vault_enc_context_t *ctx, const char *passphrase, size_t passphrase_len);

esp_err_t vault_enc_verify_key(const vault_enc_context_t *ctx, const uint8_t *key_check);

esp_err_t vault_enc_change_passphrase(vault_enc_context_t *ctx,
                                      const char *old_passphrase, size_t old_len,
                                      const char *new_passphrase, size_t new_len);

bool vault_enc_is_initialized(const vault_enc_context_t *ctx);

#ifdef __cplusplus
}
#endif
