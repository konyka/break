#include "test_framework.h"
#if defined(MYUI_SCREEN_PAL_REAL_SERVICE)
#error "this suite drives the fake Screen service and cannot build against real libscreen"
#endif
#include "mypal/screen/my_pal_screen.h"
#include "mypal/screen/my_pal_screen_cursor.h"
#include <errno.h>
#include <platform/time.h>
#include <screen/screen.h>
#include <unistd.h>
#include "fake_screen_pal.h"

enum { kWidth = 160, kHeight = 120, kSmallWidth = 96, kSmallHeight = 64 };

static my_pal_t* g_pal;
static my_pal_window_t* g_window;
static my_pal_main_loop_t* g_loop;
static int32_t g_width;
static int32_t g_height;
static uint8_t g_clean[kWidth * kHeight * 4];
static uint8_t g_expected[kWidth * kHeight * 4];
static int g_post_count;
static int g_post_rect_count;
static my_rect_t g_post_rect;
static int g_fail_next_post;
static int g_fail_next_dequeue;
static uint64_t g_post_us[8];
static my_cursor_t g_hover_shape = (my_cursor_t)-1;

static int cursor_hook(void* context, const fake_screen_call_t* call) {
  (void)context;
  if (call->op == FAKE_SCREEN_OP_DEQUEUE && g_fail_next_dequeue != 0) {
    int error = g_fail_next_dequeue;
    g_fail_next_dequeue = 0;
    return error;
  }
  if (call->op != FAKE_SCREEN_OP_POST) return 0;
  if (g_fail_next_post != 0) {
    int error = g_fail_next_post;
    g_fail_next_post = 0;
    return error;
  }
  if (g_post_count < 8) g_post_us[g_post_count] = time_microseconds();
  g_post_count++;
  g_post_rect_count = call->count;
  g_post_rect = call->count > 0 && call->rects != NULL
                    ? my_rect_init(call->rects[0], call->rects[1],
                                   call->rects[2], call->rects[3])
                    : my_rect_init(0, 0, 0, 0);
  return 0;
}

static my_ret_t cursor_event_handler(void* context, my_pal_window_t* window,
                                     const my_event_t* event) {
  (void)context;
  if (event->type == MY_EVENT_POINTER_MOVE && window != NULL &&
      g_hover_shape != (my_cursor_t)-1) {
    (void)my_pal_window_set_cursor(window, g_hover_shape);
  }
  return MY_RET_OK;
}

static my_ret_t quit_timer(void* context) {
  (void)context;
  (void)my_pal_main_loop_quit(g_loop);
  return MY_RET_FAIL;
}

static screen_window_t native_window(void) {
  return (screen_window_t)my_pal_screen_native_window(g_window);
}

static my_ret_t send_pointer(int x, int y) {
  screen_window_t window = native_window();
  screen_event_t event = NULL;
  int type = SCREEN_EVENT_POINTER;
  int position[2] = {x, y};
  int buttons = 0;
  int result;
  if (screen_create_event(&event) != 0) return MY_RET_FAIL;
  result = screen_set_event_property_iv(event, SCREEN_PROPERTY_TYPE, &type) ||
           screen_set_event_property_pv(event, SCREEN_PROPERTY_WINDOW,
                                        (void**)&window) ||
           screen_set_event_property_iv(event, SCREEN_PROPERTY_SOURCE_POSITION,
                                        position) ||
           screen_set_event_property_iv(event, SCREEN_PROPERTY_POSITION,
                                        position) ||
           screen_set_event_property_iv(event, SCREEN_PROPERTY_BUTTONS,
                                        &buttons) ||
           screen_send_event(
               (screen_context_t)my_pal_screen_native_context(g_pal), event,
               getpid());
  (void)screen_destroy_event(event);
  return result == 0 ? MY_RET_OK : MY_RET_FAIL;
}

