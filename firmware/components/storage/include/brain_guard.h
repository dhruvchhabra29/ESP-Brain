#pragma once

#include "contribution.h"

#define GUARD_CLIENTS 8
#define GUARD_CREDENTIAL_LENGTH 64
#define GUARD_DB_VERSION 1

typedef enum {
    GUARD_READ = 1,
    GUARD_CONTRIBUTE = 2,
    GUARD_MAINTAIN = 4,
    GUARD_ADMIN = 8,
} guard_permission_t;

typedef struct {
    char client[CONTRIBUTION_ID_LIMIT + 1];
    char project[CONTRIBUTION_ID_LIMIT + 1];
    char digest[STORE_HASH_LENGTH + 1];
    uint8_t permissions;
} guard_client_t;

typedef struct {
    uint32_t version;
    guard_client_t clients[GUARD_CLIENTS];
} guard_db_t;

uint8_t guard_role(const char *role);
int guard_valid_hex(const char *hex);
int guard_digest(const char *credential, char digest[STORE_HASH_LENGTH + 1]);
int guard_validate_db(const guard_db_t *db);
int guard_grant(guard_db_t *db, const guard_client_t *grant);
int guard_revoke(guard_db_t *db, const char *client);
// EBADF means invalid credentials. EACCES means authenticated but outside scope.
int guard_authorize(const guard_db_t *db, const char *client, const char *digest,
                    const char *project, guard_permission_t permission);
