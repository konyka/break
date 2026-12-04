#include "test_framework.h"
#include "mypal/screen/my_pal_screen.h"
#include "myui/my_ui_command_internal.h"
#include <errno.h>
#include <screen/screen.h>
#include <sys/keycodes.h>

#define NATIVE_EVENT_LIMIT 16u

static my_pal_t* g_pal;
static my_pal_window_t* g_window;
static my_pal_main_loop_t* g_loop;
static int g_user_events;
static int g_timer_fires;
static int g_command_executes;
static int g_native_count;
static int g_native_overflow;
static int g_bad_window;
static my_event_t g_native_events[NATIVE_EVENT_LIMIT];
static char g_native_text[NATIVE_EVENT_LIMIT][8];

static my_ret_t screen_event_handler(void* context, my_pal_window_t* window,
                                     const my_event_t* event) {
  (void)context;
  if (event->type == MY_EVENT_USER) g_user_events++;
  if (event->type == MY_EVENT_COMMAND) {
    my_ui_command_dispatch((my_ui_command_t*)event->u.command.data);
  }
  if (event->type != MY_EVENT_USER && event->type != MY_EVENT_COMMAND) {
    if (window != g_window) g_bad_window++;
    if ((uint32_t)g_native_count < NATIVE_EVENT_LIMIT) {
      g_native_events[g_native_count] = *event;
      if ((event->type == MY_EVENT_IME_PREEDIT ||
           event->type == MY_EVENT_IME_COMMIT) &&
          event->u.ime.text != NULL) {
        size_t length = strlen(event->u.ime.text);
        if (length >= sizeof(g_native_text[0])) {
          g_native_overflow++;
          length = sizeof(g_native_text[0]) - 1u;
        }
        memcpy(g_native_text[g_native_count], event->u.ime.text, length);
        g_native_text[g_native_count][length] = '\0';
        g_native_events[g_native_count].u.ime.text =
            g_native_text[g_native_count];
      }
    } else {
      g_native_overflow++;
    }
    g_native_count++;
    if (event->type == MY_EVENT_QUIT) {
      (void)my_pal_main_loop_quit(g_loop);
    }
  }
  return MY_RET_OK;
}

static my_ret_t screen_timer_callback(void* context) {
  (void)context;
  g_timer_fires++;
  (void)my_pal_main_loop_quit(g_loop);
  return MY_RET_FAIL;
}

static my_ret_t screen_destroy_timer_callback(void* context) {
  (void)context;
  g_timer_fires++;
  my_pal_main_loop_destroy(g_loop);
  g_loop = NULL;
  return MY_RET_FAIL;
}

static my_ret_t screen_command_execute(void* context) {
  (void)context;
  g_command_executes++;
  (void)my_pal_main_loop_quit(g_loop);
  return MY_RET_OK;
}

static void cleanup_window(void) {
  if (g_window != NULL) {
    my_pal_window_destroy(g_window);
    g_window = NULL;
  }
}

static void cleanup_loop(void) {
  if (g_loop != NULL) {
    my_pal_main_loop_destroy(g_loop);
    g_loop = NULL;
  }
}

static screen_window_t native_window(void) {
  return (screen_window_t)my_pal_screen_native_window(g_window);
}

static void expect_native_size(int width, int height) {
  int size[2] = {0, 0};
  ASSERT_EQ(screen_get_window_property_iv(native_window(), SCREEN_PROPERTY_SIZE,
                                          size), 0);
  ASSERT_EQ(size[0], width);
  ASSERT_EQ(size[1], height);
  size[0] = 0;
  size[1] = 0;
  ASSERT_EQ(screen_get_window_property_iv(
                native_window(), SCREEN_PROPERTY_BUFFER_SIZE, size), 0);
  ASSERT_EQ(size[0], width);
  ASSERT_EQ(size[1], height);
}

static void expect_native_buffer_count(int expected) {
  int count = 0;
  ASSERT_EQ(screen_get_window_property_iv(
                native_window(), SCREEN_PROPERTY_RENDER_BUFFER_COUNT, &count),
            0);
  ASSERT_EQ(count, expected);
}

static const uint8_t* g_frame_pixels;
static uint8_t g_frame_pixel_value;
static const uint8_t* g_first_pixels;
static uint8_t g_first_pixel_value;

