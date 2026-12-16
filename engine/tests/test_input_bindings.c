#include "test_framework.h"

#include <input/input_bindings.h>
#include <kernel/break_kernel.h>
#include <platform/input.h>

#include <stdio.h>
#include <string.h>

static bool parse_ok(const char *text, InputBindings *out) {
    const char *err = NULL;
    u32 line = 0u;
    return input_bindings_parse(text, strlen(text), out, &err, &line);
}

static bool parse_fails(const char *text, const char **out_reason) {
    InputBindings bindings;
    const char *err = NULL;
    u32 line = 0u;
    bool ok = input_bindings_parse(text, strlen(text), &bindings, &err, &line);
    if (out_reason) *out_reason = err;
    return !ok;
}

TEST(parse_reads_actions_bindings_and_order)
{
    static const char k_text[] =
        "version 1\n"
        "# comment line\n"
        "\n"
        "forward key w 0 1\n"
        "forward pad_axis 1 2 1.5\n"
        "jump key 32 0\n";
    InputBindings bindings;
    ASSERT_TRUE(parse_ok(k_text, &bindings));
    ASSERT_EQ(bindings.action_count, 2u);
    ASSERT_STR_EQ(bindings.actions[0].name, "forward");
    ASSERT_EQ(bindings.actions[0].binding_count, 2u);
    ASSERT_EQ(bindings.actions[0].bindings[0].binding.source, BREAK_KERNEL_BIND_KEY);
    ASSERT_EQ(bindings.actions[0].bindings[0].binding.code, (i32)'w');
    ASSERT_TRUE(bindings.actions[0].bindings[0].binding.scale == 1.0f);
    ASSERT_EQ(bindings.actions[0].bindings[1].binding.source, BREAK_KERNEL_BIND_PAD_AXIS);
    ASSERT_EQ(bindings.actions[0].bindings[1].binding.code, 1);
    ASSERT_EQ(bindings.actions[0].bindings[1].binding.pad, 2);
    ASSERT_TRUE(bindings.actions[0].bindings[1].binding.scale == 1.5f);
    ASSERT_STR_EQ(bindings.actions[1].name, "jump");
    /* The default scale is 1 when the column is omitted. */
    ASSERT_EQ(bindings.actions[1].binding_count, 1u);
    ASSERT_TRUE(bindings.actions[1].bindings[0].binding.scale == 1.0f);
}

TEST(parse_rejects_each_malformed_shape)
{
    static const char *const k_bad[] = {
        /* no version header */
        "forward key w 0 1\n",
        /* wrong version */
        "version 2\nforward key w 0 1\n",
        /* unknown source */
        "version 1\nforward joystick 1 0 1\n",
        /* missing code */
        "version 1\nforward key\n",
        /* non-numeric non-single-char code */
        "version 1\nforward key ab 0 1\n",
        /* bad scale */
        "version 1\nforward key w 0 nope\n",
        /* too many fields */
        "version 1\nforward key w 0 1 extra\n",
        /* version valid but no actions */
        "version 1\n# only a comment\n",
        /* a pad column that is not a number */
        "version 1\nforward pad_axis 1 x 1\n",
        /* a non-numeric scale after a valid pad */
        "version 1\nforward pad_axis 1 1 x\n",
    };
    for (usize i = 0; i < sizeof(k_bad) / sizeof(k_bad[0]); i++) {
        const char *reason = NULL;
        if (!parse_fails(k_bad[i], &reason)) {
            printf("  FAIL: case %u was accepted\n", (unsigned)i);
            g_test_fail++;
            return;
        }
        ASSERT_NOT_NULL(reason);
    }
}

TEST(parse_error_reports_line_and_leaves_output_untouched)
{
    InputBindings bindings;
    memset(&bindings, 0x7f, sizeof(bindings));
    static const char k_text[] = "version 1\nforward key w 0 1\nforward bogus 1 0 1\n";
    const char *err = NULL;
    u32 line = 0u;
    ASSERT_FALSE(input_bindings_parse(k_text, strlen(k_text), &bindings, &err, &line));
    ASSERT_EQ(line, 3u);
    ASSERT_NOT_NULL(err);
    /* All-or-nothing: the failed parse did not mutate the caller's buffer. */
    ASSERT_EQ(bindings.action_count, 0x7f7f7f7fu);
}

