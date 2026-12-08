#include "record_store.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(ESP_PLATFORM)
#include "mbedtls/sha256.h"
#include "vault_encryption.h"
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif

#define MANIFEST_LIMIT 320
#define PATH_LIMIT 184
#define RECOVERY_SCAN_LIMIT 4096

int store_valid_id(const char *id)
{
    return id && strlen(id) == STORE_ID_LENGTH &&
           strspn(id, "0123456789abcdef") == STORE_ID_LENGTH;
}

int store_sha256(const void *data, size_t size, char hash[STORE_HASH_LENGTH + 1])
{
    unsigned char digest[32];
    static const char hex[] = "0123456789abcdef";
#if defined(ESP_PLATFORM)
    if (mbedtls_sha256(data, size, digest, 0) != 0) {
        return EIO;
    }
#elif defined(__APPLE__)
    CC_SHA256(data, (CC_LONG)size, digest);
#else
    SHA256(data, size, digest);
#endif
    for (size_t i = 0; i < sizeof(digest); ++i) {
        hash[i * 2] = hex[digest[i] >> 4];
        hash[i * 2 + 1] = hex[digest[i] & 15];
    }
    hash[STORE_HASH_LENGTH] = 0;
    return 0;
}

static int ensure_directory(const char *path)
{
    if (mkdir(path, 0700) == 0) {
        return 0;
    }
    if (errno != EEXIST) {
        return errno;
    }
    struct stat entry;
    if (stat(path, &entry) != 0) {
        return errno;
    }
    return S_ISDIR(entry.st_mode) ? 0 : ENOTDIR;
}

static int open_collection(record_store_t *store, const char *trusted_mount,
                           const char *collection, int has_provenance)
{
    store->has_provenance = has_provenance;
#ifdef ESP_PLATFORM
    store->collection = collection;
    store->vault_key = NULL;
#endif
    int written = snprintf(store->records, sizeof(store->records),
                           "%s/esp-brain/%s", trusted_mount, collection);
    if (written < 0 || (size_t)written >= sizeof(store->records)) {
        return ENAMETOOLONG;
    }
    char path[sizeof(store->records)];
    strcpy(path, store->records);
    for (char *part = path + strlen(trusted_mount) + 1; *part; ++part) {
        if (*part == '/') {
            *part = 0;
            int error = ensure_directory(path);
            *part = '/';
            if (error) {
                return error;
            }
        }
    }
    return ensure_directory(path);
}

int store_open(record_store_t *store, const char *trusted_mount)
{
    return open_collection(store, trusted_mount, "v1/records", 0);
}

int store_open_inbox(record_store_t *store, const char *trusted_mount)
{
    return open_collection(store, trusted_mount, "v2/raw/inbox", 1);
}

int store_open_wiki(record_store_t *store, const char *trusted_mount)
{
    return open_collection(store, trusted_mount, "v2/wiki/revisions", 1);
}

int store_open_checkpoints(record_store_t *store, const char *trusted_mount)
{
    return open_collection(store, trusted_mount, "v2/checkpoints", 1);
}

int store_open_jobs(record_store_t *store, const char *trusted_mount)
{
    return open_collection(store, trusted_mount, "v2/jobs", 0);
}

int store_open_cache(record_store_t *store, const char *trusted_mount)
{
    return open_collection(store, trusted_mount, "v2/cache", 1);
}

static int read_file(const char *path, void *data, size_t capacity, size_t *size)
{
    FILE *file = fopen(path, "rb");
    if (!file) {
        return errno;
    }
    *size = fread(data, 1, capacity, file);
    int error = ferror(file) ? EIO : 0;
    if (!error && *size == capacity && fgetc(file) != EOF) {
        error = EFBIG;
    }
    if (ferror(file)) {
        error = EIO;
    }
    if (fclose(file) != 0 && !error) {
        error = errno;
    }
    return error;
}

static int write_file(const char *path, const void *data, size_t size)
{
    FILE *file = fopen(path, "wb");
    if (!file) {
        return errno;
    }
    int error = 0;
    errno = 0;
    if (fwrite(data, 1, size, file) != size || fflush(file) != 0) {
        error = errno ? errno : EIO;
    } else if (fsync(fileno(file)) != 0) {
        error = errno;
    }
    if (fclose(file) != 0 && !error) {
        error = errno;
    }
    return error;
}

