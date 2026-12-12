/* Mutation fuzzer for break_xml_parse, which reads untrusted resource text.
 * Usage:
 *   fuzz_break_xml [iterations] [seed]
 * With BREAK_XML_LIBFUZZER=1 the same check is exported to libFuzzer.
 *
 * Invariants:
 *  - parse never reads or writes out of bounds (ASan/UBSan) and never
 *    modifies its input;
 *  - a rejected parse keeps the previous document unchanged (compared by
 *    serialization);
 *  - an accepted document walks in bounds through every accessor, and its
 *    serialization parses again to a document with the same serialization. */

#include <system/break_xml.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { k_capacity = 1u << 15, k_output = 1u << 18 };

static unsigned long long rng_state = 0x9E3779B97F4A7C15ULL;

static unsigned rnd(void) {
    rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)(rng_state >> 33);
}

static const char k_seed[] =
    "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n"
    "<!-- weapon -->\n"
    "<item name=\"SCAR\" class=\"Weapon\">\n"
    "  <params><param name=\"a\" value=\"1 &amp; 2 &#x41;&#66;\"/></params>\n"
    "  <text>line&#xA;break &lt;&gt;&quot;&apos; \xE4\xB8\xAD</text>\n"
    "  <empty/>\n"
    "</item>\n";

static const char *const k_tokens[] = {
    "<", ">", "/>", "</", "=", "\"", "'", "&amp;", "&lt;", "&#", "&#x", ";",
    "<!--", "-->", "<?", "?>", "<![CDATA[", "<!DOCTYPE", "\xEF\xBB\xBF", "\xC0\x80",
    "&#xD800;", "&#x10FFFF;", "&#4294967361;", "a", " ", "\n"
};

static usize mutate(char *buf, usize size, usize capacity) {
    unsigned ops = rnd() % 6u + 1u;
    for (unsigned i = 0u; i < ops; ++i) {
        unsigned choice = rnd() % 5u;
        if (choice == 0u && size != 0u) {
            buf[rnd() % size] = (char)(rnd() & 0xFFu);
        } else if (choice == 1u && size < capacity) {
            usize at = rnd() % (size + 1u);
            memmove(buf + at + 1u, buf + at, size - at);
            buf[at] = (char)(rnd() & 0xFFu);
            ++size;
        } else if (choice == 2u && size != 0u) {
            usize at = rnd() % size;
            memmove(buf + at, buf + at + 1u, size - at - 1u);
            --size;
        } else if (choice == 3u) {
            const char *token = k_tokens[rnd() % (sizeof(k_tokens) / sizeof(k_tokens[0]))];
            usize len = strlen(token);
            usize at = rnd() % (size + 1u);
            if (size + len <= capacity) {
                memmove(buf + at + len, buf + at, size - at);
                memcpy(buf + at, token, len);
                size += len;
            }
        } else if (size != 0u && size * 2u <= capacity && rnd() % 8u == 0u) {
            /* duplicate a span to grow node counts and depth */
            usize at = rnd() % size;
            usize len = 1u + rnd() % (size - at);
            memmove(buf + at + len, buf + at, size - at);
            size += len;
        }
    }
    return size;
}

static void walk(const BreakXmlDocument *doc) {
    u32 node = break_xml_root(doc);
    u32 stack[128];
    u32 depth = 0u;
    while (node != BREAK_XML_NONE) {
        const char *name;
        const char *value;
        if (break_xml_kind(doc, node) == BREAK_XML_ELEMENT) {
            (void)strlen(break_xml_name(doc, node));
            for (u32 i = 0u; i < break_xml_attribute_count(doc, node); ++i) {
                if (!break_xml_attribute(doc, node, i, &name, &value)) abort();
                (void)strlen(name);
                (void)strlen(value);
            }
            u32 child = break_xml_first_child(doc, node);
            if (child != BREAK_XML_NONE && depth < 128u) {
                stack[depth++] = node;
                node = child;
                continue;
            }
        } else {
            (void)strlen(break_xml_text(doc, node));
        }
        while (node != BREAK_XML_NONE) {
            u32 next = break_xml_next_sibling(doc, node);
            if (next != BREAK_XML_NONE) {
                node = next;
                break;
            }
            node = depth ? stack[--depth] : BREAK_XML_NONE;
            if (node == BREAK_XML_NONE) break;
        }
    }
}

static BreakXmlDocument *g_doc;
static BreakXmlDocument *g_again;
static char *g_before;
static char *g_after;
static char *g_second;

