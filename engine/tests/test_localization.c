#include "test_framework.h"

#include <core/localization.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char kEnglish[] =
    "# English\n"
    "break-strings 1\n"
    "lang en-US\n"
    "\n"
    "settings.title = Settings\n"
    "settings.vsync =   VSync  \n"
    "only.english = English only\n"
    "greeting.fmt = Hello, %1! %2 left\n";

static const char kChinese[] =
    "break-strings 1\r\n"
    "lang zh-CN\r\n"
    "settings.title = \xe8\xae\xbe\xe7\xbd\xae\r\n"
    "settings.vsync = \xe5\x9e\x82\xe7\x9b\xb4\xe5\x90\x8c\xe6\xad\xa5\r\n"
    "escapes = a\\nb\\tc\\\\d\r\n"
    "empty =\r\n";

/* Returns NULL (and the caller's ASSERT fails) unless both tables load. */
static Localization *load_both(void) {
    Localization *loc = localization_create();
    char error[128];
    if (loc == NULL) return NULL;
    if (localization_load_memory(loc, kEnglish, sizeof(kEnglish) - 1u, error, sizeof(error)) !=
            LOCALIZATION_OK ||
        localization_load_memory(loc, kChinese, sizeof(kChinese) - 1u, error, sizeof(error)) !=
            LOCALIZATION_OK) {
        localization_destroy(loc);
        return NULL;
    }
    return loc;
}

static LocalizationStatus load_text(Localization *loc, const char *text, char *error,
                                    usize capacity) {
    return localization_load_memory(loc, text, strlen(text), error, capacity);
}

TEST(parses_header_comments_escapes_and_crlf) {
    Localization *loc = load_both();
    ASSERT_TRUE(loc != NULL);
    ASSERT_EQ(localization_language_count(loc), 2u);
    ASSERT_STR_EQ(localization_language(loc), "");
    ASSERT_EQ(localization_entry_count(loc), 0u);
    ASSERT_TRUE(localization_set_language(loc, "en-US"));
    ASSERT_EQ(localization_entry_count(loc), 4u);
    ASSERT_STR_EQ(localization_get(loc, "settings.title"), "Settings");
    ASSERT_STR_EQ(localization_get(loc, "settings.vsync"), "VSync");
    ASSERT_TRUE(localization_set_language(loc, "zh-CN"));
    ASSERT_STR_EQ(localization_language(loc), "zh-CN");
    ASSERT_EQ(localization_entry_count(loc), 4u);
    ASSERT_STR_EQ(localization_get(loc, "settings.title"), "\xe8\xae\xbe\xe7\xbd\xae");
    ASSERT_STR_EQ(localization_get(loc, "escapes"), "a\nb\tc\\d");
    ASSERT_TRUE(localization_has(loc, "empty"));
    ASSERT_STR_EQ(localization_get(loc, "empty"), "");
    ASSERT_TRUE(!localization_set_language(loc, "fr-FR"));
    ASSERT_STR_EQ(localization_language(loc), "zh-CN");
    localization_destroy(loc);
    localization_destroy(NULL);
}

TEST(lookup_falls_back_then_returns_the_key) {
    Localization *loc = load_both();
    ASSERT_TRUE(loc != NULL);
    ASSERT_TRUE(localization_set_language(loc, "zh-CN"));
    ASSERT_TRUE(!localization_has(loc, "only.english"));
    ASSERT_STR_EQ(localization_get(loc, "only.english"), "English only");
    ASSERT_EQ(localization_missing_count(loc), 0u);
    ASSERT_STR_EQ(localization_get(loc, "no.such.key"), "no.such.key");
    ASSERT_EQ(localization_missing_count(loc), 1u);
    ASSERT_TRUE(localization_set_fallback(loc, "zh-CN"));
    ASSERT_TRUE(localization_set_language(loc, "en-US"));
    ASSERT_STR_EQ(localization_get(loc, "escapes"), "a\nb\tc\\d");
    ASSERT_TRUE(localization_set_fallback(loc, "xx-YY"));
    ASSERT_TRUE(localization_set_language(loc, "zh-CN"));
    ASSERT_STR_EQ(localization_get(loc, "only.english"), "only.english");
    ASSERT_EQ(localization_missing_count(loc), 2u);
    ASSERT_TRUE(!localization_set_fallback(loc, "bad tag"));
    ASSERT_TRUE(!localization_set_fallback(loc, ""));
    ASSERT_STR_EQ(localization_get(loc, NULL), "");
    ASSERT_STR_EQ(localization_get(NULL, "settings.title"), "settings.title");
    localization_destroy(loc);
}