static int record_file(record_store_t *store, const char *path, const char *id, const char *name,
                       void *data, size_t capacity, size_t *size, int write)
{
#ifdef ESP_PLATFORM
    if (store->vault_key) {
        char label[128];
        int length = snprintf(label, sizeof(label), "%s/%s/%s", store->collection, id, name);
        if (length < 0 || (size_t)length >= sizeof(label)) {
            return EINVAL;
        }
        size_t sealed_capacity = capacity + VAULT_FILE_OVERHEAD;
        unsigned char *sealed = malloc(sealed_capacity);
        if (!sealed) {
            return ENOMEM;
        }
        int result;
        if (write) {
            result = vault_encrypt(store->vault_key, label, data, capacity, sealed);
            if (!result) {
                result = write_file(path, sealed, sealed_capacity);
            }
        } else {
            size_t sealed_size;
            result = read_file(path, sealed, sealed_capacity, &sealed_size);
            if (!result) {
                result = vault_decrypt(store->vault_key, label, sealed, sealed_size, data);
                if (!result) {
                    *size = sealed_size - VAULT_FILE_OVERHEAD;
                }
            }
        }
        vault_wipe(sealed, sealed_capacity);
        free(sealed);
        return result;
    }
#else
    (void)store;
    (void)id;
    (void)name;
#endif
    return write ? write_file(path, data, capacity) : read_file(path, data, capacity, size);
}

static size_t render_manifest(const store_record_t *record, char out[MANIFEST_LIMIT])
{
    if (record->provenance_size) {
        return (size_t)snprintf(out, MANIFEST_LIMIT,
                                "{\"schema_version\":2,\"id\":\"%s\",\"size\":%zu,\"sha256\":\"%s\","
                                "\"provenance_size\":%zu,\"provenance_sha256\":\"%s\"}\n",
                                record->id, record->size, record->sha256,
                                record->provenance_size, record->provenance_sha256);
    }
    return (size_t)snprintf(out, MANIFEST_LIMIT,
                            "{\"schema_version\":1,\"id\":\"%s\",\"size\":%zu,\"sha256\":\"%s\"}\n",
                            record->id, record->size, record->sha256);
}

static void record_path(const record_store_t *store, const char *id, int pending,
                        char out[PATH_LIMIT])
{
    snprintf(out, PATH_LIMIT, "%s/%s%s", store->records, id, pending ? ".pending" : "");
}

static int valid_hash(const char *hash)
{
    return strspn(hash, "0123456789abcdef") == STORE_HASH_LENGTH &&
           hash[STORE_HASH_LENGTH] == 0;
}

// Only metadata is opened here. Callers can select a project before opening note.md.
static int verify_header(record_store_t *store, const char *id, int pending, store_record_t *record)
{
    char path[PATH_LIMIT + 20], directory[PATH_LIMIT], manifest[MANIFEST_LIMIT];
    record_path(store, id, pending, directory);
    struct stat entry;
    if (stat(directory, &entry) != 0) {
        return errno;
    }
    if (!S_ISDIR(entry.st_mode)) {
        return EILSEQ;
    }

    snprintf(path, sizeof(path), "%s/manifest.json", directory);
    size_t manifest_size;
    int error = record_file(store, path, id, "manifest.json", manifest, sizeof(manifest) - 1, &manifest_size, 0);
    if (error) {
        return error == ENOENT || error == EFBIG ? EILSEQ : error;
    }
    manifest[manifest_size] = 0;
    char prefix[80];
    size_t prefix_size = (size_t)snprintf(prefix, sizeof(prefix),
        "{\"schema_version\":%u,\"id\":\"%s\",\"size\":", store->has_provenance ? 2u : 1u, id);
    if (manifest_size <= prefix_size || memcmp(manifest, prefix, prefix_size) != 0) {
        return EILSEQ;
    }
    errno = 0;
    char *after;
    unsigned long size = strtoul(manifest + prefix_size, &after, 10);
    static const char sha_field[] = ",\"sha256\":\"";
    size_t field_size = sizeof(sha_field) - 1;
    if (errno || !size || size > STORE_NOTE_LIMIT ||
        (size_t)(manifest + manifest_size - after) < field_size + STORE_HASH_LENGTH ||
        memcmp(after, sha_field, field_size) != 0) {
        return EILSEQ;
    }
    memcpy(record->sha256, after + field_size, STORE_HASH_LENGTH);
    record->sha256[STORE_HASH_LENGTH] = 0;
    if (!valid_hash(record->sha256)) {
        return EILSEQ;
    }
    strcpy(record->id, id);
    record->size = size;
    record->provenance_size = 0;
    record->provenance_sha256[0] = 0;
    if (store->has_provenance) {
        snprintf(path, sizeof(path), "%s/provenance.json", directory);
        error = record_file(store, path, id, "provenance.json", store->provenance,
                            sizeof(store->provenance), &record->provenance_size, 0);
        if (error == ENOENT || error == EFBIG || (!error && !record->provenance_size)) {
            return EILSEQ;
        }
        if (error) {
            return error;
        }
        error = store_sha256(store->provenance, record->provenance_size, record->provenance_sha256);
        if (error) {
            return error;
        }
    }
    char expected[MANIFEST_LIMIT];
    size_t expected_size = render_manifest(record, expected);
    return manifest_size == expected_size && memcmp(manifest, expected, manifest_size) == 0
        ? 0 : EILSEQ;
}