/* A loop stays quit once quit, so each run uses a fresh one. */
static my_ret_t run_loop_for(uint32_t ms) {
  my_ret_t result = MY_RET_FAIL;
  g_loop = my_pal_main_loop_create(g_pal);
  if (g_loop != NULL &&
      my_pal_main_loop_add_timer(g_loop, quit_timer, NULL, ms) != 0u) {
    result = my_pal_main_loop_run(g_loop);
  }
  if (g_loop != NULL) my_pal_main_loop_destroy(g_loop);
  g_loop = NULL;
  return result;
}

static my_ret_t run_loop(void) {
  return run_loop_for(10u);
}

/* Runs the loop until no cursor post is pending (bounded). */
static my_ret_t settle_cursor(void) {
  my_pal_screen_cursor_state_t state;
  uint32_t i;
  for (i = 0u; i < 20u; ++i) {
    my_ret_t result = run_loop();
    if (result != MY_RET_OK) return result;
    if (my_pal_screen_test_cursor_state(g_window, &state) != MY_RET_OK) {
      return MY_RET_FAIL;
    }
    if (!state.pending) return MY_RET_OK;
  }
  return MY_RET_PENDING;
}

/* Runs short loops until at least count posts happened (bounded to ~2 s), so
 * a slow or contended host cannot quit the loop before the event is read. */
static my_ret_t wait_for_posts(int count) {
  uint32_t i;
  for (i = 0u; i < 2000u && g_post_count < count; ++i) {
    my_ret_t result = run_loop_for(1u);
    if (result != MY_RET_OK) return result;
  }
  return g_post_count >= count ? MY_RET_OK : MY_RET_PENDING;
}

static my_ret_t move_pointer(int x, int y) {
  if (send_pointer(x, y) != MY_RET_OK) return MY_RET_FAIL;
  return settle_cursor();
}

static void clean_fill(const my_rect_t* rect, uint8_t r, uint8_t g,
                       uint8_t b) {
  int32_t y;
  int32_t x;
  for (y = rect->y; y < rect->y + rect->h; ++y) {
    for (x = rect->x; x < rect->x + rect->w; ++x) {
      uint8_t* pixel = g_clean + ((size_t)y * (size_t)g_width + (size_t)x) * 4u;
      pixel[0] = b;
      pixel[1] = g;
      pixel[2] = r;
      pixel[3] = 255u;
    }
  }
}

static my_ret_t draw_frame(const my_rect_t* dirty, uint8_t r, uint8_t g,
                           uint8_t b) {
  my_rect_t full = my_rect_init(0, 0, g_width, g_height);
  const my_rect_t* area = dirty != NULL ? dirty : &full;
  my_lcd_t* lcd = my_pal_window_get_lcd(g_window);
  my_ret_t result;
  if (lcd == NULL) return MY_RET_FAIL;
  result = my_lcd_begin_frame(lcd, dirty);
  if (result != MY_RET_OK) return result;
  result = my_lcd_fill_rect(lcd, area, my_color_rgba(r, g, b, 255u));
  if (result != MY_RET_OK) {
    (void)my_lcd_end_frame(lcd);
    return result;
  }
  clean_fill(area, r, g, b);
  return my_lcd_end_frame(lcd);
}

/* Expected display: the clean content plus, when visible, the cursor drawn
 * by the separately tested composite at (x, y) with shape. */
static void build_expected(bool visible, my_cursor_t shape, int32_t x,
                           int32_t y) {
  my_screen_cursor_t cursor;
  memcpy(g_expected, g_clean, (size_t)g_width * (size_t)g_height * 4u);
  if (!visible) return;
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  (void)my_screen_cursor_set_shape(&cursor, shape);
  my_screen_cursor_set_position(&cursor, x, y);
  (void)my_screen_cursor_composite(&cursor, g_expected,
                                   (uint32_t)g_width * 4u, g_width, g_height,
                                   MY_PIXEL_FORMAT_BGRA8888);
}

