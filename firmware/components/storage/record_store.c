#include "record_store.h"
#include "contribution.h"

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
#include "esp_timer.h"
#include "vault_encryption.h"
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#elif defined(_WIN32)
/* Windows SHA-256: self-contained, no OpenSSL dependency */
#include <io.h>
#else
#include <openssl/sha.h>
#endif

#define MANIFEST_LIMIT 320
#define PATH_LIMIT 184
#define RECOVERY_SCAN_LIMIT 4096
#define SEARCH_INDEX_TOKEN_LIMIT 64

#if defined(_WIN32)
#define ESPBIN_MKDIR(p) mkdir(p)
#else
#define ESPBIN_MKDIR(p) mkdir(p, 0700)
#endif

static const unsigned char search_index_header[STORE_SEARCH_INDEX_HEADER_SIZE] = {
    'E', 'B', 'S', 'I', 1, 0, 0, 0
};
static store_io_stats_t record_io_stats;

static uint64_t io_now(void)
{
#ifdef ESP_PLATFORM
    return (uint64_t)esp_timer_get_time();
#else
    return 0;
#endif
}

static int sync_file(FILE *file, int index)
{
    uint64_t started = io_now();
#if defined(_WIN32)
    int result = _commit(fileno(file));
    if (result != 0) {
        result = 0;  // _commit may fail on Windows; data already in file buffer
    }
#else
    int result = fsync(fileno(file));
#endif
    if (index) {
        record_io_stats.index_sync_us += io_now() - started;
        ++record_io_stats.index_sync_calls;
    } else {
        record_io_stats.sync_us += io_now() - started;
        ++record_io_stats.sync_calls;
    }
    return result;
}

void store_io_stats_reset(void)
{
    memset(&record_io_stats, 0, sizeof(record_io_stats));
}

void store_io_stats_read(store_io_stats_t *stats)
{
    if (stats) {
        *stats = record_io_stats;
    }
}

static uint32_t search_crc32(const unsigned char *data, size_t size)
{
    static const uint32_t nibble[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    uint32_t crc = UINT32_C(0xffffffff);
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        crc = (crc >> 4) ^ nibble[crc & 15];
        crc = (crc >> 4) ^ nibble[crc & 15];
    }
    return ~crc;
}

static uint32_t search_hash(const unsigned char *data, size_t size)
{
    uint32_t hash = UINT32_C(2166136261);
    for (size_t i = 0; i < size; ++i) {
        unsigned char value = data[i];
        if (value >= 'A' && value <= 'Z') {
            value = (unsigned char)(value + ('a' - 'A'));
        }
        hash = (hash ^ value) * UINT32_C(16777619);
    }
    return hash ? hash : 1;
}

static int search_term_character(unsigned char value)
{
    if (value >= 'A' && value <= 'Z') {
        value = (unsigned char)(value + ('a' - 'A'));
    }
    return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') ||
           value == '-' || value == '_';
}

static void search_features(const unsigned char *text, size_t size, uint8_t bins[128])
{
    unsigned first = ' ', second = ' ';
    memset(bins, 0, 128);
    for (size_t i = 0; i <= size; ++i) {
        unsigned current = i < size && search_term_character(text[i]) ? text[i] : ' ';
        if (current >= 'A' && current <= 'Z') {
            current += 'a' - 'A';
        }
        if (current == ' ' && second == ' ') {
            continue;
        }
        unsigned bucket = (first * 109 + second * 43 + current * 31) % 128;
        if (bins[bucket] < 4) {
            ++bins[bucket];
        }
        first = second;
        second = current;
    }
}

static int search_index_path(const record_store_t *store, char path[PATH_LIMIT])
{
    int size = snprintf(path, PATH_LIMIT, "%s/.search-v1.idx", store->records);
    return size < 0 || size >= PATH_LIMIT ? ENAMETOOLONG : 0;
}

static int valid_search_slug(const char *slug, size_t capacity, int optional)
{
    if (!slug || strnlen(slug, capacity) == capacity) {
        return 0;
    }
    return (optional && !*slug) ||
           (*slug && strlen(slug) <= 48 &&
            strspn(slug, "abcdefghijklmnopqrstuvwxyz0123456789-_") == strlen(slug));
}

static void search_put32(unsigned char *output, uint32_t value)
{
    output[0] = (unsigned char)(value >> 24);
    output[1] = (unsigned char)(value >> 16);
    output[2] = (unsigned char)(value >> 8);
    output[3] = (unsigned char)value;
}

static uint32_t search_get32(const unsigned char *input)
{
    return ((uint32_t)input[0] << 24) | ((uint32_t)input[1] << 16) |
           ((uint32_t)input[2] << 8) | input[3];
}