TEST(no_language_set_uses_the_fallback) {
    Localization *loc = load_both();
    ASSERT_TRUE(loc != NULL);
    ASSERT_STR_EQ(localization_get(loc, "settings.title"), "Settings");
    ASSERT_TRUE(!localization_has(loc, "settings.title"));
    localization_destroy(loc);
}

TEST(reloading_a_tag_replaces_it_whole) {
    Localization *loc = load_both();
    ASSERT_TRUE(loc != NULL);
    char error[128];
    ASSERT_TRUE(localization_set_language(loc, "en-US"));
    ASSERT_EQ(load_text(loc, "break-strings 1\nlang en-US\nsettings.title = Options\n", error,
                        sizeof(error)),
              LOCALIZATION_OK);
    ASSERT_EQ(localization_language_count(loc), 2u);
    ASSERT_STR_EQ(localization_language(loc), "en-US");
    ASSERT_STR_EQ(localization_get(loc, "settings.title"), "Options");
    ASSERT_TRUE(!localization_has(loc, "only.english"));
    ASSERT_EQ(localization_entry_count(loc), 1u);
    localization_destroy(loc);
}

typedef struct BadCase {
    const char *name;
    const char *text;
    LocalizationStatus status;
    const char *error;
} BadCase;

TEST(malformed_files_are_rejected_whole) {
    static const BadCase cases[] = {
        {"empty", "", LOCALIZATION_PARSE, "line 1: missing break-strings header"},
        {"bad header", "break-strings 2\nlang en-US\n", LOCALIZATION_PARSE,
         "line 1: missing break-strings header"},
        {"no lang", "break-strings 1\na = b\n", LOCALIZATION_PARSE, "line 2: missing lang"},
        {"ends after header", "break-strings 1\n", LOCALIZATION_PARSE, "line 2: missing lang"},
        {"bad tag", "break-strings 1\nlang en_US\n", LOCALIZATION_PARSE, "line 2: bad language tag"},
        {"long tag", "break-strings 1\nlang abcdefghijklmnop\n", LOCALIZATION_PARSE,
         "line 2: bad language tag"},
        {"duplicate", "break-strings 1\nlang en-US\na = 1\nb = 2\na = 3\n", LOCALIZATION_PARSE,
         "line 5: duplicate key a"},
        {"upper key", "break-strings 1\nlang en-US\nKey = 1\n", LOCALIZATION_PARSE,
         "line 3: bad key"},
        {"no equals", "break-strings 1\nlang en-US\njust text\n", LOCALIZATION_PARSE,
         "line 3: bad key"},
        {"empty key", "break-strings 1\nlang en-US\n = x\n", LOCALIZATION_PARSE,
         "line 3: bad key"},
        {"escape", "break-strings 1\nlang en-US\na = \\q\n", LOCALIZATION_PARSE,
         "line 3: unknown escape"},
        {"trailing backslash", "break-strings 1\nlang en-US\na = x\\\n", LOCALIZATION_PARSE,
         "line 3: unknown escape"},
        {"utf8", "break-strings 1\nlang en-US\na = \xc3\x28\n", LOCALIZATION_PARSE,
         "line 3: invalid UTF-8"},
        {"overlong utf8", "break-strings 1\nlang en-US\na = \xc0\xaf\n", LOCALIZATION_PARSE,
         "line 3: invalid UTF-8"},
        {"surrogate", "break-strings 1\nlang en-US\na = \xed\xa0\x80\n", LOCALIZATION_PARSE,
         "line 3: invalid UTF-8"},
        {"above max", "break-strings 1\nlang en-US\na = \xf4\x90\x80\x80\n", LOCALIZATION_PARSE,
         "line 3: invalid UTF-8"},
        {"cut sequence", "break-strings 1\nlang en-US\na = \xe8\xae\n", LOCALIZATION_PARSE,
         "line 3: invalid UTF-8"},
        {"nul", NULL, LOCALIZATION_PARSE, "line 3: invalid UTF-8"},
    };
    Localization *loc = load_both();
    ASSERT_TRUE(loc != NULL);
    ASSERT_TRUE(localization_set_language(loc, "en-US"));
    for (usize i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char error[128];
        LocalizationStatus status;
        memset(error, 'x', sizeof(error));
        if (cases[i].text != NULL) {
            status = load_text(loc, cases[i].text, error, sizeof(error));
        } else {
            static const char with_nul[] = "break-strings 1\nlang en-US\na = x\0y\n";
            status = localization_load_memory(loc, with_nul, sizeof(with_nul) - 1u, error,
                                              sizeof(error));
        }
        if (status != cases[i].status || strcmp(error, cases[i].error) != 0) {
            printf("    case %s: status %d error '%s'\n", cases[i].name, (int)status, error);
        }
        ASSERT_EQ(status, cases[i].status);
        ASSERT_STR_EQ(error, cases[i].error);
    }
    ASSERT_EQ(localization_language_count(loc), 2u);
    ASSERT_STR_EQ(localization_get(loc, "settings.title"), "Settings");
    ASSERT_TRUE(localization_has(loc, "only.english"));
    ASSERT_EQ(localization_load_memory(loc, NULL, 3u, NULL, 0u), LOCALIZATION_INVALID);
    ASSERT_EQ(localization_load_memory(NULL, kEnglish, sizeof(kEnglish) - 1u, NULL, 0u),
              LOCALIZATION_INVALID);
    localization_destroy(loc);
}