static bool setup(void) {
    BreakXmlLimits limits = {k_capacity * 2u, 1024u, 2048u, 64u, k_capacity * 2u};
    g_doc = break_xml_create(&limits);
    g_again = break_xml_create(&limits);
    g_before = (char *)malloc(k_output);
    g_after = (char *)malloc(k_output);
    g_second = (char *)malloc(k_output);
    return g_doc && g_again && g_before && g_after && g_second &&
           break_xml_parse(g_doc, "<seed/>", 7u) == BREAK_XML_OK;
}

/* Returns non-zero on an invariant violation. */
static int check_payload(const char *data, usize size, bool *accepted) {
    char *copy = (char *)malloc(size ? size : 1u);
    usize before_size = 0u;
    usize after_size = 0u;
    int rc = 1;
    *accepted = false;
    if (!copy) return 1;
    if (size) memcpy(copy, data, size);
    if (break_xml_serialize(g_doc, g_before, k_output, &before_size) != BREAK_XML_OK) goto done;
    BreakXmlStatus status = break_xml_parse(g_doc, copy, size);
    if (size && memcmp(copy, data, size) != 0) {
        fprintf(stderr, "fuzz_break_xml: parser modified its input\n");
        goto done;
    }
    if (status != BREAK_XML_OK) {
        if (break_xml_serialize(g_doc, g_after, k_output, &after_size) != BREAK_XML_OK ||
            after_size != before_size || memcmp(g_before, g_after, before_size) != 0) {
            fprintf(stderr, "fuzz_break_xml: rejected parse changed the document\n");
            goto done;
        }
        rc = 0;
        goto done;
    }
    *accepted = true;
    walk(g_doc);
    if (break_xml_serialize(g_doc, g_after, k_output, &after_size) != BREAK_XML_OK) {
        rc = 0; /* output larger than the probe buffer */
        goto done;
    }
    {
        usize second_size = 0u;
        if (break_xml_parse(g_again, g_after, after_size) != BREAK_XML_OK ||
            break_xml_serialize(g_again, g_second, k_output, &second_size) != BREAK_XML_OK ||
            second_size != after_size || memcmp(g_after, g_second, after_size) != 0) {
            fprintf(stderr, "fuzz_break_xml: serialization did not round-trip\n");
            goto done;
        }
    }
    rc = 0;
done:
    free(copy);
    return rc;
}

#ifdef BREAK_XML_LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static bool ready = false;
    bool accepted;
    if (!ready) {
        if (!setup()) abort();
        ready = true;
    }
    if (check_payload((const char *)data, size, &accepted) != 0) abort();
    return 0;
}
#else
int main(int argc, char **argv) {
    long iterations = argc > 1 ? strtol(argv[1], NULL, 10) : 2000L;
    char *buf = (char *)malloc(k_capacity);
    usize seed_size = sizeof(k_seed) - 1u;
    unsigned accepted_count = 0u;
    unsigned rejected_count = 0u;
    bool accepted = false;
    if (argc > 2) rng_state = (unsigned long long)strtoull(argv[2], NULL, 10) + 1u;
    if (iterations <= 0L) iterations = 2000L;
    if (!buf || !setup()) return 2;
    if (check_payload(k_seed, seed_size, &accepted) != 0 || !accepted) {
        fprintf(stderr, "fuzz_break_xml: seed did not parse\n");
        return 1;
    }
    for (long iteration = 0; iteration < iterations; ++iteration) {
        usize size;
        memcpy(buf, k_seed, seed_size);
        size = mutate(buf, seed_size, k_capacity);
        if (check_payload(buf, size, &accepted) != 0) {
            fprintf(stderr, "fuzz_break_xml: failed at iteration %ld, size %lu\n", iteration,
                    (unsigned long)size);
            return 1;
        }
        if (accepted) ++accepted_count;
        else ++rejected_count;
    }
    printf("fuzz_break_xml: %ld iterations, %u accepted, %u rejected\n", iterations,
           accepted_count, rejected_count);
    if (accepted_count == 0u || rejected_count == 0u) {
        fprintf(stderr, "fuzz_break_xml: mutations did not reach both outcomes\n");
        return 1;
    }
    free(buf);
    break_xml_destroy(g_doc);
    break_xml_destroy(g_again);
    free(g_before);
    free(g_after);
    free(g_second);
    return 0;
}
#endif