static void fill_frame(my_lcd_t* lcd, uint8_t value) {
  uint32_t y;
  uint32_t width = my_lcd_get_width(lcd);
  uint32_t height = my_lcd_get_height(lcd);
  uint32_t stride = my_lcd_get_stride(lcd);
  uint8_t* pixels = my_lcd_get_buffer(lcd);
  ASSERT_NOT_NULL(pixels);
  ASSERT_TRUE(stride >= width * 4u);
  for (y = 0; y < height; ++y) memset(pixels + y * stride, value, width * 4u);
  g_frame_pixels = pixels;
  g_frame_pixel_value = pixels[0];
}

static void expect_last_frame(uint32_t count, uint8_t expected) {
  ASSERT_EQ(my_pal_screen_test_post_count(g_window), count);
  ASSERT_NOT_NULL(g_frame_pixels);
  if (count == 1u) {
    g_first_pixels = g_frame_pixels;
    g_first_pixel_value = g_frame_pixel_value;
  } else if (count == 2u) {
    ASSERT_TRUE(g_frame_pixels != g_first_pixels);
    ASSERT_EQ(g_first_pixel_value, 0x40u);
  }
  ASSERT_EQ(g_frame_pixel_value, expected);
}

static my_ret_t native_event_begin(int type, screen_event_t* event) {
  screen_window_t window = native_window();
  *event = NULL;
  if (screen_create_event(event) != 0 ||
      screen_set_event_property_iv(*event, SCREEN_PROPERTY_TYPE, &type) != 0 ||
      screen_set_event_property_pv(*event, SCREEN_PROPERTY_WINDOW,
                                   (void**)&window) != 0) {
    if (*event != NULL) (void)screen_destroy_event(*event);
    *event = NULL;
    return MY_RET_FAIL;
  }
  return MY_RET_OK;
}

static my_ret_t native_event_send(screen_event_t event) {
  screen_context_t context =
      (screen_context_t)my_pal_screen_native_context(g_pal);
  int result = screen_send_event(context, event, getpid());
  int error = errno;
  (void)screen_destroy_event(event);
  errno = error;
  return result == 0 ? MY_RET_OK : MY_RET_FAIL;
}

static my_ret_t native_send_pointer(int x, int y, int buttons, int wheel,
                                    int modifiers) {
  screen_event_t event;
  int position[2] = {x, y};
  int flags = SCREEN_FLAG_POSITION_VALID;
  if (native_event_begin(SCREEN_EVENT_POINTER, &event) != MY_RET_OK) {
    return MY_RET_FAIL;
  }
  if (screen_set_event_property_iv(event, SCREEN_PROPERTY_POSITION, position) !=
          0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_BUTTONS, &buttons) !=
          0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_MOUSE_WHEEL, &wheel) !=
          0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_MODIFIERS,
                                   &modifiers) != 0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_FLAGS, &flags) != 0) {
    (void)screen_destroy_event(event);
    return MY_RET_FAIL;
  }
  return native_event_send(event);
}

static my_ret_t native_send_displacement(int dx, int dy, int buttons,
                                         int wheel) {
  screen_event_t event;
  int displacement[2] = {dx, dy};
  int flags = SCREEN_FLAG_DISPLACEMENT_VALID;
  int modifiers = 0;
  if (native_event_begin(SCREEN_EVENT_POINTER, &event) != MY_RET_OK) {
    return MY_RET_FAIL;
  }
  if (screen_set_event_property_iv(event, SCREEN_PROPERTY_DISPLACEMENT,
                                   displacement) != 0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_BUTTONS, &buttons) !=
          0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_MOUSE_WHEEL, &wheel) !=
          0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_MODIFIERS,
                                   &modifiers) != 0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_FLAGS, &flags) != 0) {
    (void)screen_destroy_event(event);
    return MY_RET_FAIL;
  }
  return native_event_send(event);
}

static my_ret_t native_send_key_cap(int symbol, int cap, int flags,
                                    int modifiers) {
  screen_event_t event;
  if (native_event_begin(SCREEN_EVENT_KEYBOARD, &event) != MY_RET_OK) {
    return MY_RET_FAIL;
  }
  if (screen_set_event_property_iv(event, SCREEN_PROPERTY_SYM, &symbol) != 0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_KEY_CAP, &cap) != 0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_FLAGS, &flags) != 0 ||
      screen_set_event_property_iv(event, SCREEN_PROPERTY_MODIFIERS,
                                   &modifiers) != 0) {
    (void)screen_destroy_event(event);
    return MY_RET_FAIL;
  }
  return native_event_send(event);
}

