#include "core/localization.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct LocalizationEntry {
    u32 key;   /* offset into the language's text block */
    u32 value; /* offset into the language's text block */
    u32 line;  /* source line, for duplicate reports */
} LocalizationEntry;

typedef struct LocalizationLanguage {
    char tag[LOCALIZATION_MAX_TAG + 1u];
    char *text; /* NUL-terminated keys and values */
    LocalizationEntry *entries; /* sorted by key */
    u32 entry_count;
} LocalizationLanguage;

struct Localization {
    LocalizationLanguage languages[LOCALIZATION_MAX_LANGUAGES];
    u32 language_count;
    i32 current; /* index, -1 when unset */
    char fallback[LOCALIZATION_MAX_TAG + 1u];
    u32 missing;
};

static void language_free(LocalizationLanguage *language) {
    free(language->text);
    free(language->entries);
    memset(language, 0, sizeof(*language));
}

Localization *localization_create(void) {
    Localization *loc = (Localization *)calloc(1u, sizeof(*loc));
    if (loc == NULL) return NULL;
    loc->current = -1;
    memcpy(loc->fallback, "en-US", sizeof("en-US"));
    return loc;
}

void localization_destroy(Localization *loc) {
    if (loc == NULL) return;
    for (u32 i = 0u; i < loc->language_count; ++i) language_free(&loc->languages[i]);
    free(loc);
}

static void set_error(char *error, usize capacity, const char *format, ...) {
    if (error == NULL || capacity == 0u) return;
    va_list args;
    va_start(args, format);
    (void)vsnprintf(error, capacity, format, args);
    va_end(args);
}

static bool tag_valid(const char *tag, usize length) {
    if (length == 0u || length > LOCALIZATION_MAX_TAG) return false;
    for (usize i = 0u; i < length; ++i) {
        char c = tag[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '-')) {
            return false;
        }
    }
    return true;
}

static bool key_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_';
}

static bool key_valid(const char *key, usize length) {
    if (length == 0u || length > LOCALIZATION_MAX_KEY) return false;
    for (usize i = 0u; i < length; ++i) {
        if (!key_char(key[i])) return false;
    }
    return true;
}

/* Strict UTF-8: no overlong forms, surrogates or values above U+10FFFF, and
 * no NUL byte. */
