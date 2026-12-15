/* test_font_layout.c - the reference CFFont layout rules (GetTextSizeW,
 * GetTextLengthW, WrapText). Expected values follow the reference formulas;
 * every glyph is 7 px wide in the cache, so GetCharacterWidth reports 8 and
 * a proportional 16 px font at 800 x 600 advances (8 + 1) * 16/32 = 4.5. */

#include "test_framework.h"

#include <ui/font_layout.h>

static i32 seven(void *user, u32 ch) {
    (void)user;
    (void)ch;
    return 8;
}

static void utf32(const char *s, u32 *out) {
    while (*s) *out++ = (u8)*s++;
    *out = 0u;
}

static FontLayoutVec2 size_of(const FontLayout *f, const char *s, bool multiline) {
    u32 text[128];
    utf32(s, text);
    return font_layout_text_size(f, text, multiline);
}

/* Proportional: glyphs advance (8 + 1) * 0.5 = 4.5, a space 0.5 * 16 = 8, a
 * tab 4 * 16 * 0.5 = 32. Height is one line, 16. */
TEST(proportional_sizes_follow_the_reference_advances) {
    FontLayout f;
    FontLayoutVec2 v;
    font_layout_init(&f, 800u, 600u, seven, NULL);
    v = size_of(&f, "abc", true);
    ASSERT_FLOAT_EQ(v.x, 13.5f, 1e-5);
    ASSERT_FLOAT_EQ(v.y, 16.0f, 0.0);
    ASSERT_FLOAT_EQ(size_of(&f, "a b", true).x, 4.5f + 8.0f + 4.5f, 1e-5);
    ASSERT_FLOAT_EQ(size_of(&f, "\ta", true).x, 32.0f + 4.5f, 1e-5);
}

/* Newlines take the widest line and add a line height; \r only rewinds;
 * "\\n" is a newline only with ascii_multiline. $x is a colour code with no
 * width; $$ draws one '$'. */
TEST(control_characters_and_colour_codes) {
    FontLayout f;
    FontLayoutVec2 v;
    font_layout_init(&f, 800u, 600u, seven, NULL);
    v = size_of(&f, "abcd\nab", true);
    ASSERT_FLOAT_EQ(v.x, 18.0f, 1e-5);
    ASSERT_FLOAT_EQ(v.y, 32.0f, 0.0);
    v = size_of(&f, "abcd\rab", true);
    ASSERT_FLOAT_EQ(v.x, 18.0f, 1e-5);
    ASSERT_FLOAT_EQ(v.y, 16.0f, 0.0);
    ASSERT_FLOAT_EQ(size_of(&f, "ab\\ncd", true).y, 32.0f, 0.0);
    ASSERT_FLOAT_EQ(size_of(&f, "ab\\ncd", false).y, 16.0f, 0.0);
    /* without multiline, '\\' and 'n' are two glyphs */
    ASSERT_FLOAT_EQ(size_of(&f, "ab\\ncd", false).x, 6.0f * 4.5f, 1e-5);
    ASSERT_FLOAT_EQ(size_of(&f, "$3ab", true).x, 9.0f, 1e-5);
    ASSERT_FLOAT_EQ(size_of(&f, "$$a", true).x, 9.0f, 1e-5);
    {
        u32 t[32];
        utf32("$3ab\n\tc$$", t);
        ASSERT_EQ(font_layout_text_length(t, true), 4u);
        utf32("a\\nb", t);
        ASSERT_EQ(font_layout_text_length(t, true), 2u);
        ASSERT_EQ(font_layout_text_length(t, false), 4u);
    }
}

/* Fixed width: every glyph advances size.x * width_scale; a tab is
 * 4 * size.x * width_scale. In 800 x 600 units the size scales with the
 * screen: at 1600 x 1200 a 16 px font is 32 px. Each pass starts at its own
 * offset and the result is the widest. */
