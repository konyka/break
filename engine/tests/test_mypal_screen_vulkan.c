#include "test_framework.h"
#if defined(MYUI_SCREEN_PAL_REAL_SERVICE)
#error "this suite drives the fake Screen service and cannot build against real libscreen"
#endif
#include "test_vulkan_lsan.h"

#include "mypal/dummy/my_pal_dummy.h"
#include "mypal/screen/my_pal_screen.h"
#include "mypal/screen/my_pal_screen_cursor.h"
#include "myr/my_vgcanvas_vulkan.h"
#include "myui/my_window.h"
#include "myui/my_window_vk_lcd.h"

#include <errno.h>
#include <platform/time.h>
#include <screen/screen.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "fake_screen_pal.h"

/* Pixel-compare metric against the software canvas drawing the same scene
 * through the same Screen PAL. A pixel whose 3x3 neighbourhood in the
 * software image is one flat colour is "interior" and must match within
 * kInteriorTolerance per channel (both canvases fill exactly; GPU unorm
 * rounding may move a channel by 1). Every other pixel is an anti-aliased
 * edge, where the software coverage rasterizer and the GPU's MSAA sample
 * pattern legitimately differ: there the mean per-channel error must stay
 * below kEdgeMeanLimit (Intel, NVIDIA and lavapipe measure 4-5), and edges
 * must stay under kEdgeSharePercent of the
 * image so a blank or shifted frame cannot pass as "all edges". */
enum {
  kWidth = 96,
  kHeight = 64,
  kResizedWidth = 128,
  kResizedHeight = 80,
  kMaxPixels = kResizedWidth * kResizedHeight,
  kInteriorTolerance = 2,
  kEdgeMeanLimit = 16,
  kEdgeSharePercent = 25
};

typedef struct scene_widget_t {
  my_widget_t* widget;
  my_color_t color;
  bool rounded;
} scene_widget_t;

typedef struct compare_result_t {
  uint32_t interior;
  uint32_t interior_mismatches;
  uint32_t edges;
  uint64_t edge_error;
  int max_interior_delta;
} compare_result_t;

static uint8_t g_soft[kMaxPixels * 4];
static uint8_t g_vulkan[kMaxPixels * 4];
static int g_post_rect_count;
static my_rect_t g_post_rect;
static int g_fail_next_post;
static int g_fail_next_dequeue;

static int vulkan_hook(void* context, const fake_screen_call_t* call) {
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
  g_post_rect_count = call->count;
  g_post_rect = call->count > 0 && call->rects != NULL
                    ? my_rect_init(call->rects[0], call->rects[1],
                                   call->rects[2], call->rects[3])
                    : my_rect_init(0, 0, 0, 0);
  return 0;
}

static void shape_paint(my_widget_t* widget, my_vgcanvas_t* vg) {
  const scene_widget_t* shape = (const scene_widget_t*)widget->user_data;
  my_rectf_t rect = {0.0f, 0.0f, (float)widget->rect.w, (float)widget->rect.h};
  (void)my_vgcanvas_set_fill_color(vg, shape->color);
  if (shape->rounded) {
    (void)my_vgcanvas_fill_rounded_rect(vg, &rect, 9.0f);
  } else {
    (void)my_vgcanvas_fill_rect(vg, &rect);
  }
}

static void triangle_paint(my_widget_t* widget, my_vgcanvas_t* vg) {
  const scene_widget_t* shape = (const scene_widget_t*)widget->user_data;
  float w = (float)widget->rect.w;
  float h = (float)widget->rect.h;
  (void)my_vgcanvas_set_fill_color(vg, shape->color);
  (void)my_vgcanvas_begin_path(vg);
  (void)my_vgcanvas_move_to(vg, w * 0.5f, 0.0f);
  (void)my_vgcanvas_line_to(vg, w, h);
  (void)my_vgcanvas_line_to(vg, 0.0f, h);
  (void)my_vgcanvas_close_path(vg);
  (void)my_vgcanvas_fill(vg);
}

static const my_widget_vtable_t s_shape_vtable = {shape_paint, NULL, NULL,
                                                  NULL};
static const my_widget_vtable_t s_triangle_vtable = {triangle_paint, NULL,
                                                     NULL, NULL};

typedef struct scene_t {
  scene_widget_t block;
  scene_widget_t pill;
  scene_widget_t tri;
} scene_t;

static bool scene_add(my_window_t* win, scene_widget_t* shape,
                      const my_widget_vtable_t* vtable, my_rect_t rect,
                      my_color_t color, bool rounded) {
  shape->widget = my_widget_create(NULL, "p9c-shape");
  if (shape->widget == NULL) return false;
  shape->color = color;
  shape->rounded = rounded;
  shape->widget->user_data = shape;
  if (my_widget_subclass_init(shape->widget, vtable) != MY_RET_OK ||
      my_widget_set_rect(shape->widget, &rect) != MY_RET_OK ||
      my_widget_add_child((my_widget_t*)win, shape->widget) != MY_RET_OK) {
    my_widget_unref(shape->widget);
    shape->widget = NULL;
    return false;
  }
  my_widget_unref(shape->widget);
  return true;
}

