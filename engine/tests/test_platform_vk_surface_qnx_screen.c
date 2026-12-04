#include "test_framework.h"
#include <platform/platform_vk_surface.h>
#include "../src/platform/platform_vk_surface_vkabi.h"

/* platform_vk_surface.c compiled as a QNX build on the host. With
 * ENGINE_QNX_SCREEN the VK_QNX_screen_surface branch must hand the Screen
 * context/window to vkCreateScreenSurfaceQNX, and BREAK_VK_HEADLESS_SURFACE=1
 * switches it to VK_EXT_headless_surface; without the Screen layer QNX stays
 * fail-closed and never resolves an entry point. */

#define TEST_HEADLESS_ENV "BREAK_VK_HEADLESS_SURFACE"

static char test_instance;
static char test_context;
static char test_window;
static int test_available;
static i32 test_result;
static u32 test_get_proc_calls;
static u32 test_create_calls;
static const char *test_seen_name;
#if defined(ENGINE_QNX_SCREEN)
static void *test_seen_instance;
static const void *test_seen_allocator;
static u32 test_seen_stype;
static const void *test_seen_next;
static u32 test_seen_flags;
static void *test_seen_context;
static void *test_seen_window;
#endif

static i32 test_create_surface(void *instance, const void *create_info,
                               const void *allocator, u64 *out_surface)
{
    test_create_calls++;
#if defined(ENGINE_QNX_SCREEN)
    test_seen_instance = instance;
    test_seen_allocator = allocator;
    memcpy(&test_seen_stype, create_info, sizeof(test_seen_stype));
    if (test_seen_stype == 1000256000u) {
        struct { u32 sType; const void *pNext; u32 flags; } info;
        memcpy(&info, create_info, sizeof(info));
        test_seen_next = info.pNext;
        test_seen_flags = info.flags;
    } else {
        PVkScreenSurfaceCreateInfo info;
        memcpy(&info, create_info, sizeof(info));
        test_seen_next = info.pNext;
        test_seen_flags = info.flags;
        test_seen_context = info.context;
        test_seen_window = info.window;
    }
#else
    (void)instance;
    (void)create_info;
    (void)allocator;
#endif
    *out_surface = (u64)0x123456789abcdef0ULL;
    return test_result;
}

static void *test_get_proc_addr(void *instance, const char *name)
{
    PVkCreateSurfaceFn create = test_create_surface;
    void *entry = NULL;
    test_get_proc_calls++;
    test_seen_name = name;
    if (instance != &test_instance || !test_available) return NULL;
    memcpy(&entry, &create, sizeof(entry));
    return entry;
}

static void *test_get_proc_address(void)
{
    PVkGetProcAddrFn get_proc = test_get_proc_addr;
    void *address = NULL;
    memcpy(&address, &get_proc, sizeof(address));
    return address;
}

void *platform_display_native(Platform *p)
{
    return p != NULL ? &test_context : NULL;
}

void *platform_surface_native(Platform *p)
{
    return p != NULL ? &test_window : NULL;
}

static void test_reset(void)
{
    TEST_UNSETENV(TEST_HEADLESS_ENV);
    test_available = 1;
    test_result = 0;
    test_get_proc_calls = 0u;
    test_create_calls = 0u;
    test_seen_name = NULL;
#if defined(ENGINE_QNX_SCREEN)
    test_seen_instance = NULL;
    test_seen_allocator = NULL;
    test_seen_stype = 0u;
    test_seen_next = &test_instance;
    test_seen_flags = 99u;
    test_seen_context = NULL;
    test_seen_window = NULL;
#endif
}

TEST(invalid_arguments_leave_surface_untouched)
{
    u64 surface = 99u;
    void *get_proc = test_get_proc_address();
    test_reset();
    ASSERT_EQ(platform_vk_create_surface(NULL, &test_instance, get_proc, &surface),
              PLATFORM_VK_SURFACE_ERROR_INVALID_ARGUMENT);
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, &test_context,
                                                 NULL, get_proc, &surface),
              PLATFORM_VK_SURFACE_ERROR_INVALID_ARGUMENT);
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, &test_context,
                                                 &test_instance, NULL, &surface),
              PLATFORM_VK_SURFACE_ERROR_INVALID_ARGUMENT);
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, &test_context,
                                                 &test_instance, get_proc, NULL),
              PLATFORM_VK_SURFACE_ERROR_INVALID_ARGUMENT);
    ASSERT_EQ(surface, 99u);
    ASSERT_EQ(test_get_proc_calls, 0u);
    ASSERT_EQ(test_create_calls, 0u);
}

