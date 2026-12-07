#pragma once

#include "esp_err.h"
#include "brain_guard.h"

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
} storage_command_t;

esp_err_t usb_storage_start(void);
esp_err_t usb_storage_submit(storage_command_t command, const char *id, unsigned offset);


typedef struct {
    char project[CONTRIBUTION_ID_LIMIT + 1];
    char topic[CONTRIBUTION_ID_LIMIT + 1];
    char page[CONTRIBUTION_ID_LIMIT + 1];
    int wiki;
} storage_scope_t;

typedef struct {
    storage_scope_t scope;
    char contributor[CONTRIBUTION_ID_LIMIT + 1];
    char source[CONTRIBUTION_ID_LIMIT + 1];
    char title[CONTRIBUTION_TITLE_LIMIT + 1];
    char created[21];
    char evidence[11];
    char parent[STORE_ID_LENGTH + 1];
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