static bool scene_build(my_window_t* win, scene_t* scene) {
  win->bg_color = my_color_rgb(24, 28, 40);
  return scene_add(win, &scene->block, &s_shape_vtable,
                   my_rect_init(6, 6, 40, 24), my_color_rgb(241, 18, 56),
                   false) &&
         scene_add(win, &scene->pill, &s_shape_vtable,
                   my_rect_init(50, 8, 40, 30), my_color_rgb(17, 203, 91),
                   true) &&
         scene_add(win, &scene->tri, &s_triangle_vtable,
                   my_rect_init(14, 34, 52, 26), my_color_rgb(29, 77, 219),
                   false);
}

static screen_window_t native_of(my_window_t* win) {
  return (screen_window_t)my_pal_screen_native_window(win->pal_window);
}

static bool capture_displayed(my_window_t* win, int32_t width, int32_t height,
                              uint8_t* out) {
  int32_t x;
  int32_t y;
  for (y = 0; y < height; ++y) {
    for (x = 0; x < width; ++x) {
      uint8_t* px = out + ((size_t)y * (size_t)width + (size_t)x) * 4u;
      if (!fake_screen_displayed_rgba(native_of(win), x, y, &px[0], &px[1],
                                      &px[2], &px[3])) {
        return false;
      }
    }
  }
  return true;
}

static bool flat_neighbourhood(const uint8_t* img, int32_t width,
                               int32_t height, int32_t x, int32_t y) {
  const uint8_t* centre = img + ((size_t)y * (size_t)width + (size_t)x) * 4u;
  int dy;
  int dx;
  for (dy = -1; dy <= 1; ++dy) {
    for (dx = -1; dx <= 1; ++dx) {
      int32_t nx = x + dx;
      int32_t ny = y + dy;
      const uint8_t* n;
      if (nx < 0 || ny < 0 || nx >= width || ny >= height) continue;
      n = img + ((size_t)ny * (size_t)width + (size_t)nx) * 4u;
      if (memcmp(n, centre, 3u) != 0) return false;
    }
  }
  return true;
}

static compare_result_t compare_images(const uint8_t* soft,
                                       const uint8_t* vulkan, int32_t width,
                                       int32_t height) {
  compare_result_t result;
  int32_t x;
  int32_t y;
  memset(&result, 0, sizeof(result));
  for (y = 0; y < height; ++y) {
    for (x = 0; x < width; ++x) {
      size_t offset = ((size_t)y * (size_t)width + (size_t)x) * 4u;
      int worst = 0;
      int sum = 0;
      int c;
      for (c = 0; c < 3; ++c) {
        int delta = abs((int)soft[offset + c] - (int)vulkan[offset + c]);
        if (delta > worst) worst = delta;
        sum += delta;
      }
      if (flat_neighbourhood(soft, width, height, x, y)) {
        result.interior++;
        if (worst > result.max_interior_delta) {
          result.max_interior_delta = worst;
        }
        if (worst > kInteriorTolerance) {
          if (result.interior_mismatches == 0u) {
            printf("  interior mismatch at (%d,%d): soft %u,%u,%u vulkan "
                   "%u,%u,%u\n",
                   x, y, soft[offset], soft[offset + 1], soft[offset + 2],
                   vulkan[offset], vulkan[offset + 1], vulkan[offset + 2]);
          }
          result.interior_mismatches++;
        }
      } else {
        result.edges++;
        result.edge_error += (uint64_t)sum;
      }
    }
  }
  return result;
}

static bool compare_ok(const compare_result_t* result, int32_t width,
                       int32_t height) {
  uint32_t total = (uint32_t)width * (uint32_t)height;
  uint64_t edge_mean =
      result->edges != 0u ? result->edge_error / ((uint64_t)result->edges * 3u)
                          : 0u;
  printf("  [metric] interior=%u mismatches=%u max_delta=%d edges=%u "
         "edge_mean=%llu\n",
         result->interior, result->interior_mismatches,
         result->max_interior_delta, result->edges,
         (unsigned long long)edge_mean);
  return result->interior_mismatches == 0u &&
         result->edges * 100u < total * (uint32_t)kEdgeSharePercent &&
         edge_mean < (uint64_t)kEdgeMeanLimit;
}

typedef struct fixture_t {
  my_allocator_t* debug;
  my_pal_t* pal;
  my_window_t* win;
  scene_t scene;
} fixture_t;

static bool fixture_open(fixture_t* f, bool vulkan, const char* title) {
  memset(f, 0, sizeof(*f));
  f->debug = my_allocator_debug_create(NULL);
  if (f->debug == NULL) return false;
  f->pal = my_pal_screen_create(f->debug);
  if (f->pal == NULL) return false;
  f->win = my_window_create(f->debug, f->pal, kWidth, kHeight, title);
  if (f->win == NULL || !scene_build(f->win, &f->scene)) return false;
  if (vulkan) {
    my_ret_t mount = my_window_enable_gpu(f->win, MY_GPU_VULKAN);
    if (mount != MY_RET_OK) {
      printf("  Vulkan lcd mount failed: %d\n", mount);
      return false;
    }
  }
  return true;
}