static char *repeat_entries(u32 count, usize value_bytes) {
    usize capacity = 64u + (usize)count * (value_bytes + 32u);
    char *text = (char *)malloc(capacity);
    usize used;
    if (text == NULL) abort();
    used = (usize)snprintf(text, capacity, "break-strings 1\nlang en-US\n");
    for (u32 i = 0u; i < count; ++i) {
        used += (usize)snprintf(text + used, capacity - used, "k%u = ", i);
        memset(text + used, 'v', value_bytes);
        used += value_bytes;
        text[used++] = '\n';
    }
    text[used] = '\0';
    return text;
}

TEST(limits_are_enforced) {
    Localization *loc = localization_create();
    char error[128];
    char *text = repeat_entries(LOCALIZATION_MAX_ENTRIES, 4u);
    ASSERT_EQ(load_text(loc, text, error, sizeof(error)), LOCALIZATION_OK);
    free(text);
    text = repeat_entries(LOCALIZATION_MAX_ENTRIES + 1u, 4u);
    ASSERT_EQ(load_text(loc, text, error, sizeof(error)), LOCALIZATION_LIMIT);
    ASSERT_STR_EQ(error, "line 1027: too many entries");
    free(text);
    text = repeat_entries(1u, LOCALIZATION_MAX_VALUE);
    ASSERT_EQ(load_text(loc, text, error, sizeof(error)), LOCALIZATION_OK);
    free(text);
    text = repeat_entries(1u, LOCALIZATION_MAX_VALUE + 1u);
    ASSERT_EQ(load_text(loc, text, error, sizeof(error)), LOCALIZATION_LIMIT);
    ASSERT_STR_EQ(error, "line 3: value too long");
    free(text);
    {
        char key_line[160];
        int length = snprintf(key_line, sizeof(key_line),
                              "break-strings 1\nlang en-US\n%064d = x\n", 0);
        ASSERT_TRUE(length > 0);
        ASSERT_EQ(load_text(loc, key_line, error, sizeof(error)), LOCALIZATION_PARSE);
        ASSERT_STR_EQ(error, "line 3: bad key");
    }
    text = (char *)calloc(1u, LOCALIZATION_MAX_FILE_BYTES + 2u);
    ASSERT_TRUE(text != NULL);
    memset(text, '#', LOCALIZATION_MAX_FILE_BYTES + 1u);
    ASSERT_EQ(localization_load_memory(loc, text, LOCALIZATION_MAX_FILE_BYTES + 1u, error,
                                       sizeof(error)),
              LOCALIZATION_LIMIT);
    ASSERT_STR_EQ(error, "file too large");
    free(text);
    for (u32 i = 0u; i < LOCALIZATION_MAX_LANGUAGES + 1u; ++i) {
        char tag_file[64];
        (void)snprintf(tag_file, sizeof(tag_file), "break-strings 1\nlang t%u\na = b\n", i);
        LocalizationStatus status = load_text(loc, tag_file, error, sizeof(error));
        /* en-US already occupies one slot */
        ASSERT_EQ(status, i + 1u < LOCALIZATION_MAX_LANGUAGES ? LOCALIZATION_OK
                                                              : LOCALIZATION_LIMIT);
    }
    ASSERT_STR_EQ(error, "too many languages");
    ASSERT_EQ(localization_language_count(loc), LOCALIZATION_MAX_LANGUAGES);
    ASSERT_EQ(load_text(loc, "break-strings 1\nlang t0\nc = d\n", error, sizeof(error)),
              LOCALIZATION_OK);
    localization_destroy(loc);
}