TEST(parse_caps_per_action_and_total_actions)
{
    char text[4096];
    usize at = (usize)snprintf(text, sizeof(text), "version 1\n");
    for (u32 i = 0; i < INPUT_BINDINGS_MAX_PER_ACTION + 1u; i++) {
        at += (usize)snprintf(text + at, sizeof(text) - at, "forward key w 0 1\n");
    }
    const char *reason = NULL;
    ASSERT_TRUE(parse_fails(text, &reason));
    ASSERT_STR_EQ(reason, "too many bindings for one action");

    at = (usize)snprintf(text, sizeof(text), "version 1\n");
    for (u32 i = 0; i < INPUT_BINDINGS_MAX_ACTIONS + 1u; i++) {
        at += (usize)snprintf(text + at, sizeof(text) - at, "a%u key w 0 1\n", i);
    }
    ASSERT_TRUE(parse_fails(text, &reason));
    ASSERT_STR_EQ(reason, "too many actions");
}

TEST(describe_points_into_the_bindings)
{
    static const char k_text[] = "version 1\nforward key w 0 1\njump key 32 0 1\n";
    InputBindings bindings;
    ASSERT_TRUE(parse_ok(k_text, &bindings));
    BreakKernelActionDesc descs[INPUT_BINDINGS_MAX_ACTIONS];
    ASSERT_EQ(input_bindings_describe(&bindings, descs, 1u), 0u); /* cap too small */
    ASSERT_EQ(input_bindings_describe(&bindings, descs, INPUT_BINDINGS_MAX_ACTIONS), 2u);
    ASSERT_STR_EQ(descs[0].name, "forward");
    ASSERT_EQ(descs[0].binding_count, 1u);
    ASSERT_EQ(descs[0].bindings[0].code, (i32)'w');
    /* The descriptors alias the parsed storage instead of copying it. */
    ASSERT_TRUE(descs[0].bindings == &bindings.actions[0].bindings[0].binding);
}

TEST(default_text_parses_and_covers_core_app_actions)
{
    static const char *const k_actions[] = {"forward", "back", "left", "right", "jump",
                                            "interact", "fire", "save", "load",
                                            "rotate_yaw", "rotate_pitch", "crouch", "prone"};
    InputBindings bindings;
    ASSERT_TRUE(parse_ok(input_bindings_default_text(), &bindings));
    ASSERT_EQ(bindings.action_count, 13u);
    for (usize i = 0; i < sizeof(k_actions) / sizeof(k_actions[0]); i++) {
        bool found = false;
        for (u32 a = 0; a < bindings.action_count; a++) {
            if (strcmp(bindings.actions[a].name, k_actions[i]) == 0) found = true;
        }
        if (!found) {
            printf("  FAIL: default bindings lack '%s'\n", k_actions[i]);
            g_test_fail++;
            return;
        }
    }
}

/* The default text claims to be core_app's built-in table: every binding must
 * use the code the platform layer reports for that control. */
TEST(default_text_codes_match_the_platform_constants)
{
    static const struct {
        const char           *action;
        BreakKernelBindSource source;
        i32                   code;
        f32                   scale;
    } k_expected[] = {
        {"forward", BREAK_KERNEL_BIND_KEY, 'w', 1.0f},
        {"forward", BREAK_KERNEL_BIND_PAD_AXIS, PAD_AXIS_LEFT_Y, -1.0f},
        {"back", BREAK_KERNEL_BIND_KEY, 's', 1.0f},
        {"left", BREAK_KERNEL_BIND_KEY, 'a', 1.0f},
        {"right", BREAK_KERNEL_BIND_KEY, 'd', 1.0f},
        {"right", BREAK_KERNEL_BIND_PAD_AXIS, PAD_AXIS_LEFT_X, 1.0f},
        {"jump", BREAK_KERNEL_BIND_KEY, 32, 1.0f},
        {"jump", BREAK_KERNEL_BIND_PAD_BUTTON, PAD_BTN_SOUTH, 1.0f},
        {"interact", BREAK_KERNEL_BIND_KEY, 'e', 1.0f},
        {"interact", BREAK_KERNEL_BIND_PAD_BUTTON, PAD_BTN_WEST, 1.0f},
        {"fire", BREAK_KERNEL_BIND_MOUSE_BUTTON, INPUT_MOUSE_LEFT, 1.0f},
        {"fire", BREAK_KERNEL_BIND_PAD_BUTTON, PAD_BTN_RB, 1.0f},
        {"save", BREAK_KERNEL_BIND_KEY, 275, 1.0f}, /* F5 */
        {"load", BREAK_KERNEL_BIND_KEY, 279, 1.0f}, /* F9 */
        /* the reference rotateyaw: mouse x, moving right turns right
         * (m_deltaRotation.z -= value) */
        {"rotate_yaw", BREAK_KERNEL_BIND_MOUSE_AXIS, 0, -1.0f},
        /* rotatepitch: mouse y, m_deltaRotation.x -= value */
        {"rotate_pitch", BREAK_KERNEL_BIND_MOUSE_AXIS, 1, -1.0f},
        {"crouch", BREAK_KERNEL_BIND_KEY, 'c', 1.0f},
        {"prone", BREAK_KERNEL_BIND_KEY, 'z', 1.0f},
    };
    InputBindings bindings;
    ASSERT_TRUE(parse_ok(input_bindings_default_text(), &bindings));
    usize at = 0u;
    for (u32 a = 0; a < bindings.action_count; a++) {
        const InputAction *action = &bindings.actions[a];
        for (u32 b = 0; b < action->binding_count; b++, at++) {
            ASSERT_TRUE(at < sizeof(k_expected) / sizeof(k_expected[0]));
            const BreakKernelBinding *got = &action->bindings[b].binding;
            ASSERT_STR_EQ(action->name, k_expected[at].action);
            ASSERT_EQ(got->source, k_expected[at].source);
            ASSERT_EQ(got->code, k_expected[at].code);
            ASSERT_EQ(got->pad, 0);
            ASSERT_TRUE(got->scale == k_expected[at].scale);
        }
    }
    ASSERT_EQ(at, sizeof(k_expected) / sizeof(k_expected[0]));
}