static int fixture_close(fixture_t* f) {
  int leaks = 0;
  if (f->win != NULL) my_widget_unref((my_widget_t*)f->win);
  if (f->pal != NULL) my_pal_destroy(f->pal);
  if (f->debug != NULL) {
    leaks = my_allocator_debug_leak_count(f->debug);
    my_allocator_debug_destroy(f->debug);
  }
  memset(f, 0, sizeof(*f));
  return leaks;
}

static bool paint_full(fixture_t* f) {
  uint32_t posts = my_pal_screen_test_post_count(f->win->pal_window);
  my_widget_invalidate((my_widget_t*)f->win, NULL);
  my_window_paint(f->win);
  return my_pal_screen_test_post_count(f->win->pal_window) == posts + 1u;
}

TEST(vulkan_mount_uses_the_offscreen_canvas_on_screen) {
  fixture_t f;
  bool opened = fixture_open(&f, true, "mount");
  ASSERT_TRUE(opened);
  ASSERT_EQ(f.win->gpu_backend, MY_GPU_VULKAN);
  ASSERT_TRUE(f.win->gl != NULL);
  ASSERT_TRUE(f.win->vg != NULL);
  ASSERT_EQ(fixture_close(&f), 0);
}

TEST(vulkan_frame_matches_software_canvas_on_the_display) {
  fixture_t soft;
  fixture_t vk;
  compare_result_t result;
  bool ok;
  ASSERT_TRUE(fixture_open(&soft, false, "soft"));
  ASSERT_TRUE(paint_full(&soft));
  ASSERT_TRUE(capture_displayed(soft.win, kWidth, kHeight, g_soft));
  ASSERT_EQ(fixture_close(&soft), 0);
  ok = fixture_open(&vk, true, "vulkan");
  ASSERT_TRUE(ok);
  ASSERT_TRUE(paint_full(&vk));
  ASSERT_TRUE(capture_displayed(vk.win, kWidth, kHeight, g_vulkan));
  ASSERT_EQ(fixture_close(&vk), 0);
  result = compare_images(g_soft, g_vulkan, kWidth, kHeight);
  ASSERT_TRUE(result.interior > (uint32_t)(kWidth * kHeight) / 2u);
  ASSERT_TRUE(compare_ok(&result, kWidth, kHeight));
}

TEST(vulkan_partial_repaint_posts_only_the_damage) {
  fixture_t f;
  my_rect_t damage = my_rect_init(50, 8, 40, 30);
  compare_result_t result;
  ASSERT_TRUE(fixture_open(&f, true, "damage"));
  fake_screen_set_hook(vulkan_hook, NULL);
  ASSERT_TRUE(paint_full(&f));
  ASSERT_EQ(g_post_rect_count, 1);
  ASSERT_EQ(g_post_rect.w, kWidth);
  ASSERT_EQ(g_post_rect.h, kHeight);
  f.scene.pill.color = my_color_rgb(244, 108, 17);
  my_widget_invalidate(f.scene.pill.widget, NULL);
  my_window_paint(f.win);
  fake_screen_set_hook(NULL, NULL);
  ASSERT_EQ(g_post_rect_count, 1);
  ASSERT_EQ(g_post_rect.x, damage.x);
  ASSERT_EQ(g_post_rect.y, damage.y);
  ASSERT_EQ(g_post_rect.w, damage.w);
  ASSERT_EQ(g_post_rect.h, damage.h);
  ASSERT_TRUE(capture_displayed(f.win, kWidth, kHeight, g_vulkan));
  ASSERT_EQ(fixture_close(&f), 0);
  ASSERT_TRUE(fixture_open(&f, false, "soft-damage"));
  f.scene.pill.color = my_color_rgb(244, 108, 17);
  ASSERT_TRUE(paint_full(&f));
  ASSERT_TRUE(capture_displayed(f.win, kWidth, kHeight, g_soft));
  ASSERT_EQ(fixture_close(&f), 0);
  result = compare_images(g_soft, g_vulkan, kWidth, kHeight);
  ASSERT_TRUE(compare_ok(&result, kWidth, kHeight));
}

TEST(vulkan_frames_alternate_buffers_without_losing_history) {
  fixture_t f;
  fixture_t soft;
  int frame;
  compare_result_t result;
  static const my_color_t colors[3] = {{244, 108, 17, 255},
                                       {83, 49, 188, 255},
                                       {13, 181, 194, 255}};
  ASSERT_TRUE(fixture_open(&f, true, "history"));
  ASSERT_TRUE(paint_full(&f));
  for (frame = 0; frame < 3; ++frame) {
    scene_widget_t* shape = frame % 2 == 0 ? &f.scene.block : &f.scene.tri;
    shape->color = colors[frame];
    my_widget_invalidate(shape->widget, NULL);
    my_window_paint(f.win);
  }
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 4u);
  ASSERT_TRUE(capture_displayed(f.win, kWidth, kHeight, g_vulkan));
  ASSERT_EQ(fixture_close(&f), 0);
  ASSERT_TRUE(fixture_open(&soft, false, "history-soft"));
  soft.scene.block.color = colors[2];
  soft.scene.tri.color = colors[1];
  ASSERT_TRUE(paint_full(&soft));
  ASSERT_TRUE(capture_displayed(soft.win, kWidth, kHeight, g_soft));
  ASSERT_EQ(fixture_close(&soft), 0);
  result = compare_images(g_soft, g_vulkan, kWidth, kHeight);
  ASSERT_TRUE(compare_ok(&result, kWidth, kHeight));
}

