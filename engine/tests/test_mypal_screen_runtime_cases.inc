/* Test bodies for test_mypal_screen_runtime.c (included once). */

TEST(screen_window_lifecycle_and_double_buffer)
{
  my_lcd_t* lcd;
  int32_t width = 0;
  int32_t height = 0;
  int format = 0;
  int usage = 0;

  g_window = my_pal_window_create(g_pal, 320, 180, "myui Screen TDD");
  ASSERT_NOT_NULL(g_window);
  ASSERT_NOT_NULL(native_window());
  expect_native_size(320, 180);
  expect_native_buffer_count(2);
  ASSERT_EQ(screen_get_window_property_iv(native_window(),
                                          SCREEN_PROPERTY_FORMAT, &format), 0);
  ASSERT_EQ(format, SCREEN_FORMAT_RGBX8888);
  ASSERT_EQ(screen_get_window_property_iv(native_window(),
                                          SCREEN_PROPERTY_USAGE, &usage), 0);
  ASSERT_EQ(usage & (SCREEN_USAGE_READ | SCREEN_USAGE_WRITE),
            SCREEN_USAGE_READ | SCREEN_USAGE_WRITE);

  ASSERT_EQ(my_pal_window_set_title(g_window, "renamed"), MY_RET_OK);
  ASSERT_EQ(my_pal_window_show(g_window), MY_RET_OK);
  ASSERT_EQ(my_pal_window_get_size(g_window, &width, &height), MY_RET_OK);
  ASSERT_EQ(width, 320);
  ASSERT_EQ(height, 180);
  lcd = my_pal_window_get_lcd(g_window);
  ASSERT_NOT_NULL(lcd);
  ASSERT_EQ(my_lcd_get_width(lcd), 320u);
  ASSERT_EQ(my_lcd_get_height(lcd), 180u);
  ASSERT_EQ(my_lcd_get_format(lcd), MY_PIXEL_FORMAT_BGRA8888);

  ASSERT_EQ(my_lcd_begin_frame(lcd, NULL), MY_RET_OK);
  fill_frame(lcd, 0x40u);
  ASSERT_EQ(my_lcd_end_frame(lcd), MY_RET_OK);
  expect_last_frame(1u, 0x40u);

  ASSERT_EQ(my_lcd_begin_frame(lcd, NULL), MY_RET_OK);
  fill_frame(lcd, 0x80u);
  ASSERT_EQ(my_lcd_end_frame(lcd), MY_RET_OK);
  expect_last_frame(2u, 0x80u);

  ASSERT_EQ(my_pal_window_resize(g_window, 160, 120), MY_RET_OK);
  expect_native_size(160, 120);
  expect_native_buffer_count(2);
  ASSERT_EQ(my_pal_window_get_size(g_window, &width, &height), MY_RET_OK);
  ASSERT_EQ(width, 160);
  ASSERT_EQ(height, 120);
  lcd = my_pal_window_get_lcd(g_window);
  ASSERT_NOT_NULL(lcd);
  ASSERT_EQ(my_lcd_get_width(lcd), 160u);
  ASSERT_EQ(my_lcd_get_height(lcd), 120u);
  ASSERT_EQ(my_lcd_begin_frame(lcd, NULL), MY_RET_OK);
  fill_frame(lcd, 0x20u);
  ASSERT_EQ(my_lcd_end_frame(lcd), MY_RET_OK);
  expect_last_frame(3u, 0x20u);
  ASSERT_TRUE(my_pal_time_now_ms(g_pal) > 0u);
}