static int verify_body(record_store_t *store, int pending, const store_record_t *record)
{
    char path[PATH_LIMIT + 20], directory[PATH_LIMIT];
    record_path(store, record->id, pending, directory);
    snprintf(path, sizeof(path), "%s/note.md", directory);
    size_t size;
    int error = record_file(store, path, record->id, "note.md", store->scratch, sizeof(store->scratch), &size, 0);
    if (error == ENOENT || error == EFBIG || (!error && size != record->size)) {
        return EILSEQ;
    }
    if (error) {
        return error;
    }
    char hash[STORE_HASH_LENGTH + 1];
    error = store_sha256(store->scratch, size, hash);
    return error ? error : (strcmp(hash, record->sha256) == 0 ? 0 : EILSEQ);
}

static int verify(record_store_t *store, const char *id, int pending, store_record_t *record)
{
    int error = verify_header(store, id, pending, record);
    return error ? error : verify_body(store, pending, record);
}

static int promote(record_store_t *store, const char *id)
{
    char pending[PATH_LIMIT], committed[PATH_LIMIT];
    record_path(store, id, 1, pending);
    record_path(store, id, 0, committed);
    struct stat entry;
    if (stat(committed, &entry) == 0) {
        return EEXIST;
    }
    if (errno != ENOENT) {
        return errno;
    }
    return rename(pending, committed) == 0 ? 0 : errno;
}

static int check_guard(store_guard_t guard, void *context)
{
    return guard ? guard(context) : 0;
}

static int finish_pending(record_store_t *store, const char *id, store_guard_t guard,
                          void *context, store_record_t *record)
{
    int error = check_guard(guard, context);
    if (!error) {
        error = promote(store, id);
    }
    if (!error) {
        error = check_guard(guard, context);
    }
    if (!error) {
        error = verify(store, id, 0, record);
    }
    return error ? error : check_guard(guard, context);
}

static int matches(const store_record_t *expected, const store_record_t *actual)
{
    return strcmp(expected->sha256, actual->sha256) == 0 &&
           strcmp(expected->provenance_sha256, actual->provenance_sha256) == 0;
}

