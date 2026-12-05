#include "test_framework.h"
#include "mypal/screen/my_pal_screen_cursor.h"
#include <limits.h>
#include <stdint.h>

enum { kWidth = 40, kHeight = 30, kPadding = 8, kStride = (kWidth + kPadding) * 4 };

static const uint8_t kBackground[4] = {10u, 20u, 30u, 0u};
static const uint8_t kBlack[4] = {0u, 0u, 0u, 255u};
static const uint8_t kWhite[4] = {255u, 255u, 255u, 255u};

static uint8_t g_pixels[kStride * kHeight];
static uint8_t g_original[kStride * kHeight];

static void reset_pixels(void) {
  int32_t y;
  int32_t x;
  memset(g_pixels, 0xa5, sizeof(g_pixels));
  for (y = 0; y < kHeight; ++y) {
    for (x = 0; x < kWidth; ++x) {
      memcpy(g_pixels + (size_t)y * kStride + (size_t)x * 4u, kBackground, 4u);
    }
  }
  memcpy(g_original, g_pixels, sizeof(g_pixels));
}

static bool pixel_is(int32_t x, int32_t y, const uint8_t expected[4]) {
  return memcmp(g_pixels + (size_t)y * kStride + (size_t)x * 4u, expected,
                4u) == 0;
}

static uint32_t changed_pixels(void) {
  uint32_t count = 0u;
  size_t i;
  for (i = 0u; i < sizeof(g_pixels); i += 4u) {
    if (memcmp(g_pixels + i, g_original + i, 4u) != 0) count++;
  }
  return count;
}

static bool changes_inside(const my_rect_t* rect) {
  int32_t y;
  int32_t x;
  for (y = 0; y < kHeight; ++y) {
    for (x = 0; x < kWidth + kPadding; ++x) {
      size_t offset = (size_t)y * kStride + (size_t)x * 4u;
      if (memcmp(g_pixels + offset, g_original + offset, 4u) != 0 &&
          !my_rect_contains(rect, x, y)) {
        return false;
      }
    }
  }
  return true;
}

static my_ret_t composite(const my_screen_cursor_t* cursor) {
  return my_screen_cursor_composite(cursor, g_pixels, kStride, kWidth, kHeight,
                                    MY_PIXEL_FORMAT_BGRA8888);
}

static void expect_rect(my_rect_t rect, int32_t x, int32_t y, int32_t w,
                        int32_t h) {
  ASSERT_EQ(rect.x, x);
  ASSERT_EQ(rect.y, y);
  ASSERT_EQ(rect.w, w);
  ASSERT_EQ(rect.h, h);
}

TEST(cursor_hidden_until_enabled_and_positioned)
{
  my_screen_cursor_t cursor;
  my_screen_cursor_init(&cursor);
  reset_pixels();
  ASSERT_FALSE(cursor.enabled);
  ASSERT_EQ(cursor.shape, MY_CURSOR_ARROW);
  {
    my_rect_t rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
    ASSERT_TRUE(my_rect_is_empty(&rect));
  }
  my_screen_cursor_set_position(&cursor, 4, 5);
  ASSERT_EQ(composite(&cursor), MY_RET_OK);
  ASSERT_EQ(changed_pixels(), 0u);
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  {
    my_rect_t rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
    ASSERT_TRUE(my_rect_is_empty(&rect));
  }
  ASSERT_EQ(composite(&cursor), MY_RET_OK);
  ASSERT_EQ(changed_pixels(), 0u);
}

TEST(cursor_arrow_pixels_land_as_bgra_bytes)
{
  my_screen_cursor_t cursor;
  my_rect_t rect;
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  my_screen_cursor_set_position(&cursor, 4, 5);
  reset_pixels();
  rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
  expect_rect(rect, 4, 5, 16, 16);
  ASSERT_EQ(composite(&cursor), MY_RET_OK);
  ASSERT_TRUE(pixel_is(4, 5, kBlack));
  ASSERT_TRUE(pixel_is(5, 7, kWhite));
  ASSERT_TRUE(pixel_is(6, 7, kBlack));
  ASSERT_TRUE(pixel_is(7, 7, kBackground));
  ASSERT_TRUE(pixel_is(19, 5, kBackground));
  ASSERT_TRUE(changed_pixels() > 0u);
  ASSERT_TRUE(changed_pixels() <= MY_SCREEN_CURSOR_SIZE * MY_SCREEN_CURSOR_SIZE);
  ASSERT_TRUE(changes_inside(&rect));
}