TEST(vulkan_failed_post_keeps_damage_for_the_next_frame) {
  fixture_t f;
  my_rect_t pill = my_rect_init(50, 8, 40, 30);
  my_rect_t block = my_rect_init(6, 6, 40, 24);
  my_rect_t expected;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  ASSERT_TRUE(fixture_open(&f, true, "post-fail"));
  fake_screen_set_hook(vulkan_hook, NULL);
  ASSERT_TRUE(paint_full(&f));
  f.scene.pill.color = my_color_rgb(244, 108, 17);
  my_widget_invalidate(f.scene.pill.widget, NULL);
  g_fail_next_post = EIO;
  my_window_paint(f.win);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 1u);
  f.scene.block.color = my_color_rgb(83, 49, 188);
  my_widget_invalidate(f.scene.block.widget, NULL);
  my_window_paint(f.win);
  fake_screen_set_hook(NULL, NULL);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 2u);
  my_rect_union(&pill, &block, &expected);
  ASSERT_EQ(g_post_rect_count, 1);
  ASSERT_EQ(g_post_rect.x, expected.x);
  ASSERT_EQ(g_post_rect.y, expected.y);
  ASSERT_EQ(g_post_rect.w, expected.w);
  ASSERT_EQ(g_post_rect.h, expected.h);
  ASSERT_TRUE(fake_screen_displayed_rgba(native_of(f.win), 70, 22, &r, &g, &b,
                                         NULL));
  ASSERT_TRUE(abs((int)r - 244) <= kInteriorTolerance &&
              abs((int)g - 108) <= kInteriorTolerance &&
              abs((int)b - 17) <= kInteriorTolerance);
  ASSERT_EQ(fixture_close(&f), 0);
}

TEST(vulkan_busy_lcd_keeps_the_window_dirty_for_a_retry) {
  fixture_t f;
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  ASSERT_TRUE(fixture_open(&f, true, "busy"));
  fake_screen_set_hook(vulkan_hook, NULL);
  ASSERT_TRUE(paint_full(&f));
  /* the posted buffer is front; the other one is free until it is
   * dequeued, so make both dequeues of the next frame fail */
  f.scene.pill.color = my_color_rgb(244, 108, 17);
  my_widget_invalidate(f.scene.pill.widget, NULL);
  g_fail_next_dequeue = EWOULDBLOCK;
  my_window_paint(f.win);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 1u);
  my_window_paint(f.win);
  fake_screen_set_hook(NULL, NULL);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 2u);
  ASSERT_TRUE(fake_screen_displayed_rgba(native_of(f.win), 70, 22, &r, &g, &b,
                                         NULL));
  ASSERT_TRUE(abs((int)r - 244) <= kInteriorTolerance &&
              abs((int)g - 108) <= kInteriorTolerance &&
              abs((int)b - 17) <= kInteriorTolerance);
  ASSERT_EQ(fixture_close(&f), 0);
}

/* Offscreen fence waits per Vulkan paint: begin_frame, end_frame, readback. */
enum { kWaitBegin = 0, kWaitEnd = 1, kWaitReadback = 2 };
#define TEST_WAIT_NS 30000000000ull

static bool display_matches_soft_scene(fixture_t* f, int32_t width,
                                       int32_t height) {
  fixture_t soft;
  compare_result_t result;
  if (!capture_displayed(f->win, width, height, g_vulkan)) return false;
  if (!fixture_open(&soft, false, "reference")) return false;
  soft.scene.block.color = f->scene.block.color;
  soft.scene.pill.color = f->scene.pill.color;
  soft.scene.tri.color = f->scene.tri.color;
  if (width != kWidth || height != kHeight) {
    my_event_t event = my_event_init(MY_EVENT_RESIZE);
    if (my_pal_window_resize(soft.win->pal_window, width, height) !=
        MY_RET_OK) {
      (void)fixture_close(&soft);
      return false;
    }
    event.u.resize.w = width;
    event.u.resize.h = height;
    (void)my_window_on_pal_event(soft.win, &event);
  }
  if (!paint_full(&soft) || !capture_displayed(soft.win, width, height, g_soft)) {
    (void)fixture_close(&soft);
    return false;
  }
  (void)fixture_close(&soft);
  result = compare_images(g_soft, g_vulkan, width, height);
  return compare_ok(&result, width, height);
}

static void repaint_pill(fixture_t* f, my_color_t color) {
  f->scene.pill.color = color;
  my_widget_invalidate(f->scene.pill.widget, NULL);
  my_window_paint(f->win);
}

/* A frame whose fence wait timed out is already submitted, so the paint
 * neither re-renders it nor restores dirty rects (re-rendering would resubmit
 * and never converge on a GPU slower than the bound). The readback is queued
 * after the frame and its fence covers it: the post lands as soon as that
 * readback completes, here in the same paint, otherwise on a later one. */
