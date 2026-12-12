#include "test_framework.h"

#include <system/break_xml.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static BreakXmlLimits limits(void) {
    BreakXmlLimits value;
    value.max_input_bytes = 4096u;
    value.max_nodes = 64u;
    value.max_attributes = 64u;
    value.max_depth = 8u;
    value.max_text_bytes = 4096u;
    return value;
}

static BreakXmlDocument *create_default(void) {
    BreakXmlLimits value = limits();
    return break_xml_create(&value);
}

TEST(xml_parses_tree_entities_utf8_and_roundtrips) {
    const char *input = "<?xml version=\"1.0\"?><!--before--><root a=\"1 &amp; 2\" quote=\"&quot;&apos;\"><child/>text &lt; \xE4\xB8\xAD &gt;</root>";
    char encoded[2048];
    usize written = 0u;
    BreakXmlDocument *doc = create_default();
    u32 root;
    u32 child;
    u32 text;
    const char *name;
    const char *value;
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, input, strlen(input)), BREAK_XML_OK);
    root = break_xml_root(doc);
    ASSERT_EQ(break_xml_kind(doc, root), BREAK_XML_ELEMENT);
    ASSERT_STR_EQ(break_xml_name(doc, root), "root");
    ASSERT_EQ(break_xml_attribute_count(doc, root), 2u);
    ASSERT_TRUE(break_xml_attribute(doc, root, 0u, &name, &value));
    ASSERT_STR_EQ(name, "a");
    ASSERT_STR_EQ(value, "1 & 2");
    ASSERT_TRUE(break_xml_attribute(doc, root, 1u, &name, &value));
    ASSERT_STR_EQ(value, "\"'");
    child = break_xml_first_child(doc, root);
    ASSERT_STR_EQ(break_xml_name(doc, child), "child");
    text = break_xml_next_sibling(doc, child);
    ASSERT_EQ(break_xml_kind(doc, text), BREAK_XML_TEXT);
    ASSERT_STR_EQ(break_xml_text(doc, text), "text < \xE4\xB8\xAD >");
    ASSERT_EQ(break_xml_next_sibling(doc, text), BREAK_XML_NONE);
    ASSERT_EQ(break_xml_serialize(doc, encoded, sizeof(encoded), &written), BREAK_XML_OK);
    ASSERT_TRUE(written > 0u && written < sizeof(encoded));
    ASSERT_STR_EQ(encoded + written, "");
    ASSERT_EQ(break_xml_parse(doc, encoded, written), BREAK_XML_OK);
    ASSERT_EQ(break_xml_serialize(doc, encoded, sizeof(encoded), &written), BREAK_XML_OK);
    ASSERT_TRUE(strstr(encoded, "&amp;") != NULL);
    ASSERT_TRUE(strstr(encoded, "&lt;") != NULL);
    break_xml_destroy(doc);
}

/* The reference system reader parses through Expat, which takes a
 * leading UTF-8 byte order mark as the encoding signature; reference
 * level-name XML starts with one. Only the
 * first three bytes may be a BOM: one after whitespace or a second one is
 * character data outside the root and is rejected. */
TEST(xml_accepts_a_leading_utf8_bom_only) {
    const char *bom = "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<LevelNames a=\"b\"/>";
    const char *late = " \xEF\xBB\xBF<root/>";
    const char *twice = "\xEF\xBB\xBF\xEF\xBB\xBF<root/>";
    const char *inside = "<root>\xEF\xBB\xBF</root>";
    BreakXmlDocument *doc = create_default();
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, bom, strlen(bom)), BREAK_XML_OK);
    ASSERT_STR_EQ(break_xml_name(doc, break_xml_root(doc)), "LevelNames");
    ASSERT_EQ(break_xml_parse(doc, late, strlen(late)), BREAK_XML_INVALID);
    ASSERT_STR_EQ(break_xml_name(doc, break_xml_root(doc)), "LevelNames");
    ASSERT_EQ(break_xml_parse(doc, twice, strlen(twice)), BREAK_XML_INVALID);
    ASSERT_EQ(break_xml_parse(doc, inside, strlen(inside)), BREAK_XML_OK);
    ASSERT_STR_EQ(break_xml_text(doc, break_xml_first_child(doc, break_xml_root(doc))),
                  "\xEF\xBB\xBF");
    break_xml_destroy(doc);
}

