#include "vault_encryption.h"

#include <errno.h>
#include <string.h>

#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"

#define NONCE_SIZE 12
#define TAG_SIZE 16

void vault_wipe(void *data, size_t size)
{
    mbedtls_platform_zeroize(data, size);
}

static int file_nonce(const unsigned char key[VAULT_KEY_SIZE], const char *label,
                      const void *plain, size_t size, unsigned char nonce[NONCE_SIZE])
{
    static const char domain[] = "ESP Brain vault nonce key v1";
    unsigned char nonce_key[32], seed[32], mac[32];
    const mbedtls_md_info_t *sha = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash);
    // Identical content at the same logical path can safely reuse its nonce.
    // Changes to the path or content get a pseudorandom nonce even when offline.
    int result = mbedtls_md_hmac(sha, key, VAULT_KEY_SIZE, (const unsigned char *)domain,
                                 sizeof(domain) - 1, nonce_key);
    if (!result) {
        result = mbedtls_sha256_starts(&hash, 0);
    }
    if (!result) {
        result = mbedtls_sha256_update(&hash, (const unsigned char *)label, strlen(label) + 1);
    }
    if (!result) {
        result = mbedtls_sha256_update(&hash, plain, size);
    }
    if (!result) {
        result = mbedtls_sha256_finish(&hash, seed);
    }
    if (!result) {
        result = mbedtls_md_hmac(sha, nonce_key, sizeof(nonce_key), seed, sizeof(seed), mac);
    }
    if (!result) {
        memcpy(nonce, mac, NONCE_SIZE);
    }
    mbedtls_sha256_free(&hash);
    vault_wipe(nonce_key, sizeof(nonce_key));
    vault_wipe(seed, sizeof(seed));
    vault_wipe(mac, sizeof(mac));
    return result;
}

int vault_encrypt(const unsigned char key[VAULT_KEY_SIZE], const char *label,
                  const void *plain, size_t size, unsigned char *sealed)
{
    mbedtls_gcm_context cipher;
    mbedtls_gcm_init(&cipher);
    int result = mbedtls_gcm_setkey(&cipher, MBEDTLS_CIPHER_ID_AES, key, VAULT_KEY_SIZE * 8);
    if (!result) {
        result = file_nonce(key, label, plain, size, sealed);
    }
    if (!result) {
        result = mbedtls_gcm_crypt_and_tag(&cipher, MBEDTLS_GCM_ENCRYPT, size,
                sealed, NONCE_SIZE, (const unsigned char *)label, strlen(label), plain,
                sealed + NONCE_SIZE, TAG_SIZE, sealed + NONCE_SIZE + size);
    }
    mbedtls_gcm_free(&cipher);
    return result ? EIO : 0;
}

int vault_decrypt(const unsigned char key[VAULT_KEY_SIZE], const char *label,
                  const unsigned char *sealed, size_t size, void *plain)
{
    if (size < VAULT_FILE_OVERHEAD) {
        return EILSEQ;
    }
    size -= VAULT_FILE_OVERHEAD;
    mbedtls_gcm_context cipher;
    mbedtls_gcm_init(&cipher);
    int result = mbedtls_gcm_setkey(&cipher, MBEDTLS_CIPHER_ID_AES, key, VAULT_KEY_SIZE * 8);
    if (!result) {
        result = mbedtls_gcm_auth_decrypt(&cipher, size, sealed, NONCE_SIZE,
                (const unsigned char *)label, strlen(label), sealed + NONCE_SIZE + size,
                TAG_SIZE, sealed + NONCE_SIZE, plain);
    }
    mbedtls_gcm_free(&cipher);
    if (result) {
        vault_wipe(plain, size);
    }
    return result ? EILSEQ : 0;
}
