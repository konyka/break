#include "test_framework.h"

/* QNX Screen window layer (window_screen.c) compiled on the host against a
 * fake Screen SDK (tests/fake_qnx_screen): checks the fixed-fullscreen
 * window-mode contract (FS2/FS4), the cancellable close and the input
 * contract without a QNX target. */

#include "platform/platform.h"

#include <screen/screen.h>

#include <stdlib.h>
#include <string.h>
#include <sys/keycodes.h>

struct _screen_context { int unused; };
struct _screen_window { int size[2]; int visible; };
struct _screen_event {
    int type;
    int source;
    int subtype;
    int pos[2];
    int buttons;
    int wheel;
    int sym;
    int flags;
};

enum {
    FAKE_SCREEN_SOURCE_OWN = 0,
    FAKE_SCREEN_SOURCE_OTHER,
    FAKE_SCREEN_SOURCE_MISSING
};

typedef struct ScriptedScreenEvent {
    int type;
    int source;
    int subtype;
    int pos[2];
    int buttons;
    int wheel;
    int sym;
    int flags;
} ScriptedScreenEvent;

#define FAKE_SCREEN_QUEUE_CAPACITY 16
#define FAKE_SCREEN_MANAGER_CLOSE 0x4d595543

enum {
    FAKE_SCREEN_FAIL_NONE = 0,
    FAKE_SCREEN_FAIL_SIZE,
    FAKE_SCREEN_FAIL_FORMAT,
    FAKE_SCREEN_FAIL_USAGE,
    FAKE_SCREEN_FAIL_FLUSH
};

static int g_fail_point = FAKE_SCREEN_FAIL_NONE;
static int g_last_usage = 0;
static int g_context_count = 0;
static int g_window_count = 0;
static int g_event_count = 0;
static ScriptedScreenEvent g_queue[FAKE_SCREEN_QUEUE_CAPACITY];
static int g_queue_head = 0;
static int g_queue_tail = 0;
static screen_window_t g_own_window = NULL;
static struct _screen_window g_other_window;

static void fake_screen_reset(void)
{
    g_fail_point = FAKE_SCREEN_FAIL_NONE;
    g_last_usage = 0;
    g_queue_head = 0;
    g_queue_tail = 0;
}

static void fake_screen_push(ScriptedScreenEvent event)
{
    if (g_queue_tail < FAKE_SCREEN_QUEUE_CAPACITY) g_queue[g_queue_tail++] = event;
}

int screen_create_context(screen_context_t *pctx, int flags)
{
    (void)flags;
    *pctx = calloc(1, sizeof(**pctx));
    if (*pctx != NULL) g_context_count++;
    return *pctx != NULL ? 0 : -1;
}

int screen_destroy_context(screen_context_t ctx)
{
    if (ctx != NULL) g_context_count--;
    free(ctx);
    return 0;
}

int screen_flush_context(screen_context_t ctx, int flags)
{
    (void)ctx;
    (void)flags;
    return g_fail_point == FAKE_SCREEN_FAIL_FLUSH ? -1 : 0;
}

int screen_create_window(screen_window_t *pwin, screen_context_t ctx)
{
    (void)ctx;
    *pwin = calloc(1, sizeof(**pwin));
    if (*pwin != NULL) g_window_count++;
    g_own_window = *pwin;
    return *pwin != NULL ? 0 : -1;
}

int screen_destroy_window(screen_window_t win)
{
    if (win != NULL) g_window_count--;
    free(win);
    return 0;
}

int screen_set_window_property_iv(screen_window_t win, int pname, const int *param)
{
    if ((pname == SCREEN_PROPERTY_SIZE && g_fail_point == FAKE_SCREEN_FAIL_SIZE) ||
        (pname == SCREEN_PROPERTY_FORMAT && g_fail_point == FAKE_SCREEN_FAIL_FORMAT) ||
        (pname == SCREEN_PROPERTY_USAGE && g_fail_point == FAKE_SCREEN_FAIL_USAGE))
        return -1;
    if (pname == SCREEN_PROPERTY_USAGE) g_last_usage = param[0];
    if (pname == SCREEN_PROPERTY_SIZE) {
        win->size[0] = param[0];
        win->size[1] = param[1];
    } else if (pname == SCREEN_PROPERTY_VISIBLE) {
        win->visible = param[0];
    }
    return 0;
}

int screen_get_window_property_iv(screen_window_t win, int pname, int *param)
{
    if (pname != SCREEN_PROPERTY_SIZE) return -1;
    param[0] = win->size[0];
    param[1] = win->size[1];
    return 0;
}

int screen_create_event(screen_event_t *pev)
{
    *pev = calloc(1, sizeof(**pev));
    if (*pev != NULL) g_event_count++;
    return *pev != NULL ? 0 : -1;
}