TEST(vulkan_end_frame_timeout_does_not_rerender_and_still_posts) {
  fixture_t f;
  ASSERT_TRUE(fixture_open(&f, true, "end-timeout"));
  ASSERT_TRUE(paint_full(&f));
  my_vgcanvas_vulkan_test_inject_offscreen_wait(MY_RET_PENDING, kWaitEnd, 1u);
  repaint_pill(&f, my_color_rgb(244, 108, 17));
  ASSERT_EQ(my_dirty_rects_count(&f.win->dirty), 0u);
  ASSERT_EQ(f.win->gpu_backend, MY_GPU_VULKAN);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 2u);
  my_window_paint(f.win);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 2u);
  ASSERT_TRUE(display_matches_soft_scene(&f, kWidth, kHeight));
  ASSERT_EQ(fixture_close(&f), 0);
}

/* End frame and readback both time out: nothing posts, the damage waits in
 * the adapter, and the next paint (no new invalidation) posts it. */
TEST(vulkan_end_and_readback_timeouts_post_on_the_next_paint) {
  fixture_t f;
  ASSERT_TRUE(fixture_open(&f, true, "end-readback-timeout"));
  ASSERT_TRUE(paint_full(&f));
  my_vgcanvas_vulkan_test_inject_offscreen_wait(MY_RET_PENDING, kWaitEnd, 1u);
  my_vgcanvas_vulkan_test_inject_offscreen_wait(MY_RET_PENDING, kWaitReadback,
                                                1u);
  repaint_pill(&f, my_color_rgb(244, 108, 17));
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 1u);
  ASSERT_EQ(my_dirty_rects_count(&f.win->dirty), 0u);
  my_window_paint(f.win);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 2u);
  ASSERT_TRUE(display_matches_soft_scene(&f, kWidth, kHeight));
  ASSERT_EQ(fixture_close(&f), 0);
}

static FILE* g_capture;
static int g_saved_stderr = -1;

static bool capture_begin(void) {
  fflush(stderr);
  g_capture = tmpfile();
  if (g_capture == NULL) return false;
  g_saved_stderr = dup(STDERR_FILENO);
  if (g_saved_stderr < 0 || dup2(fileno(g_capture), STDERR_FILENO) < 0) {
    fclose(g_capture);
    g_capture = NULL;
    return false;
  }
  return true;
}

static int capture_end_count(const char* marker) {
  char line[512];
  int count = 0;
  fflush(stderr);
  (void)dup2(g_saved_stderr, STDERR_FILENO);
  close(g_saved_stderr);
  g_saved_stderr = -1;
  rewind(g_capture);
  while (fgets(line, sizeof(line), g_capture) != NULL) {
    if (strstr(line, marker) != NULL) count++;
  }
  fclose(g_capture);
  g_capture = NULL;
  return count;
}

/* A lost device makes the step fail (not time out): the window must drop the
 * Vulkan canvas once, log once and repaint everything in software. */
static void check_device_loss_falls_back(int wait) {
  fixture_t f;
  int logs;
  ASSERT_TRUE(fixture_open(&f, true, "device-lost"));
  ASSERT_TRUE(paint_full(&f));
  ASSERT_TRUE(capture_begin());
  my_vgcanvas_vulkan_test_inject_offscreen_wait(MY_RET_FAIL, wait, 1000u);
  repaint_pill(&f, my_color_rgb(244, 108, 17));
  my_window_paint(f.win);
  my_window_paint(f.win);
  my_vgcanvas_vulkan_test_inject_offscreen_wait(MY_RET_OK, wait, 0u);
  logs = capture_end_count("falling back to the software canvas");
  ASSERT_EQ(logs, 1);
  ASSERT_EQ(f.win->gpu_backend, MY_GPU_SOFT);
  ASSERT_TRUE(f.win->gl == NULL);
  ASSERT_EQ(my_dirty_rects_count(&f.win->dirty), 0u);
  ASSERT_TRUE(my_pal_screen_test_post_count(f.win->pal_window) >= 2u);
  ASSERT_TRUE(display_matches_soft_scene(&f, kWidth, kHeight));
  ASSERT_EQ(fixture_close(&f), 0);
}

TEST(vulkan_device_loss_in_begin_frame_falls_back_to_software) {
  check_device_loss_falls_back(kWaitBegin);
}

TEST(vulkan_device_loss_in_end_frame_falls_back_to_software) {
  check_device_loss_falls_back(kWaitEnd);
}

TEST(vulkan_device_loss_in_readback_falls_back_to_software) {
  check_device_loss_falls_back(kWaitReadback);
}

TEST(vulkan_readback_timeout_recovers_on_the_next_frame) {
  fixture_t f;
  ASSERT_TRUE(fixture_open(&f, true, "readback-timeout"));
  ASSERT_TRUE(paint_full(&f));
  my_vgcanvas_vulkan_test_inject_offscreen_wait(MY_RET_PENDING, kWaitReadback,
                                                1u);
  repaint_pill(&f, my_color_rgb(244, 108, 17));
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 1u);
  ASSERT_EQ(my_dirty_rects_count(&f.win->dirty), 0u);
  my_window_paint(f.win);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 2u);
  ASSERT_TRUE(display_matches_soft_scene(&f, kWidth, kHeight));
  ASSERT_EQ(fixture_close(&f), 0);
}