static uint32_t displayed_mismatches(void) {
  uint32_t mismatches = 0u;
  int32_t y;
  int32_t x;
  for (y = 0; y < g_height; ++y) {
    for (x = 0; x < g_width; ++x) {
      uint8_t pixel[4];
      const uint8_t* expected =
          g_expected + ((size_t)y * (size_t)g_width + (size_t)x) * 4u;
      if (!fake_screen_displayed_pixel(native_window(), x, y, pixel) ||
          memcmp(pixel, expected, 4u) != 0) {
        if (mismatches == 0u) {
          printf("  first mismatch at (%d,%d): got %u,%u,%u,%u want "
                 "%u,%u,%u,%u\n",
                 x, y, pixel[0], pixel[1], pixel[2], pixel[3], expected[0],
                 expected[1], expected[2], expected[3]);
        }
        mismatches++;
      }
    }
  }
  return mismatches;
}

static bool rect_equal(my_rect_t a, my_rect_t b) {
  return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

static bool posted_rect_is(my_rect_t expected) {
  bool same = g_post_rect_count == 1 && rect_equal(g_post_rect, expected);
  if (!same) {
    printf("  posted rect count=%d (%d,%d %dx%d), expected (%d,%d %dx%d)\n",
           g_post_rect_count, g_post_rect.x, g_post_rect.y, g_post_rect.w,
           g_post_rect.h, expected.x, expected.y, expected.w, expected.h);
  }
  return same;
}

static my_rect_t union_of(size_t count, const my_rect_t* rects) {
  my_rect_t out = my_rect_init(0, 0, 0, 0);
  size_t i;
  for (i = 0u; i < count; ++i) my_rect_union(&out, &rects[i], &out);
  return out;
}

#define UNION_OF(...)                                              \
  union_of(sizeof((my_rect_t[]){__VA_ARGS__}) / sizeof(my_rect_t), \
           (my_rect_t[]){__VA_ARGS__})

/* The window-clipped rect of an arrow cursor whose hotspot is (x, y). */
static my_rect_t arrow_at(int32_t x, int32_t y) {
  my_rect_t bounds = my_rect_init(0, 0, g_width, g_height);
  my_rect_t rect = my_rect_init(x, y, MY_SCREEN_CURSOR_SIZE,
                                MY_SCREEN_CURSOR_SIZE);
  my_rect_t clipped = my_rect_init(0, 0, 0, 0);
  (void)my_rect_intersect(&rect, &bounds, &clipped);
  return clipped;
}

static void open_window(void) {
  g_width = kWidth;
  g_height = kHeight;
  memset(g_clean, 0, sizeof(g_clean));
  g_window = my_pal_window_create(g_pal, kWidth, kHeight, "myui cursor");
  g_fail_next_post = 0;
  g_fail_next_dequeue = 0;
  g_hover_shape = (my_cursor_t)-1;
  g_post_count = 0;
  g_post_rect_count = -1;
}

static void close_window(void) {
  if (g_window != NULL) my_pal_window_destroy(g_window);
  g_window = NULL;
}

TEST(cursor_is_off_by_default_and_set_cursor_stays_unsupported)
{
  my_pal_screen_cursor_state_t state;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
  ASSERT_FALSE(state.enabled);
  ASSERT_EQ(state.shape, MY_CURSOR_ARROW);
  ASSERT_EQ(my_pal_window_set_cursor(g_window, MY_CURSOR_HAND),
            MY_RET_NOT_SUPPORTED);
  ASSERT_EQ(my_pal_window_set_cursor(g_window, (my_cursor_t)99),
            MY_RET_NOT_SUPPORTED);
  ASSERT_EQ(draw_frame(NULL, 40u, 80u, 120u), MY_RET_OK);
  g_post_count = 0;
  ASSERT_EQ(move_pointer(20, 30), MY_RET_OK);
  ASSERT_EQ(g_post_count, 0);
  build_expected(false, MY_CURSOR_ARROW, 0, 0);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
  ASSERT_TRUE(state.has_position);
  ASSERT_EQ(state.x, 20);
  ASSERT_EQ(state.y, 30);
  ASSERT_EQ(state.shape, MY_CURSOR_HAND);
  ASSERT_TRUE(my_rect_is_empty(&state.posted));
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(NULL, true),
            MY_RET_INVALID_PARAMS);
}