/* A version line after leading comments reports its real line, and the reason
 * does not claim a different one. */
TEST(missing_version_reports_the_real_line)
{
    static const char k_text[] = "# header\n\nforward key w 0 1\n";
    InputBindings bindings;
    const char *err = NULL;
    u32 line = 0u;
    ASSERT_FALSE(input_bindings_parse(k_text, strlen(k_text), &bindings, &err, &line));
    ASSERT_EQ(line, 3u);
    ASSERT_STR_EQ(err, "first line must be 'version 1'");
}

TEST(load_file_reads_and_reports_a_missing_path)
{
    const char *path = "test_input_bindings_tmp.binds";
    remove(path);
    const char *err = NULL;
    u32 line = 0u;
    InputBindings bindings;
    ASSERT_FALSE(input_bindings_load_file(path, &bindings, &err, &line));
    ASSERT_STR_EQ(err, "cannot read bindings file");

    FILE *file = fopen(path, "wb");
    ASSERT_NOT_NULL(file);
    static const char k_text[] = "version 1\nforward key w 0 1\n";
    ASSERT_EQ(fwrite(k_text, 1u, sizeof(k_text) - 1u, file), sizeof(k_text) - 1u);
    fclose(file);
    ASSERT_TRUE(input_bindings_load_file(path, &bindings, &err, &line));
    ASSERT_EQ(bindings.action_count, 1u);
    remove(path);
}

/* A single character names a key, but never a pad/mouse code: "pad_axis 1"
 * must stay the number 1, not become the character '1'. */
TEST(single_character_code_only_applies_to_keys)
{
    static const char k_text[] =
        "version 1\n"
        "forward pad_axis 1 0 1\n"
        "jump key w 0 1\n";
    InputBindings bindings;
    ASSERT_TRUE(parse_ok(k_text, &bindings));
    ASSERT_EQ(bindings.actions[0].bindings[0].binding.code, 1);
    ASSERT_EQ(bindings.actions[1].bindings[0].binding.code, (i32)'w');

    /* A non-numeric single character on a non-key source is an error. */
    const char *reason = NULL;
    ASSERT_TRUE(parse_fails("version 1\nforward pad_axis x 0 1\n", &reason));
}

/* "key W" would bind code 87, which no platform layer ever reports (letters
 * arrive lowercase), and a NUL would silently cut a line short. Both are
 * errors with their own reason. */
TEST(uppercase_letters_and_nul_bytes_are_rejected)
{
    const char *reason = NULL;
    ASSERT_TRUE(parse_fails("version 1\nforward key W 0 1\n", &reason));
    ASSERT_STR_EQ(reason, "bad key/button code");
    InputBindings bindings;
    ASSERT_TRUE(parse_ok("version 1\nforward key 87 0 1\n", &bindings));
    ASSERT_EQ(bindings.actions[0].bindings[0].binding.code, 87);

    static const char k_nul[] = "version 1\nforward key w 0 1\0junk\njump key 32 0 1\n";
    const char *err = NULL;
    u32 line = 0u;
    ASSERT_FALSE(input_bindings_parse(k_nul, sizeof(k_nul) - 1u, &bindings, &err, &line));
    ASSERT_STR_EQ(err, "NUL byte in line");
    ASSERT_EQ(line, 2u);
}

