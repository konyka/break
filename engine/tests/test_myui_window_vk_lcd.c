#include "test_framework.h"

#include "myc/my_mem.h"
#include "myui/my_window_vk_lcd.h"

#include <stdint.h>
#include <string.h>

TEST(logical_damage_scales_outward_to_drawable_pixels) {
  my_rect_t logical = my_rect_init(3, 5, 10, 7);
  my_rect_t out;
  ASSERT_EQ(my_window_vk_lcd_scale_damage(&logical, 1.0f, 64, 64, &out),
            MY_RET_OK);
  ASSERT_EQ(out.x, 3);
  ASSERT_EQ(out.y, 5);
  ASSERT_EQ(out.w, 10);
  ASSERT_EQ(out.h, 7);
  ASSERT_EQ(my_window_vk_lcd_scale_damage(&logical, 2.0f, 64, 64, &out),
            MY_RET_OK);
  ASSERT_EQ(out.x, 6);
  ASSERT_EQ(out.y, 10);
  ASSERT_EQ(out.w, 20);
  ASSERT_EQ(out.h, 14);
  /* fractional scales round outward so no physical pixel is missed */
  ASSERT_EQ(my_window_vk_lcd_scale_damage(&logical, 1.5f, 64, 64, &out),
            MY_RET_OK);
  ASSERT_EQ(out.x, 4);
  ASSERT_EQ(out.y, 7);
  ASSERT_EQ(out.w, 16);
  ASSERT_EQ(out.h, 11);
}

TEST(scaled_damage_is_clipped_to_the_drawable) {
  my_rect_t logical = my_rect_init(-4, 20, 40, 30);
  my_rect_t outside = my_rect_init(100, 100, 5, 5);
  my_rect_t out;
  ASSERT_EQ(my_window_vk_lcd_scale_damage(&logical, 2.0f, 64, 48, &out),
            MY_RET_OK);
  ASSERT_EQ(out.x, 0);
  ASSERT_EQ(out.y, 40);
  ASSERT_EQ(out.w, 64);
  ASSERT_EQ(out.h, 8);
  ASSERT_EQ(my_window_vk_lcd_scale_damage(&outside, 1.0f, 64, 48, &out),
            MY_RET_NOT_FOUND);
  ASSERT_EQ(my_window_vk_lcd_scale_damage(&logical, 0.0f, 64, 48, &out),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_window_vk_lcd_scale_damage(NULL, 1.0f, 64, 48, &out),
            MY_RET_INVALID_PARAMS);
}

TEST(swizzle_converts_rgba_to_bgra_inside_the_rect_only) {
  enum { kW = 3, kH = 2, kStride = 16 };
  uint8_t rgba[kW * kH * 4];
  uint8_t dst[kH * kStride];
  my_rect_t rect = my_rect_init(1, 0, 2, 2);
  int i;
  for (i = 0; i < kW * kH; ++i) {
    rgba[i * 4 + 0] = (uint8_t)(10 + i);
    rgba[i * 4 + 1] = (uint8_t)(100 + i);
    rgba[i * 4 + 2] = (uint8_t)(200 + i);
    rgba[i * 4 + 3] = (uint8_t)(50 + i);
  }
  memset(dst, 0xEE, sizeof(dst));
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(dst, kStride, rgba, kW, kH,
                                               &rect),
            MY_RET_OK);
  ASSERT_EQ(dst[0], 0xEE);
  ASSERT_EQ(dst[3], 0xEE);
  ASSERT_EQ(dst[4], 201);
  ASSERT_EQ(dst[5], 101);
  ASSERT_EQ(dst[6], 11);
  ASSERT_EQ(dst[7], 51);
  ASSERT_EQ(dst[kStride + 8], 205);
  ASSERT_EQ(dst[kStride + 9], 105);
  ASSERT_EQ(dst[kStride + 10], 15);
  ASSERT_EQ(dst[kStride + 11], 55);
  ASSERT_EQ(dst[12], 0xEE);
  ASSERT_EQ(dst[kStride + 12], 0xEE);
  ASSERT_EQ(dst[kStride], 0xEE);
}

TEST(swizzle_clips_and_defaults_to_the_whole_image) {
  enum { kW = 2, kH = 2 };
  uint8_t rgba[kW * kH * 4];
  uint8_t dst[kW * kH * 4];
  my_rect_t outside = my_rect_init(-5, -5, 6, 6);
  my_rect_t disjoint = my_rect_init(10, 10, 2, 2);
  int i;
  for (i = 0; i < kW * kH * 4; ++i) rgba[i] = (uint8_t)i;
  memset(dst, 0, sizeof(dst));
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(dst, kW * 4, rgba, kW, kH,
                                               &outside),
            MY_RET_OK);
  ASSERT_EQ(dst[0], 2);
  ASSERT_EQ(dst[2], 0);
  ASSERT_EQ(dst[4], 0);
  memset(dst, 0, sizeof(dst));
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(dst, kW * 4, rgba, kW, kH,
                                               &disjoint),
            MY_RET_OK);
  for (i = 0; i < kW * kH * 4; ++i) ASSERT_EQ(dst[i], 0);
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(dst, kW * 4, rgba, kW, kH,
                                               NULL),
            MY_RET_OK);
  for (i = 0; i < kW * kH; ++i) {
    ASSERT_EQ(dst[i * 4 + 0], rgba[i * 4 + 2]);
    ASSERT_EQ(dst[i * 4 + 1], rgba[i * 4 + 1]);
    ASSERT_EQ(dst[i * 4 + 2], rgba[i * 4 + 0]);
    ASSERT_EQ(dst[i * 4 + 3], rgba[i * 4 + 3]);
  }
}