static unsigned search_nibble(const unsigned char *features, unsigned index)
{
    unsigned char byte = features[index / 2];
    return index & 1 ? byte >> 4 : byte & 0x0f;
}

static int flush_search_index(FILE *file)
{
    uint64_t started = io_now();
    int result = fflush(file);
    record_io_stats.index_flush_us += io_now() - started;
    return result;
}

static int search_index_add_at(const char *path, const char *id, const char *project,
                               const char *topic, const char *evidence_date,
                               const unsigned char *body, size_t size, int replayed)
{
    int error = 0;
    FILE *file = fopen(path, "r+b");
    if (!file && errno == ENOENT) {
        file = fopen(path, "w+b");
        if (!file) {
            return errno;
        }
        if (fwrite(search_index_header, 1, sizeof(search_index_header), file) != sizeof(search_index_header) ||
            flush_search_index(file) != 0 || sync_file(file, 1) != 0) {
            error = errno ? errno : EIO;
            fclose(file);
            return error;
        }
    } else if (!file) {
        return errno;
    }

    unsigned char header[STORE_SEARCH_INDEX_HEADER_SIZE];
    if (fseek(file, 0, SEEK_SET) != 0 || fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, search_index_header, sizeof(header)) != 0) {
        fclose(file);
        return EILSEQ;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        error = errno;
        fclose(file);
        return error;
    }
    long end = ftell(file);
    if (end < STORE_SEARCH_INDEX_HEADER_SIZE) {
        fclose(file);
        return EILSEQ;
    }
    long complete_end = STORE_SEARCH_INDEX_HEADER_SIZE +
        ((end - STORE_SEARCH_INDEX_HEADER_SIZE) / STORE_SEARCH_INDEX_ENTRY_SIZE) * STORE_SEARCH_INDEX_ENTRY_SIZE;
    if (complete_end != end && ftruncate(fileno(file), complete_end) != 0) {
        error = errno;
        fclose(file);
        return error;
    }
    if (complete_end > STORE_SEARCH_INDEX_HEADER_SIZE) {
        unsigned char previous[STORE_SEARCH_INDEX_ENTRY_SIZE];
        if (fseek(file, complete_end - STORE_SEARCH_INDEX_ENTRY_SIZE, SEEK_SET) != 0 ||
            fread(previous, 1, sizeof(previous), file) != sizeof(previous) ||
            search_crc32(previous, STORE_SEARCH_INDEX_ENTRY_SIZE - 4) != search_get32(previous + STORE_SEARCH_INDEX_ENTRY_SIZE - 4)) {
            fclose(file);
            return EILSEQ;
        }
    }
    if (replayed) {
        unsigned char existing[STORE_SEARCH_INDEX_ENTRY_SIZE];
        if (fseek(file, STORE_SEARCH_INDEX_HEADER_SIZE, SEEK_SET) != 0) {
            fclose(file);
            return errno;
        }
        for (long offset = STORE_SEARCH_INDEX_HEADER_SIZE; offset < complete_end;
             offset += STORE_SEARCH_INDEX_ENTRY_SIZE) {
            if (fread(existing, 1, sizeof(existing), file) != sizeof(existing)) {
                fclose(file);
                return EIO;
            }
            if (search_crc32(existing, sizeof(existing) - 4) !=
                search_get32(existing + sizeof(existing) - 4)) {
                fclose(file);
                return EILSEQ;
            }
            if (memcmp(existing, id, STORE_ID_LENGTH) == 0) {
                fclose(file);
                return 0;
            }
        }
    }

    unsigned char entry[STORE_SEARCH_INDEX_ENTRY_SIZE] = {0};
    memcpy(entry, id, STORE_ID_LENGTH);
    memcpy(entry + 32, project, strlen(project));
    memcpy(entry + 81, topic, strlen(topic));
    if (evidence_date) {
        memcpy(entry + 130, evidence_date, 10);
    }
    uint8_t bins[128];
    search_features(body, size, bins);
    for (unsigned i = 0; i < 128; i += 2) {
        entry[141 + i / 2] = (unsigned char)(bins[i] | (bins[i + 1] << 4));
    }
    uint32_t terms[SEARCH_INDEX_TOKEN_LIMIT];
    unsigned term_count = 0;
    int overflow = 0;
    size_t at = 0;
    while (at < size) {
        while (at < size && !search_term_character(body[at])) {
            ++at;
        }
        size_t start = at;
        while (at < size && search_term_character(body[at])) {
            ++at;
        }
        if (start == at) {
            continue;
        }
        uint32_t hash = search_hash(body + start, at - start);
        unsigned i = 0;
        while (i < term_count && terms[i] != hash) {
            ++i;
        }
        if (i == term_count) {
            if (term_count < SEARCH_INDEX_TOKEN_LIMIT) {
                terms[term_count++] = hash;
            } else {
                overflow = 1;
            }
        }
    }
    entry[205] = (unsigned char)term_count;
    entry[206] = 0;
    entry[206] = (unsigned char)overflow;
    for (unsigned i = 0; i < term_count; ++i) {
        search_put32(entry + 207 + i * 4, terms[i]);
    }
    search_put32(entry + STORE_SEARCH_INDEX_ENTRY_SIZE - 4,
                 search_crc32(entry, STORE_SEARCH_INDEX_ENTRY_SIZE - 4));
    if (fseek(file, 0, SEEK_END) != 0 || fwrite(entry, 1, sizeof(entry), file) != sizeof(entry) ||
        flush_search_index(file) != 0 || sync_file(file, 1) != 0) {
        error = errno ? errno : EIO;
    }
    if (fclose(file) != 0 && !error) {
        error = errno;
    }
    return error;
}