#if defined(ENGINE_QNX_SCREEN)
TEST(screen_required_extensions)
{
    const char *extensions[2] = { NULL, NULL };
    const char *small[1] = { (const char *)&test_instance };
    test_reset();
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, NULL, 0u), 2u);
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, small, 1u), 2u);
    ASSERT_TRUE(small[0] == (const char *)&test_instance);
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, extensions, 2u), 2u);
    ASSERT_STR_EQ(extensions[0], "VK_KHR_surface");
    ASSERT_STR_EQ(extensions[1], "VK_QNX_screen_surface");
    ASSERT_EQ(platform_vk_instance_create_flags(NULL), 0u);
}

TEST(screen_missing_native_handles_are_unavailable)
{
    u64 surface = 99u;
    void *get_proc = test_get_proc_address();
    test_reset();
    ASSERT_EQ(platform_vk_create_surface_handles(NULL, &test_context,
                                                 &test_instance, get_proc, &surface),
              PLATFORM_VK_SURFACE_ERROR_UNAVAILABLE);
    ASSERT_EQ(surface, 0u);
    surface = 99u;
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, NULL,
                                                 &test_instance, get_proc, &surface),
              PLATFORM_VK_SURFACE_ERROR_UNAVAILABLE);
    ASSERT_EQ(surface, 0u);
    ASSERT_EQ(test_get_proc_calls, 0u);
    ASSERT_EQ(test_create_calls, 0u);
}

TEST(screen_missing_entry_point_is_proc_missing)
{
    u64 surface = 99u;
    test_reset();
    test_available = 0;
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, &test_context,
                                                 &test_instance,
                                                 test_get_proc_address(), &surface),
              PLATFORM_VK_SURFACE_ERROR_PROC_MISSING);
    ASSERT_EQ(surface, 0u);
    ASSERT_EQ(test_get_proc_calls, 1u);
    ASSERT_STR_EQ(test_seen_name, "vkCreateScreenSurfaceQNX");
    ASSERT_EQ(test_create_calls, 0u);
}

TEST(screen_create_info_carries_context_and_window)
{
    Platform *platform = (Platform *)&test_instance;
    u64 surface = 0u;
    test_reset();
    ASSERT_EQ(platform_vk_create_surface(platform, &test_instance,
                                         test_get_proc_address(), &surface),
              PLATFORM_VK_SURFACE_OK);
    ASSERT_EQ(surface, (u64)0x123456789abcdef0ULL);
    ASSERT_EQ(test_get_proc_calls, 1u);
    ASSERT_STR_EQ(test_seen_name, "vkCreateScreenSurfaceQNX");
    ASSERT_EQ(test_create_calls, 1u);
    ASSERT_TRUE(test_seen_instance == &test_instance);
    ASSERT_TRUE(test_seen_allocator == NULL);
    ASSERT_EQ(test_seen_stype, 1000378000u);
    ASSERT_EQ(PVK_STYPE_SCREEN_SURFACE_CREATE_INFO_QNX, 1000378000u);
    ASSERT_TRUE(test_seen_next == NULL);
    ASSERT_EQ(test_seen_flags, 0u);
    ASSERT_TRUE(test_seen_context == &test_context);
    ASSERT_TRUE(test_seen_window == &test_window);
}

TEST(screen_create_failure_clears_surface)
{
    u64 surface = 99u;
    test_reset();
    test_result = -9;
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, &test_context,
                                                 &test_instance,
                                                 test_get_proc_address(), &surface),
              PLATFORM_VK_SURFACE_ERROR_CREATE_FAILED);
    ASSERT_EQ(surface, 0u);
    ASSERT_EQ(test_create_calls, 1u);
    ASSERT_TRUE(test_seen_context == &test_context);
    ASSERT_TRUE(test_seen_window == &test_window);
}

TEST(screen_headless_switch_requires_headless_extension)
{
    const char *extensions[2] = { NULL, NULL };
    const char *small[1] = { (const char *)&test_instance };
    test_reset();
    TEST_SETENV(TEST_HEADLESS_ENV, "1");
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, NULL, 0u), 2u);
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, small, 1u), 2u);
    ASSERT_TRUE(small[0] == (const char *)&test_instance);
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, extensions, 2u), 2u);
    ASSERT_STR_EQ(extensions[0], "VK_KHR_surface");
    ASSERT_STR_EQ(extensions[1], "VK_EXT_headless_surface");
    TEST_SETENV(TEST_HEADLESS_ENV, "0");
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, extensions, 2u), 2u);
    ASSERT_STR_EQ(extensions[1], "VK_QNX_screen_surface");
    TEST_SETENV(TEST_HEADLESS_ENV, "");
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, extensions, 2u), 2u);
    ASSERT_STR_EQ(extensions[1], "VK_QNX_screen_surface");
    test_reset();
}