TEST(cursor_hotspots_and_shapes_differ)
{
  static const my_cursor_t shapes[3] = {MY_CURSOR_ARROW, MY_CURSOR_TEXT,
                                        MY_CURSOR_HAND};
  uint8_t images[3][kStride * kHeight];
  my_screen_cursor_t cursor;
  my_rect_t rect;
  uint32_t i;
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  my_screen_cursor_set_position(&cursor, 10, 10);
  ASSERT_EQ(my_screen_cursor_set_shape(&cursor, MY_CURSOR_TEXT), MY_RET_OK);
  rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
  expect_rect(rect, 3, 3, 16, 16);
  reset_pixels();
  ASSERT_EQ(composite(&cursor), MY_RET_OK);
  ASSERT_TRUE(pixel_is(10, 10, kWhite));
  ASSERT_TRUE(pixel_is(9, 10, kBlack));
  ASSERT_TRUE(pixel_is(11, 10, kBlack));
  ASSERT_TRUE(pixel_is(12, 10, kBackground));
  ASSERT_EQ(my_screen_cursor_set_shape(&cursor, MY_CURSOR_HAND), MY_RET_OK);
  rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
  expect_rect(rect, 5, 10, 16, 16);
  reset_pixels();
  ASSERT_EQ(composite(&cursor), MY_RET_OK);
  ASSERT_TRUE(pixel_is(10, 10, kBlack));
  ASSERT_TRUE(pixel_is(10, 11, kWhite));
  ASSERT_TRUE(pixel_is(5, 10, kBackground));
  for (i = 0u; i < 3u; ++i) {
    ASSERT_EQ(my_screen_cursor_set_shape(&cursor, shapes[i]), MY_RET_OK);
    reset_pixels();
    ASSERT_EQ(composite(&cursor), MY_RET_OK);
    ASSERT_TRUE(changes_inside(&(my_rect_t){3, 3, 23, 23}));
    memcpy(images[i], g_pixels, sizeof(g_pixels));
  }
  ASSERT_TRUE(memcmp(images[0], images[1], sizeof(images[0])) != 0);
  ASSERT_TRUE(memcmp(images[0], images[2], sizeof(images[0])) != 0);
  ASSERT_TRUE(memcmp(images[1], images[2], sizeof(images[0])) != 0);
}

