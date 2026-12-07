#pragma once

#include <core/types.h>

/* Runtime string tables loaded from per-language `.strings` files (design:
 * docs/superpowers/specs/2026-12-06-localization-design.md). Owner-thread
 * only, no locks. Loads sort through one file-static pointer, so two loads
 * must not run at the same time even on different Localization objects.
 *
 * File format (UTF-8, an optional leading BOM is skipped):
 *   # comment
 *   break-strings 1
 *   lang zh-CN
 *   key.name = value with \n, \t and \\ escapes
 * Keys are 1..LOCALIZATION_MAX_KEY bytes of [a-z0-9._]; tags are
 * 1..LOCALIZATION_MAX_TAG bytes of [A-Za-z0-9-]. A file with a duplicate
 * key, an unknown escape, invalid UTF-8 or any limit exceeded is rejected
 * whole and leaves the loaded languages unchanged. */

#define LOCALIZATION_MAX_LANGUAGES 8u
#define LOCALIZATION_MAX_ENTRIES 1024u
#define LOCALIZATION_MAX_KEY 63u
#define LOCALIZATION_MAX_TAG 15u
#define LOCALIZATION_MAX_VALUE 1023u /* decoded bytes */
#define LOCALIZATION_MAX_FILE_BYTES (256u * 1024u)

typedef enum LocalizationStatus {
    LOCALIZATION_OK = 0,
    LOCALIZATION_INVALID, /* NULL argument */
    LOCALIZATION_PARSE,   /* malformed file; error says "line N: reason" */
    LOCALIZATION_IO,      /* the file could not be read */
    LOCALIZATION_LIMIT    /* too large, too many entries or languages */
} LocalizationStatus;

typedef struct Localization Localization;

Localization *localization_create(void);
void localization_destroy(Localization *loc);

/* Parses one language and adds it, replacing a language with the same tag.
 * error (may be NULL) receives a NUL-terminated reason on failure. */
LocalizationStatus localization_load_memory(Localization *loc, const char *bytes, usize size,
                                            char *error, usize error_capacity);
LocalizationStatus localization_load_file(Localization *loc, const char *path, char *error,
                                          usize error_capacity);

/* Tags are matched exactly. False for a tag that is not loaded. */
bool localization_set_language(Localization *loc, const char *tag);
/* Current tag, "" before set_language succeeds; "" for NULL. */
const char *localization_language(const Localization *loc);
/* Default "en-US". The fallback need not be loaded yet; false only for a
 * malformed tag. */
bool localization_set_fallback(Localization *loc, const char *tag);
u32 localization_language_count(const Localization *loc);
/* Entries in the current language; 0 when none is set. */
u32 localization_entry_count(const Localization *loc);

/* Current language, then the fallback, then the key itself (counted in
 * localization_missing_count). The pointer stays valid until the next load
 * or destroy. NULL key returns "". */
const char *localization_get(Localization *loc, const char *key);
/* Current language only. */
bool localization_has(const Localization *loc, const char *key);
u32 localization_missing_count(const Localization *loc);

/* Replaces every @key (the longest run of key characters after '@', minus any
 * trailing '.'s) with localization_get; a key that is not found stays
 * "@key"; "@@" writes "@"; a lone '@' is kept. Always NUL-terminates when
 * capacity > 0 and never ends on a partial UTF-8 sequence; false when
 * truncated. */
bool localization_expand(Localization *loc, const char *text, char *out, usize capacity);

/* Replaces %1..%9 with args[0..8]; "%%" writes "%"; a number at or above
 * arg_count and any other '%' are kept. Truncates like expand. */
bool localization_format(const char *pattern, const char *const *args, u32 arg_count, char *out,
                         usize capacity);
