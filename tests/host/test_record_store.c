#include "record_store.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static const char id[] = "00112233445566778899aabbccddeeff";
static const char partial_id[] = "11111111111111111111111111111111";
static const char note[] = "abc";
static const char sha[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
static record_store_t store;
static store_record_t record;
static int replayed;

typedef struct {
    char bytes[32768];
    size_t length;
} output_t;

static int collect(const void *data, size_t size, void *context)
{
    output_t *out = context;
    assert(out->length + size < sizeof(out->bytes));
    memcpy(out->bytes + out->length, data, size);
    out->length += size;
    out->bytes[out->length] = 0;
    return 0;
}

static int space(uint64_t *available, void *context)
{
    *available = *(const uint64_t *)context;
    return 0;
}

static int guard(void *context)
{
    return *(const int *)context;
}

static void create_file(const char *path, const char *contents)
{
    FILE *file = fopen(path, "wb");
    assert(file);
    assert(fwrite(contents, 1, strlen(contents), file) == strlen(contents));
    assert(fclose(file) == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    uint64_t free_bytes = STORE_HEADROOM;
    assert(store_open(&store, argv[1]) == 0);
    assert(store_save(&store, id, note, 3, space, &free_bytes, &record, &replayed) == ENOSPC);
    assert(store_read(&store, id, &record, collect, NULL) == ENOENT);
    free_bytes = 1024 * 1024;
    assert(store_save(&store, "../bad", note, 3, space, &free_bytes, &record, &replayed) == EINVAL);
    assert(store_save(&store, id, note, STORE_NOTE_LIMIT + 1, space, &free_bytes, &record, &replayed) == EINVAL);
    assert(store_save(&store, id, note, 3, space, &free_bytes, &record, &replayed) == 0);
    assert(!replayed && record.size == 3 && strcmp(record.sha256, sha) == 0);
    assert(store_save(&store, id, note, 3, space, &free_bytes, &record, &replayed) == 0);
    assert(replayed);
    assert(store_save(&store, id, "bad", 3, space, &free_bytes, &record, &replayed) == EEXIST);

    memset(&store, 0, sizeof(store));
    assert(store_open(&store, argv[1]) == 0);
    output_t output = {0};
    assert(store_read(&store, id, &record, collect, &output) == 0);
    assert(output.length == 3 && memcmp(output.bytes, note, 3) == 0);

    char committed[160], pending[160], partial[160], path[180];
    snprintf(committed, sizeof(committed), "%s/%s", store.records, id);
    snprintf(pending, sizeof(pending), "%s/%s.pending", store.records, id);
    snprintf(partial, sizeof(partial), "%s/%s.pending", store.records, partial_id);
    assert(rename(committed, pending) == 0);
    assert(mkdir(partial, 0700) == 0);
    snprintf(path, sizeof(path), "%s/note.md", partial);
    create_file(path, "partial bytes");
    assert(store_read(&store, id, &record, collect, &output) == ENOENT);
    unsigned recovered, retained;
    int stop = ENODEV;
    assert(store_recover(&store, guard, &stop, &recovered, &retained) == ENODEV);
    stop = 0;
    assert(store_recover(&store, guard, &stop, &recovered, &retained) == 0);
    assert(recovered == 1 && retained >= 1);
    assert(store_save(&store, partial_id, note, 3, space, &free_bytes, &record, &replayed) == EILSEQ);
    struct stat evidence;
    assert(stat(path, &evidence) == 0 && evidence.st_size == 13);

    unsigned next;
    int more;
    output.length = 0;
    assert(store_export(&store, 0, collect, NULL, &output, &next, &more) == 0);
    assert(next == 1 && !more && strstr(output.bytes, sha) && strstr(output.bytes, "\nabc\n"));

    for (unsigned i = 0; i < STORE_EXPORT_PAGE; ++i) {
        char key[STORE_ID_LENGTH + 1];
        snprintf(key, sizeof(key), "%032x", i + 1);
        assert(store_save(&store, key, note, 3, space, &free_bytes, &record, &replayed) == 0);
    }
    output.length = 0;
    assert(store_export(&store, 0, collect, NULL, &output, &next, &more) == 0);
    assert(next == STORE_EXPORT_PAGE && more);
    output.length = 0;
    assert(store_export(&store, next, collect, NULL, &output, &next, &more) == 0);
    assert(next == STORE_EXPORT_PAGE + 1 && !more);

    snprintf(path, sizeof(path), "%s/note.md", committed);
    create_file(path, "bad");
    output.length = 0;
    assert(store_read(&store, id, &record, collect, &output) == EILSEQ);
    assert(output.length == 0);
    assert(store_save(&store, id, note, 3, space, &free_bytes, &record, &replayed) == EILSEQ);
    puts("record_store: SHA-256, readback, retry, recovery, export, corruption, and headroom passed");
}