TEST(header_only_file_and_four_byte_utf8_load) {
    Localization *loc = localization_create();
    char error[64];
    ASSERT_EQ(load_text(loc, "break-strings 1\nlang en-US\n", error, sizeof(error)),
              LOCALIZATION_OK);
    ASSERT_TRUE(localization_set_language(loc, "en-US"));
    ASSERT_EQ(localization_entry_count(loc), 0u);
    ASSERT_EQ(load_text(loc, "break-strings 1\nlang x\nk = \xf0\x9f\x98\x80\n", error,
                        sizeof(error)),
              LOCALIZATION_OK);
    ASSERT_TRUE(localization_set_language(loc, "x"));
    ASSERT_STR_EQ(localization_get(loc, "k"), "\xf0\x9f\x98\x80");
    localization_destroy(loc);
}

TEST(bom_and_tab_after_lang_are_accepted) {
    Localization *loc = localization_create();
    char error[64];
    ASSERT_EQ(load_text(loc, "\xef\xbb\xbf" "break-strings 1\nlang\ten-US\na = b\n", error,
                        sizeof(error)),
              LOCALIZATION_OK);
    ASSERT_TRUE(localization_set_language(loc, "en-US"));
    ASSERT_STR_EQ(localization_get(loc, "a"), "b");
    ASSERT_EQ(load_text(loc, "break-strings 1\n\xef\xbb\xbf" "lang x\n", error, sizeof(error)),
              LOCALIZATION_PARSE);
    ASSERT_STR_EQ(error, "line 2: missing lang");
    localization_destroy(loc);
}

TEST(truncation_never_splits_a_utf8_sequence) {
    Localization *loc = load_both();
    char out[16];
    const char *args[] = {"\xe8\xae\xbe\xe7\xbd\xae"};
    ASSERT_TRUE(loc != NULL);
    ASSERT_TRUE(localization_set_language(loc, "zh-CN"));
    /* 6 bytes of CJK; capacity 5 leaves room for 4, one whole character is 3. */
    ASSERT_TRUE(!localization_expand(loc, "@settings.title", out, 5u));
    ASSERT_STR_EQ(out, "\xe8\xae\xbe");
    ASSERT_TRUE(!localization_expand(loc, "@settings.title", out, 3u));
    ASSERT_STR_EQ(out, "");
    ASSERT_TRUE(!localization_format("x%1", args, 1u, out, 6u));
    ASSERT_STR_EQ(out, "x\xe8\xae\xbe");
    ASSERT_TRUE(!localization_format("\xe8\xae\xbe\xe7\xbd\xae", NULL, 0u, out, 6u));
    ASSERT_STR_EQ(out, "\xe8\xae\xbe");
    {
        /* Stray continuation bytes are not part of any character: keep the
         * valid prefix instead of backing over it. */
        const char *stray[] = {"a\x80\x80\x80"};
        ASSERT_TRUE(!localization_format("%1", stray, 1u, out, 4u));
        ASSERT_STR_EQ(out, "a\x80\x80");
    }
    localization_destroy(loc);
}

