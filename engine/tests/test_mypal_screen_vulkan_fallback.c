#include "test_framework.h"
#if defined(MYUI_SCREEN_PAL_REAL_SERVICE)
#error "this suite drives the fake Screen service and cannot build against real libscreen"
#endif
#include "test_vulkan_lsan.h"

#include "mypal/screen/my_pal_screen.h"
#include "myr/my_vgcanvas_vulkan.h"
#include "myui/my_window.h"

#include <screen/screen.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "fake_screen_pal.h"

#define FALLBACK_LOG_MARKER "falling back to the software canvas"

enum { kWidth = 48, kHeight = 32 };

static FILE* g_capture;
static int g_saved_stderr = -1;

static bool capture_begin(void) {
  fflush(stderr);
  g_capture = test_tmpfile();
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

TEST(screen_vulkan_provider_is_surfaceless) {
  my_pal_t* pal = my_pal_screen_create(NULL);
  my_pal_window_t* window;
  my_pal_vulkan_instance_extensions_t extensions;
  ASSERT_NOT_NULL(pal);
  window = my_pal_window_create(pal, kWidth, kHeight, "provider");
  ASSERT_NOT_NULL(window);
  ASSERT_EQ(my_pal_get_vulkan_instance_extensions(pal, window, &extensions),
            MY_RET_OK);
  ASSERT_EQ(extensions.count, 0u);
  ASSERT_TRUE(my_pal_window_vk_create_surface(window, (void*)1) == NULL);
  ASSERT_EQ(my_pal_get_vulkan_instance_extensions(pal, NULL, &extensions),
            MY_RET_INVALID_PARAMS);
  my_pal_window_destroy(window);
  my_pal_destroy(pal);
  ASSERT_EQ(my_pal_get_vulkan_instance_extensions(pal, NULL, &extensions),
            MY_RET_NOT_SUPPORTED);
}

TEST(screen_vulkan_provider_rejects_foreign_windows) {
  my_pal_t* first = my_pal_screen_create(NULL);
  my_pal_t* second = my_pal_screen_create(NULL);
  my_pal_window_t* window;
  my_pal_vulkan_instance_extensions_t extensions;
  ASSERT_NOT_NULL(first);
  ASSERT_NOT_NULL(second);
  window = my_pal_window_create(second, kWidth, kHeight, "foreign");
  ASSERT_NOT_NULL(window);
  ASSERT_EQ(my_pal_get_vulkan_instance_extensions(first, window, &extensions),
            MY_RET_INVALID_PARAMS);
  my_pal_window_destroy(window);
  my_pal_destroy(second);
  my_pal_destroy(first);
}

static bool displayed_rgb(my_pal_window_t* window, int x, int y,
                          uint8_t out[3]) {
  screen_window_t native = (screen_window_t)my_pal_screen_native_window(window);
  return fake_screen_displayed_rgba(native, x, y, &out[0], &out[1], &out[2],
                                    NULL);
}

static void paint_window(my_window_t* win) {
  my_widget_invalidate((my_widget_t*)win, NULL);
  my_window_paint(win);
}

TEST(vulkan_failure_falls_back_to_software_with_one_log) {
  my_allocator_t* debug = my_allocator_debug_create(NULL);
  my_pal_t* pal;
  my_window_t* win;
  my_window_t* reference;
  my_ret_t result;
  uint8_t pixel[3];
  uint8_t expected[3];
  int logs;
  ASSERT_NOT_NULL(debug);
  pal = my_pal_screen_create(debug);
  ASSERT_NOT_NULL(pal);
  win = my_window_create(debug, pal, kWidth, kHeight, "fallback");
  reference = my_window_create(debug, pal, kWidth, kHeight, "reference");
  ASSERT_NOT_NULL(win);
  ASSERT_NOT_NULL(reference);
  ASSERT_TRUE(capture_begin());
  result = my_window_enable_gpu(win, MY_GPU_VULKAN);
  logs = capture_end_count(FALLBACK_LOG_MARKER);
  ASSERT_TRUE(result != MY_RET_OK);
  ASSERT_EQ(logs, 1);
  ASSERT_EQ(win->gpu_backend, MY_GPU_SOFT);
  ASSERT_TRUE(win->gl == NULL);
  paint_window(win);
  paint_window(reference);
  ASSERT_TRUE(win->vg != NULL);
  ASSERT_EQ(my_pal_screen_test_post_count(win->pal_window), 1u);
  ASSERT_TRUE(displayed_rgb(win->pal_window, kWidth / 2, kHeight / 2, pixel));
  ASSERT_TRUE(displayed_rgb(reference->pal_window, kWidth / 2, kHeight / 2,
                            expected));
  ASSERT_TRUE(memcmp(pixel, expected, 3u) == 0);
  my_widget_unref((my_widget_t*)reference);
  my_widget_unref((my_widget_t*)win);
  my_pal_destroy(pal);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 0);
  my_allocator_debug_destroy(debug);
}