/* Expat decodes decimal and hexadecimal character references; the
 * reference animation tool XML stores line breaks as &#xA; and &#xD;. The
 * referenced code point must be an XML character, the digits well formed,
 * and the hexadecimal marker a lowercase x (XML 1.0 CharRef). */
TEST(xml_decodes_character_references) {
    const char *input = "<root a=\"x&#xA;y&#xd;z\" b=\"&#60;&#x3E;&#x41;\">&#20013;&#x1F600;&#9;</root>";
    const char *bad[] = {
        "<root>&#0;</root>",
        "<root>&#x0;</root>",
        "<root>&#xD800;</root>",
        "<root>&#xFFFE;</root>",
        "<root>&#x110000;</root>",
        "<root>&#1;</root>",
        "<root>&#;</root>",
        "<root>&#x;</root>",
        "<root>&#12a;</root>",
        "<root>&#x12g;</root>",
        "<root>&#99999999999;</root>",
        "<root>&#4294967361;</root>",
        "<root>&#x100000041;</root>",
        "<root>&#x41</root>",
        "<root>&# 65;</root>",
        "<root>&#-65;</root>",
        "<root>&#X41;</root>",
        "<root a=\"&#65\">;</root>",
        "<root>&#65<a/>;</root>"
    };
    /* a reference cut off at the end of the input: parsed from an exact-size
     * heap copy so an over-read past the digits is visible to ASan */
    static const char truncated[] = "<root>&#65";
    char *exact = (char *)malloc(sizeof(truncated) - 1u);
    ASSERT_NOT_NULL(exact);
    memcpy(exact, truncated, sizeof(truncated) - 1u);
    const char *name;
    const char *value;
    BreakXmlDocument *doc = create_default();
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, input, strlen(input)), BREAK_XML_OK);
    u32 root = break_xml_root(doc);
    ASSERT_TRUE(break_xml_attribute(doc, root, 0u, &name, &value));
    ASSERT_STR_EQ(value, "x\ny\rz");
    ASSERT_TRUE(break_xml_attribute(doc, root, 1u, &name, &value));
    ASSERT_STR_EQ(value, "<>A");
    ASSERT_STR_EQ(break_xml_text(doc, break_xml_first_child(doc, root)),
                  "\xE4\xB8\xAD\xF0\x9F\x98\x80\t");
    char encoded[512];
    usize written = 0u;
    ASSERT_EQ(break_xml_serialize(doc, encoded, sizeof(encoded), &written), BREAK_XML_OK);
    ASSERT_EQ(break_xml_parse(doc, encoded, written), BREAK_XML_OK);
    root = break_xml_root(doc);
    ASSERT_TRUE(break_xml_attribute(doc, root, 0u, &name, &value));
    ASSERT_STR_EQ(value, "x\ny\rz");
    for (u32 i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        ASSERT_EQ(break_xml_parse(doc, bad[i], strlen(bad[i])), BREAK_XML_INVALID);
        ASSERT_STR_EQ(break_xml_text(doc, break_xml_first_child(doc, break_xml_root(doc))),
                      "\xE4\xB8\xAD\xF0\x9F\x98\x80\t");
    }
    ASSERT_EQ(break_xml_parse(doc, exact, sizeof(truncated) - 1u), BREAK_XML_INVALID);
    free(exact);
    break_xml_destroy(doc);
}

TEST(xml_rejects_dtd_and_entity_expansion) {
    const char *documents[] = {
        "<!DOCTYPE root [<!ENTITY x \"boom\">]><root>&x;</root>",
        "<root>&unknown;</root>",
        "<root><![CDATA[text]]></root>",
        "<!DOCTYPE root><root/>"
    };
    BreakXmlDocument *doc = create_default();
    ASSERT_NOT_NULL(doc);
    for (u32 i = 0u; i < sizeof(documents) / sizeof(documents[0]); i++) {
        ASSERT_EQ(break_xml_parse(doc, documents[i], strlen(documents[i])), BREAK_XML_INVALID);
    }
    break_xml_destroy(doc);
}