TEST(error_buffer_is_optional_and_truncated) {
    Localization *loc = localization_create();
    char error[8];
    ASSERT_EQ(load_text(loc, "nope", NULL, 0u), LOCALIZATION_PARSE);
    ASSERT_EQ(load_text(loc, "nope", error, sizeof(error)), LOCALIZATION_PARSE);
    ASSERT_STR_EQ(error, "line 1:");
    localization_destroy(loc);
}

TEST(expand_replaces_labels) {
    Localization *loc = load_both();
    ASSERT_TRUE(loc != NULL);
    char out[64];
    ASSERT_TRUE(localization_set_language(loc, "en-US"));
    ASSERT_TRUE(localization_expand(loc, "[@settings.title] @settings.vsync.", out, sizeof(out)));
    ASSERT_STR_EQ(out, "[Settings] VSync.");
    ASSERT_TRUE(localization_expand(loc, "mail@@example and @ alone", out, sizeof(out)));
    ASSERT_STR_EQ(out, "mail@example and @ alone");
    ASSERT_TRUE(localization_expand(loc, "@missing.key!", out, sizeof(out)));
    ASSERT_STR_EQ(out, "@missing.key!");
    ASSERT_EQ(localization_missing_count(loc), 1u);
    ASSERT_TRUE(localization_expand(loc, "mail a@b.c", out, sizeof(out)));
    ASSERT_STR_EQ(out, "mail a@b.c");
    ASSERT_TRUE(localization_expand(loc, "end@", out, sizeof(out)));
    ASSERT_STR_EQ(out, "end@");
    ASSERT_TRUE(!localization_expand(loc, "@settings.title and more", out, 6u));
    ASSERT_STR_EQ(out, "Setti");
    ASSERT_TRUE(!localization_expand(loc, "x", out, 0u));
    ASSERT_TRUE(!localization_expand(loc, NULL, out, sizeof(out)));
    ASSERT_STR_EQ(out, "");
    localization_destroy(loc);
}

TEST(format_replaces_positional_arguments) {
    const char *args[] = {"A", "two", "3"};
    char out[64];
    ASSERT_TRUE(localization_format("Hello, %1! %2 left, %1 again", args, 2u, out, sizeof(out)));
    ASSERT_STR_EQ(out, "Hello, A! two left, A again");
    ASSERT_TRUE(localization_format("%3%%%4 %0 %x 100%", args, 3u, out, sizeof(out)));
    ASSERT_STR_EQ(out, "3%%4 %0 %x 100%");
    ASSERT_TRUE(localization_format("%2", args, 1u, out, sizeof(out)));
    ASSERT_STR_EQ(out, "%2");
    ASSERT_TRUE(!localization_format("%2%2%2", args, 2u, out, 5u));
    ASSERT_STR_EQ(out, "twot");
    ASSERT_TRUE(localization_format("plain", NULL, 0u, out, sizeof(out)));
    ASSERT_STR_EQ(out, "plain");
    ASSERT_TRUE(!localization_format(NULL, args, 1u, out, sizeof(out)));
    ASSERT_STR_EQ(out, "");
}

