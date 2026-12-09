#include "contribution.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

int contribution_valid_identifier(const char *id)
{
    if (!id) {
        return false;
    }
    size_t size = strnlen(id, CONTRIBUTION_ID_LIMIT + 1);
    return size && size <= CONTRIBUTION_ID_LIMIT &&
           strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789-_") == size;
}

static int decimal(const char *text, unsigned count)
{
    int value = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return -1;
        }
        value = value * 10 + text[i] - '0';
    }
    return value;
}

static bool valid_date(const char *value, bool timestamp)
{
    if (!value) {
        return true;
    }
    const size_t length = timestamp ? 20 : 10;
    if (strnlen(value, length + 1) != length || value[4] != '-' || value[7] != '-') {
        return false;
    }
    int year = decimal(value, 4);
    int month = decimal(value + 5, 2);
    int day = decimal(value + 8, 2);
    if (year < 1 || month < 1 || month > 12 || day < 1) {
        return false;
    }
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap_day = month == 2 && year % 4 == 0 && (year % 100 || year % 400 == 0);
    if (day > days[month - 1] + leap_day) {
        return false;
    }
    if (!timestamp) {
        return true;
    }
    if (value[10] != 'T' || value[13] != ':' || value[16] != ':' || value[19] != 'Z') {
        return false;
    }
    int hour = decimal(value + 11, 2);
    int minute = decimal(value + 14, 2);
    int second = decimal(value + 17, 2);
    return hour >= 0 && hour < 24 && minute >= 0 && minute < 60 && second >= 0 && second < 60;
}

static int escape_title(const char *title, char *escaped)
{
    if (!title) {
        return EINVAL;
    }
    size_t length = strnlen(title, CONTRIBUTION_TITLE_LIMIT + 1);
    if (!length || length > CONTRIBUTION_TITLE_LIMIT) {
        return EINVAL;
    }
    const unsigned char *text = (const unsigned char *)title;
    size_t written = 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned byte = text[i];
        if (byte < 32 || byte == 127) {
            return EINVAL;
        }
        if (byte < 128) {
            if (byte == '"' || byte == '\\') {
                escaped[written++] = '\\';
            }
            escaped[written++] = (char)byte;
            continue;
        }
        unsigned trailing;
        unsigned codepoint;
        if (byte >= 0xc2 && byte <= 0xdf) {
            trailing = 1;
            codepoint = byte & 0x1f;
        } else if (byte >= 0xe0 && byte <= 0xef) {
            trailing = 2;
            codepoint = byte & 0xf;
        } else if (byte >= 0xf0 && byte <= 0xf4) {
            trailing = 3;
            codepoint = byte & 7;
        } else {
            return EINVAL;
        }
        if (trailing >= length - i) {
            return EINVAL;
        }
        size_t start = i;
        for (unsigned j = 0; j < trailing; ++j) {
            unsigned continuation = text[++i];
            if ((continuation & 0xc0) != 0x80) {
                return EINVAL;
            }
            codepoint = (codepoint << 6) | (continuation & 0x3f);
        }
        static const unsigned minimum[] = {0, 0x80, 0x800, 0x10000};
        if (codepoint < minimum[trailing] || codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
            return EINVAL;
        }
        memcpy(escaped + written, text + start, trailing + 1);
        written += trailing + 1;
    }
    escaped[written] = 0;
    return 0;
}