TEST(screen_external_size_rebuilds_lcd)
{
  my_lcd_t* lcd;
  int32_t width = 0;
  int32_t height = 0;
  g_window = my_pal_window_create(g_pal, 320, 180, "myui external resize");
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(native_resize(160, 120), MY_RET_OK);
  ASSERT_EQ(my_pal_window_get_size(g_window, &width, &height), MY_RET_OK);
  ASSERT_EQ(width, 160);
  ASSERT_EQ(height, 120);
  lcd = my_pal_window_get_lcd(g_window);
  ASSERT_NOT_NULL(lcd);
  ASSERT_EQ(my_lcd_get_width(lcd), 160u);
  ASSERT_EQ(my_lcd_get_height(lcd), 120u);
  expect_native_buffer_count(2);
  ASSERT_EQ(my_lcd_begin_frame(lcd, NULL), MY_RET_OK);
  fill_frame(lcd, 0x30u);
  ASSERT_EQ(my_lcd_end_frame(lcd), MY_RET_OK);
  expect_last_frame(1u, 0x30u);
}

TEST(screen_native_property_resize_event)
{
  my_lcd_t* lcd;
  g_window = my_pal_window_create(g_pal, 320, 180, "myui resize event");
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_window_show(g_window), MY_RET_OK);
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  reset_native_events();
  ASSERT_EQ(native_resize(200, 150), MY_RET_OK);
  ASSERT_EQ(native_send_property(SCREEN_PROPERTY_SIZE), MY_RET_OK);
  ASSERT_NEQ(my_pal_main_loop_add_timer(g_loop, screen_timer_callback, NULL,
                                        1000u), 0u);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_native_count, 1);
  ASSERT_EQ(g_bad_window, 0);
  ASSERT_EQ(g_timer_fires, 1);
  ASSERT_EQ(g_native_events[0].type, MY_EVENT_RESIZE);
  ASSERT_EQ(g_native_events[0].u.resize.w, 200);
  ASSERT_EQ(g_native_events[0].u.resize.h, 150);
  lcd = my_pal_window_get_lcd(g_window);
  ASSERT_NOT_NULL(lcd);
  ASSERT_EQ(my_lcd_get_width(lcd), 200u);
  ASSERT_EQ(my_lcd_get_height(lcd), 150u);
  expect_native_buffer_count(2);
  ASSERT_EQ(my_lcd_begin_frame(lcd, NULL), MY_RET_OK);
  fill_frame(lcd, 0x50u);
  ASSERT_EQ(my_lcd_end_frame(lcd), MY_RET_OK);
  expect_last_frame(1u, 0x50u);
}

TEST(screen_user_event_and_quit)
{
  my_event_t user = my_event_init(MY_EVENT_USER);
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  g_user_events = 0;
  ASSERT_EQ(my_pal_main_loop_post_event(g_loop, &user), MY_RET_OK);
  ASSERT_EQ(my_pal_main_loop_quit(g_loop), MY_RET_OK);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_user_events, 1);
}

TEST(screen_one_shot_timer_wakes_loop)
{
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  g_timer_fires = 0;
  ASSERT_NEQ(my_pal_main_loop_add_timer(g_loop, screen_timer_callback,
                                        g_loop, 1u), 0u);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_timer_fires, 1);
}

TEST(screen_timer_callback_destroys_loop)
{
  my_pal_main_loop_t* loop;
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  loop = g_loop;
  g_timer_fires = 0;
  ASSERT_NEQ(my_pal_main_loop_add_timer(g_loop, screen_destroy_timer_callback,
                                        NULL, 1u), 0u);
  ASSERT_EQ(my_pal_main_loop_run(loop), MY_RET_OK);
  ASSERT_EQ(g_timer_fires, 1);
  ASSERT_TRUE(g_loop == NULL);
}

TEST(screen_command_dispatches_in_loop_context)
{
  my_ui_command_t* command;
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  g_command_executes = 0;
  command = my_ui_command_create(NULL, screen_command_execute, NULL, NULL);
  ASSERT_NOT_NULL(command);
  ASSERT_EQ(my_ui_command_submit(g_loop, command), MY_RET_OK);
  my_ui_command_unref(command);
  ASSERT_EQ(my_pal_main_loop_quit(g_loop), MY_RET_OK);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_command_executes, 1);
}