TEST(cursor_motion_presents_old_and_new_rect_without_trails)
{
  static const int32_t path[][2] = {{40, 30}, {12, 50}, {100, 84},
                                    {104, 86}, {150, 110}, {-4, -6}, {3, 2}};
  my_pal_screen_cursor_state_t state;
  int32_t previous[2] = {10, 10};
  size_t i;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(my_pal_window_set_cursor(g_window, MY_CURSOR_ARROW), MY_RET_OK);
  ASSERT_EQ(move_pointer(10, 10), MY_RET_OK);
  ASSERT_EQ(g_post_count, 0);
  ASSERT_EQ(draw_frame(NULL, 40u, 80u, 120u), MY_RET_OK);
  ASSERT_EQ(g_post_rect_count, 0);
  build_expected(true, MY_CURSOR_ARROW, 10, 10);
  ASSERT_EQ(displayed_mismatches(), 0u);
  for (i = 0u; i < sizeof(path) / sizeof(path[0]); ++i) {
    my_rect_t visible = arrow_at(path[i][0], path[i][1]);
    int posts = g_post_count;
    ASSERT_EQ(move_pointer(path[i][0], path[i][1]), MY_RET_OK);
    ASSERT_EQ(g_post_count, posts + 1);
    ASSERT_TRUE(posted_rect_is(
        UNION_OF(arrow_at(previous[0], previous[1]), visible)));
    build_expected(true, MY_CURSOR_ARROW, path[i][0], path[i][1]);
    ASSERT_EQ(displayed_mismatches(), 0u);
    ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
    ASSERT_TRUE(rect_equal(state.posted, visible));
    previous[0] = path[i][0];
    previous[1] = path[i][1];
  }
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, false),
            MY_RET_OK);
  ASSERT_EQ(settle_cursor(), MY_RET_OK);
  ASSERT_TRUE(posted_rect_is(arrow_at(3, 2)));
  build_expected(false, MY_CURSOR_ARROW, 0, 0);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
  ASSERT_TRUE(my_rect_is_empty(&state.posted));
  {
    int posts = g_post_count;
    ASSERT_EQ(move_pointer(50, 50), MY_RET_OK);
    ASSERT_EQ(g_post_count, posts);
  }
}

TEST(cursor_app_frames_repair_cursor_from_clean_shadow)
{
  const my_rect_t far = {120, 10, 8, 8};
  my_pal_screen_cursor_state_t state;
  uint32_t i;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(30, 20), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 40u, 80u, 120u), MY_RET_OK);
  for (i = 0u; i < 6u; ++i) {
    const my_rect_t under = {28 + (int32_t)i, 18 + (int32_t)i, 8, 8};
    const my_rect_t* app = i % 2u == 0u ? &under : &far;
    ASSERT_EQ(draw_frame(app, (uint8_t)(20u * i), 200u, 7u), MY_RET_OK);
    ASSERT_TRUE(posted_rect_is(UNION_OF(*app, arrow_at(30, 20))));
    build_expected(true, MY_CURSOR_ARROW, 30, 20);
    ASSERT_EQ(displayed_mismatches(), 0u);
  }
  ASSERT_EQ(move_pointer(70, 60), MY_RET_OK);
  build_expected(true, MY_CURSOR_ARROW, 70, 60);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, false),
            MY_RET_OK);
  ASSERT_EQ(draw_frame(&far, 1u, 2u, 3u), MY_RET_OK);
  ASSERT_TRUE(posted_rect_is(UNION_OF(far, arrow_at(70, 60))));
  ASSERT_EQ(draw_frame(&far, 4u, 5u, 6u), MY_RET_OK);
  build_expected(false, MY_CURSOR_ARROW, 0, 0);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
  ASSERT_TRUE(my_rect_is_empty(&state.posted));
}

