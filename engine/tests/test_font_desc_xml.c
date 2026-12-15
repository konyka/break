/* test_font_desc_xml.c - the reference font description loader
 * (CXmlFontShader in FFontXML.cpp). */

#include "test_framework.h"

#include <string.h>
#include <ui/font_desc_xml.h>

static BreakXmlDocument *parse(const char *text) {
    const BreakXmlLimits limits = {64u * 1024u, 1024u, 4096u, 16u, 64u * 1024u};
    BreakXmlDocument *doc = break_xml_create(&limits);
    if (doc && break_xml_parse(doc, text, strlen(text)) != BREAK_XML_OK) {
        break_xml_destroy(doc);
        return NULL;
    }
    return doc;
}

/* A description in the reference layout: the font, a "default" effect that
 * replaces the built-in one, and a "shadow" effect with two passes. Colours
 * are atof * 255 truncated (0.5 -> 127), offsets atoi, blend names map to the
 * reference GS_BL* values, "additive" is src-alpha / one. */
TEST(a_reference_description_loads) {
    static const char text[] =
        "<fontshader>"
        " <font path=\"fonts/vera.ttf\" w=\"256\" h=\"128\" smooth=\"blur\" smooth_amount=\"2\"/>"
        " <effect name=\"default\">"
        "  <pass><color r=\"1\" g=\"0.5\" b=\"0\" a=\"1\"/></pass>"
        " </effect>"
        " <effect name=\"shadow\">"
        "  <pass><color r=\"0\" g=\"0\" b=\"0\" a=\"0.75\"/><pos x=\"2\" y=\"3.9\"/>"
        "   <blend src=\"one\" dst=\"inv_src_alpha\"/></pass>"
        "  <pass><blend type=\"additive\"/></pass>"
        " </effect>"
        "</fontshader>";
    static FontDesc desc;
    BreakXmlDocument *doc = parse(text);
    FontLayout layout;
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(font_desc_load_xml(doc, &desc), FONT_DESC_OK);
    ASSERT_STR_EQ(desc.path, "fonts/vera.ttf");
    ASSERT_EQ(desc.texture_width, 256);
    ASSERT_EQ(desc.texture_height, 128);
    ASSERT_EQ(desc.smooth, FONT_SMOOTH_BLUR);
    ASSERT_EQ(desc.smooth_amount, 2);
    ASSERT_EQ(desc.effect_count, 2u);
    ASSERT_STR_EQ(desc.effects[0].name, "default");
    ASSERT_EQ(desc.effects[0].pass_count, 1u);
    ASSERT_EQ(desc.effects[0].passes[0].g, 127u);
    ASSERT_EQ(desc.effects[0].passes[0].b, 0u);
    ASSERT_EQ(desc.current_effect, 0u);
    ASSERT_EQ(desc.effects[1].pass_count, 2u);
    ASSERT_EQ(desc.effects[1].passes[0].a, 191u);
    ASSERT_FLOAT_EQ(desc.effects[1].passes[0].offset.x, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(desc.effects[1].passes[0].offset.y, 3.0f, 0.0);
    ASSERT_EQ(desc.effects[1].passes[0].blend_src, FONT_BLSRC_ONE);
    ASSERT_EQ(desc.effects[1].passes[0].blend_dst, FONT_BLDST_ONEMINUSSRCALPHA);
    ASSERT_EQ(desc.effects[1].passes[1].blend_src, FONT_BLSRC_SRCALPHA);
    ASSERT_EQ(desc.effects[1].passes[1].blend_dst, FONT_BLDST_ONE);
    ASSERT_EQ(desc.effects[1].passes[1].r, 255u);
    /* the shadow pass offset feeds the layout: one pass at +2 */
    font_desc_set_effect(&desc, "shadow");
    font_layout_init(&layout, 800u, 600u, NULL, NULL);
    font_layout_use_effect(&layout, &desc);
    ASSERT_EQ(layout.pass_count, 2u);
    ASSERT_FLOAT_EQ(layout.pass_offsets[0].x, 2.0f, 0.0);
    font_desc_set_effect(&desc, "missing");
    ASSERT_EQ(desc.current_effect, 0u);
    break_xml_destroy(doc);
}

/* No texture size gives 512 x 512; an unknown blend name is GS_BLSRC_ONE
 * even for dst, and the colour names ignore dst; a pass outside an effect
 * is dropped; too many passes is an overload. */
TEST(defaults_quirks_and_limits) {
    static FontDesc desc;
    BreakXmlDocument *doc = parse(
        "<f><font path=\"a.ttf\"/><pass><color r=\"0\"/></pass>"
        "<effect name=\"x\"><pass><blend src=\"dstcolor\" dst=\"bogus\"/></pass>"
        "<pass><blend dst=\"srccolor\"/></pass>"
        "<pass><blend dst=\"dstcolor\"/></pass></effect></f>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(font_desc_load_xml(doc, &desc), FONT_DESC_OK);
    ASSERT_EQ(desc.texture_width, 512);
    ASSERT_EQ(desc.texture_height, 512);
    ASSERT_EQ(desc.effects[0].pass_count, 1u);
    ASSERT_EQ(desc.effects[0].passes[0].r, 255u);
    ASSERT_EQ(desc.effects[1].passes[0].blend_src, FONT_BLSRC_DSTCOL);
    ASSERT_EQ(desc.effects[1].passes[0].blend_dst, FONT_BLSRC_ONE);
    ASSERT_EQ(desc.effects[1].passes[1].blend_dst, FONT_BLDST_SRCCOL);
    /* the reference returns the src value for dstcolor even as dst */
    ASSERT_EQ(desc.effects[1].passes[2].blend_dst, FONT_BLSRC_DSTCOL);
    break_xml_destroy(doc);
    doc = parse("<f><effect name=\"y\"><pass/><pass/><pass/><pass/><pass/><pass/><pass/><pass/>"
                "<pass/></effect></f>");
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(font_desc_load_xml(doc, &desc), FONT_DESC_OVERLOAD);
    ASSERT_EQ(desc.effects[1].pass_count, FONT_LAYOUT_MAX_PASSES);
    break_xml_destroy(doc);
    ASSERT_EQ(font_desc_load_xml(NULL, &desc), FONT_DESC_INVALID);
}

/* Passes of an effect past the effect capacity are dropped instead of
 * joining the last loaded effect; out-of-range numbers clamp. */
TEST(overflowing_effects_and_numbers_stay_contained) {
    static FontDesc desc;
    static char text[4096];
    BreakXmlDocument *doc;
    usize n = 0u;
    n += (usize)snprintf(text + n, sizeof(text) - n, "<f>");
    for (u32 i = 1u; i < FONT_DESC_MAX_EFFECTS; ++i) {
        n += (usize)snprintf(text + n, sizeof(text) - n, "<effect name=\"e%u\"><pass/></effect>",
                             (unsigned)i);
    }
    n += (usize)snprintf(text + n, sizeof(text) - n,
                         "<effect name=\"extra\"><pass><color r=\"0\"/></pass></effect>"
                         "<font w=\"1e30\" h=\"-1e30\" smooth_amount=\"nan\"/>"
                         "<effect name=\"default\"><pass><color r=\"3\" g=\"-2\" b=\"nan\"/>"
                         "<pos x=\"99999999999\" y=\"-99999999999\"/></pass></effect></f>");
    ASSERT_TRUE(n < sizeof(text));
    doc = parse(text);
    ASSERT_NOT_NULL(doc);
    ASSERT_EQ(font_desc_load_xml(doc, &desc), FONT_DESC_OVERLOAD);
    ASSERT_EQ(desc.effect_count, FONT_DESC_MAX_EFFECTS);
    ASSERT_EQ(desc.effects[FONT_DESC_MAX_EFFECTS - 1u].pass_count, 1u);
    ASSERT_EQ(desc.effects[FONT_DESC_MAX_EFFECTS - 1u].passes[0].r, 255u);
    ASSERT_EQ(desc.texture_width, 2147483647);
    ASSERT_EQ(desc.texture_height, -2147483647 - 1);
    ASSERT_EQ(desc.smooth_amount, 0);
    ASSERT_EQ(desc.effects[0].passes[0].r, 255u);
    ASSERT_EQ(desc.effects[0].passes[0].g, 0u);
    ASSERT_EQ(desc.effects[0].passes[0].b, 0u);
    ASSERT_FLOAT_EQ(desc.effects[0].passes[0].offset.x, 2147483647.0f, 0.0);
    ASSERT_FLOAT_EQ(desc.effects[0].passes[0].offset.y, -2147483648.0f, 0.0);
    break_xml_destroy(doc);
}

TEST_MAIN_BEGIN()
    RUN_TEST(a_reference_description_loads);
    RUN_TEST(defaults_quirks_and_limits);
    RUN_TEST(overflowing_effects_and_numbers_stay_contained);
TEST_MAIN_END()