TEST(xml_rejects_invalid_utf8_and_forbidden_characters) {
    static const u8 invalid[][8] = {
        { '<', 'r', '>', 0xC0, 0x80, '<', '/', 'r' },
        { '<', 'r', '>', 0xE2, 0x28, 0xA1, '<', '/' },
        { '<', 'r', '>', 0xED, 0xA0, 0x80, '<', '/' },
        { '<', 'r', '>', 0xF4, 0x90, 0x80, 0x80, '<' },
        { '<', 'r', '>', 0xE4, 0xB8, '<', '/', 'r' },
        { '<', 'r', '>', 0x01, '<', '/', 'r', '>' },
        { '<', 'r', '>', 0x00, '<', '/', 'r', '>' }
    };
    const char *valid = "<r>\xF4\x8F\xBF\xBF</r>";
    BreakXmlDocument *doc = create_default();
    ASSERT_NOT_NULL(doc);
    for (u32 i = 0u; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        ASSERT_EQ(break_xml_parse(doc, invalid[i], sizeof(invalid[i])), BREAK_XML_INVALID);
    ASSERT_EQ(break_xml_parse(doc, valid, strlen(valid)), BREAK_XML_OK);
    break_xml_destroy(doc);
}

TEST(xml_rejects_malformed_markup) {
    const char *documents[] = {
        "", "text", "<a/><b/>", "<a>", "</a>", "<a></b>", "<a><b></a></b>",
        "<a x=1/>", "<a x=\"1\" x=\"2\"/>", "<a><</a>", "<a>&amp</a>",
        "<a><!-- bad -- comment --></a>", "<a>text</a>junk"
    };
    BreakXmlDocument *doc = create_default();
    ASSERT_NOT_NULL(doc);
    for (u32 i = 0u; i < sizeof(documents) / sizeof(documents[0]); i++)
        ASSERT_EQ(break_xml_parse(doc, documents[i], strlen(documents[i])), BREAK_XML_INVALID);
    break_xml_destroy(doc);
}

TEST(xml_enforces_every_configured_bound) {
    BreakXmlLimits base = limits();
    const char *too_deep = "<a><b><c/></b></a>";
    const char *too_many_nodes = "<a><b/><c/></a>";
    const char *too_many_attributes = "<a x=\"1\" y=\"2\"/>";
    BreakXmlDocument *doc;
    base.max_input_bytes = 4u;
    doc = break_xml_create(&base);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, "<a></a>", 7u), BREAK_XML_OVERLOAD);
    break_xml_destroy(doc);
    base = limits();
    base.max_depth = 2u;
    doc = break_xml_create(&base);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, too_deep, strlen(too_deep)), BREAK_XML_OVERLOAD);
    break_xml_destroy(doc);
    base = limits();
    base.max_nodes = 2u;
    doc = break_xml_create(&base);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, too_many_nodes, strlen(too_many_nodes)), BREAK_XML_OVERLOAD);
    break_xml_destroy(doc);
    base = limits();
    base.max_attributes = 1u;
    doc = break_xml_create(&base);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, too_many_attributes, strlen(too_many_attributes)), BREAK_XML_OVERLOAD);
    break_xml_destroy(doc);
    base = limits();
    base.max_text_bytes = 4u;
    doc = break_xml_create(&base);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, "<abcd/>", 7u), BREAK_XML_OVERLOAD);
    break_xml_destroy(doc);
    base.max_input_bytes = 0u;
    ASSERT_TRUE(break_xml_create(&base) == NULL);
    base = limits();
    base.max_depth = BREAK_XML_HARD_MAX_DEPTH + 1u;
    ASSERT_TRUE(break_xml_create(&base) == NULL);
}

/* Reference resources reach 22322 nodes (a network object table) and 3112
 * attributes (the vehicle definition), so the hard caps admit 32768 nodes
 * and 8192 attributes; one past either cap is still rejected at create. */