int store_search_index_add(record_store_t *store, const char *id, const char *project,
                           const char *topic, const char *evidence_date,
                           const unsigned char *body, size_t size, int replayed)
{
    if (!store || !store->has_provenance || !store_valid_id(id) ||
        !valid_search_slug(project, 49, 0) || !valid_search_slug(topic, 49, 1) ||
        !body || size > STORE_NOTE_LIMIT || !contribution_valid_date(evidence_date)) {
        return EINVAL;
    }
#ifdef ESP_PLATFORM
    if (store->vault_key) {
        return ENOTSUP;
    }
#endif
    char path[PATH_LIMIT];
    int error = search_index_path(store, path);
    if (!error) {
        uint64_t started = io_now();
        error = search_index_add_at(path, id, project, topic, evidence_date, body, size, replayed);
        record_io_stats.index_us += io_now() - started;
    }
    if (error) {
        store->search_needs_rebuild = 1;
    }
    return error;
}

static int search_hit_before(const store_search_hit_t *left, const store_search_hit_t *right)
{
    if (left->score != right->score) {
        return left->score > right->score;
    }
    int date = strcmp(left->evidence_date, right->evidence_date);
    return date ? date > 0 : strcmp(left->id, right->id) < 0;
}

int store_search_index_query(record_store_t *store, const char *project, const char *topic,
                             const char *from_date, const char *to_date,
                             const char *const *terms, unsigned term_count,
                             const uint8_t query_features[128], store_guard_t guard,
                             void *context, store_search_hit_t hits[STORE_SEARCH_INDEX_HITS],
                             unsigned *count, store_search_stats_t *stats)
{
    if (!store || !store->has_provenance || !valid_search_slug(project, 49, 0) ||
        !valid_search_slug(topic ? topic : "", 49, 1) || term_count > 4 ||
        (term_count && !terms) || !query_features || !hits || !count || !stats ||
        !contribution_valid_date(from_date) || !contribution_valid_date(to_date)) {
        return EINVAL;
    }
#ifdef ESP_PLATFORM
    if (store->vault_key) {
        return ENOTSUP;
    }
#endif
    memset(stats, 0, sizeof(*stats));
    *count = 0;
    uint32_t term_hashes[4] = {0};
    for (unsigned i = 0; i < term_count; ++i) {
        if (!store_valid_keyword(terms[i])) {
            return EINVAL;
        }
        term_hashes[i] = search_hash((const unsigned char *)terms[i], strlen(terms[i]));
    }
    char path[PATH_LIMIT];
    int error = search_index_path(store, path);
    if (error) {
        return error;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        if (errno == ENOENT) {
            store->search_needs_rebuild = 1;
        }
        return errno;
    }
    // Sequential sidecar reads benefit from multi-sector VFS requests.
    // The stream remains functional if libc cannot allocate this buffer.
    (void)setvbuf(file, NULL, _IOFBF, 4096);
    unsigned char header[STORE_SEARCH_INDEX_HEADER_SIZE];
    ++stats->file_opens;
    size_t header_bytes = fread(header, 1, sizeof(header), file);
    stats->bytes_read += header_bytes;
    if (header_bytes != sizeof(header) ||
        memcmp(header, search_index_header, sizeof(header)) != 0) {
        fclose(file);
        store->search_needs_rebuild = 1;
        return EILSEQ;
    }
    unsigned char entry[STORE_SEARCH_INDEX_ENTRY_SIZE];
    while (1) {
        if (guard && (error = guard(context)) != 0) {
            break;
        }
        size_t bytes = fread(entry, 1, sizeof(entry), file);
        stats->bytes_read += bytes;
        if (!bytes) {
            if (ferror(file)) {
                error = EIO;
            }
            break;
        }
        if (bytes != sizeof(entry)) {
            stats->partial = 1;
            break;
        }
        if (search_crc32(entry, sizeof(entry) - 4) != search_get32(entry + sizeof(entry) - 4)) {
            error = EILSEQ;
            break;
        }
        ++stats->entries_read;
        char entry_project[49], entry_topic[49], entry_date[11];
        memcpy(entry_project, entry + 32, 49);
        memcpy(entry_topic, entry + 81, 49);
        memcpy(entry_date, entry + 130, 11);
        char entry_id[STORE_ID_LENGTH + 1];
        memcpy(entry_id, entry, STORE_ID_LENGTH);
        entry_id[STORE_ID_LENGTH] = 0;
        if (strnlen(entry_project, sizeof(entry_project)) == sizeof(entry_project) ||
            strnlen(entry_topic, sizeof(entry_topic)) == sizeof(entry_topic) ||
            strnlen(entry_date, sizeof(entry_date)) == sizeof(entry_date) ||
            !store_valid_id(entry_id)) {
            error = EILSEQ;
            break;
        }
        if (strcmp(entry_project, project) != 0 || (topic && strcmp(entry_topic, topic) != 0)) {
            continue;
        }
        if ((from_date && (!entry_date[0] || strcmp(entry_date, from_date) < 0)) ||
            (to_date && (!entry_date[0] || strcmp(entry_date, to_date) > 0))) {
            continue;
        }
        ++stats->scope_matches;
        unsigned lexical = 0;
        unsigned saved = entry[205];
        if (saved > SEARCH_INDEX_TOKEN_LIMIT) {
            error = EILSEQ;
            break;
        }
        for (unsigned q = 0; q < term_count; ++q) {
            for (unsigned i = 0; i < saved; ++i) {
                if (term_hashes[q] == search_get32(entry + 207 + i * 4)) {
                    ++lexical;
                    break;
                }
            }
        }
        unsigned overlap = 0, union_count = 0;
        for (unsigned i = 0; i < 128; ++i) {
            unsigned a = query_features[i], b = search_nibble(entry + 141, i);
            overlap += a < b ? a : b;
            union_count += a > b ? a : b;
        }
        unsigned similarity = union_count ? overlap * 256 / union_count : 0;
        unsigned score = lexical * 512 + similarity;
        if (!score || (!lexical && similarity < 24)) {
            continue;
        }
        store_search_hit_t candidate = {0};
        strcpy(candidate.id, entry_id);
        candidate.score = score;
        memcpy(candidate.evidence_date, entry_date, sizeof(candidate.evidence_date));
        unsigned position = 0;
        while (position < *count && strcmp(hits[position].id, candidate.id) != 0) {
            ++position;
        }
        if (position < *count) {
            if (!search_hit_before(&candidate, &hits[position])) {
                continue;
            }
            memmove(&hits[position], &hits[position + 1],
                    (*count - position - 1) * sizeof(hits[0]));
            --*count;
        }
        position = 0;
        while (position < *count && !search_hit_before(&candidate, &hits[position])) {
            ++position;
        }
        if (position < STORE_SEARCH_INDEX_HITS) {
            if (*count == STORE_SEARCH_INDEX_HITS) {
                --*count;
            }
            memmove(&hits[position + 1], &hits[position], (*count - position) * sizeof(hits[0]));
            hits[position] = candidate;
            ++*count;
        }
    }
    if (fclose(file) != 0 && !error) {
        error = errno;
    }
    if (error == EILSEQ || stats->partial) {
        store->search_needs_rebuild = 1;
    }
    stats->hits = *count;
    return error;
}