TEST(cursor_shape_change_redraws_in_place)
{
  int posts;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(30, 30), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 90u, 90u, 90u), MY_RET_OK);
  build_expected(true, MY_CURSOR_ARROW, 30, 30);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(my_pal_window_set_cursor(g_window, MY_CURSOR_TEXT), MY_RET_OK);
  ASSERT_EQ(settle_cursor(), MY_RET_OK);
  ASSERT_TRUE(posted_rect_is(
      UNION_OF(arrow_at(30, 30), my_rect_init(23, 23, 16, 16))));
  build_expected(true, MY_CURSOR_TEXT, 30, 30);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(my_pal_window_set_cursor(g_window, MY_CURSOR_HAND), MY_RET_OK);
  ASSERT_EQ(settle_cursor(), MY_RET_OK);
  ASSERT_TRUE(posted_rect_is(UNION_OF(my_rect_init(23, 23, 16, 16),
                                      my_rect_init(25, 30, 16, 16))));
  build_expected(true, MY_CURSOR_HAND, 30, 30);
  ASSERT_EQ(displayed_mismatches(), 0u);
  posts = g_post_count;
  ASSERT_EQ(my_pal_window_set_cursor(g_window, MY_CURSOR_HAND), MY_RET_OK);
  ASSERT_EQ(my_pal_window_set_cursor(g_window, (my_cursor_t)7),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(settle_cursor(), MY_RET_OK);
  ASSERT_EQ(g_post_count, posts);
  ASSERT_EQ(draw_frame(&(my_rect_t){130, 100, 4, 4}, 7u, 7u, 7u), MY_RET_OK);
  build_expected(true, MY_CURSOR_HAND, 30, 30);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

TEST(cursor_damage_survives_failed_post)
{
  const my_rect_t first = {140, 4, 6, 6};
  const my_rect_t second = {62, 42, 6, 6};
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(20, 20), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 50u, 60u, 70u), MY_RET_OK);
  g_fail_next_post = EIO;
  ASSERT_EQ(send_pointer(60, 40), MY_RET_OK);
  ASSERT_EQ(send_pointer(90, 70), MY_RET_OK);
  ASSERT_EQ(run_loop(), MY_RET_OK);
  ASSERT_EQ(g_fail_next_post, 0);
  ASSERT_TRUE(posted_rect_is(UNION_OF(arrow_at(20, 20), arrow_at(90, 70))));
  build_expected(true, MY_CURSOR_ARROW, 90, 70);
  ASSERT_EQ(displayed_mismatches(), 0u);

  g_fail_next_post = EIO;
  ASSERT_EQ(draw_frame(&first, 11u, 12u, 13u), MY_RET_FAIL);
  ASSERT_EQ(draw_frame(&second, 1u, 2u, 3u), MY_RET_OK);
  ASSERT_TRUE(posted_rect_is(UNION_OF(first, second, arrow_at(90, 70))));
  build_expected(true, MY_CURSOR_ARROW, 90, 70);
  ASSERT_EQ(displayed_mismatches(), 0u);

  g_fail_next_post = EIO;
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, false),
            MY_RET_OK);
  ASSERT_EQ(settle_cursor(), MY_RET_OK);
  ASSERT_EQ(g_fail_next_post, 0);
  ASSERT_TRUE(posted_rect_is(arrow_at(90, 70)));
  build_expected(false, MY_CURSOR_ARROW, 0, 0);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(draw_frame(&first, 11u, 12u, 13u), MY_RET_OK);
  ASSERT_TRUE(posted_rect_is(first));
  build_expected(false, MY_CURSOR_ARROW, 0, 0);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

TEST(cursor_post_carries_damage_of_a_failed_app_post)
{
  const my_rect_t app = {120, 90, 10, 8};
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(20, 20), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 50u, 60u, 70u), MY_RET_OK);
  g_fail_next_post = EIO;
  ASSERT_EQ(draw_frame(&app, 200u, 10u, 10u), MY_RET_FAIL);
  ASSERT_EQ(move_pointer(60, 40), MY_RET_OK);
  ASSERT_TRUE(posted_rect_is(
      UNION_OF(app, arrow_at(20, 20), arrow_at(60, 40))));
  build_expected(true, MY_CURSOR_ARROW, 60, 40);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