TEST(screen_process_local_clipboard_full_text)
{
  char buf[32];
  char small[5];
  char source[32] = "process local";
  char* allocated = NULL;
  char* long_text;
  my_pal_t* other;
  const size_t long_length = 16384u;
  size_t i;
  ASSERT_TRUE(my_pal_screen_clipboard_is_process_local());
  ASSERT_EQ(my_pal_clipboard_get_text(g_pal, buf, sizeof(buf)),
            MY_RET_NOT_FOUND);
  ASSERT_EQ(my_pal_clipboard_get_text_alloc(g_pal, NULL, &allocated),
            MY_RET_NOT_FOUND);
  ASSERT_TRUE(allocated == NULL);
  ASSERT_EQ(my_pal_clipboard_get_text(g_pal, NULL, 0u), MY_RET_INVALID_PARAMS);
  other = my_pal_create(NULL);
  ASSERT_NOT_NULL(other);
  ASSERT_EQ(my_pal_clipboard_set_text(g_pal, source), MY_RET_OK);
  source[0] = 'X';
  ASSERT_EQ(my_pal_clipboard_get_text(g_pal, buf, sizeof(buf)), MY_RET_OK);
  ASSERT_STR_EQ(buf, "process local");
  ASSERT_EQ(my_pal_clipboard_get_text(g_pal, small, sizeof(small)), MY_RET_OK);
  ASSERT_STR_EQ(small, "proc");
  ASSERT_EQ(my_pal_clipboard_get_text(other, buf, sizeof(buf)),
            MY_RET_NOT_FOUND);
  my_pal_destroy(other);
  ASSERT_EQ(my_pal_clipboard_set_text(
                g_pal, "\xe6\xb1\x89\xe5\xad\x97\xf0\x9f\x99\x82"), MY_RET_OK);
  ASSERT_EQ(my_pal_clipboard_get_text(g_pal, small, 4u), MY_RET_OK);
  ASSERT_STR_EQ(small, "\xe6\xb1\x89");
  ASSERT_EQ(my_pal_clipboard_get_text(g_pal, small, 2u), MY_RET_OK);
  ASSERT_STR_EQ(small, "");
  ASSERT_EQ(my_pal_clipboard_get_text_alloc(g_pal, NULL, &allocated), MY_RET_OK);
  ASSERT_NOT_NULL(allocated);
  ASSERT_STR_EQ(allocated, "\xe6\xb1\x89\xe5\xad\x97\xf0\x9f\x99\x82");
  my_mem_free(NULL, allocated);
  allocated = NULL;
  ASSERT_EQ(my_pal_clipboard_set_text(g_pal, ""), MY_RET_OK);
  buf[0] = 'X';
  ASSERT_EQ(my_pal_clipboard_get_text(g_pal, buf, sizeof(buf)), MY_RET_OK);
  ASSERT_EQ(buf[0], '\0');
  long_text = my_mem_alloc(NULL, long_length + 1u);
  ASSERT_NOT_NULL(long_text);
  for (i = 0u; i < long_length; ++i) long_text[i] = (char)('a' + i % 26u);
  long_text[long_length] = '\0';
  ASSERT_EQ(my_pal_clipboard_set_text(g_pal, long_text), MY_RET_OK);
  long_text[0] = 'X';
  ASSERT_EQ(my_pal_clipboard_get_text_alloc(g_pal, NULL, &allocated), MY_RET_OK);
  ASSERT_NOT_NULL(allocated);
  ASSERT_EQ(strlen(allocated), long_length);
  ASSERT_EQ(allocated[0], 'a');
  ASSERT_EQ(allocated[long_length - 1u], long_text[long_length - 1u]);
  my_mem_free(NULL, allocated);
  my_mem_free(NULL, long_text);
  ASSERT_EQ(my_pal_clipboard_set_text(g_pal, NULL), MY_RET_OK);
  ASSERT_EQ(my_pal_clipboard_get_text(g_pal, buf, sizeof(buf)),
            MY_RET_NOT_FOUND);
}

