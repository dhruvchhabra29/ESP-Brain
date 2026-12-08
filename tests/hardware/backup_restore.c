#include <stdio.h>
#include <string.h>

#include "record_store.h"

static int fixture_space(uint64_t *bytes, void *context)
{
    (void)context;
    *bytes = 4 * 1024 * 1024;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "create") && strcmp(argv[1], "verify"))) {
        return 1;
    }
    const int create = strcmp(argv[1], "create") == 0;
    const struct {
        int (*open)(record_store_t *, const char *);
        const char *name;
        int with_provenance;
    } collections[] = {
        {store_open, "legacy", 0},
        {store_open_inbox, "inbox", 1},
        {store_open_wiki, "wiki", 1},
        {store_open_checkpoints, "checkpoints", 1},
        {store_open_jobs, "jobs", 0},
        {store_open_cache, "cache", 1},
    };
    static const char metadata[] = "{\"schema_version\":2,\"project_id\":\"snapshot-fixture\"}\n";
    for (unsigned i = 0; i < sizeof(collections) / sizeof(collections[0]); ++i) {
        char id[STORE_ID_LENGTH + 1], note[96];
        snprintf(id, sizeof(id), "%032x", i);
        int size = snprintf(note, sizeof(note), "# Synthetic %s snapshot fixture\n", collections[i].name);
        const size_t metadata_size = collections[i].with_provenance ? sizeof(metadata) - 1 : 0;
        record_store_t store;
        store_record_t record;
        int result = collections[i].open(&store, ".");
        if (!result && create) {
            const store_payload_t payload = {note, (size_t)size, metadata, metadata_size};
            int replayed;
            result = store_save_bundle(&store, id, &payload, fixture_space, NULL, NULL, &record, &replayed);
        }
        if (!result) {
            result = store_inspect(&store, id, &record);
        }
        if (result || record.size != (size_t)size || record.provenance_size != metadata_size ||
            memcmp(store.scratch, note, (size_t)size) ||
            (metadata_size && memcmp(store.provenance, metadata, metadata_size))) {
            fprintf(stderr, "Firmware record integrity failed for %s (%d)\n", collections[i].name, result);
            return 1;
        }
    }
    return 0;
}