TEST(cursor_lands_after_busy_buffer_without_app_frames)
{
  my_pal_screen_cursor_state_t state;
  uint64_t started_us;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(20, 20), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 50u, 60u, 70u), MY_RET_OK);
  g_post_count = 0;
  g_fail_next_dequeue = EWOULDBLOCK;
  ASSERT_EQ(send_pointer(60, 40), MY_RET_OK);
  started_us = time_microseconds();
  ASSERT_EQ(run_loop_for(200u), MY_RET_OK);
  ASSERT_EQ(g_fail_next_dequeue, 0);
  ASSERT_EQ(g_post_count, 1);
  if (g_post_us[0] - started_us >= 150000u) {
    printf("  cursor retry landed after %llu us\n",
           (unsigned long long)(g_post_us[0] - started_us));
  }
  ASSERT_TRUE(g_post_us[0] - started_us < 150000u);
  ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
  ASSERT_FALSE(state.pending);
  ASSERT_TRUE(rect_equal(state.posted, arrow_at(60, 40)));
  ASSERT_TRUE(posted_rect_is(UNION_OF(arrow_at(20, 20), arrow_at(60, 40))));
  build_expected(true, MY_CURSOR_ARROW, 60, 40);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

TEST(cursor_motion_flood_coalesces_into_one_post)
{
  int posts;
  int i;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(5, 5), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 30u, 60u, 90u), MY_RET_OK);
  posts = g_post_count;
  for (i = 0; i < 200; ++i) {
    ASSERT_EQ(send_pointer(10 + i % 100, 10 + i / 4), MY_RET_OK);
  }
  ASSERT_EQ(run_loop(), MY_RET_OK);
  ASSERT_EQ(g_post_count, posts + 1);
  ASSERT_TRUE(posted_rect_is(UNION_OF(arrow_at(5, 5), arrow_at(109, 59))));
  build_expected(true, MY_CURSOR_ARROW, 109, 59);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

TEST(cursor_posts_are_spaced_and_late_motion_still_lands)
{
  int first;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(5, 5), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 30u, 60u, 90u), MY_RET_OK);
  g_post_count = 0;
  ASSERT_EQ(send_pointer(40, 40), MY_RET_OK);
  ASSERT_EQ(wait_for_posts(1), MY_RET_OK);
  first = g_post_count;
  ASSERT_EQ(first, 1);
  ASSERT_EQ(send_pointer(80, 60), MY_RET_OK);
  ASSERT_EQ(wait_for_posts(2), MY_RET_OK);
  ASSERT_EQ(run_loop(), MY_RET_OK);
  ASSERT_EQ(g_post_count, 2);
  if (g_post_us[1] - g_post_us[0] < 16000u) {
    printf("  cursor posts %llu us apart\n",
           (unsigned long long)(g_post_us[1] - g_post_us[0]));
  }
  ASSERT_TRUE(g_post_us[1] - g_post_us[0] >= 16000u);
  build_expected(true, MY_CURSOR_ARROW, 80, 60);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

TEST(cursor_app_frame_clears_pending_cursor_post)
{
  my_pal_screen_cursor_state_t state;
  int posts;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(30, 30), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 30u, 60u, 90u), MY_RET_OK);
  posts = g_post_count;
  ASSERT_EQ(my_pal_window_set_cursor(g_window, MY_CURSOR_TEXT), MY_RET_OK);
  ASSERT_EQ(g_post_count, posts);
  ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
  ASSERT_TRUE(state.pending);
  ASSERT_EQ(draw_frame(&(my_rect_t){130, 100, 4, 4}, 7u, 7u, 7u), MY_RET_OK);
  ASSERT_EQ(g_post_count, posts + 1);
  ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
  ASSERT_FALSE(state.pending);
  ASSERT_EQ(run_loop(), MY_RET_OK);
  ASSERT_EQ(g_post_count, posts + 1);
  build_expected(true, MY_CURSOR_TEXT, 30, 30);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