TEST(screen_ime_state_is_explicitly_non_native)
{
  my_pal_screen_ime_state_t state;
  char surrounding[16] = "before";
  ASSERT_FALSE(my_pal_screen_has_native_ime());
  g_window = my_pal_window_create(g_pal, 160, 120, "myui IME state");
  ASSERT_NOT_NULL(g_window);
  memset(&state, 0, sizeof(state));
  ASSERT_EQ(my_pal_screen_test_ime_state(g_window, &state), MY_RET_OK);
  ASSERT_FALSE(state.enabled);
  ASSERT_TRUE(state.surrounding == NULL);
  my_pal_window_ime_set_enabled(g_window, true);
  my_pal_window_ime_set_surrounding(g_window, surrounding, 3, 1);
  my_pal_window_ime_set_spot(g_window, 17, 29);
  surrounding[0] = 'X';
  ASSERT_EQ(my_pal_screen_test_ime_state(g_window, &state), MY_RET_OK);
  ASSERT_TRUE(state.enabled);
  ASSERT_STR_EQ(state.surrounding, "before");
  ASSERT_EQ(state.cursor, 3);
  ASSERT_EQ(state.anchor, 1);
  ASSERT_EQ(state.spot_x, 17);
  ASSERT_EQ(state.spot_y, 29);
  my_pal_window_ime_set_enabled(g_window, false);
  my_pal_window_ime_set_surrounding(g_window, NULL, 0, 0);
  ASSERT_EQ(my_pal_screen_test_ime_state(g_window, &state), MY_RET_OK);
  ASSERT_FALSE(state.enabled);
  ASSERT_STR_EQ(state.surrounding, "");
}

TEST(screen_native_pointer_and_keyboard_events)
{
  g_window = my_pal_window_create(g_pal, 320, 180, "myui native input");
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_window_show(g_window), MY_RET_OK);
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  reset_native_events();
  ASSERT_EQ(native_send_pointer(11, 12, SCREEN_LEFT_MOUSE_BUTTON, 0,
                                KEYMOD_SHIFT | KEYMOD_CTRL), MY_RET_OK);
  ASSERT_EQ(native_send_pointer(30, 40, SCREEN_LEFT_MOUSE_BUTTON, 0,
                                KEYMOD_SHIFT | KEYMOD_CTRL), MY_RET_OK);
  ASSERT_EQ(native_send_pointer(30, 40, SCREEN_LEFT_MOUSE_BUTTON, 3,
                                KEYMOD_SHIFT | KEYMOD_CTRL), MY_RET_OK);
  ASSERT_EQ(native_send_pointer(30, 40, 0, 0,
                                KEYMOD_SHIFT | KEYMOD_CTRL), MY_RET_OK);
  ASSERT_EQ(native_send_key('a', KEY_DOWN | KEY_SYM_VALID, KEYMOD_ALT),
            MY_RET_OK);
  ASSERT_EQ(native_send_key('a', KEY_SYM_VALID, KEYMOD_ALT), MY_RET_OK);
  ASSERT_EQ(native_send_key(KEYCODE_RETURN, KEY_DOWN | KEY_SYM_VALID, 0),
            MY_RET_OK);
  ASSERT_EQ(native_send_key(KEYCODE_RETURN, KEY_SYM_VALID, 0), MY_RET_OK);
  ASSERT_NEQ(my_pal_main_loop_add_timer(g_loop, screen_timer_callback, NULL,
                                        1000u), 0u);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_native_count, 8);
  ASSERT_EQ(g_native_overflow, 0);
  ASSERT_EQ(g_bad_window, 0);
  ASSERT_EQ(g_timer_fires, 1);
  ASSERT_EQ(g_native_events[0].type, MY_EVENT_POINTER_DOWN);
  ASSERT_EQ(g_native_events[0].u.pointer.x, 11);
  ASSERT_EQ(g_native_events[0].u.pointer.y, 12);
  ASSERT_EQ(g_native_events[0].u.pointer.button, 1u);
  ASSERT_EQ(g_native_events[0].u.pointer.modifiers,
            MY_KEYMOD_SHIFT | MY_KEYMOD_CTRL);
  ASSERT_EQ(g_native_events[1].type, MY_EVENT_POINTER_MOVE);
  ASSERT_EQ(g_native_events[1].u.pointer.x, 30);
  ASSERT_EQ(g_native_events[1].u.pointer.y, 40);
  ASSERT_EQ(g_native_events[2].type, MY_EVENT_POINTER_WHEEL);
  /* Raw Screen MOUSE_WHEEL is positive for wheel-down (Qt QNX plugin negates
   * it); myui delta is positive for wheel-up like the Wayland PAL. */
  ASSERT_EQ(g_native_events[2].u.pointer.delta, -3);
  ASSERT_EQ(g_native_events[3].type, MY_EVENT_POINTER_UP);
  ASSERT_EQ(g_native_events[3].u.pointer.button, 1u);
  ASSERT_EQ(g_native_events[4].type, MY_EVENT_KEY_DOWN);
  ASSERT_EQ(g_native_events[4].u.key.key, (uint32_t)'a');
  ASSERT_EQ(g_native_events[4].u.key.modifiers, MY_KEYMOD_ALT);
  ASSERT_EQ(g_native_events[5].type, MY_EVENT_KEY_UP);
  ASSERT_EQ(g_native_events[5].u.key.key, (uint32_t)'a');
  ASSERT_EQ(g_native_events[6].type, MY_EVENT_KEY_DOWN);
  ASSERT_EQ(g_native_events[6].u.key.key, MY_KEY_RETURN);
  ASSERT_EQ(g_native_events[7].type, MY_EVENT_KEY_UP);
  ASSERT_EQ(g_native_events[7].u.key.key, MY_KEY_RETURN);
}