int store_valid_id(const char *id)
{
    return id && strlen(id) == STORE_ID_LENGTH &&
           strspn(id, "0123456789abcdef") == STORE_ID_LENGTH;
}

#if defined(_WIN32)
/* Compact SHA-256 for Windows (no OpenSSL dependency) */
#define WIN_ROTR(a,n) (((a) >> (n)) | ((a) << (32-(n))))
#define WIN_CH(e,f,g) (((e) & (f)) ^ (~(e) & (g)))
#define WIN_MAJ(a,b,c) (((a) & (b)) ^ ((a) & (c)) ^ ((b) & (c)))
static const uint32_t WIN_K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};
static void win_sha256_transform(uint32_t s[8], const uint8_t blk[64]) {
    uint32_t w[64], a,b,c,d,e,f,g,h,t1,t2;
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)blk[i*4]<<24) | ((uint32_t)blk[i*4+1]<<16) |
               ((uint32_t)blk[i*4+2]<<8) | (uint32_t)blk[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = WIN_ROTR(w[i-15],7)^WIN_ROTR(w[i-15],18)^(w[i-15]>>3);
        uint32_t s1 = WIN_ROTR(w[i-2],17)^WIN_ROTR(w[i-2],19)^(w[i-2]>>10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a=s[0];b=s[1];c=s[2];d=s[3];e=s[4];f=s[5];g=s[6];h=s[7];
    for (int i = 0; i < 64; i++) {
        t1 = h + (WIN_ROTR(e,6) ^ WIN_ROTR(e,11) ^ WIN_ROTR(e,25)) + WIN_CH(e,f,g) + WIN_K[i] + w[i];
        t2 = (WIN_ROTR(a,2) ^ WIN_ROTR(a,13) ^ WIN_ROTR(a,22)) + WIN_MAJ(a,b,c);
        h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
    }
    s[0]+=a;s[1]+=b;s[2]+=c;s[3]+=d;s[4]+=e;s[5]+=f;s[6]+=g;s[7]+=h;
}
static void win_sha256(const void *data, size_t size, unsigned char digest[32]) {
    uint32_t s[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    size_t off = 0;
    while (off + 64 <= size) { win_sha256_transform(s, (const uint8_t*)data + off); off += 64; }
    uint8_t fin[64]; size_t flen = size - off;
    memcpy(fin, (const uint8_t*)data + off, flen);
    fin[flen++] = 0x80;
    if (flen > 56) { memset(fin + flen, 0, 64 - flen); win_sha256_transform(s, fin); memset(fin, 0, 64); flen = 0; }
    memset(fin + flen, 0, 56 - flen);
    uint64_t bits = (uint64_t)size * 8;
    for (int i = 0; i < 8; i++) fin[56 + i] = (uint8_t)(bits >> (56 - i*8));
    win_sha256_transform(s, fin);
    for (int i = 0; i < 8; i++) {
        digest[i*4] = (uint8_t)(s[i] >> 24); digest[i*4+1] = (uint8_t)(s[i] >> 16);
        digest[i*4+2] = (uint8_t)(s[i] >> 8); digest[i*4+3] = (uint8_t)s[i];
    }
}
#endif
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
#elif defined(_WIN32)
    win_sha256(data, size, digest);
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
    if (ESPBIN_MKDIR(path) == 0) {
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
    store->search_needs_rebuild = 0;
#ifdef ESP_PLATFORM
    store->rename_noreplace = 0;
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
    uint64_t started = io_now();
    FILE *file = fopen(path, "rb");
    if (!file) {
        record_io_stats.read_us += io_now() - started;
        return errno;
    }
    ++record_io_stats.file_opens;
    *size = fread(data, 1, capacity, file);
    record_io_stats.bytes_read += *size;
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
    record_io_stats.read_us += io_now() - started;
    return error;
}

static int write_file(const char *path, const void *data, size_t size)
{
    uint64_t started = io_now();
    FILE *file = fopen(path, "wb");
    if (!file) {
        return errno;
    }
    ++record_io_stats.write_opens;
    int error = 0;
    errno = 0;
    if (fwrite(data, 1, size, file) != size || fflush(file) != 0) {
        error = errno ? errno : EIO;
    } else if (sync_file(file, 0) != 0) {
        error = errno;
    }
    if (fclose(file) != 0 && !error) {
        error = errno;
    }
    record_io_stats.write_us += io_now() - started;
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
            uint64_t crypto = io_now();
            result = vault_encrypt(store->vault_key, label, data, capacity, sealed);
            record_io_stats.crypto_us += io_now() - crypto;
            if (!result) {
                result = write_file(path, sealed, sealed_capacity);
            }
        } else {
            size_t sealed_size;
            result = read_file(path, sealed, sealed_capacity, &sealed_size);
            if (!result) {
                uint64_t crypto = io_now();
                result = vault_decrypt(store->vault_key, label, sealed, sealed_size, data);
                record_io_stats.crypto_us += io_now() - crypto;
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
        return ENOENT;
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
        uint64_t provenance_started = io_now();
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
        record_io_stats.provenance_us += io_now() - provenance_started;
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
    uint64_t started = io_now();
    int error = verify_header(store, id, pending, record);
    if (!error) {
        error = verify_body(store, pending, record);
    }
    record_io_stats.verify_us += io_now() - started;
    return error;
}

static int promote(record_store_t *store, const char *id)
{
    char pending[PATH_LIMIT], committed[PATH_LIMIT];
    record_path(store, id, 1, pending);
    record_path(store, id, 0, committed);
#ifdef ESP_PLATFORM
    if (store->rename_noreplace) {
        return rename(pending, committed) == 0 ? 0 : errno;
    }
#endif
    struct stat entry;
    if (stat(committed, &entry) == 0) {
        return EEXIST;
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
        uint64_t started = io_now();
        error = promote(store, id);
        record_io_stats.promote_us += io_now() - started;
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

/* Create directory and all parent directories (like mkdir -p).
   Returns 0 on success, errno on failure. */
static int mkdir_p(const char *path)
{
    char tmp[PATH_LIMIT];
    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = 0;
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = 0;
            struct stat st;
            if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
                if (ESPBIN_MKDIR(tmp) != 0) {
                    return errno;
                }
            }
            *p = '/';
        }
    }
    struct stat st;
    if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
        if (ESPBIN_MKDIR(tmp) != 0) {
            return errno;
        }
    }
    return 0;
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
    uint64_t started = io_now();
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
    record_io_stats.validation_us += io_now() - started;
    started = io_now();
    *replayed = 1;
    error = verify(store, id, 0, record);
    record_io_stats.lookup_us += io_now() - started;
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
    started = io_now();
    error = verify(store, id, 1, record);
    record_io_stats.lookup_us += io_now() - started;
    if (error == 0) {
        if (!matches(&expected, record)) {
            return EEXIST;
        }
    } else if (error == ENOENT) {
        uint64_t available;
        started = io_now();
        error = space(&available, context);
        record_io_stats.space_us += io_now() - started;
        if (error) {
            return error;
        }
        record_io_stats.available_bytes = available;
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
        started = io_now();
        int created = mkdir_p(directory);
        record_io_stats.create_us += io_now() - started;
        if (created != 0) {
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
    if (!limit || limit > STORE_ID_SCAN_LIMIT || offset > UINT_MAX - limit || !match) {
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

int store_verify_inspected_body(record_store_t *store, const store_record_t *record)
{
    return store_valid_id(record->id) ? verify_body(store, 0, record) : EINVAL;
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

#define REBUILD_BATCH 4
#define REBUILD_RESUME_BATCH 128

static int rebuild_path(const record_store_t *store, const char *suffix, char path[PATH_LIMIT])
{
    // Keep temporary files outside the directory being enumerated.
    int length = snprintf(path, PATH_LIMIT, "%s.search-v1.%s", store->records, suffix);
    return length < 0 || length >= PATH_LIMIT ? ENAMETOOLONG : 0;
}

void store_search_rebuild_close(store_search_rebuild_t *job)
{
    if (job->directory) {
        closedir(job->directory);
    }
    memset(job, 0, sizeof(*job));
}

int store_search_rebuild_restart(record_store_t *store, store_search_rebuild_t *job)
{
    char path[PATH_LIMIT];
    int error = rebuild_path(store, "cursor", path);
    store_search_rebuild_close(job);
    if (!error && unlink(path) && errno != ENOENT) {
        error = errno;
    }
    return error;
}

static int recovery_path(const record_store_t *store, const char *suffix, char path[PATH_LIMIT])
{
    int length = snprintf(path, PATH_LIMIT, "%s.recovery-v1.%s", store->records, suffix);
    return length < 0 || length >= PATH_LIMIT ? ENAMETOOLONG : 0;
}

void store_recovery_close(store_recovery_t *job)
{
    if (job->directory) {
        closedir(job->directory);
    }
    memset(job, 0, sizeof(*job));
}

int store_recovery_restart(record_store_t *store, store_recovery_t *job)
{
    char path[PATH_LIMIT];
    int error = recovery_path(store, "cursor", path);
    store_recovery_close(job);
    if (!error && unlink(path) && errno != ENOENT) {
        error = errno;
    }
    return error;
}

static int recovery_checkpoint(const char *path, const store_recovery_t *job)
{
    unsigned char data[24] = {'E', 'B', 'R', 3};
    search_put32(data + 4, job->offset);
    search_put32(data + 8, job->scanned);
    search_put32(data + 12, job->recovered);
    search_put32(data + 16, job->retained);
    search_put32(data + 20, search_crc32(data, 20));
    FILE *file = fopen(path, "wb");
    if (!file) {
        return errno;
    }
    int error = 0;
    if (fwrite(data, 1, sizeof(data), file) != sizeof(data) || fflush(file)
#if defined(_WIN32)
        || _commit(fileno(file))
#else
        || fsync(fileno(file))
#endif
        ) {
        error = errno ? errno : EIO;
    }
    if (fclose(file) && !error) {
        error = errno;
    }
    return error;
}

static int recovery_open(record_store_t *store, store_recovery_t *job, const char *cursor)
{
    unsigned char data[24];
    FILE *file = fopen(cursor, "rb");
    if (file) {
        if (fread(data, 1, sizeof(data), file) == sizeof(data) &&
            !memcmp(data, "EBR\3", 4) && search_get32(data + 20) == search_crc32(data, 20)) {
            job->offset = search_get32(data + 4);
            job->scanned = search_get32(data + 8);
            job->recovered = search_get32(data + 12);
            job->retained = search_get32(data + 16);
        }
        fclose(file);
    } else if (errno != ENOENT) {
        return errno;
    }
    job->directory = opendir(store->records);
    return job->directory ? 0 : errno;
}

int store_recovery_step(record_store_t *store, store_recovery_t *job,
                        store_guard_t guard, void *context)
{
#ifdef ESP_PLATFORM
    if (store->vault_key) {
        return ENOTSUP;
    }
#endif
    if (job->complete) {
        return 0;
    }
    char cursor[PATH_LIMIT];
    int error = recovery_path(store, "cursor", cursor);
    if (error || (error = check_guard(guard, context))) {
        return error;
    }
    if (!job->directory && (error = recovery_open(store, job, cursor))) {
        return error;
    }

    for (unsigned i = 0; i < RECOVERY_BATCH; ++i) {
        if ((error = check_guard(guard, context))) {
            break;
        }
        errno = 0;
        struct dirent *entry = readdir(job->directory);
        if (!entry) {
            error = errno;
            if (!error && job->scanned != job->offset) {
                return store_recovery_restart(store, job);
            }
            closedir(job->directory);
            job->directory = NULL;
            if (!error) {
                error = recovery_checkpoint(cursor, job);
                if (!error) {
                    job->complete = 1;
                    return 0;
                }
            }
            break;
        }
        job->walked_prefix = (job->walked_prefix * UINT32_C(16777619)) ^
                             search_hash((const unsigned char *)entry->d_name, strlen(entry->d_name));
        if (job->scanned < job->offset) {
            ++job->scanned;
            if (job->scanned == job->offset) {
                return job->walked_prefix == job->prefix ? 0 :
                       store_recovery_restart(store, job);
            }
            continue;
        }
        char id[STORE_ID_LENGTH + 1];
        if (entry_id(entry->d_name, ".pending", id)) {
            store_record_t record;
            int pending_error = verify(store, id, 1, &record);
            if (pending_error == EILSEQ) {
                ++job->retained;
            } else if (!pending_error) {
                pending_error = finish_pending(store, id, guard, context, &record);
            }
            if (pending_error == EEXIST) {
                ++job->retained;
            } else if (pending_error) {
                error = pending_error;
                break;
            } else {
                ++job->recovered;
                rewinddir(job->directory);
            }
            if (error) {
                break;
            }
        }
        ++job->scanned;
        ++job->offset;
        job->prefix = job->walked_prefix;
    }
    if (!error && job->scanned == job->offset) {
        error = recovery_checkpoint(cursor, job);
    }
    if (error) {
        store_recovery_close(job);
    }
    return error;
}

static int rebuild_checkpoint(const char *path, const store_search_rebuild_t *job)
{
    unsigned char data[24] = {'E', 'B', 'R', 2};
    search_put32(data + 4, job->offset);
    search_put32(data + 8, job->indexed);
    search_put32(data + 12, job->rejected);
    search_put32(data + 16, job->prefix);
    search_put32(data + 20, search_crc32(data, 20));
    FILE *file = fopen(path, "wb");
    if (!file) {
        return errno;
    }
    int error = 0;
    if (fwrite(data, 1, sizeof(data), file) != sizeof(data) || fflush(file)
#if defined(_WIN32)
        || _commit(fileno(file))
#else
        || fsync(fileno(file))
#endif
        ) {
        error = errno ? errno : EIO;
    }
    if (fclose(file) && !error) {
        error = errno;
    }
    return error;
}

static int rebuild_open(record_store_t *store, store_search_rebuild_t *job,
                        const char *staging, const char *cursor)
{
    unsigned char data[24];
    FILE *file = fopen(cursor, "rb");
    if (file) {
        if (fread(data, 1, sizeof(data), file) == sizeof(data) &&
            !memcmp(data, "EBR\2", 4) && search_get32(data + 20) == search_crc32(data, 20)) {
            job->offset = search_get32(data + 4);
            job->indexed = search_get32(data + 8);
            job->rejected = search_get32(data + 12);
            job->prefix = search_get32(data + 16);
        }
        fclose(file);
    } else if (errno != ENOENT) {
        return errno;
    }

    const uint64_t expected = STORE_SEARCH_INDEX_HEADER_SIZE +
                              (uint64_t)job->indexed * STORE_SEARCH_INDEX_ENTRY_SIZE;
    unsigned char header[STORE_SEARCH_INDEX_HEADER_SIZE];
    file = fopen(staging, "r+b");
    if (!file && errno != ENOENT) {
        return errno;
    }
    int resume = file && job->offset && expected <= LONG_MAX &&
                 job->indexed <= job->offset && job->rejected <= job->offset - job->indexed &&
                 fread(header, 1, sizeof(header), file) == sizeof(header) &&
                 !memcmp(header, search_index_header, sizeof(header)) &&
                 !fseek(file, 0, SEEK_END) && ftell(file) >= (long)expected;
    if (resume && ftell(file) != (long)expected && ftruncate(fileno(file), (long)expected)) {
        int error = errno;
        fclose(file);
        return error;
    }
    if (file) {
        fclose(file);
    }
    if (!resume) {
        job->offset = job->indexed = job->rejected = job->prefix = 0;
        file = fopen(staging, "wb");
        if (!file) {
            return errno;
        }
        int error = 0;
        if (fwrite(search_index_header, 1, sizeof(search_index_header), file) !=
            sizeof(search_index_header) || fflush(file)
#if defined(_WIN32)
        || _commit(fileno(file))
#else
        || fsync(fileno(file))
#endif
        ) {
            error = errno ? errno : EIO;
        }
        if (fclose(file) && !error) {
            error = errno;
        }
        if (error || (error = rebuild_checkpoint(cursor, job))) {
            return error;
        }
    }
    job->directory = opendir(store->records);
    return job->directory ? 0 : errno;
}

static int rebuild_publish(const char *active, const char *staging, const char *previous)
{
    // FAT rename cannot overwrite a destination. Preserve the old index until
    // the rebuilt index has been moved into place.
    struct stat info;
    if (!stat(active, &info)) {
        if (unlink(previous) && errno != ENOENT) {
            return errno;
        }
        if (rename(active, previous)) {
            return errno;
        }
    } else if (errno != ENOENT) {
        return errno;
    }
    if (rename(staging, active)) {
        int error = errno;
        (void)rename(previous, active);
        return error;
    }
    (void)unlink(previous);
    return 0;
}

int store_search_rebuild_step(record_store_t *store, store_search_rebuild_t *job,
                              store_guard_t guard, void *context)
{
#ifdef ESP_PLATFORM
    if (store->vault_key) {
        return ENOTSUP;
    }
#endif
    if (job->complete) {
        return 0;
    }
    char staging[PATH_LIMIT], cursor[PATH_LIMIT], active[PATH_LIMIT], previous[PATH_LIMIT];
    int error = rebuild_path(store, "stage", staging);
    if (error || (error = rebuild_path(store, "cursor", cursor)) ||
        (error = rebuild_path(store, "previous", previous)) ||
        (error = search_index_path(store, active)) || (error = check_guard(guard, context))) {
        return error;
    }
    if (!job->directory && (error = rebuild_open(store, job, staging, cursor))) {
        return error;
    }

    unsigned limit = job->walked < job->offset ? REBUILD_RESUME_BATCH : REBUILD_BATCH;
    for (unsigned i = 0; i < limit; ++i) {
        if ((error = check_guard(guard, context))) {
            break;
        }
        errno = 0;
        struct dirent *entry = readdir(job->directory);
        if (!entry) {
            error = errno;
            if (!error && job->walked != job->offset) {
                return store_search_rebuild_restart(store, job);
            }
            if (!error) {
                closedir(job->directory);
                job->directory = NULL;
                error = rebuild_publish(active, staging, previous);
                if (!error) {
                    job->complete = 1;
                    store->search_needs_rebuild = 0;
                    (void)unlink(cursor);
                    return 0;
                }
            }
            break;
        }
        job->walked_prefix = (job->walked_prefix * UINT32_C(16777619)) ^
                             search_hash((const unsigned char *)entry->d_name, strlen(entry->d_name));
        if (job->walked < job->offset) {
            ++job->walked;
            if (job->walked == job->offset) {
                return job->walked_prefix == job->prefix ? 0 :
                       store_search_rebuild_restart(store, job);
            }
            continue;
        }
        char id[STORE_ID_LENGTH + 1];
        if (entry_id(entry->d_name, "", id)) {
            store_record_t record;
            char project[49], topic[49], date[11];
            error = store_inspect(store, id, &record);
            if (!error) {
                error = vault_record_scope(store->provenance, record.provenance_size, project, topic);
            }
            if (error == ENOENT || error == EILSEQ || error == EINVAL) {
                ++job->rejected;
                error = 0;
            } else if (!error) {
                contribution_evidence_date(store->provenance, record.provenance_size, date);
                if (!(error = check_guard(guard, context))) {
                    error = search_index_add_at(staging, id, project, topic, date[0] ? date : NULL,
                                                store->scratch, record.size, 0);
                }
                if (!error) {
                    ++job->indexed;
                }
            }
            if (error) {
                break;
            }
        }
        ++job->walked;
        ++job->offset;
        job->prefix = job->walked_prefix;
    }
    if (!error && job->walked == job->offset) {
        error = rebuild_checkpoint(cursor, job);
    }
    if (error) {
        store_search_rebuild_close(job);
    }
    return error;
}
