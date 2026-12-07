#include "brain_guard.h"

#include <errno.h>
#include <string.h>

uint8_t guard_role(const char *role)
{
    if (!role) {
        return 0;
    }
    if (strcmp(role, "read") == 0) {
        return GUARD_READ;
    }
    if (strcmp(role, "contribute") == 0) {
        return GUARD_CONTRIBUTE;
    }
    if (strcmp(role, "read-contribute") == 0) {
        return GUARD_READ | GUARD_CONTRIBUTE;
    }
    if (strcmp(role, "maintain") == 0) {
        return GUARD_READ | GUARD_MAINTAIN;
    }
    if (strcmp(role, "admin") == 0) {
        return GUARD_READ | GUARD_CONTRIBUTE | GUARD_MAINTAIN | GUARD_ADMIN;
    }
    return 0;
}

int guard_valid_hex(const char *hex)
{
    return hex && strnlen(hex, GUARD_CREDENTIAL_LENGTH + 1) == GUARD_CREDENTIAL_LENGTH &&
           strspn(hex, "0123456789abcdef") == GUARD_CREDENTIAL_LENGTH;
}

int guard_digest(const char *credential, char digest[STORE_HASH_LENGTH + 1])
{
    if (!guard_valid_hex(credential)) {
        return EINVAL;
    }
    return store_sha256(credential, GUARD_CREDENTIAL_LENGTH, digest);
}

static int valid_client(const guard_client_t *client)
{
    const uint8_t mask = GUARD_READ | GUARD_CONTRIBUTE | GUARD_MAINTAIN | GUARD_ADMIN;
    return contribution_valid_identifier(client->client) &&
           contribution_valid_identifier(client->project) &&
           guard_valid_hex(client->digest) && client->permissions && !(client->permissions & ~mask);
}

int guard_validate_db(const guard_db_t *db)
{
    if (db->version != GUARD_DB_VERSION) {
        return EILSEQ;
    }
    for (unsigned i = 0; i < GUARD_CLIENTS; ++i) {
        const guard_client_t *entry = &db->clients[i];
        if (!entry->client[0]) {
            continue;
        }
        if (!valid_client(entry)) {
            return EILSEQ;
        }
        for (unsigned j = 0; j < i; ++j) {
            const guard_client_t *other = &db->clients[j];
            if (other->client[0] && (strcmp(other->client, entry->client) == 0 ||
                                     strcmp(other->digest, entry->digest) == 0)) {
                return EILSEQ;
            }
        }
    }
    return 0;
}

int guard_grant(guard_db_t *db, const guard_client_t *grant)
{
    if (db->version != GUARD_DB_VERSION || !valid_client(grant)) {
        return EINVAL;
    }
    guard_client_t *existing = NULL, *available = NULL;
    for (unsigned i = 0; i < GUARD_CLIENTS; ++i) {
        guard_client_t *entry = &db->clients[i];
        if (!entry->client[0]) {
            if (!available) {
                available = entry;
            }
            continue;
        }
        if (strcmp(entry->client, grant->client) == 0) {
            existing = entry;
        } else if (strcmp(entry->digest, grant->digest) == 0) {
            return EEXIST;
        }
    }
    guard_client_t *target = existing ? existing : available;
    if (!target) {
        return ENOSPC;
    }
    *target = *grant;
    return 0;
}

int guard_revoke(guard_db_t *db, const char *client)
{
    if (db->version != GUARD_DB_VERSION || !contribution_valid_identifier(client)) {
        return EINVAL;
    }
    for (unsigned i = 0; i < GUARD_CLIENTS; ++i) {
        if (strcmp(db->clients[i].client, client) == 0) {
            memset(&db->clients[i], 0, sizeof(db->clients[i]));
            return 0;
        }
    }
    return ENOENT;
}

static int digest_equal(const char *left, const char *right)
{
    unsigned difference = 0;
    for (unsigned i = 0; i < STORE_HASH_LENGTH; ++i) {
        difference |= (unsigned char)left[i] ^ (unsigned char)right[i];
    }
    return difference == 0;
}

int guard_authorize(const guard_db_t *db, const char *client, const char *digest,
                    const char *project, guard_permission_t permission)
{
    if (db->version != GUARD_DB_VERSION || !contribution_valid_identifier(client) ||
        !guard_valid_hex(digest)) {
        return EBADF;
    }
    for (unsigned i = 0; i < GUARD_CLIENTS; ++i) {
        const guard_client_t *entry = &db->clients[i];
        if (strcmp(entry->client, client) != 0) {
            continue;
        }
        if (!digest_equal(entry->digest, digest)) {
            return EBADF;
        }
        return project && strcmp(entry->project, project) == 0 &&
               (entry->permissions & permission) == permission ? 0 : EACCES;
    }
    return EBADF;
}