int store_save_bundle(record_store_t *store, const char *id, const store_payload_t *payload,
                      store_space_t space, store_guard_t guard, void *context,
                      store_record_t *record, int *replayed)
{
    if (!store_valid_id(id) || !payload || !payload->note || !payload->size ||
        payload->size > STORE_NOTE_LIMIT || !space ||
        payload->provenance_size > STORE_PROVENANCE_LIMIT ||
        (store->has_provenance && (!payload->provenance || !payload->provenance_size)) ||
        (!store->has_provenance && payload->provenance_size)) {
        return EINVAL;
    }
    store_record_t expected = {.size = payload->size, .provenance_size = payload->provenance_size};
    strcpy(expected.id, id);
    int error = check_guard(guard, context);
    if (!error) {
        error = store_sha256(payload->note, payload->size, expected.sha256);
    }
    if (!error && payload->provenance_size) {
        error = store_sha256(payload->provenance, payload->provenance_size, expected.provenance_sha256);
    }
    if (error) {
        return error;
    }
    *replayed = 1;
    error = verify(store, id, 0, record);
    if (error == 0) {
        error = check_guard(guard, context);
        if (error) {
            return error;
        }
        return matches(&expected, record) ? 0 : EEXIST;
    }
    if (error != ENOENT) {
        return error;
    }

    error = check_guard(guard, context);
    if (error) {
        return error;
    }
    error = verify(store, id, 1, record);
    if (error == 0) {
        if (!matches(&expected, record)) {
            return EEXIST;
        }
    } else if (error == ENOENT) {
        uint64_t available;
        error = space(&available, context);
        if (error) {
            return error;
        }
        unsigned allocations = store->has_provenance ? 4 : 3;
        if (available < STORE_HEADROOM + allocations * 65536 + payload->size +
                        payload->provenance_size) {
            return ENOSPC;
        }
        error = check_guard(guard, context);
        if (error) {
            return error;
        }
        char directory[PATH_LIMIT], path[PATH_LIMIT + 20], manifest[MANIFEST_LIMIT];
        record_path(store, id, 1, directory);
        if (mkdir(directory, 0700) != 0) {
            return errno;
        }
        snprintf(path, sizeof(path), "%s/manifest.json", directory);
        size_t manifest_size = render_manifest(&expected, manifest);
        error = check_guard(guard, context);
        if (!error) {
            error = record_file(store, path, id, "manifest.json", manifest, manifest_size, NULL, 1);
        }
        if (error) {
            return error;
        }
        snprintf(path, sizeof(path), "%s/note.md", directory);
        error = check_guard(guard, context);
        if (!error) {
            error = record_file(store, path, id, "note.md", (void *)payload->note, payload->size, NULL, 1);
        }
        if (error) {
            return error;
        }
        if (store->has_provenance) {
            snprintf(path, sizeof(path), "%s/provenance.json", directory);
            error = check_guard(guard, context);
            if (!error) {
                error = record_file(store, path, id, "provenance.json",
                                    (void *)payload->provenance, payload->provenance_size, NULL, 1);
            }
            if (error) {
                return error;
            }
        }
        error = check_guard(guard, context);
        if (!error) {
            error = verify(store, id, 1, record);
        }
        if (error) {
            return error;
        }
        *replayed = 0;
    } else {
        return error;
    }

    return finish_pending(store, id, guard, context, record);
}

int store_save(record_store_t *store, const char *id, const void *data, size_t size,
               store_space_t space, store_guard_t guard, void *context,
               store_record_t *record, int *replayed)
{
    const store_payload_t payload = {.note = data, .size = size};
    return store_save_bundle(store, id, &payload, space, guard, context, record, replayed);
}

static int entry_id(const char *name, const char *suffix, char *id)
{
    if (strlen(name) != STORE_ID_LENGTH + strlen(suffix) ||
        strcmp(name + STORE_ID_LENGTH, suffix) != 0) {
        return 0;
    }
    memcpy(id, name, STORE_ID_LENGTH);
    id[STORE_ID_LENGTH] = 0;
    return store_valid_id(id);
}

int store_list_ids(record_store_t *store, unsigned offset, unsigned limit,
                   store_match_t match, store_guard_t guard, void *context,
                   unsigned *next, int *more)
{
    if (!limit || limit > STORE_SEARCH_SCAN || offset > UINT_MAX - limit || !match) {
        return EINVAL;
    }
    DIR *directory = opendir(store->records);
    if (!directory) {
        return errno;
    }
    *next = offset;
    *more = 0;
    int error;
    unsigned skipped = 0;
    while (!(error = check_guard(guard, context))) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) {
            error = errno;
            break;
        }
        if (skipped < offset) {
            ++skipped;
            continue;
        }
        if (*next - offset == limit) {
            *more = 1;
            break;
        }
        ++*next;
        store_record_t entry_record = {0};
        if (entry_id(entry->d_name, "", entry_record.id)) {
            error = match(&entry_record, context);
            if (error) {
                break;
            }
        }
    }
    if (closedir(directory) != 0 && !error) {
        error = errno;
    }
    return error;
}