static my_ret_t occupy_provider(void* context, my_pal_window_t* window,
                                const char* const** names, uint32_t* count) {
  (void)context;
  (void)window;
  *names = NULL;
  *count = 0u;
  return MY_RET_OK;
}

static void occupy_release(void* context) {
  (void)context;
}

enum { kProviderSlots = 64 };

/* With every provider slot taken the PAL still works (software only): one
 * warning, a usable window and lcd, and Vulkan reported unsupported. */
TEST(screen_pal_survives_a_full_vulkan_provider_table) {
  static my_pal_t fillers[kProviderSlots];
  static const my_pal_vtable_t filler_vtable = {0};
  my_pal_vulkan_provider_t provider = {
      sizeof(provider), MY_PAL_VULKAN_PROVIDER_ABI_VERSION, occupy_provider,
      NULL, occupy_release};
  my_pal_vulkan_instance_extensions_t extensions;
  my_pal_t* pal;
  my_window_t* win;
  int registered = 0;
  int logs;
  int i;
  for (i = 0; i < kProviderSlots; ++i) {
    fillers[i].vtable = &filler_vtable;
    if (my_pal_register_vulkan_provider(&fillers[i], &provider) == MY_RET_OK) {
      registered++;
    }
  }
  ASSERT_TRUE(capture_begin());
  pal = my_pal_screen_create(NULL);
  logs = capture_end_count("Vulkan provider");
  for (i = 0; i < registered; ++i) my_pal_unregister_vulkan_provider(&fillers[i]);
  ASSERT_NOT_NULL(pal);
  ASSERT_EQ(logs, 1);
  ASSERT_EQ(my_pal_get_vulkan_instance_extensions(pal, NULL, &extensions),
            MY_RET_NOT_SUPPORTED);
  win = my_window_create(NULL, pal, kWidth, kHeight, "no-provider");
  ASSERT_NOT_NULL(win);
  ASSERT_EQ(my_window_enable_gpu(win, MY_GPU_VULKAN), MY_RET_NOT_SUPPORTED);
  ASSERT_EQ(win->gpu_backend, MY_GPU_SOFT);
  paint_window(win);
  ASSERT_EQ(my_pal_screen_test_post_count(win->pal_window), 1u);
  my_widget_unref((my_widget_t*)win);
  my_pal_destroy(pal);
}

TEST(auto_backend_without_a_device_stays_on_software) {
  my_pal_t* pal = my_pal_screen_create(NULL);
  my_window_t* win;
  ASSERT_NOT_NULL(pal);
  win = my_window_create(NULL, pal, kWidth, kHeight, "auto");
  ASSERT_NOT_NULL(win);
  ASSERT_EQ(my_window_enable_gpu(win, MY_GPU_AUTO), MY_RET_OK);
  ASSERT_EQ(win->gpu_backend, MY_GPU_SOFT);
  ASSERT_TRUE(win->gl == NULL);
  my_widget_unref((my_widget_t*)win);
  my_pal_destroy(pal);
}

int main(void) {
  my_vgcanvas_t* probe;
  if (getenv("BREAK_MYUI_SKIP_VK_SENSITIVE") != NULL) {
    printf("SKIP: BREAK_MYUI_SKIP_VK_SENSITIVE (MoltenVK GPU-less host)\n");
    return 77;
  }
  /* Hide every ICD so vkCreateInstance fails like a target without one. */
  TEST_SETENV("VK_DRIVER_FILES", "/nonexistent/p9c-no-icd.json");
  TEST_SETENV("VK_ICD_FILENAMES", "/nonexistent/p9c-no-icd.json");
  TEST_UNSETENV("VK_ADD_DRIVER_FILES");
  probe = my_vgcanvas_vulkan_create_offscreen(NULL, 8, 8);
  if (probe != NULL) {
    my_vgcanvas_destroy(probe);
    printf("SKIP: the Vulkan loader still found a device with no ICD files\n");
    return 77;
  }
  printf("=== Running Tests ===\n");
  RUN_TEST(screen_vulkan_provider_is_surfaceless);
  RUN_TEST(screen_vulkan_provider_rejects_foreign_windows);
  RUN_TEST(vulkan_failure_falls_back_to_software_with_one_log);
  RUN_TEST(auto_backend_without_a_device_stays_on_software);
  RUN_TEST(screen_pal_survives_a_full_vulkan_provider_table);
  printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass,
         g_test_fail, g_test_count);
  return g_test_fail > 0 ? 1 : 0;
}