TEST(screen_headless_switch_creates_headless_surface)
{
    u64 surface = 0u;
    test_reset();
    TEST_SETENV(TEST_HEADLESS_ENV, "1");
    ASSERT_EQ(platform_vk_create_surface_handles(NULL, NULL, &test_instance,
                                                 test_get_proc_address(), &surface),
              PLATFORM_VK_SURFACE_OK);
    ASSERT_EQ(surface, (u64)0x123456789abcdef0ULL);
    ASSERT_EQ(test_get_proc_calls, 1u);
    ASSERT_STR_EQ(test_seen_name, "vkCreateHeadlessSurfaceEXT");
    ASSERT_EQ(test_create_calls, 1u);
    ASSERT_TRUE(test_seen_instance == &test_instance);
    ASSERT_TRUE(test_seen_allocator == NULL);
    ASSERT_EQ(test_seen_stype, 1000256000u);
    ASSERT_TRUE(test_seen_next == NULL);
    ASSERT_EQ(test_seen_flags, 0u);
    ASSERT_TRUE(test_seen_context == NULL);
    ASSERT_TRUE(test_seen_window == NULL);
    test_reset();
}

TEST(screen_headless_switch_failures)
{
    u64 surface = 99u;
    test_reset();
    TEST_SETENV(TEST_HEADLESS_ENV, "1");
    test_available = 0;
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, &test_context,
                                                 &test_instance,
                                                 test_get_proc_address(), &surface),
              PLATFORM_VK_SURFACE_ERROR_PROC_MISSING);
    ASSERT_EQ(surface, 0u);
    ASSERT_STR_EQ(test_seen_name, "vkCreateHeadlessSurfaceEXT");
    ASSERT_EQ(test_create_calls, 0u);
    test_available = 1;
    test_result = -3;
    surface = 99u;
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, &test_context,
                                                 &test_instance,
                                                 test_get_proc_address(), &surface),
              PLATFORM_VK_SURFACE_ERROR_CREATE_FAILED);
    ASSERT_EQ(surface, 0u);
    ASSERT_EQ(test_create_calls, 1u);
    test_reset();
}
#else
TEST(headless_requires_only_the_surface_extension)
{
    const char *extensions[1] = { NULL };
    test_reset();
    TEST_SETENV(TEST_HEADLESS_ENV, "1");
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, NULL, 0u), 1u);
    ASSERT_EQ(platform_vk_required_instance_extensions(NULL, extensions, 1u), 1u);
    ASSERT_STR_EQ(extensions[0], "VK_KHR_surface");
    test_reset();
}

TEST(headless_surface_is_unavailable_without_lookup)
{
    u64 surface = 99u;
    test_reset();
    TEST_SETENV(TEST_HEADLESS_ENV, "1");
    ASSERT_EQ(platform_vk_create_surface_handles(&test_window, &test_context,
                                                 &test_instance,
                                                 test_get_proc_address(), &surface),
              PLATFORM_VK_SURFACE_ERROR_UNAVAILABLE);
    ASSERT_EQ(surface, 0u);
    ASSERT_EQ(test_get_proc_calls, 0u);
    ASSERT_TRUE(test_seen_name == NULL);
    ASSERT_EQ(test_create_calls, 0u);
    test_reset();
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(invalid_arguments_leave_surface_untouched);
#if defined(ENGINE_QNX_SCREEN)
    RUN_TEST(screen_required_extensions);
    RUN_TEST(screen_missing_native_handles_are_unavailable);
    RUN_TEST(screen_missing_entry_point_is_proc_missing);
    RUN_TEST(screen_create_info_carries_context_and_window);
    RUN_TEST(screen_create_failure_clears_surface);
    RUN_TEST(screen_headless_switch_requires_headless_extension);
    RUN_TEST(screen_headless_switch_creates_headless_surface);
    RUN_TEST(screen_headless_switch_failures);
#else
    RUN_TEST(headless_requires_only_the_surface_extension);
    RUN_TEST(headless_surface_is_unavailable_without_lookup);
#endif
TEST_MAIN_END()
