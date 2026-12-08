#include "vault_encryption.h"

#include <string.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_random.h"
#include "mbedtls/aes.h"
#include "mbedtls/gcm.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"

#define TAG "vault_enc"

static const uint8_t KEY_CHECK_LABEL[] = "vault-key-check";
static const uint8_t ENC_KEY_LABEL[] = "vault-enc-key";
static const uint8_t KEY_DERIV_LABEL[] = "vault-key-deriv";

esp_err_t vault_enc_init(vault_enc_context_t *ctx)
{
    if (!ctx) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(ctx, 0, sizeof(vault_enc_context_t));
    ctx->header.algo = VAULT_ENC_ALGO_AES256_GCM;
    ctx->header.version = VAULT_ENC_VERSION;
    return ESP_OK;
}

void vault_enc_deinit(vault_enc_context_t *ctx)
{
    if (!ctx) return;
    if (ctx->key) {
        mbedtls_platform_zeroize(ctx->key, ctx->key_len);
        free(ctx->key);
        ctx->key = NULL;
    }
    mbedtls_platform_zeroize(&ctx->header, sizeof(ctx->header));
    ctx->initialized = false;
}

esp_err_t vault_enc_generate_salt(uint8_t *salt, size_t salt_len)
{
    if (!salt || salt_len < VAULT_ENC_SALT_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_fill_random(salt, salt_len);
    return ESP_OK;
}

esp_err_t vault_enc_derive_key(const char *passphrase, size_t passphrase_len,
                               const uint8_t *salt, size_t salt_len,
                               uint8_t *key, size_t key_len)
{
    if (!passphrase || passphrase_len < VAULT_MIN_PASSPHRASE || passphrase_len > VAULT_MAX_PASSPHRASE ||
        !salt || salt_len != VAULT_ENC_SALT_LEN ||
        !key || key_len != VAULT_ENC_KEY_LEN) {
        return ESP_ERR_INVALID_ARG;
    }

    int ret = mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           salt, salt_len,
                           (const uint8_t *)passphrase, passphrase_len,
                           KEY_DERIV_LABEL, sizeof(KEY_DERIV_LABEL) - 1,
                           key, key_len);
    return ret == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t derive_encryption_key(const uint8_t *master_key, uint8_t *enc_key)
{
    return mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                        NULL, 0,
                        master_key, VAULT_ENC_KEY_LEN,
                        ENC_KEY_LABEL, sizeof(ENC_KEY_LABEL) - 1,
                        enc_key, VAULT_ENC_KEY_LEN) == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t derive_key_check(const uint8_t *master_key, uint8_t *key_check)
{
    return mbedtls_hkdf(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                        NULL, 0,
                        master_key, VAULT_ENC_KEY_LEN,
                        KEY_CHECK_LABEL, sizeof(KEY_CHECK_LABEL) - 1,
                        key_check, VAULT_ENC_TAG_LEN) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t vault_enc_write_header(vault_enc_context_t *ctx, const char *passphrase, size_t passphrase_len)
{
    if (!ctx || !ctx->key || !passphrase) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = vault_enc_generate_salt(ctx->header.salt, VAULT_ENC_SALT_LEN);
    if (err != ESP_OK) {
        return err;
    }

    err = derive_key_check(ctx->key, ctx->header.key_check);
    if (err != ESP_OK) {
        return err;
    }

    ctx->initialized = true;
    ESP_LOGI(TAG, "Vault encryption header written");
    return ESP_OK;
}

esp_err_t vault_enc_read_header(vault_enc_context_t *ctx, const char *passphrase, size_t passphrase_len)
{
    if (!ctx || !passphrase) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t master_key[VAULT_ENC_KEY_LEN];
    esp_err_t err = vault_enc_derive_key(passphrase, passphrase_len,
                                         ctx->header.salt, VAULT_ENC_SALT_LEN,
                                         master_key, VAULT_ENC_KEY_LEN);
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(master_key, sizeof(master_key));
        return err;
    }

    uint8_t key_check[VAULT_ENC_TAG_LEN];
    err = derive_key_check(master_key, key_check);
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(master_key, sizeof(master_key));
        return err;
    }

    if (memcmp(key_check, ctx->header.key_check, VAULT_ENC_TAG_LEN) != 0) {
        mbedtls_platform_zeroize(master_key, sizeof(master_key));
        mbedtls_platform_zeroize(key_check, sizeof(key_check));
        ESP_LOGE(TAG, "Invalid passphrase");
        return ESP_ERR_INVALID_ARG;
    }

    err = derive_encryption_key(master_key, ctx->key);
    mbedtls_platform_zeroize(master_key, sizeof(master_key));
    mbedtls_platform_zeroize(key_check, sizeof(key_check));

    if (err != ESP_OK) {
        return err;
    }

    ctx->initialized = true;
    ESP_LOGI(TAG, "Vault encryption header verified");
    return ESP_OK;
}