int store_recover(record_store_t *store, store_guard_t guard, void *context,
                  unsigned *recovered, unsigned *retained)
{
    *recovered = *retained = 0;
    int error = check_guard(guard, context);
    if (error) {
        return error;
    }
    DIR *directory = opendir(store->records);
    if (!directory) {
        return errno;
    }

    for (unsigned scanned = 0; ; ++scanned) {
        if ((error = check_guard(guard, context)) != 0 || scanned == RECOVERY_SCAN_LIMIT) {
            if (!error) {
                error = EAGAIN;
            }
            break;
        }
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) {
            error = errno;
            break;
        }
        char id[STORE_ID_LENGTH + 1];
        if (!entry_id(entry->d_name, ".pending", id)) {
            continue;
        }
        store_record_t record;
        int pending_error = verify(store, id, 1, &record);
        if (pending_error == EILSEQ) {
            ++*retained;
            continue;
        }
        if (!pending_error) {
            pending_error = finish_pending(store, id, guard, context, &record);
        }
        if (pending_error == EEXIST) {
            ++*retained;
        } else if (pending_error) {
            error = pending_error;
            break;
        } else {
            ++*recovered;
            // Renaming the directory can change FAT iteration order.
            rewinddir(directory);
        }
    }
    if (closedir(directory) != 0 && !error) {
        error = errno;
    }
    return error;
}

int store_inspect_header(record_store_t *store, const char *id, store_record_t *record)
{
    return store_valid_id(id) ? verify_header(store, id, 0, record) : EINVAL;
}

int store_inspect(record_store_t *store, const char *id, store_record_t *record)
{
    return store_valid_id(id) ? verify(store, id, 0, record) : EINVAL;
}

int store_read(record_store_t *store, const char *id, store_record_t *record,
               store_sink_t sink, void *context)
{
    if (!store_valid_id(id) || !sink) {
        return EINVAL;
    }
    int error = verify(store, id, 0, record);
    return error ? error : sink(store->scratch, record->size, context);
}

int store_read_provenance(record_store_t *store, const char *id, store_record_t *record,
                          store_sink_t sink, void *context)
{
    if (!store->has_provenance || !store_valid_id(id) || !sink) {
        return EINVAL;
    }
    int error = verify(store, id, 0, record);
    return error ? error : sink(store->provenance, record->provenance_size, context);
}

int store_read_visible(record_store_t *store, const char *id, int metadata_only,
                       store_select_t select, store_sink_t sink, void *context)
{
    if (!store->has_provenance || !store_valid_id(id) || !select || !sink) {
        return EINVAL;
    }
    store_record_t record;
    int error = verify_header(store, id, 0, &record);
    if (error == EILSEQ || (!error && select(&record, store->provenance, record.provenance_size, context) <= 0)) {
        return ENOENT;
    }
    if (error) {
        return error;
    }
    if (metadata_only) {
        return sink(store->provenance, record.provenance_size, context);
    }
    error = verify_body(store, 0, &record);
    return error ? error : sink(store->scratch, record.size, context);
}

int store_export(record_store_t *store, unsigned offset, store_sink_t sink, store_guard_t guard,
                 void *context, unsigned *next, int *more)
{
    if (store->has_provenance) {
        return ENOTSUP;
    }
    if (!sink || offset > UINT_MAX - STORE_EXPORT_PAGE) {
        return EINVAL;
    }
    *next = offset;
    *more = 0;
    DIR *directory = opendir(store->records);
    if (!directory) {
        return errno;
    }

    static const char header[] = "ESP-BRAIN-EXPORT 1\n";
    int error = sink(header, sizeof(header) - 1, context);
    unsigned skipped = 0;
    while (!error) {
        if (guard && (error = guard(context)) != 0) {
            break;
        }
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) {
            error = errno;
            break;
        }
        char id[STORE_ID_LENGTH + 1];
        if (!entry_id(entry->d_name, "", id)) {
            continue;
        }
        if (skipped < offset) {
            ++skipped;
            continue;
        }
        if (*next - offset == STORE_EXPORT_PAGE) {
            *more = 1;
            break;
        }
        store_record_t record;
        error = verify(store, id, 0, &record);
        if (!error) {
            char manifest[MANIFEST_LIMIT];
            size_t bytes = render_manifest(&record, manifest);
            error = sink(manifest, bytes, context);
        }
        if (!error) {
            error = sink(store->scratch, record.size, context);
        }
        if (!error) {
            error = sink("\n", 1, context);
        }
        if (!error) {
            ++*next;
        }
    }
    if (closedir(directory) != 0 && !error) {
        error = errno;
    }
    return error;
}