int screen_destroy_event(screen_event_t ev)
{
    if (ev != NULL) g_event_count--;
    free(ev);
    return 0;
}

int screen_get_event(screen_context_t ctx, screen_event_t ev, unsigned long long timeout)
{
    (void)ctx;
    (void)timeout;
    memset(ev, 0, sizeof(*ev));
    if (g_queue_head < g_queue_tail) {
        const ScriptedScreenEvent *next = &g_queue[g_queue_head++];
        ev->type = next->type;
        ev->source = next->source;
        ev->subtype = next->subtype;
        ev->pos[0] = next->pos[0];
        ev->pos[1] = next->pos[1];
        ev->buttons = next->buttons;
        ev->wheel = next->wheel;
        ev->sym = next->sym;
        ev->flags = next->flags;
    }
    return 0;
}

int screen_get_event_property_iv(screen_event_t ev, int pname, int *param)
{
    switch (pname) {
    case SCREEN_PROPERTY_TYPE: param[0] = ev->type; return 0;
    case SCREEN_PROPERTY_POSITION:
        param[0] = ev->pos[0];
        param[1] = ev->pos[1];
        return 0;
    case SCREEN_PROPERTY_BUTTONS: param[0] = ev->buttons; return 0;
    case SCREEN_PROPERTY_MOUSE_WHEEL: param[0] = ev->wheel; return 0;
    case SCREEN_PROPERTY_SYM: param[0] = ev->sym; return 0;
    case SCREEN_PROPERTY_FLAGS: param[0] = ev->flags; return 0;
    case SCREEN_PROPERTY_SUBTYPE: param[0] = ev->subtype; return 0;
    default: return -1;
    }
}

int screen_get_event_property_pv(screen_event_t ev, int pname, void **param)
{
    if (pname != SCREEN_PROPERTY_WINDOW ||
        ev->source == FAKE_SCREEN_SOURCE_MISSING) return -1;
    *(screen_window_t *)param = ev->source == FAKE_SCREEN_SOURCE_OTHER
                                    ? &g_other_window : g_own_window;
    return 0;
}

static Platform *screen_create_default(void)
{
    const PlatformConfig config = {.width = 640, .height = 360, .title = "Break QNX Screen"};
    fake_screen_reset();
    return platform_create(&config);
}

static void assert_no_live_handles(void)
{
    ASSERT_EQ(g_context_count, 0);
    ASSERT_EQ(g_window_count, 0);
    ASSERT_EQ(g_event_count, 0);
}

TEST(screen_window_is_fixed_borderless_fullscreen)
{
    const PlatformConfig config = {.width = 640, .height = 360, .title = "Break QNX Screen"};
    Platform *platform = platform_create(&config);
    u32 width = 0;
    u32 height = 0;

    ASSERT_NOT_NULL(platform);
    ASSERT_EQ(g_window_count, 1);
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    ASSERT_EQ(platform_get_window_mode(platform), PLATFORM_WINDOW_MODE_BORDERLESS_FULLSCREEN);
    ASSERT_TRUE(platform_set_window_mode(platform, PLATFORM_WINDOW_MODE_BORDERLESS_FULLSCREEN));
    ASSERT_FALSE(platform_set_window_mode(platform, PLATFORM_WINDOW_MODE_WINDOWED));
    ASSERT_FALSE(platform_set_window_mode(platform, (PlatformWindowMode)7));
    platform_toggle_fullscreen(platform);
    ASSERT_EQ(platform_get_window_mode(platform), PLATFORM_WINDOW_MODE_BORDERLESS_FULLSCREEN);
    ASSERT_FALSE(platform_needs_client_decoration(platform));
    ASSERT_FALSE(platform_get_window_decorated(platform));
    ASSERT_FALSE(platform_window_title_bar_visible(platform));
    ASSERT_TRUE(platform_set_window_decorated(platform, false));
    ASSERT_FALSE(platform_set_window_decorated(platform, true));
    platform_get_size(platform, &width, &height);
    ASSERT_EQ(width, 640u);
    ASSERT_EQ(height, 360u);
    platform_destroy(platform);
    ASSERT_EQ(g_window_count, 0);
}

TEST(screen_start_fullscreen_is_the_same_fixed_mode)
{
    const PlatformConfig config = {.width = 640, .height = 360,
                                   .title = "Break QNX Screen start fullscreen",
                                   .start_fullscreen = true};
    Platform *platform = platform_create(&config);

    ASSERT_NOT_NULL(platform);
    ASSERT_EQ(platform_get_window_mode(platform), PLATFORM_WINDOW_MODE_BORDERLESS_FULLSCREEN);
    ASSERT_FALSE(platform_set_window_mode(platform, PLATFORM_WINDOW_MODE_WINDOWED));
    platform_destroy(platform);
}