TEST(xml_hard_caps_fit_reference_resources) {
    BreakXmlLimits big;
    big.max_input_bytes = BREAK_XML_HARD_MAX_INPUT_BYTES;
    big.max_nodes = 32768u;
    big.max_attributes = 8192u;
    big.max_depth = 16u;
    big.max_text_bytes = BREAK_XML_HARD_MAX_TEXT_BYTES;
    BreakXmlDocument *doc = break_xml_create(&big);
    ASSERT_NOT_NULL(doc);
    const u32 rows = 11000u;
    char *xml = (char *)malloc(600000u);
    ASSERT_NOT_NULL(xml);
    usize at = (usize)sprintf(xml, "<t>");
    for (u32 i = 0u; i < rows; ++i) {
        if (i < 2730u) at += (usize)sprintf(xml + at, "\n<r a=\"%u\" b=\"x\" c=\"y\"/>", i);
        else at += (usize)sprintf(xml + at, "\n<r/>");
    }
    at += (usize)sprintf(xml + at, "\n</t>");
    ASSERT_EQ(break_xml_parse(doc, xml, at), BREAK_XML_OK);
    u32 count = 0u;
    for (u32 child = break_xml_first_child(doc, break_xml_root(doc)); child != BREAK_XML_NONE;
         child = break_xml_next_sibling(doc, child)) {
        count++;
    }
    ASSERT_EQ(count, 2u * rows + 1u);
    free(xml);
    break_xml_destroy(doc);
    big.max_nodes = 32769u;
    ASSERT_TRUE(break_xml_create(&big) == NULL);
    big.max_nodes = 32768u;
    big.max_attributes = 8193u;
    ASSERT_TRUE(break_xml_create(&big) == NULL);
    ASSERT_EQ(BREAK_SCENE_XML_HARD_MAX_ENTITIES, 682u);
}

TEST(failed_parse_preserves_previous_document) {
    BreakXmlDocument *doc = create_default();
    const char *bad = "<new>";
    const char *old = "<old><kept/></old>";
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, old, strlen(old)), BREAK_XML_OK);
    ASSERT_EQ(break_xml_parse(doc, bad, strlen(bad)), BREAK_XML_INVALID);
    ASSERT_STR_EQ(break_xml_name(doc, break_xml_root(doc)), "old");
    ASSERT_STR_EQ(break_xml_name(doc, break_xml_first_child(doc, break_xml_root(doc))), "kept");
    break_xml_destroy(doc);
}

TEST(serializer_reports_output_capacity_without_length) {
    BreakXmlDocument *doc = create_default();
    char output[4];
    usize written = 99u;
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, "<root/>", 7u), BREAK_XML_OK);
    ASSERT_EQ(break_xml_serialize(doc, output, sizeof(output), &written), BREAK_XML_OVERLOAD);
    ASSERT_EQ(written, 0u);
    break_xml_destroy(doc);
}

TEST(scene_sidecar_roundtrip_uses_versioned_schema) {
    BreakSceneXmlEntity rows[2] = {{1u, 7u, "User"}, {8u, 2u, "Chaser.Grunt"}};
    BreakSceneXmlEntity loaded[2];
    BreakXmlDocument *doc = create_default();
    char xml[1024];
    usize written = 0u;
    u32 count = 0u;
    memset(loaded, 0, sizeof(loaded));
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_scene_xml_write(rows, 2u, xml, sizeof(xml), &written), BREAK_XML_OK);
    ASSERT_EQ(break_xml_parse(doc, xml, written), BREAK_XML_OK);
    ASSERT_EQ(break_scene_xml_read(doc, loaded, 2u, &count), BREAK_XML_OK);
    ASSERT_EQ(count, 2u);
    ASSERT_EQ(loaded[0].index, 1u);
    ASSERT_EQ(loaded[0].generation, 7u);
    ASSERT_STR_EQ(loaded[0].class_name, "User");
    ASSERT_EQ(loaded[1].index, 8u);
    ASSERT_STR_EQ(loaded[1].class_name, "Chaser.Grunt");
    break_xml_destroy(doc);
}