TEST(vulkan_destroy_while_a_readback_is_in_flight) {
  fixture_t f;
  ASSERT_TRUE(fixture_open(&f, true, "destroy-in-flight"));
  ASSERT_TRUE(paint_full(&f));
  my_vgcanvas_vulkan_test_inject_offscreen_wait(MY_RET_PENDING, kWaitReadback,
                                                1u);
  repaint_pill(&f, my_color_rgb(244, 108, 17));
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 1u);
  ASSERT_EQ(fixture_close(&f), 0);
}

static my_ret_t resize_native(fixture_t* f, int width, int height) {
  my_event_t event = my_event_init(MY_EVENT_RESIZE);
  if (my_pal_window_resize(f->win->pal_window, width, height) != MY_RET_OK) {
    return MY_RET_FAIL;
  }
  event.u.resize.w = width;
  event.u.resize.h = height;
  return my_window_on_pal_event(f->win, &event);
}

TEST(vulkan_resize_recreates_the_offscreen_target) {
  uint32_t posts;
  fixture_t f;
  fixture_t soft;
  compare_result_t result;
  ASSERT_TRUE(fixture_open(&f, true, "resize"));
  ASSERT_TRUE(paint_full(&f));
  ASSERT_EQ(resize_native(&f, kResizedWidth, kResizedHeight), MY_RET_OK);
  ASSERT_EQ(f.win->gpu_backend, MY_GPU_VULKAN);
  f.scene.block.color = my_color_rgb(201, 31, 143);
  posts = my_pal_screen_test_post_count(f.win->pal_window);
  my_window_paint(f.win);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), posts + 1u);
  ASSERT_TRUE(capture_displayed(f.win, kResizedWidth, kResizedHeight,
                                g_vulkan));
  ASSERT_EQ(fixture_close(&f), 0);
  ASSERT_TRUE(fixture_open(&soft, false, "resize-soft"));
  ASSERT_EQ(resize_native(&soft, kResizedWidth, kResizedHeight), MY_RET_OK);
  soft.scene.block.color = my_color_rgb(201, 31, 143);
  my_window_paint(soft.win);
  ASSERT_TRUE(capture_displayed(soft.win, kResizedWidth, kResizedHeight,
                                g_soft));
  ASSERT_EQ(fixture_close(&soft), 0);
  result = compare_images(g_soft, g_vulkan, kResizedWidth, kResizedHeight);
  ASSERT_TRUE(compare_ok(&result, kResizedWidth, kResizedHeight));
}

static my_pal_main_loop_t* g_loop;

static my_ret_t quit_timer(void* context) {
  (void)context;
  (void)my_pal_main_loop_quit(g_loop);
  return MY_RET_FAIL;
}

static bool send_pointer(fixture_t* f, int x, int y) {
  screen_event_t event = NULL;
  screen_window_t window = native_of(f->win);
  int type = SCREEN_EVENT_POINTER;
  int position[2] = {x, y};
  int buttons = 0;
  int failed;
  my_ret_t run = MY_RET_FAIL;
  if (screen_create_event(&event) != 0) return false;
  failed = screen_set_event_property_iv(event, SCREEN_PROPERTY_TYPE, &type) ||
           screen_set_event_property_pv(event, SCREEN_PROPERTY_WINDOW,
                                        (void**)&window) ||
           screen_set_event_property_iv(event, SCREEN_PROPERTY_SOURCE_POSITION,
                                        position) ||
           screen_set_event_property_iv(event, SCREEN_PROPERTY_POSITION,
                                        position) ||
           screen_set_event_property_iv(event, SCREEN_PROPERTY_BUTTONS,
                                        &buttons) ||
           screen_send_event(
               (screen_context_t)my_pal_screen_native_context(f->pal), event,
               getpid());
  (void)screen_destroy_event(event);
  if (failed) return false;
  g_loop = my_pal_main_loop_create(f->pal);
  if (g_loop != NULL &&
      my_pal_main_loop_add_timer(g_loop, quit_timer, NULL, 10u) != 0u) {
    run = my_pal_main_loop_run(g_loop);
  }
  if (g_loop != NULL) my_pal_main_loop_destroy(g_loop);
  g_loop = NULL;
  return run == MY_RET_OK;
}

/* displayed pixels come back as R,G,B,A; the cursor composite works on the
 * Screen lcd's B,G,R,A */
static void rgba_to_bgra_in_place(uint8_t* pixels, size_t count) {
  size_t i;
  for (i = 0; i < count; ++i) {
    uint8_t t = pixels[i * 4u];
    pixels[i * 4u] = pixels[i * 4u + 2u];
    pixels[i * 4u + 2u] = t;
  }
}

TEST(vulkan_resize_while_a_readback_is_in_flight) {
  fixture_t f;
  ASSERT_TRUE(fixture_open(&f, true, "resize-in-flight"));
  ASSERT_TRUE(paint_full(&f));
  my_vgcanvas_vulkan_test_inject_offscreen_wait(MY_RET_PENDING, kWaitReadback,
                                                1u);
  repaint_pill(&f, my_color_rgb(244, 108, 17));
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 1u);
  ASSERT_EQ(resize_native(&f, kResizedWidth, kResizedHeight), MY_RET_OK);
  my_window_paint(f.win);
  ASSERT_EQ(f.win->gpu_backend, MY_GPU_VULKAN);
  ASSERT_EQ(my_dirty_rects_count(&f.win->dirty), 0u);
  ASSERT_TRUE(display_matches_soft_scene(&f, kResizedWidth, kResizedHeight));
  ASSERT_EQ(fixture_close(&f), 0);
}