TEST(cursor_invalid_shape_is_rejected)
{
  my_screen_cursor_t cursor;
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  my_screen_cursor_set_position(&cursor, 8, 8);
  ASSERT_EQ(my_screen_cursor_set_shape(&cursor, MY_CURSOR_HAND), MY_RET_OK);
  ASSERT_EQ(my_screen_cursor_set_shape(&cursor, (my_cursor_t)99),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_screen_cursor_set_shape(&cursor, (my_cursor_t)-1),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(cursor.shape, MY_CURSOR_HAND);
  ASSERT_EQ(my_screen_cursor_set_shape(NULL, MY_CURSOR_ARROW),
            MY_RET_INVALID_PARAMS);
  cursor.shape = (my_cursor_t)42;
  reset_pixels();
  {
    my_rect_t rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
    ASSERT_TRUE(my_rect_is_empty(&rect));
  }
  ASSERT_EQ(composite(&cursor), MY_RET_INVALID_PARAMS);
  ASSERT_EQ(changed_pixels(), 0u);
}

TEST(cursor_clips_negative_and_edge_positions)
{
  my_screen_cursor_t cursor;
  my_rect_t rect;
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  my_screen_cursor_set_position(&cursor, -3, -4);
  rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
  expect_rect(rect, 0, 0, 13, 12);
  reset_pixels();
  ASSERT_EQ(composite(&cursor), MY_RET_OK);
  ASSERT_TRUE(pixel_is(0, 0, kWhite));
  ASSERT_TRUE(pixel_is(1, 0, kBlack));
  ASSERT_TRUE(changes_inside(&rect));

  my_screen_cursor_set_position(&cursor, kWidth - 1, kHeight - 1);
  rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
  expect_rect(rect, kWidth - 1, kHeight - 1, 1, 1);
  reset_pixels();
  ASSERT_EQ(composite(&cursor), MY_RET_OK);
  ASSERT_TRUE(pixel_is(kWidth - 1, kHeight - 1, kBlack));
  ASSERT_EQ(changed_pixels(), 1u);

  my_screen_cursor_set_position(&cursor, kWidth - 4, 2);
  rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
  expect_rect(rect, kWidth - 4, 2, 4, 16);
  reset_pixels();
  ASSERT_EQ(composite(&cursor), MY_RET_OK);
  ASSERT_TRUE(changes_inside(&rect));
}

TEST(cursor_off_window_and_extreme_positions_draw_nothing)
{
  static const int32_t positions[][2] = {
      {kWidth, 0},       {0, kHeight},          {-16, 0},
      {0, -16},          {INT32_MIN, INT32_MIN}, {INT32_MAX, INT32_MAX},
      {INT32_MIN, 5},    {5, INT32_MAX}};
  my_screen_cursor_t cursor;
  size_t i;
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  for (i = 0u; i < sizeof(positions) / sizeof(positions[0]); ++i) {
    my_rect_t rect;
    my_screen_cursor_set_position(&cursor, positions[i][0], positions[i][1]);
    rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
    ASSERT_TRUE(my_rect_is_empty(&rect));
    reset_pixels();
    ASSERT_EQ(composite(&cursor), MY_RET_OK);
    ASSERT_EQ(changed_pixels(), 0u);
  }
  ASSERT_EQ(my_screen_cursor_set_shape(&cursor, MY_CURSOR_TEXT), MY_RET_OK);
  my_screen_cursor_set_position(&cursor, INT32_MIN + 3, INT32_MIN + 3);
  {
    my_rect_t rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
    ASSERT_TRUE(my_rect_is_empty(&rect));
  }
}

TEST(cursor_composite_rejects_bad_targets)
{
  my_screen_cursor_t cursor;
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  my_screen_cursor_set_position(&cursor, 2, 2);
  reset_pixels();
  ASSERT_EQ(my_screen_cursor_composite(NULL, g_pixels, kStride, kWidth,
                                       kHeight, MY_PIXEL_FORMAT_BGRA8888),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_screen_cursor_composite(&cursor, NULL, kStride, kWidth, kHeight,
                                       MY_PIXEL_FORMAT_BGRA8888),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_screen_cursor_composite(&cursor, g_pixels, kWidth * 4u - 1u,
                                       kWidth, kHeight,
                                       MY_PIXEL_FORMAT_BGRA8888),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_screen_cursor_composite(&cursor, g_pixels, kStride, -1, kHeight,
                                       MY_PIXEL_FORMAT_BGRA8888),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_screen_cursor_composite(&cursor, g_pixels, kStride, kWidth,
                                       kHeight, MY_PIXEL_FORMAT_RGB565),
            MY_RET_NOT_SUPPORTED);
  ASSERT_EQ(changed_pixels(), 0u);
  ASSERT_EQ(my_screen_cursor_composite(&cursor, g_pixels, kStride, 0, 0,
                                       MY_PIXEL_FORMAT_BGRA8888),
            MY_RET_OK);
  ASSERT_EQ(changed_pixels(), 0u);
}

int main(void)
{
  setvbuf(stdout, NULL, _IONBF, 0);
  printf("=== Running Tests ===\n");
  RUN_TEST(cursor_hidden_until_enabled_and_positioned);
  RUN_TEST(cursor_arrow_pixels_land_as_bgra_bytes);
  RUN_TEST(cursor_hotspots_and_shapes_differ);
  RUN_TEST(cursor_invalid_shape_is_rejected);
  RUN_TEST(cursor_clips_negative_and_edge_positions);
  RUN_TEST(cursor_off_window_and_extreme_positions_draw_nothing);
  RUN_TEST(cursor_composite_rejects_bad_targets);
  printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass,
         g_test_fail, g_test_count);
  return g_test_fail > 0 ? 1 : 0;
}