TEST(fixed_width_screen_scale_and_passes) {
    FontLayout f;
    FontLayoutVec2 v;
    font_layout_init(&f, 800u, 600u, seven, NULL);
    f.proportional = false;
    f.width_scale = 0.5f;
    ASSERT_FLOAT_EQ(size_of(&f, "abc", true).x, 24.0f, 1e-5);
    ASSERT_FLOAT_EQ(size_of(&f, "\t", true).x, 32.0f, 1e-5);
    font_layout_init(&f, 1600u, 1200u, seven, NULL);
    v = size_of(&f, "ab", true);
    ASSERT_FLOAT_EQ(v.x, 2.0f * 9.0f, 1e-5);
    ASSERT_FLOAT_EQ(v.y, 32.0f, 0.0);
    f.size_in_800x600 = false;
    ASSERT_FLOAT_EQ(size_of(&f, "ab", true).y, 16.0f, 0.0);
    f.pass_count = 2u;
    f.pass_offsets[1].x = 3.0f;
    f.pass_offsets[1].y = 2.0f;
    v = size_of(&f, "ab", true);
    ASSERT_FLOAT_EQ(v.x, 9.0f + 3.0f, 1e-5);
    ASSERT_FLOAT_EQ(v.y, 18.0f, 0.0);
}

static void wrap_of(const FontLayout *f, const char *s, f32 width, char *out) {
    u32 text[128], wrapped[128];
    u32 i = 0u;
    utf32(s, text);
    ASSERT_TRUE(font_layout_wrap(f, width, text, wrapped, 128u));
    for (; wrapped[i]; ++i) out[i] = (char)wrapped[i];
    out[i] = '\0';
}

/* WrapText: text that fits is unchanged; a line breaks at its last space
 * when the space is within 16 characters, otherwise at the character itself,
 * which the newline replaces (the reference overwrites it). Widths: glyph
 * 4.5, space 8, limit 30 then 20. */
TEST(wrap_breaks_at_spaces_or_overwrites_the_character) {
    FontLayout f;
    char out[128];
    u32 text[8], small[2];
    font_layout_init(&f, 800u, 600u, seven, NULL);
    wrap_of(&f, "ab", 100.0f, out);
    ASSERT_STR_EQ(out, "ab");
    wrap_of(&f, "aaaa bbbb cccc", 30.0f, out);
    ASSERT_STR_EQ(out, "aaaa\nbbbb\ncccc");
    wrap_of(&f, "abcdefghijkl", 20.0f, out);
    ASSERT_STR_EQ(out, "abcd\nfgh\njkl");
    /* The first overflow is at 'e' (17 + 4.5 >= 30 at index 5) with the
     * space 3 characters back: under 16, so the space becomes the break and
     * the line keeps "cde". Later lines have no space (the reference resets
     * last_space to 0 after a break) and overwrite the overflowing glyph. */
    wrap_of(&f, "ab cdefghijklmnopqrstu", 30.0f, out);
    ASSERT_STR_EQ(out, "ab\ncdefgh\njklmn\npqrstu");
    utf32("abcdef", text);
    ASSERT_FALSE(font_layout_wrap(&f, 5.0f, text, small, 2u));
    ASSERT_FALSE(font_layout_wrap(NULL, 5.0f, text, small, 2u));
}

/* A pass count past the fixed offsets is refused rather than read. */
TEST(pass_counts_past_the_capacity_are_refused) {
    FontLayout f;
    static FontDesc desc;
    font_layout_init(&f, 800u, 600u, seven, NULL);
    f.pass_count = FONT_LAYOUT_MAX_PASSES + 1u;
    ASSERT_FLOAT_EQ(size_of(&f, "ab", true).x, 0.0f, 0.0);
    font_layout_init(&f, 800u, 600u, seven, NULL);
    font_desc_init(&desc);
    desc.effects[0].pass_count = 1000u;
    font_layout_use_effect(&f, &desc);
    ASSERT_EQ(f.pass_count, 1u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(proportional_sizes_follow_the_reference_advances);
    RUN_TEST(control_characters_and_colour_codes);
    RUN_TEST(fixed_width_screen_scale_and_passes);
    RUN_TEST(wrap_breaks_at_spaces_or_overwrites_the_character);
    RUN_TEST(pass_counts_past_the_capacity_are_refused);
TEST_MAIN_END()
