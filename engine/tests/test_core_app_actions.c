#include "test_framework.h"
#include "core_app_actions.h"

#include <string.h>

TEST(core_app_defaults_and_partial_override) {
    BreakKernelActionMap *map = break_kernel_action_map_create();
    ASSERT_NOT_NULL(map);
    ASSERT_EQ(core_app_actions_bind(map, NULL), BREAK_KERNEL_OK);

    InputState input;
    memset(&input, 0, sizeof(input));
    input_set_key(&input, 'w', true);
    input_set_key(&input, INPUT_MOUSE_LEFT, true);
    input.pads[0].connected = true;
    input_set_pad_button(&input, 0, PAD_BTN_RB, true);
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_FORWARD].down);
    ASSERT_FLOAT_EQ(values[CORE_APP_ACTION_FORWARD].axis, 1.0f, 1e-6);
    ASSERT_TRUE(values[CORE_APP_ACTION_FIRE].down);
    ASSERT_FLOAT_EQ(values[CORE_APP_ACTION_FIRE].axis, 1.0f, 1e-6);

    InputBindings override;
    const char *override_text = "version 1\nfire key f 0 1\n";
    ASSERT_TRUE(input_bindings_parse(override_text, strlen(override_text), &override, NULL, NULL));
    ASSERT_EQ(core_app_actions_bind(map, &override), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_FORWARD].down);
    ASSERT_FLOAT_EQ(values[CORE_APP_ACTION_FORWARD].axis, 1.0f, 1e-6);
    ASSERT_FALSE(values[CORE_APP_ACTION_FIRE].down);
    ASSERT_FLOAT_EQ(values[CORE_APP_ACTION_FIRE].axis, 0.0f, 1e-6);

    input_set_key(&input, 'f', true);
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_FORWARD].down);
    ASSERT_TRUE(values[CORE_APP_ACTION_FIRE].down);
    ASSERT_FLOAT_EQ(values[CORE_APP_ACTION_FIRE].axis, 1.0f, 1e-6);
    break_kernel_action_map_destroy(map);
}

static void assert_default_eval_equal(const BreakKernelActionMap *shared,
                                      const BreakKernelActionMap *from_text,
                                      const InputState *input) {
    BreakKernelActionValue expected[CORE_APP_ACTION_COUNT];
    BreakKernelActionValue actual[CORE_APP_ACTION_COUNT];
    ASSERT_EQ(break_kernel_action_map_eval(shared, input, expected, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_action_map_eval(from_text, input, actual, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    for (u32 i = 0u; i < CORE_APP_ACTION_COUNT; ++i) {
        ASSERT_EQ(actual[i].down, expected[i].down);
        ASSERT_FLOAT_EQ(actual[i].axis, expected[i].axis, 1e-6);
    }
}

TEST(default_text_and_shared_defaults_evaluate_identically) {
    static const i32 default_keys[] = {
        'w', 's', 'a', 'd', 32, 'e', INPUT_MOUSE_LEFT, 275, 279, 'c', 'z'
    };
    static const i32 default_pad_buttons[] = {
        PAD_BTN_SOUTH, PAD_BTN_WEST, PAD_BTN_RB
    };
    BreakKernelActionMap *shared = break_kernel_action_map_create();
    BreakKernelActionMap *from_text = break_kernel_action_map_create();
    ASSERT_NOT_NULL(shared);
    ASSERT_NOT_NULL(from_text);
    ASSERT_EQ(core_app_actions_bind(shared, NULL), BREAK_KERNEL_OK);

    InputBindings parsed;
    ASSERT_TRUE(input_bindings_parse(input_bindings_default_text(),
                                     strlen(input_bindings_default_text()),
                                     &parsed, NULL, NULL));
    ASSERT_EQ(parsed.action_count, (u32)CORE_APP_ACTION_COUNT);
    ASSERT_EQ(core_app_actions_bind(from_text, &parsed), BREAK_KERNEL_OK);

    InputState states[17];
    memset(states, 0, sizeof(states));
    for (u32 i = 0u; i < sizeof(default_keys) / sizeof(default_keys[0]); ++i) {
        input_set_key(&states[i], default_keys[i], true);
    }
    for (u32 i = 0u; i < sizeof(default_pad_buttons) / sizeof(default_pad_buttons[0]); ++i) {
        states[11u + i].pads[0].connected = true;
        input_set_pad_button(&states[11u + i], 0, default_pad_buttons[i], true);
    }
    states[14].pads[0].connected = true;
    states[14].pads[0].axes[PAD_AXIS_LEFT_X] = 0.25f;
    states[14].pads[0].axes[PAD_AXIS_LEFT_Y] = -0.5f;
    states[15].pads[0].connected = true;
    states[15].pads[0].axes[PAD_AXIS_LEFT_X] = -0.75f;
    states[15].pads[0].axes[PAD_AXIS_LEFT_Y] = 0.5f;
    for (u32 i = 0u; i < sizeof(states) / sizeof(states[0]); ++i) {
        assert_default_eval_equal(shared, from_text, &states[i]);
    }

    break_kernel_action_map_destroy(from_text);
    break_kernel_action_map_destroy(shared);
}

TEST(stance_defaults_and_named_rebind) {
    BreakKernelActionMap *map = break_kernel_action_map_create();
    ASSERT_NOT_NULL(map);
    ASSERT_EQ(core_app_actions_bind(map, NULL), BREAK_KERNEL_OK);
    InputState input;
    memset(&input, 0, sizeof(input));
    input_set_key(&input, 'c', true);
    input_set_key(&input, 'z', true);
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_CROUCH].down);
    ASSERT_TRUE(values[CORE_APP_ACTION_PRONE].down);
    InputBindings override;
    const char *text = "version 1\nprone key x 0 1\n";
    ASSERT_TRUE(input_bindings_parse(text, strlen(text), &override, NULL, NULL));
    ASSERT_EQ(core_app_actions_bind(map, &override), BREAK_KERNEL_OK);
    input_set_key(&input, 'z', false);
    input_set_key(&input, 'x', true);
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_PRONE].down);
    input_set_key(&input, 'x', false);
    input_set_key(&input, 'z', true);
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(values[CORE_APP_ACTION_PRONE].down);
    input_set_key(&input, 'z', false);
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_CROUCH].down);
    break_kernel_action_map_destroy(map);
}

TEST(unknown_action_reports_first_name_outside_core_app_table) {
    static const char known_text[] =
        "version 1\nforward key w 0 1\nfire key f 0 1\nload key l 0 1\n";
    static const char unknown_text[] =
        "version 1\nfire key f 0 1\nfrowrad key w 0 1\nreload key r 0 1\n";
    InputBindings bindings;
    ASSERT_EQ(core_app_actions_unknown_action(NULL), NULL);
    ASSERT_TRUE(input_bindings_parse(known_text, strlen(known_text), &bindings, NULL, NULL));
    ASSERT_EQ(core_app_actions_unknown_action(&bindings), NULL);
    ASSERT_TRUE(input_bindings_parse(unknown_text, strlen(unknown_text), &bindings, NULL, NULL));
    ASSERT_STR_EQ(core_app_actions_unknown_action(&bindings), "frowrad");
}

TEST_MAIN_BEGIN()
    RUN_TEST(core_app_defaults_and_partial_override);
    RUN_TEST(default_text_and_shared_defaults_evaluate_identically);
    RUN_TEST(stance_defaults_and_named_rebind);
    RUN_TEST(unknown_action_reports_first_name_outside_core_app_table);
TEST_MAIN_END()