static unsigned char fold_ascii(unsigned char byte)
{
    return byte >= 'A' && byte <= 'Z' ? byte + ('a' - 'A') : byte;
}

int store_valid_keyword(const char *word)
{
    if (!word) {
        return 0;
    }
    size_t length = strnlen(word, STORE_ID_LENGTH + 1);
    return length && length <= STORE_ID_LENGTH &&
           strspn(word, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == length;
}

static int contains_word(const unsigned char *bytes, size_t length, const char *keyword)
{
    size_t count = strlen(keyword);
    for (size_t i = 0; i + count <= length; ++i) {
        size_t j = 0;
        while (j < count && fold_ascii(bytes[i + j]) == fold_ascii((unsigned char)keyword[j])) {
            ++j;
        }
        if (j == count) {
            return 1;
        }
    }
    return 0;
}

static int find_page(record_store_t *store, const char *keyword, unsigned offset,
                     store_select_t select, store_match_t match, store_guard_t guard,
                     void *context, unsigned *next, int *more, int protected)
{
    if ((keyword && !store_valid_keyword(keyword)) || !match || offset > UINT_MAX - STORE_SEARCH_SCAN) {
        return EINVAL;
    }
    *next = offset;
    *more = 0;
    DIR *directory = opendir(store->records);
    if (!directory) {
        return errno;
    }

    int error = 0;
    unsigned skipped = 0, hits = 0;
    while ((error = check_guard(guard, context)) == 0) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) {
            error = errno;
            break;
        }
        if (skipped < offset) {
            ++skipped;
            continue;
        }
        if (*next - offset == STORE_SEARCH_SCAN || hits == STORE_SEARCH_HITS) {
            *more = 1;
            break;
        }
        ++*next;
        char id[STORE_ID_LENGTH + 1];
        if (!entry_id(entry->d_name, "", id)) {
            continue;
        }
        store_record_t record;
        error = verify_header(store, id, 0, &record);
        if (protected && (error == EILSEQ || error == ENOENT)) {
            continue;
        }
        if (error) {
            break;
        }
        if (select) {
            int selected = select(&record, store->provenance, record.provenance_size, context);
            if (selected < 0 && !protected) {
                error = -selected;
                break;
            }
            if (selected <= 0) {
                continue;
            }
        }
        error = verify_body(store, 0, &record);
        if (error) {
            break;
        }
        if (!keyword || contains_word(store->scratch, record.size, keyword)) {
            error = match(&record, context);
            if (error) {
                break;
            }
            ++hits;
        }
    }
    if (closedir(directory) != 0 && !error) {
        error = errno;
    }
    return error;
}


int store_find_filtered(record_store_t *store, const char *keyword, unsigned offset,
                        store_select_t select, store_match_t match, store_guard_t guard,
                        void *context, unsigned *next, int *more)
{
    return find_page(store, keyword, offset, select, match, guard, context, next, more, 0);
}

int store_find_visible_page(record_store_t *store, const char *keyword, unsigned offset,
                            store_select_t select, store_match_t match, store_guard_t guard,
                            void *context, unsigned *next, int *more)
{
    if (!store->has_provenance || !select) {
        return EINVAL;
    }
    return find_page(store, keyword, offset, select, match, guard, context, next, more, 1);
}

int store_find_visible(record_store_t *store, const char *keyword, store_select_t select,
                       store_match_t match, store_guard_t guard, void *context)
{
    unsigned next;
    int more;
    return store_find_visible_page(store, keyword, 0, select, match, guard, context, &next, &more);
}

int store_find_keyword(record_store_t *store, const char *keyword, unsigned offset,
                       store_match_t match, store_guard_t guard, void *context,
                       unsigned *next, int *more)
{
    if (!keyword) {
        return EINVAL;
    }
    return store_find_filtered(store, keyword, offset, NULL, match, guard, context, next, more);
}