/* A zero bound makes every fence wait poll once, so the real VK_TIMEOUT
 * path runs; the loop must still converge on the correct frame. */
TEST(vulkan_zero_wait_bound_converges_through_real_timeouts) {
  fixture_t f;
  int paints = 0;
  uint64_t start_us;
  ASSERT_TRUE(fixture_open(&f, true, "zero-wait"));
  ASSERT_TRUE(paint_full(&f));
  f.scene.pill.color = my_color_rgb(244, 108, 17);
  my_widget_invalidate(f.scene.pill.widget, NULL);
  my_vgcanvas_vulkan_test_set_offscreen_wait_ns(0u);
  start_us = time_microseconds();
  while (my_pal_screen_test_post_count(f.win->pal_window) < 2u &&
         time_microseconds() - start_us < 10000000u) {
    my_window_paint(f.win);
    paints++;
    time_sleep_us(200u);
  }
  my_vgcanvas_vulkan_test_set_offscreen_wait_ns(TEST_WAIT_NS);
  printf("  [zero-wait] paints=%d posts=%u ", paints,
         my_pal_screen_test_post_count(f.win->pal_window));
  ASSERT_EQ(my_dirty_rects_count(&f.win->dirty), 0u);
  ASSERT_EQ(f.win->gpu_backend, MY_GPU_VULKAN);
  ASSERT_EQ(my_pal_screen_test_post_count(f.win->pal_window), 2u);
  ASSERT_TRUE(display_matches_soft_scene(&f, kWidth, kHeight));
  ASSERT_EQ(fixture_close(&f), 0);
}

TEST(vulkan_frames_composite_the_software_cursor_on_top) {
  fixture_t f;
  my_screen_cursor_t cursor;
  my_rect_t rect;
  size_t count = (size_t)kWidth * (size_t)kHeight;
  ASSERT_TRUE(fixture_open(&f, true, "cursor-base"));
  ASSERT_TRUE(paint_full(&f));
  ASSERT_TRUE(capture_displayed(f.win, kWidth, kHeight, g_soft));
  ASSERT_EQ(fixture_close(&f), 0);
  ASSERT_TRUE(fixture_open(&f, true, "cursor"));
  ASSERT_EQ(my_pal_screen_software_cursor_set_enabled(f.win->pal_window, true),
            MY_RET_OK);
  ASSERT_TRUE(send_pointer(&f, 30, 20));
  ASSERT_TRUE(paint_full(&f));
  ASSERT_TRUE(capture_displayed(f.win, kWidth, kHeight, g_vulkan));
  ASSERT_EQ(fixture_close(&f), 0);
  rgba_to_bgra_in_place(g_soft, count);
  rgba_to_bgra_in_place(g_vulkan, count);
  my_screen_cursor_init(&cursor);
  my_screen_cursor_set_enabled(&cursor, true);
  my_screen_cursor_set_position(&cursor, 30, 20);
  rect = my_screen_cursor_rect(&cursor, kWidth, kHeight);
  ASSERT_FALSE(my_rect_is_empty(&rect));
  ASSERT_EQ(my_screen_cursor_composite(&cursor, g_soft, kWidth * 4u, kWidth,
                                       kHeight, MY_PIXEL_FORMAT_BGRA8888),
            MY_RET_OK);
  ASSERT_TRUE(memcmp(g_soft, g_vulkan, count * 4u) == 0);
}

/* A failed lcd copy (after the lcd frame began) must keep the rendered
 * damage so the next paint copies it again. */
TEST(vulkan_failed_lcd_copy_keeps_the_damage) {
  fixture_t f;
  ASSERT_TRUE(fixture_open(&f, true, "copy-fail"));
  ASSERT_TRUE(paint_full(&f));
  my_window_test_fail_next_vk_lcd_copy();
  repaint_pill(&f, my_color_rgb(244, 108, 17));
  ASSERT_EQ(f.win->gpu_backend, MY_GPU_VULKAN);
  my_window_paint(f.win);
  ASSERT_TRUE(display_matches_soft_scene(&f, kWidth, kHeight));
  ASSERT_EQ(fixture_close(&f), 0);
}

static my_ret_t surfaceless_provider(void* context, my_pal_window_t* window,
                                     const char* const** names,
                                     uint32_t* count) {
  (void)context;
  (void)window;
  *names = NULL;
  *count = 0u;
  return MY_RET_OK;
}

static void surfaceless_release(void* context) {
  (void)context;
}

/* Draws the scene at scale 2 on the dummy PAL (BGRA lcd of twice the logical
 * size), repaints one shape, and returns the lcd pixels as R,G,B,A. */