static my_ret_t native_send_key(int symbol, int flags, int modifiers) {
  return native_send_key_cap(symbol, symbol, flags | KEY_CAP_VALID, modifiers);
}

static my_ret_t native_resize(int width, int height) {
  int size[2] = {width, height};
  screen_context_t context =
      (screen_context_t)my_pal_screen_native_context(g_pal);
  if (screen_set_window_property_iv(native_window(), SCREEN_PROPERTY_SIZE,
                                    size) != 0 ||
      screen_flush_context(context, 0) != 0) {
    return MY_RET_FAIL;
  }
  return MY_RET_OK;
}

static my_ret_t native_send_property(int property) {
  screen_event_t event;
  if (native_event_begin(SCREEN_EVENT_PROPERTY, &event) != MY_RET_OK) {
    return MY_RET_FAIL;
  }
  if (screen_set_event_property_iv(event, SCREEN_PROPERTY_NAME, &property) !=
      0) {
    (void)screen_destroy_event(event);
    return MY_RET_FAIL;
  }
  return native_event_send(event);
}

static my_ret_t native_send_manager(int subtype) {
  screen_context_t context = NULL;
  screen_event_t event;
  int result;
  int error;
  if (screen_create_context(&context, SCREEN_WINDOW_MANAGER_CONTEXT) != 0 ||
      native_event_begin(SCREEN_EVENT_MANAGER, &event) != MY_RET_OK) {
    if (context != NULL) (void)screen_destroy_context(context);
    return MY_RET_FAIL;
  }
  if (screen_set_event_property_iv(event, SCREEN_PROPERTY_SUBTYPE, &subtype) !=
      0) {
    (void)screen_destroy_event(event);
    (void)screen_destroy_context(context);
    return MY_RET_FAIL;
  }
  result = screen_send_event(context, event, getpid());
  error = errno;
  (void)screen_destroy_event(event);
  (void)screen_destroy_context(context);
  errno = error;
  return result == 0 ? MY_RET_OK : MY_RET_FAIL;
}

static my_ret_t native_send_close(void) {
  return native_send_manager((int)MY_PAL_SCREEN_MANAGER_CLOSE);
}

static void reset_native_events(void) {
  g_native_count = 0;
  g_native_overflow = 0;
  g_bad_window = 0;
  g_timer_fires = 0;
}

#include "test_mypal_screen_runtime_cases.inc"

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  g_pal = my_pal_create(NULL);
  if (g_pal == NULL) {
    printf("SKIP: no usable QNX Screen service\n");
    return getenv("BREAK_QNX_SCREEN_REQUIRED") != NULL ? 1 : 77;
  }
  (void)my_pal_set_event_handler(g_pal, screen_event_handler, NULL);
  printf("=== Running Tests ===\n");
  RUN_TEST(screen_window_lifecycle_and_double_buffer);
  cleanup_window();
  RUN_TEST(screen_external_size_rebuilds_lcd);
  cleanup_window();
  RUN_TEST(screen_native_property_resize_event);
  cleanup_loop();
  cleanup_window();
  RUN_TEST(screen_user_event_and_quit);
  cleanup_loop();
  RUN_TEST(screen_one_shot_timer_wakes_loop);
  cleanup_loop();
  RUN_TEST(screen_timer_callback_destroys_loop);
  cleanup_loop();
  RUN_TEST(screen_command_dispatches_in_loop_context);
  cleanup_loop();
  RUN_TEST(screen_process_local_clipboard_full_text);
  RUN_TEST(screen_ime_state_is_explicitly_non_native);
  cleanup_window();
  RUN_TEST(screen_native_pointer_and_keyboard_events);
  cleanup_loop();
  cleanup_window();
  RUN_TEST(screen_native_keycap_unicode_text_events);
  cleanup_loop();
  cleanup_window();
  RUN_TEST(screen_native_displacement_moves_without_fake_wheel);
  cleanup_loop();
  cleanup_window();
  RUN_TEST(screen_native_close_has_source_window);
  cleanup_loop();
  cleanup_window();
  RUN_TEST(screen_standard_manager_close_subtype);
  cleanup_loop();
  cleanup_window();
  RUN_TEST(screen_gles_unavailable_is_fail_closed_and_balanced);
  my_pal_destroy(g_pal);
  printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass,
         g_test_fail, g_test_count);
  return g_test_fail > 0 ? 1 : 0;
}