int contribution_save(record_store_t *inbox, const contribution_t *report,
                      store_space_t space, store_guard_t guard, void *context,
                      store_record_t *record, int *replayed)
{
    if (!inbox->has_provenance || !report || !contribution_valid_identifier(report->project_id) ||
        !contribution_valid_identifier(report->contributor) || !contribution_valid_identifier(report->source_id) ||
        (report->topic && !contribution_valid_identifier(report->topic)) ||
        !valid_date(report->created_at, true) || !valid_date(report->evidence_date, false)) {
        return EINVAL;
    }
    char escaped[CONTRIBUTION_TITLE_LIMIT * 2 + 1];
    int error = escape_title(report->title, escaped);
    if (error) {
        return error;
    }

    // Separators are excluded from identifiers, so source keys are unambiguous.
    char identity[3 * CONTRIBUTION_ID_LIMIT + 3];
    int length = snprintf(identity, sizeof(identity), "%s:%s:%s",
                          report->project_id, report->contributor, report->source_id);
    char hash[STORE_HASH_LENGTH + 1];
    error = store_sha256(identity, (size_t)length, hash);
    if (error) {
        return error;
    }
    hash[STORE_ID_LENGTH] = 0;

    char created[23] = "null", evidence[13] = "null";
    if (report->created_at) {
        snprintf(created, sizeof(created), "\"%s\"", report->created_at);
    }
    if (report->evidence_date) {
        snprintf(evidence, sizeof(evidence), "\"%s\"", report->evidence_date);
    }
    char topic[CONTRIBUTION_ID_LIMIT + 12] = "";
    if (report->topic) {
        snprintf(topic, sizeof(topic), "\"topic\":\"%s\",", report->topic);
    }
    char provenance[STORE_PROVENANCE_LIMIT];
    length = snprintf(provenance, sizeof(provenance),
                      "{\"schema_version\":%d,\"record_type\":\"raw_contribution\","
                      "\"project_id\":\"%s\",%s\"contributor\":\"%s\",\"source_id\":\"%s\",\"title\":\"%s\","
                      "\"created_at\":%s,\"evidence_date\":%s,\"ingested_at\":null,"
                      "\"verification_state\":\"reported\",\"revision\":1}\n",
                      report->topic ? 2 : 1, report->project_id, topic, report->contributor,
                      report->source_id, escaped, created, evidence);
    if (length < 0 || (size_t)length >= sizeof(provenance)) {
        return EFBIG;
    }
    const store_payload_t payload = {
        .note = report->source, .size = report->source_size,
        .provenance = provenance, .provenance_size = (size_t)length,
    };
    error = store_save_bundle(inbox, hash, &payload, space, guard, context, record, replayed);
    if (error) {
        return error;
    }
    // The canonical contribution is committed before its disposable search entry.
    // A retry can safely append the index entry again after an interrupted update.
    int index_error = store_search_index_add(inbox, record->id, report->project_id,
                                             report->topic ? report->topic : "",
                                             report->evidence_date, report->source,
                                             report->source_size, *replayed);
    return index_error == ENOTSUP ? 0 : index_error;
}


static const unsigned char *read_slug(const unsigned char *data, const unsigned char *end,
                                      const char *prefix, char *out)
{
    size_t prefix_size = strlen(prefix);
    if ((size_t)(end - data) < prefix_size || memcmp(data, prefix, prefix_size) != 0) {
        return NULL;
    }
    data += prefix_size;
    const unsigned char *stop = memchr(data, '"', (size_t)(end - data));
    if (!stop || stop - data > CONTRIBUTION_ID_LIMIT) {
        return NULL;
    }
    size_t size = (size_t)(stop - data);
    memcpy(out, data, size);
    out[size] = 0;
    return contribution_valid_identifier(out) ? stop + 1 : NULL;
}

int vault_record_scope(const unsigned char *metadata, size_t size,
                       char project[CONTRIBUTION_ID_LIMIT + 1],
                       char topic[CONTRIBUTION_ID_LIMIT + 1])
{
    static const char legacy[] = "{\"schema_version\":1,\"record_type\":\"raw_contribution\",\"project_id\":\"";
    static const char current[] = "{\"schema_version\":2,\"record_type\":\"raw_contribution\",\"project_id\":\"";
    if (!metadata || !size) {
        return EILSEQ;
    }
    const unsigned char *end = metadata + size;
    topic[0] = 0;
    if (read_slug(metadata, end, legacy, project)) {
        return 0;
    }
    static const char wiki[] = "{\"schema_version\":1,\"record_type\":\"wiki_revision\",\"project_id\":\"";
    const unsigned char *after = read_slug(metadata, end, current, project);
    if (!after) {
        after = read_slug(metadata, end, wiki, project);
    }
    if (!after) {
        static const char checkpoint[] =
            "{\"schema_version\":1,\"record_type\":\"context_checkpoint\",\"project_id\":\"";
        after = read_slug(metadata, end, checkpoint, project);
    }
    return after && read_slug(after, end, ",\"topic\":\"", topic) ? 0 : EILSEQ;
}


int contribution_valid_date(const char *date)
{
    return valid_date(date, false);
}

void contribution_evidence_date(const unsigned char *metadata, size_t size, char date[11])
{
    static const char key[] = ",\"evidence_date\":\"";
    const size_t prefix = sizeof(key) - 1;
    date[0] = 0;
    for (size_t i = 0; i + prefix + 11 <= size; ++i) {
        if (memcmp(metadata + i, key, prefix) == 0 && metadata[i + prefix + 10] == '"') {
            memcpy(date, metadata + i + prefix, 10);
            date[10] = 0;
            if (!valid_date(date, false)) {
                date[0] = 0;
            }
            return;
        }
    }
}