static bool utf8_valid(const unsigned char *bytes, usize length) {
    usize i = 0u;
    while (i < length) {
        unsigned char c = bytes[i];
        usize extra;
        u32 codepoint;
        if (c == 0u) return false;
        if (c < 0x80u) {
            ++i;
            continue;
        }
        if (c >= 0xC2u && c <= 0xDFu) {
            extra = 1u;
            codepoint = c & 0x1Fu;
        } else if (c >= 0xE0u && c <= 0xEFu) {
            extra = 2u;
            codepoint = c & 0x0Fu;
        } else if (c >= 0xF0u && c <= 0xF4u) {
            extra = 3u;
            codepoint = c & 0x07u;
        } else {
            return false;
        }
        if (length - i <= extra) return false;
        for (usize k = 1u; k <= extra; ++k) {
            unsigned char next = bytes[i + k];
            if ((next & 0xC0u) != 0x80u) return false;
            codepoint = (codepoint << 6) | (next & 0x3Fu);
        }
        if ((extra == 2u && codepoint < 0x800u) || (extra == 3u && codepoint < 0x10000u) ||
            codepoint > 0x10FFFFu || (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
            return false;
        }
        i += extra + 1u;
    }
    return true;
}

/* qsort has no context argument; loads run on the owner thread only. */
static const char *sort_text;

static int entry_compare(const void *a, const void *b) {
    const LocalizationEntry *left = (const LocalizationEntry *)a;
    const LocalizationEntry *right = (const LocalizationEntry *)b;
    int order = strcmp(sort_text + left->key, sort_text + right->key);
    if (order != 0) return order;
    return left->line < right->line ? -1 : (left->line > right->line ? 1 : 0);
}

typedef struct Line {
    const char *start;
    usize length; /* without the line ending */
} Line;

/* Next line from [*cursor, end); false at the end. Strips one trailing \r. */
static bool next_line(const char **cursor, const char *end, Line *line) {
    if (*cursor >= end) return false;
    const char *start = *cursor;
    const char *newline = (const char *)memchr(start, '\n', (usize)(end - start));
    const char *stop = newline != NULL ? newline : end;
    *cursor = newline != NULL ? newline + 1 : end;
    line->start = start;
    line->length = (usize)(stop - start);
    if (line->length > 0u && start[line->length - 1u] == '\r') line->length--;
    return true;
}

static void trim(const char **start, usize *length) {
    while (*length > 0u && ((*start)[0] == ' ' || (*start)[0] == '\t')) {
        (*start)++;
        (*length)--;
    }
    while (*length > 0u && ((*start)[*length - 1u] == ' ' || (*start)[*length - 1u] == '\t')) {
        (*length)--;
    }
}

static bool skip_line(const Line *line) {
    const char *start = line->start;
    usize length = line->length;
    trim(&start, &length);
    return length == 0u || start[0] == '#';
}

static bool line_equals(const Line *line, const char *text) {
    const char *start = line->start;
    usize length = line->length;
    trim(&start, &length);
    return length == strlen(text) && memcmp(start, text, length) == 0;
}

LocalizationStatus localization_load_memory(Localization *loc, const char *bytes, usize size,
                                            char *error, usize error_capacity) {
    if (error != NULL && error_capacity > 0u) error[0] = '\0';
    if (loc == NULL || (bytes == NULL && size > 0u)) {
        set_error(error, error_capacity, "invalid argument");
        return LOCALIZATION_INVALID;
    }
    if (size > LOCALIZATION_MAX_FILE_BYTES) {
        set_error(error, error_capacity, "file too large");
        return LOCALIZATION_LIMIT;
    }
    const char *cursor = bytes;
    const char *end = bytes + size;
    if (size >= 3u && memcmp(bytes, "\xEF\xBB\xBF", 3u) == 0) cursor += 3; /* UTF-8 BOM */
    Line line;
    u32 line_number = 0u;
    bool have_line = false;
    while ((have_line = next_line(&cursor, end, &line))) {
        ++line_number;
        if (!skip_line(&line)) break;
    }
    if (!have_line || !line_equals(&line, "break-strings 1")) {
        set_error(error, error_capacity, "line %u: missing break-strings header",
                  have_line ? line_number : line_number + 1u);
        return LOCALIZATION_PARSE;
    }
    while ((have_line = next_line(&cursor, end, &line))) {
        ++line_number;
        if (!skip_line(&line)) break;
    }
    const char *tag = NULL;
    usize tag_length = 0u;
    bool lang_line_seen = have_line;
    if (have_line) {
        const char *start = line.start;
        usize length = line.length;
        trim(&start, &length);
        if (length < 5u || memcmp(start, "lang", 4u) != 0 || (start[4] != ' ' && start[4] != '\t')) {
            have_line = false;
        } else {
            tag = start + 5;
            tag_length = length - 5u;
            trim(&tag, &tag_length);
        }
    }
    if (!have_line) {
        /* At end of input the missing line is the one after the last. */
        set_error(error, error_capacity, "line %u: missing lang",
                  lang_line_seen ? line_number : line_number + 1u);
        return LOCALIZATION_PARSE;
    }
    if (!tag_valid(tag, tag_length)) {
        set_error(error, error_capacity, "line %u: bad language tag", line_number);
        return LOCALIZATION_PARSE;
    }

    u32 slot = loc->language_count;
    for (u32 i = 0u; i < loc->language_count; ++i) {
        if (strlen(loc->languages[i].tag) == tag_length &&
            memcmp(loc->languages[i].tag, tag, tag_length) == 0) {
            slot = i;
        }
    }

    /* Decoded text never exceeds the input, plus one NUL per key and value. */
    usize text_capacity = size + 2u * (LOCALIZATION_MAX_ENTRIES + 1u);
    char *text = (char *)malloc(text_capacity);
    LocalizationEntry *entries =
        (LocalizationEntry *)malloc(sizeof(LocalizationEntry) * LOCALIZATION_MAX_ENTRIES);
    if (text == NULL || entries == NULL) {
        free(text);
        free(entries);
        set_error(error, error_capacity, "out of memory");
        return LOCALIZATION_LIMIT;
    }
    usize used = 0u;
    u32 count = 0u;
    LocalizationStatus status = LOCALIZATION_OK;
    while (status == LOCALIZATION_OK && next_line(&cursor, end, &line)) {
        ++line_number;
        if (skip_line(&line)) continue;
        if (!utf8_valid((const unsigned char *)line.start, line.length)) {
            set_error(error, error_capacity, "line %u: invalid UTF-8", line_number);
            status = LOCALIZATION_PARSE;
            break;
        }
        const char *equals = (const char *)memchr(line.start, '=', line.length);
        const char *key = line.start;
        usize key_length = equals != NULL ? (usize)(equals - line.start) : 0u;
        trim(&key, &key_length);
        if (equals == NULL || !key_valid(key, key_length)) {
            set_error(error, error_capacity, "line %u: bad key", line_number);
            status = LOCALIZATION_PARSE;
            break;
        }
        if (count == LOCALIZATION_MAX_ENTRIES) {
            set_error(error, error_capacity, "line %u: too many entries", line_number);
            status = LOCALIZATION_LIMIT;
            break;
        }
        const char *value = equals + 1;
        usize value_length = line.length - (usize)(value - line.start);
        trim(&value, &value_length);
        entries[count].key = (u32)used;
        memcpy(text + used, key, key_length);
        used += key_length;
        text[used++] = '\0';
        entries[count].value = (u32)used;
        usize decoded = 0u;
        for (usize i = 0u; i < value_length && status == LOCALIZATION_OK; ++i) {
            char c = value[i];
            if (c == '\\') {
                char escaped = i + 1u < value_length ? value[i + 1u] : '\0';
                if (escaped == 'n') {
                    c = '\n';
                } else if (escaped == 't') {
                    c = '\t';
                } else if (escaped == '\\') {
                    c = '\\';
                } else {
                    set_error(error, error_capacity, "line %u: unknown escape", line_number);
                    status = LOCALIZATION_PARSE;
                    break;
                }
                ++i;
            }
            if (decoded == LOCALIZATION_MAX_VALUE) {
                set_error(error, error_capacity, "line %u: value too long", line_number);
                status = LOCALIZATION_LIMIT;
                break;
            }
            text[used + decoded++] = c;
        }
        if (status != LOCALIZATION_OK) break;
        used += decoded;
        text[used++] = '\0';
        entries[count].line = line_number;
        ++count;
    }
    if (status == LOCALIZATION_OK && slot == loc->language_count &&
        loc->language_count == LOCALIZATION_MAX_LANGUAGES) {
        set_error(error, error_capacity, "too many languages");
        status = LOCALIZATION_LIMIT;
    }
    if (status == LOCALIZATION_OK && count > 0u) {
        sort_text = text;
        qsort(entries, count, sizeof(entries[0]), entry_compare);
        sort_text = NULL;
        for (u32 i = 1u; i < count; ++i) {
            if (strcmp(text + entries[i - 1u].key, text + entries[i].key) == 0) {
                /* Sorted by (key, line): entries[i] is the second occurrence. */
                set_error(error, error_capacity, "line %u: duplicate key %s", entries[i].line,
                          text + entries[i].key);
                status = LOCALIZATION_PARSE;
                break;
            }
        }
    }
    if (status != LOCALIZATION_OK) {
        free(text);
        free(entries);
        return status;
    }
    LocalizationLanguage *language = &loc->languages[slot];
    if (slot < loc->language_count) {
        free(language->text);
        free(language->entries);
    } else {
        loc->language_count++;
    }
    memset(language, 0, sizeof(*language));
    memcpy(language->tag, tag, tag_length);
    language->text = text;
    language->entries = entries;
    language->entry_count = count;
    return LOCALIZATION_OK;
}

LocalizationStatus localization_load_file(Localization *loc, const char *path, char *error,
                                          usize error_capacity) {
    if (error != NULL && error_capacity > 0u) error[0] = '\0';
    if (loc == NULL || path == NULL) {
        set_error(error, error_capacity, "invalid argument");
        return LOCALIZATION_INVALID;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        set_error(error, error_capacity, "cannot read %s", path);
        return LOCALIZATION_IO;
    }
    char *bytes = (char *)malloc(LOCALIZATION_MAX_FILE_BYTES + 1u);
    if (bytes == NULL) {
        fclose(file);
        set_error(error, error_capacity, "out of memory");
        return LOCALIZATION_LIMIT;
    }
    usize size = fread(bytes, 1u, LOCALIZATION_MAX_FILE_BYTES + 1u, file);
    bool failed = ferror(file) != 0;
    fclose(file);
    LocalizationStatus status;
    if (failed) {
        set_error(error, error_capacity, "cannot read %s", path);
        status = LOCALIZATION_IO;
    } else {
        status = localization_load_memory(loc, bytes, size, error, error_capacity);
    }
    free(bytes);
    return status;
}

static i32 find_language(const Localization *loc, const char *tag) {
    for (u32 i = 0u; i < loc->language_count; ++i) {
        if (strcmp(loc->languages[i].tag, tag) == 0) return (i32)i;
    }
    return -1;
}

bool localization_set_language(Localization *loc, const char *tag) {
    if (loc == NULL || tag == NULL) return false;
    i32 index = find_language(loc, tag);
    if (index < 0) return false;
    loc->current = index;
    return true;
}

const char *localization_language(const Localization *loc) {
    if (loc == NULL || loc->current < 0) return "";
    return loc->languages[loc->current].tag;
}

bool localization_set_fallback(Localization *loc, const char *tag) {
    if (loc == NULL || tag == NULL || !tag_valid(tag, strlen(tag))) return false;
    memcpy(loc->fallback, tag, strlen(tag) + 1u);
    return true;
}

u32 localization_language_count(const Localization *loc) {
    return loc != NULL ? loc->language_count : 0u;
}

u32 localization_entry_count(const Localization *loc) {
    if (loc == NULL || loc->current < 0) return 0u;
    return loc->languages[loc->current].entry_count;
}

static const char *language_find(const LocalizationLanguage *language, const char *key) {
    u32 low = 0u;
    u32 high = language->entry_count;
    while (low < high) {
        u32 mid = low + (high - low) / 2u;
        int order = strcmp(language->text + language->entries[mid].key, key);
        if (order == 0) return language->text + language->entries[mid].value;
        if (order < 0) {
            low = mid + 1u;
        } else {
            high = mid;
        }
    }
    return NULL;
}

const char *localization_get(Localization *loc, const char *key) {
    if (key == NULL) return "";
    if (loc == NULL) return key;
    if (loc->current >= 0) {
        const char *value = language_find(&loc->languages[loc->current], key);
        if (value != NULL) return value;
    }
    i32 fallback = find_language(loc, loc->fallback);
    if (fallback >= 0 && fallback != loc->current) {
        const char *value = language_find(&loc->languages[fallback], key);
        if (value != NULL) return value;
    }
    loc->missing++;
    return key;
}

bool localization_has(const Localization *loc, const char *key) {
    if (loc == NULL || key == NULL || loc->current < 0) return false;
    return language_find(&loc->languages[loc->current], key) != NULL;
}

u32 localization_missing_count(const Localization *loc) {
    return loc != NULL ? loc->missing : 0u;
}

typedef struct Writer {
    char *out;
    usize capacity;
    usize used;
    bool truncated;
} Writer;

static void writer_put(Writer *writer, const char *bytes, usize length) {
    if (writer->truncated) return;
    usize room = writer->capacity - 1u - writer->used;
    if (length > room) {
        length = room;
        writer->truncated = true;
        /* Never end on a partial UTF-8 sequence: if a lead byte within the
         * last 3 kept bytes starts a sequence that runs past the cut, drop it
         * and its continuation bytes. Stray continuation bytes are kept. */
        for (usize back = 1u; back <= 3u && back <= length; ++back) {
            unsigned char c = (unsigned char)bytes[length - back];
            if ((c & 0xC0u) != 0x80u) {
                usize need = c >= 0xF0u ? 4u : c >= 0xE0u ? 3u : c >= 0xC0u ? 2u : 1u;
                if (need > back) length -= back;
                break;
            }
        }
    }
    memcpy(writer->out + writer->used, bytes, length);
    writer->used += length;
}

/* Bytes in the UTF-8 sequence starting at p (1 for ASCII, a stray byte or
 * a sequence cut short by the NUL). */
static usize sequence_length(const char *p) {
    unsigned char c = (unsigned char)p[0];
    usize length = c >= 0xF0u ? 4u : c >= 0xE0u ? 3u : c >= 0xC0u ? 2u : 1u;
    for (usize i = 1u; i < length; ++i) {
        if (((unsigned char)p[i] & 0xC0u) != 0x80u) return 1u;
    }
    return length;
}

bool localization_expand(Localization *loc, const char *text, char *out, usize capacity) {
    if (out == NULL || capacity == 0u) return false;
    out[0] = '\0';
    if (text == NULL) return false;
    Writer writer = {out, capacity, 0u, false};
    const char *p = text;
    while (*p != '\0' && !writer.truncated) {
        if (p[0] == '@' && p[1] == '@') {
            writer_put(&writer, "@", 1u);
            p += 2;
            continue;
        }
        if (p[0] == '@' && key_char(p[1])) {
            usize length = 0u;
            while (key_char(p[1 + length])) ++length;
            while (length > 0u && p[length] == '.') --length;
            if (length > 0u && length <= LOCALIZATION_MAX_KEY) {
                char key[LOCALIZATION_MAX_KEY + 1u];
                memcpy(key, p + 1, length);
                key[length] = '\0';
                const char *value = localization_get(loc, key);
                /* localization_get returns its key argument on a miss: keep "@key". */
                if (value == key) writer_put(&writer, p, 1u);
                writer_put(&writer, value, strlen(value));
                p += 1u + length;
                continue;
            }
        }
        usize run = sequence_length(p);
        writer_put(&writer, p, run);
        p += run;
    }
    out[writer.used] = '\0';
    return !writer.truncated;
}

bool localization_format(const char *pattern, const char *const *args, u32 arg_count, char *out,
                         usize capacity) {
    if (out == NULL || capacity == 0u) return false;
    out[0] = '\0';
    if (pattern == NULL) return false;
    Writer writer = {out, capacity, 0u, false};
    const char *p = pattern;
    while (*p != '\0' && !writer.truncated) {
        if (p[0] == '%' && p[1] == '%') {
            writer_put(&writer, "%", 1u);
            p += 2;
            continue;
        }
        if (p[0] == '%' && p[1] >= '1' && p[1] <= '9') {
            u32 index = (u32)(p[1] - '1');
            if (index < arg_count && args != NULL && args[index] != NULL) {
                writer_put(&writer, args[index], strlen(args[index]));
                p += 2;
                continue;
            }
        }
        usize run = sequence_length(p);
        writer_put(&writer, p, run);
        p += run;
    }
    out[writer.used] = '\0';
    return !writer.truncated;
}
