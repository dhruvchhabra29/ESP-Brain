#pragma once

#include "esp_err.h"
#include "brain_context.h"
#include "brain_guard.h"
#include "vault_encryption.h"

typedef enum {
    STORAGE_STATUS,
    STORAGE_SAVE_DEMO,
    STORAGE_READ,
    STORAGE_EXPORT,
    STORAGE_EJECT,
    STORAGE_MOUNT,
    STORAGE_INBOX_DEMO,
    STORAGE_INBOX_READ,
    STORAGE_INBOX_PROVENANCE,
    STORAGE_INBOX_FIND,
    STORAGE_VAULT_FIND,
    STORAGE_INDEX,
    STORAGE_DUPLICATE,
    STORAGE_INBOX_ADD,
    STORAGE_WIKI_ADD,
    STORAGE_WIKI_READ,
    STORAGE_WIKI_PROVENANCE,
    STORAGE_WIKI_HEAD,
    STORAGE_CLIENT_GRANT,
    STORAGE_CLIENT_REVOKE,
    STORAGE_CLIENT_READ,
    STORAGE_CLIENT_META,
    STORAGE_CLIENT_FIND,
    STORAGE_CLIENT_CONTEXT,
    STORAGE_CLIENT_CHECKPOINT,
    STORAGE_CLIENT_RESTORE,
    STORAGE_CLIENT_ADD,
    STORAGE_KEEPER_STATUS,
    STORAGE_KEEPER_PREPARE,
    STORAGE_KEEPER_REVIEW,
    STORAGE_KEEPER_APPROVE,
    STORAGE_KEEPER_APPLY,
    STORAGE_HEALTH,
    STORAGE_CACHE_ADD,
    STORAGE_CLIENT_CACHE,
    STORAGE_ACCESS,
    STORAGE_PROVIDER,
    STORAGE_UNLOCK,
    STORAGE_VAULT_POLICY,
} storage_command_t;

typedef enum {
    VAULT_POLICY_STATUS,
    VAULT_POLICY_ALLOW_PLAINTEXT,
    VAULT_POLICY_REQUIRE_SEALED,
} storage_vault_policy_t;

esp_err_t usb_storage_start(void);
unsigned usb_storage_stack_free(void);
esp_err_t usb_storage_submit(storage_command_t command, const char *id, unsigned offset);
esp_err_t usb_storage_approve(const char *id, const char *digest);
int usb_storage_unlock(const unsigned char key[VAULT_KEY_SIZE]);


typedef struct {
    char project[CONTRIBUTION_ID_LIMIT + 1];
    char topic[CONTRIBUTION_ID_LIMIT + 1];
    char page[CONTRIBUTION_ID_LIMIT + 1];
    int wiki;
    unsigned budget;
    int json;
    int history;
    int hybrid;
    int vector;
    int exact_source;
    char from_date[11];
    char to_date[11];
} storage_scope_t;

typedef struct {
    uint32_t parse_us, frame_us;
    storage_scope_t scope;
    guard_client_t client;
    char contributor[CONTRIBUTION_ID_LIMIT + 1];
    char source[CONTRIBUTION_ID_LIMIT + 1];
    char title[CONTRIBUTION_TITLE_LIMIT + 1];
    char created[21];
    char evidence[11];
    char parent[STORE_ID_LENGTH + 1];
    char model[96];
    size_t size;
    unsigned char body[STORE_NOTE_LIMIT];
} storage_upload_t;

esp_err_t usb_storage_submit_scoped(storage_command_t command, const char *value, unsigned offset,
                                   const storage_scope_t *scope);
storage_upload_t *usb_storage_begin_upload(void);
void usb_storage_cancel_upload(void);
esp_err_t usb_storage_finish_upload(storage_command_t command);

esp_err_t usb_storage_submit_client(storage_command_t command, const guard_client_t *client,
                                    const storage_scope_t *scope, const char *value);