TEST(screen_native_keycap_unicode_text_events)
{
  /* Qt QNX plugin model (qqnxscreeneventhandler.cpp): KEY_CAP_VALID is
   * required, the key is SYM when valid (and not 0xFFFFFFFF) else CAP, and
   * text comes only from a valid SYM. Printable ASCII arrives as KEY_DOWN
   * alone (text widgets insert it), other text as IME_COMMIT alone. */
  const int both = KEY_DOWN | KEY_SYM_VALID | KEY_CAP_VALID;
  g_window = my_pal_window_create(g_pal, 160, 120, "myui Unicode keycap");
  ASSERT_NOT_NULL(g_window);
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  reset_native_events();
  ASSERT_EQ(native_send_key_cap('A', 'a', both, KEYMOD_SHIFT), MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(0, 'a', KEY_CAP_VALID, KEYMOD_SHIFT),
            MY_RET_OK);
  ASSERT_EQ(native_send_key_cap('Z', 'z', both, KEYMOD_CTRL | KEYMOD_SHIFT),
            MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(0xe9, 0xe9, both, 0), MY_RET_OK);
  ASSERT_EQ(native_send_key_cap('a', 0xe9, both, 0), MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(0x1f642, 0x1f642, both, 0), MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(0xd800, 'a', both, 0), MY_RET_OK);
  ASSERT_EQ(native_send_key_cap('a', 'a', KEY_DOWN | KEY_SYM_VALID, 0),
            MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(0, 'a', KEY_DOWN | KEY_CAP_VALID, 0),
            MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(0, 'c', KEY_DOWN | KEY_CAP_VALID, KEYMOD_CTRL),
            MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(-1, 'a', both, 0), MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(0xe9, 0xe9, both, KEYMOD_CTRL), MY_RET_OK);
  ASSERT_EQ(native_send_key_cap(KEYCODE_RETURN, KEYCODE_RETURN, both, 0),
            MY_RET_OK);
  ASSERT_NEQ(my_pal_main_loop_add_timer(g_loop, screen_timer_callback, NULL,
                                        1000u), 0u);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_native_count, 8);
  ASSERT_EQ(g_native_overflow, 0);
  ASSERT_EQ(g_bad_window, 0);
  ASSERT_EQ(g_native_events[0].type, MY_EVENT_KEY_DOWN);
  ASSERT_EQ(g_native_events[0].u.key.key, (uint32_t)'A');
  ASSERT_EQ(g_native_events[0].u.key.modifiers, MY_KEYMOD_SHIFT);
  ASSERT_EQ(g_native_events[1].type, MY_EVENT_KEY_UP);
  ASSERT_EQ(g_native_events[1].u.key.key, (uint32_t)'a');
  ASSERT_EQ(g_native_events[2].type, MY_EVENT_KEY_DOWN);
  ASSERT_EQ(g_native_events[2].u.key.key, (uint32_t)'Z');
  ASSERT_EQ(g_native_events[2].u.key.modifiers,
            MY_KEYMOD_CTRL | MY_KEYMOD_SHIFT);
  ASSERT_EQ(g_native_events[3].type, MY_EVENT_IME_COMMIT);
  ASSERT_STR_EQ(g_native_events[3].u.ime.text, "\xc3\xa9");
  ASSERT_EQ(g_native_events[4].type, MY_EVENT_KEY_DOWN);
  ASSERT_EQ(g_native_events[4].u.key.key, (uint32_t)'a');
  ASSERT_EQ(g_native_events[5].type, MY_EVENT_IME_COMMIT);
  ASSERT_STR_EQ(g_native_events[5].u.ime.text, "\xf0\x9f\x99\x82");
  ASSERT_EQ(g_native_events[6].type, MY_EVENT_KEY_DOWN);
  ASSERT_EQ(g_native_events[6].u.key.key, (uint32_t)'c');
  ASSERT_EQ(g_native_events[6].u.key.modifiers, MY_KEYMOD_CTRL);
  ASSERT_EQ(g_native_events[7].type, MY_EVENT_KEY_DOWN);
  ASSERT_EQ(g_native_events[7].u.key.key, MY_KEY_RETURN);
}