TEST(scene_sidecar_rejects_unknown_or_ambiguous_data) {
    const char *documents[] = {
        "<break-scene version=\"2\"/>",
        "<break-scene version=\"1\"><actor index=\"1\" generation=\"1\" class=\"P\"/></break-scene>",
        "<break-scene version=\"1\"><entity index=\"0\" generation=\"1\" class=\"P\"/></break-scene>",
        "<break-scene version=\"1\"><entity index=\"1\" generation=\"0\" class=\"P\"/></break-scene>",
        "<break-scene version=\"1\"><entity index=\"4294967296\" generation=\"1\" class=\"P\"/></break-scene>",
        "<break-scene version=\"1\"><entity index=\"1\" generation=\"1\" class=\"bad class\"/></break-scene>",
        "<break-scene version=\"1\"><entity index=\"1\" generation=\"1\" class=\"P\" extra=\"x\"/></break-scene>",
        "<break-scene version=\"1\"><entity index=\"1\" generation=\"1\" class=\"P\">text</entity></break-scene>",
        "<break-scene version=\"1\"><entity index=\"1\" generation=\"1\" class=\"P\"/><entity index=\"1\" generation=\"1\" class=\"Q\"/></break-scene>"
    };
    BreakXmlDocument *doc = create_default();
    BreakSceneXmlEntity output[1];
    u32 count = 99u;
    ASSERT_NOT_NULL(doc);
    memset(&output[0], 0x5a, sizeof(output[0]));
    for (u32 i = 0u; i < sizeof(documents) / sizeof(documents[0]); i++) {
        ASSERT_EQ(break_xml_parse(doc, documents[i], strlen(documents[i])), BREAK_XML_OK);
        ASSERT_EQ(break_scene_xml_read(doc, output, 1u, &count), BREAK_XML_INVALID);
        ASSERT_EQ(count, 0u);
        ASSERT_EQ(output[0].index, 0x5a5a5a5au);
    }
    break_xml_destroy(doc);
}

TEST(scene_sidecar_read_capacity_is_transactional) {
    const char *xml = "<break-scene version=\"1\"><entity index=\"1\" generation=\"2\" class=\"P\"/><entity index=\"2\" generation=\"3\" class=\"Q\"/></break-scene>";
    BreakXmlDocument *doc = create_default();
    BreakSceneXmlEntity output[1];
    u32 count = 0u;
    ASSERT_NOT_NULL(doc);
    memset(&output[0], 0x5a, sizeof(output[0]));
    ASSERT_EQ(break_xml_parse(doc, xml, strlen(xml)), BREAK_XML_OK);
    ASSERT_EQ(break_scene_xml_read(doc, output, 1u, &count), BREAK_XML_OVERLOAD);
    ASSERT_EQ(count, 2u);
    ASSERT_EQ(output[0].index, 0x5a5a5a5au);
    break_xml_destroy(doc);
}

TEST(xml_serializes_max_depth_without_changing_structure) {
    char input[1024];
    char output[1024];
    usize used = 0u;
    usize written = 0u;
    BreakXmlLimits deep = limits();
    BreakXmlDocument *doc;
    for (u32 i = 0u; i < 63u; i++) {
        memcpy(input + used, "<n>", 3u);
        used += 3u;
    }
    memcpy(input + used, "<n/>", 4u);
    used += 4u;
    for (u32 i = 0u; i < 63u; i++) {
        memcpy(input + used, "</n>", 4u);
        used += 4u;
    }
    input[used] = '\0';
    deep.max_depth = BREAK_XML_HARD_MAX_DEPTH;
    deep.max_nodes = 64u;
    doc = break_xml_create(&deep);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, input, used), BREAK_XML_OK);
    ASSERT_EQ(break_xml_serialize(doc, output, sizeof(output), &written), BREAK_XML_OK);
    ASSERT_EQ(written, used);
    ASSERT_STR_EQ(output, input);
    break_xml_destroy(doc);
}