TEST(load_file_reads_and_reports_io_errors) {
    char path[256];
    char error[128];
    FILE *file;
    Localization *loc = localization_create();
    (void)snprintf(path, sizeof(path), "test_localization_%d.strings", (int)TEST_GETPID());
    file = fopen(path, "wb");
    ASSERT_TRUE(file != NULL);
    ASSERT_EQ(fwrite(kChinese, 1u, sizeof(kChinese) - 1u, file), sizeof(kChinese) - 1u);
    ASSERT_EQ(fclose(file), 0);
    ASSERT_EQ(localization_load_file(loc, path, error, sizeof(error)), LOCALIZATION_OK);
    ASSERT_TRUE(localization_set_language(loc, "zh-CN"));
    ASSERT_STR_EQ(localization_get(loc, "escapes"), "a\nb\tc\\d");
    ASSERT_EQ(remove(path), 0);
    ASSERT_EQ(localization_load_file(loc, path, error, sizeof(error)), LOCALIZATION_IO);
    ASSERT_TRUE(strncmp(error, "cannot read ", 12u) == 0);
    ASSERT_EQ(localization_load_file(loc, NULL, error, sizeof(error)), LOCALIZATION_INVALID);
    localization_destroy(loc);
}

#ifndef BREAK_TEST_ASSET_DIR
#error "BREAK_TEST_ASSET_DIR must name engine/assets"
#endif

/* The shipped engine_demo tables load, carry the same keys and no empty
 * value. test_main_localization_contract ties the keys to main.c. */
TEST(shipped_tables_load_with_matching_non_empty_keys) {
    static const char *const kKeys[] = {
        "settings.title",       "settings.general",    "settings.vsync",
        "settings.wireframe",   "settings.sun_azimuth", "settings.sun_elevation",
        "settings.quality",     "settings.fxaa_low",   "settings.fxaa_medium",
        "settings.fxaa_high",   "settings.ssao"};
    static const char *const kTags[] = {"en-US", "zh-CN"};
    Localization *loc = localization_create();
    char error[128];
    ASSERT_TRUE(loc != NULL);
    ASSERT_EQ(localization_load_file(loc, BREAK_TEST_ASSET_DIR "/strings/en-US.strings", error,
                                     sizeof(error)),
              LOCALIZATION_OK);
    ASSERT_EQ(localization_load_file(loc, BREAK_TEST_ASSET_DIR "/strings/zh-CN.strings", error,
                                     sizeof(error)),
              LOCALIZATION_OK);
    for (usize t = 0u; t < sizeof(kTags) / sizeof(kTags[0]); ++t) {
        ASSERT_TRUE(localization_set_language(loc, kTags[t]));
        ASSERT_EQ(localization_entry_count(loc), (u32)(sizeof(kKeys) / sizeof(kKeys[0])));
        for (usize k = 0u; k < sizeof(kKeys) / sizeof(kKeys[0]); ++k) {
            if (!localization_has(loc, kKeys[k])) printf("    %s lacks %s\n", kTags[t], kKeys[k]);
            ASSERT_TRUE(localization_has(loc, kKeys[k]));
            ASSERT_TRUE(localization_get(loc, kKeys[k])[0] != '\0');
        }
    }
    ASSERT_STR_EQ(localization_get(loc, "settings.vsync"), "\xe5\x9e\x82\xe7\x9b\xb4"
                                                          "\xe5\x90\x8c\xe6\xad\xa5");
    localization_destroy(loc);
}

TEST_MAIN_BEGIN()
    RUN_TEST(parses_header_comments_escapes_and_crlf);
    RUN_TEST(lookup_falls_back_then_returns_the_key);
    RUN_TEST(no_language_set_uses_the_fallback);
    RUN_TEST(reloading_a_tag_replaces_it_whole);
    RUN_TEST(malformed_files_are_rejected_whole);
    RUN_TEST(limits_are_enforced);
    RUN_TEST(header_only_file_and_four_byte_utf8_load);
    RUN_TEST(bom_and_tab_after_lang_are_accepted);
    RUN_TEST(truncation_never_splits_a_utf8_sequence);
    RUN_TEST(error_buffer_is_optional_and_truncated);
    RUN_TEST(expand_replaces_labels);
    RUN_TEST(format_replaces_positional_arguments);
    RUN_TEST(load_file_reads_and_reports_io_errors);
    RUN_TEST(shipped_tables_load_with_matching_non_empty_keys);
TEST_MAIN_END()
