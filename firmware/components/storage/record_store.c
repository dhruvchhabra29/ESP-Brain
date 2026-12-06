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
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif

#define MANIFEST_LIMIT 180
#define PATH_LIMIT 160
#define RECOVERY_SCAN_LIMIT 4096

int store_valid_id(const char *id)
{
    return id && strlen(id) == STORE_ID_LENGTH &&
           strspn(id, "0123456789abcdef") == STORE_ID_LENGTH;
}

static int fingerprint(const void *data, size_t size, char hash[STORE_HASH_LENGTH + 1])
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

int store_open(record_store_t *store, const char *trusted_mount)
{
    int written = snprintf(store->records, sizeof(store->records),
                           "%s/esp-brain/v1/records", trusted_mount);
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

static size_t render_manifest(const store_record_t *record, char out[MANIFEST_LIMIT])
{
    return (size_t)snprintf(out, MANIFEST_LIMIT,
                            "{\"schema_version\":1,\"id\":\"%s\",\"size\":%zu,\"sha256\":\"%s\"}\n",
                            record->id, record->size, record->sha256);
}

static void record_path(const record_store_t *store, const char *id, int pending,
                        char out[PATH_LIMIT])
{
    snprintf(out, PATH_LIMIT, "%s/%s%s", store->records, id, pending ? ".pending" : "");
}

static int verify(record_store_t *store, const char *id, int pending, store_record_t *record)
{
    char path[PATH_LIMIT + 16], directory[PATH_LIMIT], manifest[MANIFEST_LIMIT];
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
    int error = read_file(path, manifest, sizeof(manifest), &manifest_size);
    if (error) {
        return error == ENOENT || error == EFBIG ? EILSEQ : error;
    }
    snprintf(path, sizeof(path), "%s/note.md", directory);
    size_t note_size;
    error = read_file(path, store->scratch, sizeof(store->scratch), &note_size);
    if (error) {
        return error == ENOENT || error == EFBIG ? EILSEQ : error;
    }
    if (note_size == 0) {
        return EILSEQ;
    }

    strcpy(record->id, id);
    record->size = note_size;
    error = fingerprint(store->scratch, note_size, record->sha256);
    if (error) {
        return error;
    }
    char expected[MANIFEST_LIMIT];
    size_t expected_size = render_manifest(record, expected);
    return manifest_size == expected_size && memcmp(manifest, expected, manifest_size) == 0
        ? 0 : EILSEQ;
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

int store_save(record_store_t *store, const char *id, const void *data, size_t size,
               store_space_t space, void *context, store_record_t *record, int *replayed)
{
    if (!store_valid_id(id) || !data || size == 0 || size > STORE_NOTE_LIMIT || !space) {
        return EINVAL;
    }
    store_record_t expected = {.size = size};
    strcpy(expected.id, id);
    int error = fingerprint(data, size, expected.sha256);
    if (error) {
        return error;
    }
    *replayed = 1;
    error = verify(store, id, 0, record);
    if (error == 0) {
        return strcmp(expected.sha256, record->sha256) == 0 ? 0 : EEXIST;
    }
    if (error != ENOENT) {
        return error;
    }

    error = verify(store, id, 1, record);
    if (error == 0) {
        if (strcmp(expected.sha256, record->sha256) != 0) {
            return EEXIST;
        }
    } else if (error == ENOENT) {
        uint64_t available;
        error = space(&available, context);
        if (error) {
            return error;
        }
        // Reserve space for the volume plus three worst-case FAT32 allocations.
        if (available < STORE_HEADROOM + 3 * 65536 + size) {
            return ENOSPC;
        }
        char directory[PATH_LIMIT], path[PATH_LIMIT + 16], manifest[MANIFEST_LIMIT];
        record_path(store, id, 1, directory);
        if (mkdir(directory, 0700) != 0) {
            return errno;
        }
        snprintf(path, sizeof(path), "%s/manifest.json", directory);
        size_t manifest_size = render_manifest(&expected, manifest);
        error = write_file(path, manifest, manifest_size);
        if (error) {
            return error;
        }
        snprintf(path, sizeof(path), "%s/note.md", directory);
        error = write_file(path, data, size);
        if (error) {
            return error;
        }
        error = verify(store, id, 1, record);
        if (error) {
            return error;
        }
        *replayed = 0;
    } else {
        return error;
    }

    error = promote(store, id);
    return error ? error : verify(store, id, 0, record);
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

int store_recover(record_store_t *store, store_guard_t guard, void *context,
                  unsigned *recovered, unsigned *retained)
{
    *recovered = *retained = 0;
    DIR *directory = opendir(store->records);
    if (!directory) {
        return errno;
    }

    int error = 0;
    for (unsigned scanned = 0; ; ++scanned) {
        if ((error = guard(context)) != 0 || scanned == RECOVERY_SCAN_LIMIT) {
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
        if (!pending_error) {
            pending_error = promote(store, id);
        }
        if (pending_error == EILSEQ || pending_error == EEXIST) {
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

int store_read(record_store_t *store, const char *id, store_record_t *record,
               store_sink_t sink, void *context)
{
    if (!store_valid_id(id) || !sink) {
        return EINVAL;
    }
    int error = verify(store, id, 0, record);
    return error ? error : sink(store->scratch, record->size, context);
}

int store_export(record_store_t *store, unsigned offset, store_sink_t sink, store_guard_t guard,
                 void *context, unsigned *next, int *more)
{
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