TEST(screen_native_displacement_moves_without_fake_wheel)
{
  g_window = my_pal_window_create(g_pal, 160, 120, "myui relative pointer");
  ASSERT_NOT_NULL(g_window);
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  reset_native_events();
  ASSERT_EQ(native_send_pointer(10, 20, 0, 0, 0), MY_RET_OK);
  ASSERT_EQ(native_send_displacement(3, -2, 0, 0), MY_RET_OK);
  ASSERT_EQ(native_send_displacement(-4, 5, SCREEN_LEFT_MOUSE_BUTTON, 2),
            MY_RET_OK);
  ASSERT_EQ(native_send_displacement(1, 1, SCREEN_LEFT_MOUSE_BUTTON, 0),
            MY_RET_OK);
  ASSERT_NEQ(my_pal_main_loop_add_timer(g_loop, screen_timer_callback, NULL,
                                        1000u), 0u);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_native_count, 5);
  ASSERT_EQ(g_native_overflow, 0);
  ASSERT_EQ(g_bad_window, 0);
  ASSERT_EQ(g_native_events[0].type, MY_EVENT_POINTER_MOVE);
  ASSERT_EQ(g_native_events[0].u.pointer.x, 13);
  ASSERT_EQ(g_native_events[0].u.pointer.y, 18);
  ASSERT_EQ(g_native_events[0].u.pointer.delta, 0);
  ASSERT_EQ(g_native_events[1].type, MY_EVENT_POINTER_MOVE);
  ASSERT_EQ(g_native_events[1].u.pointer.x, 9);
  ASSERT_EQ(g_native_events[1].u.pointer.y, 23);
  ASSERT_EQ(g_native_events[1].u.pointer.delta, 0);
  ASSERT_EQ(g_native_events[2].type, MY_EVENT_POINTER_WHEEL);
  ASSERT_EQ(g_native_events[2].u.pointer.x, 9);
  ASSERT_EQ(g_native_events[2].u.pointer.y, 23);
  ASSERT_EQ(g_native_events[2].u.pointer.delta, -2);
  ASSERT_EQ(g_native_events[3].type, MY_EVENT_POINTER_DOWN);
  ASSERT_EQ(g_native_events[3].u.pointer.x, 9);
  ASSERT_EQ(g_native_events[3].u.pointer.y, 23);
  ASSERT_EQ(g_native_events[4].type, MY_EVENT_POINTER_MOVE);
  ASSERT_EQ(g_native_events[4].u.pointer.x, 10);
  ASSERT_EQ(g_native_events[4].u.pointer.y, 24);
  ASSERT_EQ(g_native_events[4].u.pointer.delta, 0);
}

