#pragma once

#include <stddef.h>

#define VAULT_KEY_SIZE 32
#define VAULT_FILE_OVERHEAD 28
#define VAULT_MARKER "esp-brain/vault.enc"
#define VAULT_MARKER_TEXT "ESP Brain sealed vault v1"
#define VAULT_MARKER_LABEL "vault.enc"

// Files store a 12-byte nonce, ciphertext of equal length, and a 16-byte tag.
// Encryption is available only with an independently generated 256-bit key.
int vault_encrypt(const unsigned char key[VAULT_KEY_SIZE], const char *label,
                  const void *plain, size_t size, unsigned char *sealed);
int vault_decrypt(const unsigned char key[VAULT_KEY_SIZE], const char *label,
                  const unsigned char *sealed, size_t size, void *plain);
void vault_wipe(void *data, size_t size);