TEST(swizzle_rejects_bad_arguments) {
  uint8_t rgba[16] = {0};
  uint8_t dst[16] = {0};
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(NULL, 8, rgba, 2, 2, NULL),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(dst, 8, NULL, 2, 2, NULL),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(dst, 7, rgba, 2, 2, NULL),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(dst, 8, rgba, 0, 2, NULL),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_window_vk_lcd_copy_rgba_to_bgra(dst, 8, rgba, 2, -1, NULL),
            MY_RET_INVALID_PARAMS);
}

TEST(staging_reallocates_only_when_the_size_changes) {
  my_allocator_t* debug = my_allocator_debug_create(NULL);
  my_window_vk_lcd_staging_t staging = {0};
  uint8_t* first;
  ASSERT_NOT_NULL(debug);
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(debug, &staging, 4, 3),
            MY_RET_OK);
  ASSERT_NOT_NULL(staging.pixels);
  ASSERT_EQ(staging.width, 4);
  ASSERT_EQ(staging.height, 3);
  first = staging.pixels;
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(debug, &staging, 4, 3),
            MY_RET_OK);
  ASSERT_TRUE(staging.pixels == first);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 1);
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(debug, &staging, 8, 6),
            MY_RET_OK);
  ASSERT_EQ(staging.width, 8);
  ASSERT_EQ(staging.height, 6);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 1);
  my_window_vk_lcd_staging_release(debug, &staging);
  ASSERT_TRUE(staging.pixels == NULL);
  ASSERT_EQ(staging.width, 0);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 0);
  my_allocator_debug_destroy(debug);
}

TEST(staging_rejects_invalid_and_overflowing_sizes_and_keeps_the_old_one) {
  my_allocator_t* debug = my_allocator_debug_create(NULL);
  my_window_vk_lcd_staging_t staging = {0};
  uint8_t* kept;
  ASSERT_NOT_NULL(debug);
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(debug, &staging, 2, 2),
            MY_RET_OK);
  kept = staging.pixels;
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(debug, &staging, 0, 2),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(debug, &staging, 2, -3),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(debug, &staging, INT32_MAX,
                                             INT32_MAX),
            MY_RET_INVALID_PARAMS);
  ASSERT_TRUE(staging.pixels == kept);
  ASSERT_EQ(staging.width, 2);
  ASSERT_EQ(staging.height, 2);
  my_window_vk_lcd_staging_release(debug, &staging);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 0);
  my_allocator_debug_destroy(debug);
}

static void* failing_alloc(void* ctx, size_t size) {
  (void)ctx;
  (void)size;
  return NULL;
}

static void* failing_calloc(void* ctx, size_t count, size_t size) {
  (void)ctx;
  (void)count;
  (void)size;
  return NULL;
}

static void* failing_realloc(void* ctx, void* ptr, size_t size) {
  (void)ctx;
  (void)ptr;
  (void)size;
  return NULL;
}

static void failing_free(void* ctx, void* ptr) {
  (void)ctx;
  (void)ptr;
}

TEST(staging_oom_keeps_the_previous_buffer) {
  my_allocator_t failing = {NULL, failing_alloc, failing_calloc,
                            failing_realloc, failing_free};
  my_allocator_t* debug = my_allocator_debug_create(NULL);
  my_window_vk_lcd_staging_t staging = {0};
  uint8_t* kept;
  ASSERT_NOT_NULL(debug);
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(debug, &staging, 2, 2),
            MY_RET_OK);
  kept = staging.pixels;
  ASSERT_EQ(my_window_vk_lcd_staging_reserve(&failing, &staging, 3, 3),
            MY_RET_OOM);
  ASSERT_TRUE(staging.pixels == kept);
  ASSERT_EQ(staging.width, 2);
  my_window_vk_lcd_staging_release(debug, &staging);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 0);
  my_allocator_debug_destroy(debug);
}

TEST_MAIN_BEGIN()
  RUN_TEST(logical_damage_scales_outward_to_drawable_pixels);
  RUN_TEST(scaled_damage_is_clipped_to_the_drawable);
  RUN_TEST(swizzle_converts_rgba_to_bgra_inside_the_rect_only);
  RUN_TEST(swizzle_clips_and_defaults_to_the_whole_image);
  RUN_TEST(swizzle_rejects_bad_arguments);
  RUN_TEST(staging_reallocates_only_when_the_size_changes);
  RUN_TEST(staging_rejects_invalid_and_overflowing_sizes_and_keeps_the_old_one);
  RUN_TEST(staging_oom_keeps_the_previous_buffer);
TEST_MAIN_END()