TEST(cursor_hover_shape_change_shares_the_motion_post)
{
  int posts;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(30, 30), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 30u, 60u, 90u), MY_RET_OK);
  posts = g_post_count;
  g_hover_shape = MY_CURSOR_HAND;
  ASSERT_EQ(move_pointer(50, 50), MY_RET_OK);
  ASSERT_EQ(g_post_count, posts + 1);
  build_expected(true, MY_CURSOR_HAND, 50, 50);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

TEST(cursor_follows_resize_and_clips_to_new_bounds)
{
  my_pal_screen_cursor_state_t state;
  int posts;
  open_window();
  ASSERT_NOT_NULL(g_window);
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(g_window, true),
            MY_RET_OK);
  ASSERT_EQ(move_pointer(150, 110), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 20u, 40u, 60u), MY_RET_OK);
  ASSERT_EQ(my_pal_window_resize(g_window, kSmallWidth, kSmallHeight),
            MY_RET_OK);
  g_width = kSmallWidth;
  g_height = kSmallHeight;
  memset(g_clean, 0, sizeof(g_clean));
  ASSERT_EQ(my_pal_screen_test_cursor_state(g_window, &state), MY_RET_OK);
  ASSERT_TRUE(my_rect_is_empty(&state.posted));
  posts = g_post_count;
  ASSERT_EQ(move_pointer(20, 20), MY_RET_OK);
  ASSERT_EQ(g_post_count, posts);
  ASSERT_EQ(move_pointer(150, 110), MY_RET_OK);
  ASSERT_EQ(draw_frame(NULL, 70u, 80u, 90u), MY_RET_OK);
  build_expected(false, MY_CURSOR_ARROW, 0, 0);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(move_pointer(kSmallWidth - 6, kSmallHeight - 5), MY_RET_OK);
  ASSERT_TRUE(posted_rect_is(
      my_rect_init(kSmallWidth - 6, kSmallHeight - 5, 6, 5)));
  build_expected(true, MY_CURSOR_ARROW, kSmallWidth - 6, kSmallHeight - 5);
  ASSERT_EQ(displayed_mismatches(), 0u);
  ASSERT_EQ(move_pointer(10, 10), MY_RET_OK);
  build_expected(true, MY_CURSOR_ARROW, 10, 10);
  ASSERT_EQ(displayed_mismatches(), 0u);
}

int main(void)
{
  my_pal_t* probe;
  setvbuf(stdout, NULL, _IONBF, 0);
  time_init();
  fake_screen_set_hook(cursor_hook, NULL);
  probe = my_pal_create(NULL);
  if (probe == NULL || my_pal_screen_native_context(probe) == NULL) {
    if (probe != NULL) my_pal_destroy(probe);
    printf("SKIP: no usable QNX Screen service\n");
    return 77;
  }
  g_pal = probe;
  (void)my_pal_set_event_handler(g_pal, cursor_event_handler, NULL);
  printf("=== Running Tests ===\n");
  RUN_TEST(cursor_is_off_by_default_and_set_cursor_stays_unsupported);
  close_window();
  RUN_TEST(cursor_motion_presents_old_and_new_rect_without_trails);
  close_window();
  RUN_TEST(cursor_app_frames_repair_cursor_from_clean_shadow);
  close_window();
  RUN_TEST(cursor_shape_change_redraws_in_place);
  close_window();
  RUN_TEST(cursor_damage_survives_failed_post);
  close_window();
  RUN_TEST(cursor_post_carries_damage_of_a_failed_app_post);
  close_window();
  RUN_TEST(cursor_lands_after_busy_buffer_without_app_frames);
  close_window();
  RUN_TEST(cursor_motion_flood_coalesces_into_one_post);
  close_window();
  RUN_TEST(cursor_posts_are_spaced_and_late_motion_still_lands);
  close_window();
  RUN_TEST(cursor_app_frame_clears_pending_cursor_post);
  close_window();
  RUN_TEST(cursor_hover_shape_change_shares_the_motion_post);
  close_window();
  RUN_TEST(cursor_follows_resize_and_clips_to_new_bounds);
  close_window();
  my_pal_destroy(g_pal);
  printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass,
         g_test_fail, g_test_count);
  return g_test_fail > 0 ? 1 : 0;
}