TEST(screen_window_mode_null_safety)
{
    ASSERT_FALSE(platform_set_window_mode(NULL, PLATFORM_WINDOW_MODE_BORDERLESS_FULLSCREEN));
    ASSERT_EQ(platform_get_window_mode(NULL), PLATFORM_WINDOW_MODE_WINDOWED);
    platform_toggle_fullscreen(NULL);
}

TEST(screen_close_is_cancellable)
{
    Platform *platform = screen_create_default();

    ASSERT_NOT_NULL(platform);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_CLOSE});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_QUIT);
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_QUIT);
    platform_cancel_close(platform);
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_CLOSE});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_QUIT);
    platform_cancel_close(platform);
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    platform_cancel_close(NULL);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_close_still_drains_later_events)
{
    Platform *platform = screen_create_default();
    InputState *input;

    ASSERT_NOT_NULL(platform);
    input = platform_input(platform);
    ASSERT_NOT_NULL(input);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_CLOSE});
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_KEYBOARD,
                                           .sym = KEYCODE_ESCAPE,
                                           .flags = KEY_SYM_VALID | KEY_DOWN});
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_POINTER,
                                           .pos = {7, 9}});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_QUIT);
    ASSERT_TRUE(input_key_down(input, 256));
    ASSERT_FLOAT_EQ(input->mouse_x, 7.0f, 0.001f);
    ASSERT_EQ(g_queue_head, g_queue_tail);
    platform_cancel_close(platform);
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_window_title_is_unsupported)
{
    Platform *platform = screen_create_default();

    ASSERT_NOT_NULL(platform);
    ASSERT_FALSE(platform_set_window_title(platform, "Break QNX Screen"));
    ASSERT_FALSE(platform_set_window_title(platform, NULL));
    ASSERT_FALSE(platform_set_window_title(NULL, "Break QNX Screen"));
    platform_destroy(platform);
}