TEST(xml_rejects_noncharacters_without_replacing_old_document) {
    const char *old = "<old/>";
    const char *text = "<new>\xEF\xBF\xBE</new>";
    const char *attribute = "<new a=\"\xEF\xBF\xBF\"/>";
    const char *valid = "<new>\xEF\xBF\xBD</new>";
    BreakXmlDocument *doc = create_default();
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(break_xml_parse(doc, old, strlen(old)), BREAK_XML_OK);
    ASSERT_EQ(break_xml_parse(doc, text, strlen(text)), BREAK_XML_INVALID);
    ASSERT_STR_EQ(break_xml_name(doc, break_xml_root(doc)), "old");
    ASSERT_EQ(break_xml_parse(doc, attribute, strlen(attribute)), BREAK_XML_INVALID);
    ASSERT_STR_EQ(break_xml_name(doc, break_xml_root(doc)), "old");
    ASSERT_EQ(break_xml_parse(doc, valid, strlen(valid)), BREAK_XML_OK);
    break_xml_destroy(doc);
}

TEST(scene_writer_matches_global_attribute_closure) {
    const u32 max_entities = 682u;
    BreakSceneXmlEntity *entities = (BreakSceneXmlEntity *)calloc(683u, sizeof(*entities));
    BreakSceneXmlEntity *loaded = (BreakSceneXmlEntity *)calloc(682u, sizeof(*loaded));
    char *xml = (char *)malloc(131072u);
    BreakXmlLimits large = limits();
    BreakXmlDocument *doc;
    usize written = 99u;
    u32 count = 0u;
    ASSERT_NOT_NULL(entities);
    ASSERT_NOT_NULL(loaded);
    ASSERT_NOT_NULL(xml);
    for (u32 i = 0u; i < 683u; i++) {
        entities[i].index = i + 1u;
        entities[i].generation = i + 11u;
        memcpy(entities[i].class_name, "P", 2u);
    }
    large.max_input_bytes = 131072u;
    large.max_nodes = BREAK_XML_HARD_MAX_NODES;
    large.max_attributes = BREAK_XML_HARD_MAX_ATTRIBUTES;
    large.max_text_bytes = 131072u;
    doc = break_xml_create(&large);
    ASSERT_NOT_NULL(doc);
    xml[0] = (char)0x5a;
    ASSERT_EQ(break_scene_xml_write(entities, 683u, xml, 131072u, &written), BREAK_XML_OVERLOAD);
    ASSERT_EQ(written, 0u);
    ASSERT_EQ((u8)xml[0], 0x5au);
    ASSERT_EQ(break_scene_xml_write(entities, max_entities, xml, 131072u, &written), BREAK_XML_OK);
    ASSERT_EQ(break_xml_parse(doc, xml, written), BREAK_XML_OK);
    ASSERT_EQ(break_scene_xml_read(doc, loaded, max_entities, &count), BREAK_XML_OK);
    ASSERT_EQ(count, max_entities);
    ASSERT_EQ(loaded[681].index, 682u);
    ASSERT_EQ(loaded[681].generation, 692u);
    break_xml_destroy(doc);
    free(xml);
    free(loaded);
    free(entities);
}

TEST_MAIN_BEGIN()
    RUN_TEST(xml_parses_tree_entities_utf8_and_roundtrips);
    RUN_TEST(xml_accepts_a_leading_utf8_bom_only);
    RUN_TEST(xml_decodes_character_references);
    RUN_TEST(xml_rejects_dtd_and_entity_expansion);
    RUN_TEST(xml_rejects_invalid_utf8_and_forbidden_characters);
    RUN_TEST(xml_serializes_max_depth_without_changing_structure);
    RUN_TEST(xml_rejects_noncharacters_without_replacing_old_document);
    RUN_TEST(xml_rejects_malformed_markup);
    RUN_TEST(xml_enforces_every_configured_bound);
    RUN_TEST(xml_hard_caps_fit_reference_resources);
    RUN_TEST(failed_parse_preserves_previous_document);
    RUN_TEST(serializer_reports_output_capacity_without_length);
    RUN_TEST(scene_sidecar_roundtrip_uses_versioned_schema);
    RUN_TEST(scene_sidecar_rejects_unknown_or_ambiguous_data);
    RUN_TEST(scene_sidecar_read_capacity_is_transactional);
    RUN_TEST(scene_writer_matches_global_attribute_closure);
TEST_MAIN_END()