esp_err_t vault_enc_verify_key(const vault_enc_context_t *ctx, const uint8_t *key_check)
{
    if (!ctx || !ctx->key || !key_check) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t computed_check[VAULT_ENC_TAG_LEN];
    uint8_t master_key[VAULT_ENC_KEY_LEN];

    esp_err_t err = derive_encryption_key(ctx->key, master_key);
    if (err != ESP_OK) {
        return err;
    }

    err = derive_key_check(master_key, computed_check);
    mbedtls_platform_zeroize(master_key, sizeof(master_key));

    if (err != ESP_OK) {
        return err;
    }

    int result = memcmp(computed_check, key_check, VAULT_ENC_TAG_LEN) == 0 ? ESP_OK : ESP_ERR_INVALID_ARG;
    mbedtls_platform_zeroize(computed_check, sizeof(computed_check));
    return result;
}

esp_err_t vault_enc_encrypt(vault_enc_context_t *ctx, const void *plaintext, size_t plaintext_len,
                            void *ciphertext, size_t *ciphertext_len)
{
    if (!ctx || !ctx->initialized || !ctx->key || !plaintext || !ciphertext || !ciphertext_len) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t required = plaintext_len + VAULT_ENC_NONCE_LEN + VAULT_ENC_TAG_LEN;
    if (*ciphertext_len < required) {
        *ciphertext_len = required;
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t *out = ciphertext;
    uint8_t nonce[VAULT_ENC_NONCE_LEN];
    esp_fill_random(nonce, VAULT_ENC_NONCE_LEN);
    memcpy(out, nonce, VAULT_ENC_NONCE_LEN);
    out += VAULT_ENC_NONCE_LEN;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, ctx->key, VAULT_ENC_KEY_LEN * 8);
    if (ret == 0) {
        ret = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, plaintext_len,
                                        nonce, VAULT_ENC_NONCE_LEN,
                                        NULL, 0,
                                        plaintext, out,
                                        VAULT_ENC_TAG_LEN, out + plaintext_len);
    }
    mbedtls_gcm_free(&gcm);

    if (ret != 0) {
        ESP_LOGE(TAG, "Encryption failed: %d", ret);
        return ESP_FAIL;
    }

    *ciphertext_len = required;
    return ESP_OK;
}

esp_err_t vault_enc_decrypt(vault_enc_context_t *ctx, const void *ciphertext, size_t ciphertext_len,
                            void *plaintext, size_t *plaintext_len)
{
    if (!ctx || !ctx->initialized || !ctx->key || !ciphertext || !plaintext || !plaintext_len) {
        return ESP_ERR_INVALID_ARG;
    }

    if (ciphertext_len < VAULT_ENC_NONCE_LEN + VAULT_ENC_TAG_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }

    const uint8_t *in = ciphertext;
    uint8_t nonce[VAULT_ENC_NONCE_LEN];
    memcpy(nonce, in, VAULT_ENC_NONCE_LEN);
    in += VAULT_ENC_NONCE_LEN;

    size_t data_len = ciphertext_len - VAULT_ENC_NONCE_LEN - VAULT_ENC_TAG_LEN;
    const uint8_t *tag = in + data_len;

    if (*plaintext_len < data_len) {
        *plaintext_len = data_len;
        return ESP_ERR_INVALID_SIZE;
    }

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, ctx->key, VAULT_ENC_KEY_LEN * 8);
    if (ret == 0) {
        ret = mbedtls_gcm_auth_decrypt(&gcm, data_len,
                                       nonce, VAULT_ENC_NONCE_LEN,
                                       NULL, 0,
                                       tag, VAULT_ENC_TAG_LEN,
                                       in, plaintext);
    }
    mbedtls_gcm_free(&gcm);

    if (ret != 0) {
        ESP_LOGE(TAG, "Decryption failed: %d", ret);
        return ESP_FAIL;
    }

    *plaintext_len = data_len;
    return ESP_OK;
}

esp_err_t vault_enc_change_passphrase(vault_enc_context_t *ctx,
                                      const char *old_passphrase, size_t old_len,
                                      const char *new_passphrase, size_t new_len)
{
    if (!ctx || !ctx->initialized || !ctx->key || !old_passphrase || !new_passphrase) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t master_key[VAULT_ENC_KEY_LEN];
    esp_err_t err = vault_enc_derive_key(old_passphrase, old_len,
                                         ctx->header.salt, VAULT_ENC_SALT_LEN,
                                         master_key, VAULT_ENC_KEY_LEN);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t key_check[VAULT_ENC_TAG_LEN];
    err = derive_key_check(master_key, key_check);
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(master_key, sizeof(master_key));
        return err;
    }

    if (memcmp(key_check, ctx->header.key_check, VAULT_ENC_TAG_LEN) != 0) {
        mbedtls_platform_zeroize(master_key, sizeof(master_key));
        mbedtls_platform_zeroize(key_check, sizeof(key_check));
        return ESP_ERR_INVALID_ARG;
    }

    err = derive_encryption_key(master_key, ctx->key);
    mbedtls_platform_zeroize(master_key, sizeof(master_key));
    mbedtls_platform_zeroize(key_check, sizeof(key_check));

    if (err != ESP_OK) {
        return err;
    }

    err = vault_enc_generate_salt(ctx->header.salt, VAULT_ENC_SALT_LEN);
    if (err != ESP_OK) {
        return err;
    }

    err = derive_key_check(ctx->key, ctx->header.key_check);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG, "Vault passphrase changed");
    return ESP_OK;
}

bool vault_enc_is_initialized(const vault_enc_context_t *ctx)
{
    return ctx && ctx->initialized && ctx->key;
}