/* Every code/pad the parser accepts must also pass break_kernel_bind_actions,
 * and the first value past each kernel limit must be a parse error, so a file
 * that loads cannot fail later when core_app binds it. */
TEST(parse_limits_match_the_kernel_binder)
{
    static const struct {
        const char *source;
        i32 code_end;
        i32 pad_end;
    } k_limits[] = {
        {"key", INPUT_MAX_KEYS, 1},
        {"mouse_button", INPUT_MAX_KEYS, 1},
        {"mouse_axis", 3, 1},
        {"pad_button", INPUT_MAX_PAD_BUTTONS, INPUT_MAX_PADS},
        {"pad_axis", INPUT_MAX_AXES, INPUT_MAX_PADS},
    };
    World *world = world_create();
    BreakKernel *kernel = break_kernel_create(world, NULL);
    ASSERT_NOT_NULL(kernel);
    for (usize i = 0; i < sizeof(k_limits) / sizeof(k_limits[0]); i++) {
        char text[96];
        InputBindings bindings;
        BreakKernelActionDesc descs[INPUT_BINDINGS_MAX_ACTIONS];
        snprintf(text, sizeof(text), "version 1\na %s %d %d 1\n", k_limits[i].source,
                 (int)(k_limits[i].code_end - 1), (int)(k_limits[i].pad_end - 1));
        ASSERT_TRUE(parse_ok(text, &bindings));
        u32 count = input_bindings_describe(&bindings, descs, INPUT_BINDINGS_MAX_ACTIONS);
        ASSERT_EQ(break_kernel_bind_actions(kernel, descs, count), BREAK_KERNEL_OK);
        snprintf(text, sizeof(text), "version 1\na %s %d 0 1\n", k_limits[i].source,
                 (int)k_limits[i].code_end);
        ASSERT_TRUE(parse_fails(text, NULL));
        snprintf(text, sizeof(text), "version 1\na %s 0 %d 1\n", k_limits[i].source,
                 (int)k_limits[i].pad_end);
        ASSERT_TRUE(parse_fails(text, NULL));
    }
    const char *reason = NULL;
    ASSERT_TRUE(parse_fails("version 1\na#b key w 0 1\n", &reason));
    ASSERT_STR_EQ(reason, "bad action name");
    ASSERT_TRUE(parse_fails("version 1\na\x01 key w 0 1\n", &reason));
    ASSERT_STR_EQ(reason, "bad action name");
    break_kernel_destroy(kernel);
    world_destroy(world);
}

/* The 255-byte line limit counts visible bytes, whatever the line ending. */
TEST(line_limit_is_the_same_for_lf_and_crlf)
{
    static const char *const k_endings[] = {"\n", "\r\n"};
    for (usize e = 0; e < 2u; e++) {
        char text[700];
        char comment[300];
        const char *reason = NULL;
        InputBindings bindings;
        memset(comment, 'x', sizeof(comment));
        comment[0] = '#';
        comment[255] = '\0';
        snprintf(text, sizeof(text), "version 1%s%s%sjump key 32 0 1%s", k_endings[e], comment,
                 k_endings[e], k_endings[e]);
        ASSERT_TRUE(parse_ok(text, &bindings));
        ASSERT_EQ(bindings.action_count, 1u);
        comment[255] = 'x';
        comment[256] = '\0';
        snprintf(text, sizeof(text), "version 1%s%s%sjump key 32 0 1%s", k_endings[e], comment,
                 k_endings[e], k_endings[e]);
        ASSERT_TRUE(parse_fails(text, &reason));
        ASSERT_STR_EQ(reason, "line too long");
    }
}

TEST_MAIN_BEGIN()
    RUN_TEST(parse_reads_actions_bindings_and_order);
    RUN_TEST(parse_rejects_each_malformed_shape);
    RUN_TEST(parse_error_reports_line_and_leaves_output_untouched);
    RUN_TEST(parse_caps_per_action_and_total_actions);
    RUN_TEST(describe_points_into_the_bindings);
    RUN_TEST(default_text_parses_and_covers_core_app_actions);
    RUN_TEST(default_text_codes_match_the_platform_constants);
    RUN_TEST(missing_version_reports_the_real_line);
    RUN_TEST(load_file_reads_and_reports_a_missing_path);
    RUN_TEST(single_character_code_only_applies_to_keys);
    RUN_TEST(parse_limits_match_the_kernel_binder);
    RUN_TEST(uppercase_letters_and_nul_bytes_are_rejected);
    RUN_TEST(line_limit_is_the_same_for_lf_and_crlf);
TEST_MAIN_END()