TEST(screen_native_close_has_source_window)
{
  g_window = my_pal_window_create(g_pal, 160, 120, "myui native close");
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_window_show(g_window), MY_RET_OK);
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  reset_native_events();
  ASSERT_EQ(native_send_close(), MY_RET_OK);
  ASSERT_NEQ(my_pal_main_loop_add_timer(g_loop, screen_timer_callback, NULL,
                                        1000u), 0u);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_native_count, 1);
  ASSERT_EQ(g_native_overflow, 0);
  ASSERT_EQ(g_bad_window, 0);
  ASSERT_EQ(g_native_events[0].type, MY_EVENT_QUIT);
  ASSERT_EQ(g_timer_fires, 0);
}

TEST(screen_standard_manager_close_subtype)
{
  /* Window managers request close with SCREEN_EVENT_MANAGER whose SUBTYPE is
   * SCREEN_EVENT_CLOSE (Qt QNX plugin handleManagerEvent); other subtypes are
   * ignored. Not yet verified on a target. */
  g_window = my_pal_window_create(g_pal, 160, 120, "myui manager close");
  ASSERT_NOT_NULL(g_window);
  g_loop = my_pal_main_loop_create(g_pal);
  ASSERT_NOT_NULL(g_loop);
  reset_native_events();
  ASSERT_EQ(native_send_manager(SCREEN_EVENT_POINTER), MY_RET_OK);
  ASSERT_EQ(native_send_manager(SCREEN_EVENT_CLOSE), MY_RET_OK);
  ASSERT_NEQ(my_pal_main_loop_add_timer(g_loop, screen_timer_callback, NULL,
                                        1000u), 0u);
  ASSERT_EQ(my_pal_main_loop_run(g_loop), MY_RET_OK);
  ASSERT_EQ(g_native_count, 1);
  ASSERT_EQ(g_bad_window, 0);
  ASSERT_EQ(g_native_events[0].type, MY_EVENT_QUIT);
  ASSERT_EQ(g_timer_fires, 0);
}

TEST(screen_gles_unavailable_is_fail_closed_and_balanced)
{
  my_allocator_t* debug = my_allocator_debug_create(NULL);
  my_pal_t* pal;
  my_pal_window_t* window;
  my_pal_gl_t* gl;
  ASSERT_NOT_NULL(debug);
  pal = my_pal_create(debug);
  ASSERT_NOT_NULL(pal);
  window = my_pal_window_create(pal, 64, 48, "myui GLES unavailable");
  ASSERT_NOT_NULL(window);
  gl = my_pal_window_gl_enable(window);
  ASSERT_TRUE(gl == NULL);
  ASSERT_TRUE(my_pal_window_gl_enable_api(window, MY_PAL_GL_API_GLES2) == NULL);
  ASSERT_TRUE(my_pal_window_gl_enable_api(window, MY_PAL_GL_API_OPENGL) == NULL);
  my_pal_gl_destroy(gl);
  my_pal_gl_destroy(gl);
  my_pal_window_destroy(window);
  my_pal_destroy(pal);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 0);
  my_allocator_debug_destroy(debug);
}
