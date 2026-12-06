#include "contribution.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static bool valid_identifier(const char *id)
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
    if (!inbox->has_provenance || !report || !valid_identifier(report->project_id) ||
        !valid_identifier(report->contributor) || !valid_identifier(report->source_id) ||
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
    char provenance[STORE_PROVENANCE_LIMIT];
    length = snprintf(provenance, sizeof(provenance),
                      "{\"schema_version\":1,\"record_type\":\"raw_contribution\","
                      "\"project_id\":\"%s\",\"contributor\":\"%s\",\"source_id\":\"%s\",\"title\":\"%s\","
                      "\"created_at\":%s,\"evidence_date\":%s,\"ingested_at\":null,"
                      "\"verification_state\":\"reported\",\"revision\":1}\n",
                      report->project_id, report->contributor, report->source_id, escaped, created, evidence);
    if (length < 0 || (size_t)length >= sizeof(provenance)) {
        return EFBIG;
    }
    const store_payload_t payload = {
        .note = report->source, .size = report->source_size,
        .provenance = provenance, .provenance_size = (size_t)length,
    };
    return store_save_bundle(inbox, hash, &payload, space, guard, context, record, replayed);
}