TEST(screen_pointer_and_keyboard_reach_input_state)
{
    Platform *platform = screen_create_default();
    InputState *input;

    ASSERT_NOT_NULL(platform);
    ASSERT_NOT_NULL(platform_input_extended(platform));
    ASSERT_TRUE(platform_input_extended(NULL) == NULL);
    ASSERT_TRUE(platform_input(NULL) == NULL);
    input = platform_input(platform);
    ASSERT_NOT_NULL(input);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_POINTER,
                                           .pos = {12, 34},
                                           .buttons = SCREEN_LEFT_MOUSE_BUTTON,
                                           .wheel = 2});
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_KEYBOARD,
                                           .sym = KEYCODE_ESCAPE,
                                           .flags = KEY_SYM_VALID | KEY_DOWN});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    ASSERT_FLOAT_EQ(input->mouse_x, 12.0f, 0.001f);
    ASSERT_FLOAT_EQ(input->mouse_y, 34.0f, 0.001f);
    ASSERT_FLOAT_EQ(input->scroll_dy, 2.0f, 0.001f);
    ASSERT_TRUE(input_key_down(input, INPUT_MOUSE_LEFT));
    ASSERT_TRUE(input_key_down(input, 256));
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_KEYBOARD,
                                           .sym = KEYCODE_ESCAPE,
                                           .flags = KEY_SYM_VALID});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    ASSERT_FALSE(input_key_down(input, 256));
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_input_from_other_windows_is_ignored)
{
    static const int foreign_sources[] = {
        FAKE_SCREEN_SOURCE_OTHER, FAKE_SCREEN_SOURCE_MISSING
    };
    Platform *platform = screen_create_default();
    InputState *input;

    ASSERT_NOT_NULL(platform);
    input = platform_input(platform);
    ASSERT_NOT_NULL(input);
    for (size_t i = 0; i < sizeof(foreign_sources) / sizeof(foreign_sources[0]); i++) {
        fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_POINTER,
                                               .source = foreign_sources[i],
                                               .pos = {50, 60},
                                               .buttons = SCREEN_LEFT_MOUSE_BUTTON,
                                               .wheel = 3});
        fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_KEYBOARD,
                                               .source = foreign_sources[i],
                                               .sym = KEYCODE_ESCAPE,
                                               .flags = KEY_SYM_VALID | KEY_DOWN});
        ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
        ASSERT_FLOAT_EQ(input->mouse_x, 0.0f, 0.001f);
        ASSERT_FLOAT_EQ(input->mouse_y, 0.0f, 0.001f);
        ASSERT_FLOAT_EQ(input->scroll_dy, 0.0f, 0.001f);
        ASSERT_FALSE(input_key_down(input, INPUT_MOUSE_LEFT));
        ASSERT_FALSE(input_key_down(input, 256));
    }
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_close_of_other_windows_is_ignored)
{
    Platform *platform = screen_create_default();

    ASSERT_NOT_NULL(platform);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_CLOSE,
                                           .source = FAKE_SCREEN_SOURCE_OTHER});
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_CLOSE,
                                           .source = FAKE_SCREEN_SOURCE_MISSING});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    ASSERT_EQ(g_queue_head, g_queue_tail);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_manager_close_filters_source_and_subtype)
{
    Platform *platform = screen_create_default();

    ASSERT_NOT_NULL(platform);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_MANAGER,
                                           .source = FAKE_SCREEN_SOURCE_OTHER,
                                           .subtype = FAKE_SCREEN_MANAGER_CLOSE});
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_MANAGER,
                                           .source = FAKE_SCREEN_SOURCE_MISSING,
                                           .subtype = FAKE_SCREEN_MANAGER_CLOSE});
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_MANAGER,
                                           .subtype = 0});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_MANAGER,
                                           .subtype = FAKE_SCREEN_MANAGER_CLOSE});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_QUIT);
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_QUIT);
    platform_cancel_close(platform);
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_size_change_resizes_wsi_surface)
{
    Platform *platform = screen_create_default();
    PlatformWsiSurface wsi;
    const int resized[2] = { 800, 480 };
    const int invalid[2] = { 0, 480 };
    u32 width = 0;
    u32 height = 0;

    ASSERT_NOT_NULL(platform);
    platform_get_size(platform, &width, &height);
    ASSERT_TRUE(platform_wsi_surface_query(platform, &wsi));
    ASSERT_EQ(wsi.state, PLATFORM_WSI_CREATED);
    ASSERT_EQ(screen_set_window_property_iv(
                  (screen_window_t)platform_window_native(platform),
                  SCREEN_PROPERTY_SIZE, resized), 0);
    platform_get_drawable_size(platform, &width, &height);
    ASSERT_EQ(width, 800u);
    ASSERT_EQ(height, 480u);
    ASSERT_TRUE(platform_wsi_surface_query(platform, &wsi));
    ASSERT_EQ(wsi.state, PLATFORM_WSI_RESIZED);
    ASSERT_EQ(wsi.logical_width, 800u);
    ASSERT_EQ(wsi.logical_height, 480u);
    ASSERT_EQ(wsi.drawable_width, 800u);
    ASSERT_EQ(wsi.drawable_height, 480u);
    ASSERT_EQ(screen_set_window_property_iv(
                  (screen_window_t)platform_window_native(platform),
                  SCREEN_PROPERTY_SIZE, invalid), 0);
    platform_get_size(platform, &width, &height);
    ASSERT_EQ(width, 800u);
    ASSERT_TRUE(platform_wsi_surface_query(platform, &wsi));
    ASSERT_EQ(wsi.drawable_width, 800u);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_property_failure_cleans_up)
{
    const PlatformConfig config = {.width = 640, .height = 360, .title = "Break QNX Screen"};
    static const int fail_points[] = {
        FAKE_SCREEN_FAIL_SIZE, FAKE_SCREEN_FAIL_FORMAT,
        FAKE_SCREEN_FAIL_USAGE, FAKE_SCREEN_FAIL_FLUSH
    };

    for (size_t i = 0; i < sizeof(fail_points) / sizeof(fail_points[0]); i++) {
        Platform *platform;
        fake_screen_reset();
        g_fail_point = fail_points[i];
        platform = platform_create(&config);
        ASSERT_TRUE(platform == NULL);
        assert_no_live_handles();
    }
    fake_screen_reset();
}

TEST(screen_window_usage_matches_build)
{
    Platform *platform = screen_create_default();

    ASSERT_NOT_NULL(platform);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_READ) != 0);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_WRITE) != 0);
#if defined(ENGINE_VULKAN)
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_VULKAN) != 0);
#else
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_VULKAN) == 0);
#endif
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST_MAIN_BEGIN()
    RUN_TEST(screen_window_is_fixed_borderless_fullscreen);
    RUN_TEST(screen_start_fullscreen_is_the_same_fixed_mode);
    RUN_TEST(screen_window_mode_null_safety);
    RUN_TEST(screen_close_is_cancellable);
    RUN_TEST(screen_close_still_drains_later_events);
    RUN_TEST(screen_window_title_is_unsupported);
    RUN_TEST(screen_pointer_and_keyboard_reach_input_state);
    RUN_TEST(screen_input_from_other_windows_is_ignored);
    RUN_TEST(screen_close_of_other_windows_is_ignored);
    RUN_TEST(screen_manager_close_filters_source_and_subtype);
    RUN_TEST(screen_size_change_resizes_wsi_surface);
    RUN_TEST(screen_property_failure_cleans_up);
    RUN_TEST(screen_window_usage_matches_build);
TEST_MAIN_END()