static bool hidpi_render(bool vulkan, uint8_t* out) {
  my_pal_vulkan_provider_t provider = {
      sizeof(provider), MY_PAL_VULKAN_PROVIDER_ABI_VERSION,
      surfaceless_provider, NULL, surfaceless_release};
  my_pal_t* pal = my_pal_dummy_create(NULL);
  my_window_t* win = NULL;
  scene_t scene;
  my_lcd_t* lcd;
  bool ok = false;
  int32_t y;
  if (pal == NULL) return false;
  my_pal_dummy_set_scale_factor(pal, 2.0f);
  if (my_pal_register_vulkan_provider(pal, &provider) != MY_RET_OK) goto out;
  win = my_window_create(NULL, pal, kWidth, kHeight, "hidpi");
  /* path fills are not scale-correct on the GPU canvases (my_vggeometry_fill
   * scans device rows over unscaled points), so HiDPI uses rect shapes */
  if (win == NULL || !scene_build(win, &scene)) goto out;
  my_widget_remove_child((my_widget_t*)win, scene.tri.widget);
  if (vulkan && my_window_enable_gpu(win, MY_GPU_VULKAN) != MY_RET_OK) {
    printf("  HiDPI Vulkan mount failed\n");
    goto out;
  }
  my_widget_invalidate((my_widget_t*)win, NULL);
  my_window_paint(win);
  scene.pill.color = my_color_rgb(244, 108, 17);
  my_widget_invalidate(scene.pill.widget, NULL);
  my_window_paint(win);
  lcd = my_pal_window_get_lcd(win->pal_window);
  if (lcd == NULL || my_lcd_get_width(lcd) != 2u * kWidth ||
      my_lcd_get_height(lcd) != 2u * kHeight) {
    goto out;
  }
  for (y = 0; y < 2 * kHeight; ++y) {
    memcpy(out + (size_t)y * 2u * kWidth * 4u,
           my_lcd_get_buffer(lcd) + (size_t)y * my_lcd_get_stride(lcd),
           2u * kWidth * 4u);
  }
  rgba_to_bgra_in_place(out, (size_t)4u * kWidth * kHeight);
  ok = true;
out:
  if (win != NULL) my_widget_unref((my_widget_t*)win);
  my_pal_unregister_vulkan_provider(pal);
  my_pal_destroy(pal);
  return ok;
}

TEST(vulkan_lcd_mount_scales_logical_damage_to_drawable_pixels) {
  static uint8_t soft[4 * kWidth * kHeight * 4];
  static uint8_t vk[4 * kWidth * kHeight * 4];
  compare_result_t result;
  ASSERT_TRUE(hidpi_render(false, soft));
  ASSERT_TRUE(hidpi_render(true, vk));
  result = compare_images(soft, vk, 2 * kWidth, 2 * kHeight);
  ASSERT_TRUE(compare_ok(&result, 2 * kWidth, 2 * kHeight));
}

int main(void) {
  my_vgcanvas_t* probe;
  if (getenv("BREAK_MYUI_SKIP_VK_SENSITIVE") != NULL) {
    printf("SKIP: BREAK_MYUI_SKIP_VK_SENSITIVE (MoltenVK GPU-less host)\n");
    return 77;
  }
  probe = my_vgcanvas_vulkan_create_offscreen(NULL, 8, 8);
  if (probe == NULL) {
    printf("SKIP: no usable Vulkan offscreen device\n");
    return 77;
  }
  my_vgcanvas_destroy(probe);
  /* slow software ICDs under sanitizers must not turn a long frame into a
   * spurious PENDING; the timeout cases inject or shrink the bound */
  my_vgcanvas_vulkan_test_set_offscreen_wait_ns(TEST_WAIT_NS);
  printf("=== Running Tests ===\n");
  RUN_TEST(vulkan_mount_uses_the_offscreen_canvas_on_screen);
  RUN_TEST(vulkan_frame_matches_software_canvas_on_the_display);
  RUN_TEST(vulkan_partial_repaint_posts_only_the_damage);
  RUN_TEST(vulkan_frames_alternate_buffers_without_losing_history);
  RUN_TEST(vulkan_failed_post_keeps_damage_for_the_next_frame);
  RUN_TEST(vulkan_busy_lcd_keeps_the_window_dirty_for_a_retry);
  RUN_TEST(vulkan_resize_recreates_the_offscreen_target);
  RUN_TEST(vulkan_end_frame_timeout_does_not_rerender_and_still_posts);
  RUN_TEST(vulkan_end_and_readback_timeouts_post_on_the_next_paint);
  RUN_TEST(vulkan_readback_timeout_recovers_on_the_next_frame);
  RUN_TEST(vulkan_device_loss_in_begin_frame_falls_back_to_software);
  RUN_TEST(vulkan_device_loss_in_end_frame_falls_back_to_software);
  RUN_TEST(vulkan_device_loss_in_readback_falls_back_to_software);
  RUN_TEST(vulkan_destroy_while_a_readback_is_in_flight);
  RUN_TEST(vulkan_resize_while_a_readback_is_in_flight);
  RUN_TEST(vulkan_zero_wait_bound_converges_through_real_timeouts);
  RUN_TEST(vulkan_frames_composite_the_software_cursor_on_top);
  RUN_TEST(vulkan_failed_lcd_copy_keeps_the_damage);
  RUN_TEST(vulkan_lcd_mount_scales_logical_damage_to_drawable_pixels);
  printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass,
         g_test_fail, g_test_count);
  return g_test_fail > 0 ? 1 : 0;
}
