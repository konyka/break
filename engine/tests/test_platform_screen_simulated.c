#include "test_framework.h"

/* QNX Screen window layer (window_screen.c) compiled on the host against a
 * fake Screen SDK (tests/fake_qnx_screen): checks the fixed-fullscreen
 * window-mode contract (FS2/FS4), the cancellable close and the input
 * contract without a QNX target. */

#include "platform/platform.h"

#include <screen/screen.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/keycodes.h>

#define FAKE_SCREEN_DISPLAY_CAP (PLATFORM_MAX_MONITORS + 1)
#define FAKE_SCREEN_NATIVE_DISPLAY_LIMIT 64

struct _screen_context { int unused; };
struct _screen_window { int size[2]; int visible; screen_display_t display; };
struct _screen_display {
    int size[2];
    int position[2];
    int physical_size[2];
    int dpi[2];
    int failure_property;
    screen_display_mode_t mode;
    char name[64];
};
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
static struct _screen_display g_displays[FAKE_SCREEN_DISPLAY_CAP];
static screen_display_t g_display_refs[FAKE_SCREEN_DISPLAY_CAP];
static int g_native_display_count = 1;
static int g_context_failure_property = -1;
static int g_window_failure_property = -1;
static int g_display_list_calls = 0;

static void fake_screen_reset(void)
{
    g_fail_point = FAKE_SCREEN_FAIL_NONE;
    g_last_usage = 0;
    g_queue_head = 0;
    g_queue_tail = 0;
    memset(g_displays, 0, sizeof(g_displays));
    for (int i = 0; i < FAKE_SCREEN_DISPLAY_CAP; i++) {
        g_display_refs[i] = &g_displays[i];
        g_displays[i].size[0] = 1280;
        g_displays[i].size[1] = 768;
        g_displays[i].position[0] = i * 1280;
        g_displays[i].failure_property = -1;
        g_displays[i].mode.refresh = 60u;
        g_displays[i].mode.flags = SCREEN_DISPLAY_MODE_REFRESH_VALID;
        (void)snprintf(g_displays[i].name, sizeof(g_displays[i].name),
                       "screen-%d", i + 1);
    }
    g_native_display_count = 1;
    g_context_failure_property = -1;
    g_window_failure_property = -1;
    g_display_list_calls = 0;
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

int screen_get_context_property_iv(screen_context_t ctx, int pname, int *param)
{
    (void)ctx;
    if (pname == g_context_failure_property ||
        pname != SCREEN_PROPERTY_DISPLAY_COUNT) return -1;
    param[0] = g_native_display_count;
    return 0;
}

int screen_get_context_property_pv(screen_context_t ctx, int pname, void **param)
{
    (void)ctx;
    if (pname == g_context_failure_property || pname != SCREEN_PROPERTY_DISPLAYS ||
        g_native_display_count < 0 || g_native_display_count > FAKE_SCREEN_DISPLAY_CAP)
        return -1;
    g_display_list_calls++;
    memcpy(param, g_display_refs,
           (size_t)g_native_display_count * sizeof(g_display_refs[0]));
    return 0;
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

int screen_get_window_property_pv(screen_window_t win, int pname, void **param)
{
    if (pname == g_window_failure_property || pname != SCREEN_PROPERTY_DISPLAY)
        return -1;
    *(screen_display_t *)param = win->display;
    return 0;
}

int screen_get_display_property_iv(screen_display_t disp, int pname, int *param)
{
    const int *value;
    if (disp == NULL || pname == disp->failure_property) return -1;
    switch (pname) {
    case SCREEN_PROPERTY_SIZE: value = disp->size; break;
    case SCREEN_PROPERTY_POSITION: value = disp->position; break;
    case SCREEN_PROPERTY_PHYSICAL_SIZE: value = disp->physical_size; break;
    case SCREEN_PROPERTY_DPI: value = disp->dpi; break;
    default: return -1;
    }
    param[0] = value[0];
    param[1] = value[1];
    return 0;
}

int screen_get_display_property_pv(screen_display_t disp, int pname, void **param)
{
    if (disp == NULL || pname == disp->failure_property || pname != SCREEN_PROPERTY_MODE)
        return -1;
    memcpy(param, &disp->mode, sizeof(disp->mode));
    return 0;
}

int screen_get_display_property_cv(screen_display_t disp, int pname, int len,
                                   char *param)
{
    size_t length;
    if (disp == NULL || pname == disp->failure_property ||
        pname != SCREEN_PROPERTY_ID_STRING || len <= 0) return -1;
    length = strlen(disp->name);
    memcpy(param, disp->name, length >= (size_t)len ? (size_t)len : length + 1u);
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
    if (ev->source == FAKE_SCREEN_SOURCE_OTHER) {
        /* Like libscreen, a window this context did not create comes back as
         * a fresh local handle the caller must release with
         * screen_destroy_window(). */
        screen_window_t foreign = calloc(1, sizeof(*foreign));
        if (foreign == NULL) return -1;
        g_window_count++;
        *(screen_window_t *)param = foreign;
        return 0;
    }
    *(screen_window_t *)param = g_own_window;
    return 0;
}

static Platform *screen_create_default(void)
{
    const PlatformConfig config = {.width = 640, .height = 360, .title = "Break QNX Screen"};
    fake_screen_reset();
    return platform_create(&config);
}

static bool monitor_info_is_zero(const MonitorInfo *info)
{
    MonitorInfo zero;
    memset(&zero, 0, sizeof(zero));
    return memcmp(info, &zero, sizeof(*info)) == 0;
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
    /* Raw Screen MOUSE_WHEEL is positive for wheel-down (the Qt QNX plugin
     * negates it); engine scroll_dy is positive for wheel-up like Win32. */
    ASSERT_FLOAT_EQ(input->scroll_dy, -2.0f, 0.001f);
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

TEST(screen_standard_manager_close_subtype_is_cancellable)
{
    /* SCREEN_EVENT_MANAGER with SUBTYPE == SCREEN_EVENT_CLOSE is the stock
     * window-manager close request (Qt QNX plugin handleManagerEvent). Not
     * yet verified on a target. */
    Platform *platform = screen_create_default();

    ASSERT_NOT_NULL(platform);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_MANAGER,
                                           .source = FAKE_SCREEN_SOURCE_OTHER,
                                           .subtype = SCREEN_EVENT_CLOSE});
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_MANAGER,
                                           .subtype = SCREEN_EVENT_POINTER});
    ASSERT_EQ(platform_poll(platform), PLATFORM_EVENT_NONE);
    fake_screen_push((ScriptedScreenEvent){.type = SCREEN_EVENT_MANAGER,
                                           .subtype = SCREEN_EVENT_CLOSE});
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

TEST(screen_monitor_enumerates_native_display_metadata)
{
    Platform *platform = screen_create_default();
    MonitorInfo info;

    ASSERT_NOT_NULL(platform);
    g_displays[0].dpi[0] = 192;
    g_displays[0].dpi[1] = 192;
    g_displays[0].position[0] = 16;
    g_displays[0].position[1] = 32;
    (void)snprintf(g_displays[0].name, sizeof(g_displays[0].name), "virtual-1");

    ASSERT_EQ(platform_get_monitor_count(platform), 1u);
    memset(&info, 0, sizeof(info));
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_STR_EQ(info.name, "virtual-1");
    ASSERT_EQ(info.x, 16);
    ASSERT_EQ(info.y, 32);
    ASSERT_EQ(info.width, 1280u);
    ASSERT_EQ(info.height, 768u);
    ASSERT_EQ(info.refresh_rate, 60u);
    ASSERT_FLOAT_EQ(info.dpi, 192.0f, 0.001f);
    ASSERT_EQ(info.scale, 2);
    ASSERT_TRUE(info.primary);
    ASSERT_FLOAT_EQ(platform_get_dpi(platform), 192.0f, 0.001f);
    ASSERT_FLOAT_EQ(platform_get_dpi(NULL), 96.0f, 0.001f);

    memset(&info, 0xa5, sizeof(info));
    ASSERT_FALSE(platform_get_monitor_info(platform, 1u, &info));
    ASSERT_TRUE(monitor_info_is_zero(&info));
    ASSERT_FALSE(platform_get_monitor_info(platform, 0u, NULL));
    ASSERT_EQ(platform_get_monitor_count(NULL), 0u);
    memset(&info, 0xa5, sizeof(info));
    ASSERT_FALSE(platform_get_monitor_info(NULL, 0u, &info));
    ASSERT_TRUE(monitor_info_is_zero(&info));
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_monitor_dpi_falls_back_to_physical_size_then_96)
{
    Platform *platform = screen_create_default();
    MonitorInfo info;

    ASSERT_NOT_NULL(platform);
    g_displays[0].size[0] = 1920;
    g_displays[0].size[1] = 1080;
    g_displays[0].physical_size[0] = 254;
    g_displays[0].physical_size[1] = 143;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_FLOAT_EQ(info.dpi, 192.0f, 0.01f);
    ASSERT_EQ(info.scale, 2);

    g_displays[0].physical_size[0] = 0;
    g_displays[0].physical_size[1] = 135;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_FLOAT_EQ(info.dpi, 203.2f, 0.01f);
    ASSERT_EQ(info.scale, 2);

    g_displays[0].physical_size[1] = 0;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_FLOAT_EQ(info.dpi, 96.0f, 0.001f);
    ASSERT_EQ(info.scale, 1);

    g_displays[0].physical_size[0] = 254;
    g_displays[0].failure_property = SCREEN_PROPERTY_PHYSICAL_SIZE;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_FLOAT_EQ(info.dpi, 96.0f, 0.001f);
    ASSERT_FLOAT_EQ(platform_get_dpi(platform), 96.0f, 0.001f);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_monitor_extreme_metadata_does_not_overflow)
{
    Platform *platform = screen_create_default();
    MonitorInfo info;

    ASSERT_NOT_NULL(platform);
    g_displays[0].size[0] = INT_MAX;
    g_displays[0].size[1] = INT_MAX;
    g_displays[0].physical_size[0] = 1;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_TRUE(info.dpi > 5.0e10f);
    ASSERT_TRUE(info.scale > 500000000);

    g_displays[0].dpi[0] = 96 * 1000003;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_EQ(info.scale, 1000003);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_monitor_optional_metadata_degrades)
{
    Platform *platform = screen_create_default();
    MonitorInfo info;

    ASSERT_NOT_NULL(platform);
    g_displays[0].failure_property = SCREEN_PROPERTY_MODE;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_EQ(info.refresh_rate, 0u);

    g_displays[0].failure_property = SCREEN_PROPERTY_ID_STRING;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_STR_EQ(info.name, "Screen 1");

    g_displays[0].failure_property = -1;
    g_displays[0].mode.flags = 0u;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_EQ(info.refresh_rate, 0u);

    memset(g_displays[0].name, 'n', sizeof(g_displays[0].name));
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_EQ(strlen(info.name), sizeof(info.name) - 1u);

    g_window_failure_property = SCREEN_PROPERTY_DISPLAY;
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_TRUE(info.primary);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_monitor_primary_is_the_window_display)
{
    Platform *platform = screen_create_default();
    MonitorInfo first;
    MonitorInfo second;
    screen_window_t window;

    ASSERT_NOT_NULL(platform);
    g_native_display_count = 2;
    window = (screen_window_t)platform_window_native(platform);
    g_displays[1].dpi[0] = 288;

    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &first));
    ASSERT_TRUE(platform_get_monitor_info(platform, 1u, &second));
    ASSERT_TRUE(first.primary);
    ASSERT_FALSE(second.primary);
    ASSERT_STR_EQ(second.name, "screen-2");
    ASSERT_EQ(second.x, 1280);
    ASSERT_FLOAT_EQ(platform_get_dpi(platform), 96.0f, 0.001f);

    window->display = &g_displays[1];
    ASSERT_TRUE(platform_get_monitor_info(platform, 0u, &first));
    ASSERT_TRUE(platform_get_monitor_info(platform, 1u, &second));
    ASSERT_FALSE(first.primary);
    ASSERT_TRUE(second.primary);
    ASSERT_FLOAT_EQ(platform_get_dpi(platform), 288.0f, 0.001f);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_monitor_count_is_bounded)
{
    Platform *platform = screen_create_default();
    MonitorInfo info;
    int list_calls;

    ASSERT_NOT_NULL(platform);
    g_native_display_count = PLATFORM_MAX_MONITORS + 1;
    ASSERT_EQ(platform_get_monitor_count(platform), (u32)PLATFORM_MAX_MONITORS);
    ASSERT_TRUE(platform_get_monitor_info(platform, PLATFORM_MAX_MONITORS - 1u, &info));
    memset(&info, 0xa5, sizeof(info));
    ASSERT_FALSE(platform_get_monitor_info(platform, PLATFORM_MAX_MONITORS, &info));
    ASSERT_TRUE(monitor_info_is_zero(&info));

    static const int rejected[] = { FAKE_SCREEN_NATIVE_DISPLAY_LIMIT + 1, INT_MAX, -1 };
    for (size_t i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        g_native_display_count = rejected[i];
        list_calls = g_display_list_calls;
        ASSERT_EQ(platform_get_monitor_count(platform), 0u);
        memset(&info, 0xa5, sizeof(info));
        ASSERT_FALSE(platform_get_monitor_info(platform, 0u, &info));
        ASSERT_TRUE(monitor_info_is_zero(&info));
        ASSERT_EQ(g_display_list_calls, list_calls);
    }

    g_native_display_count = 0;
    ASSERT_EQ(platform_get_monitor_count(platform), 0u);
    ASSERT_FALSE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_FLOAT_EQ(platform_get_dpi(platform), 96.0f, 0.001f);

    g_native_display_count = 1;
    g_display_refs[0] = NULL;
    ASSERT_EQ(platform_get_monitor_count(platform), 0u);
    memset(&info, 0xa5, sizeof(info));
    ASSERT_FALSE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_TRUE(monitor_info_is_zero(&info));
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_monitor_errors_fail_closed)
{
    static const int display_failures[] = { SCREEN_PROPERTY_SIZE, SCREEN_PROPERTY_POSITION };
    Platform *platform = screen_create_default();
    MonitorInfo info;

    ASSERT_NOT_NULL(platform);
    g_context_failure_property = SCREEN_PROPERTY_DISPLAY_COUNT;
    ASSERT_EQ(platform_get_monitor_count(platform), 0u);
    memset(&info, 0xa5, sizeof(info));
    ASSERT_FALSE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_TRUE(monitor_info_is_zero(&info));

    g_context_failure_property = SCREEN_PROPERTY_DISPLAYS;
    ASSERT_EQ(platform_get_monitor_count(platform), 0u);
    memset(&info, 0xa5, sizeof(info));
    ASSERT_FALSE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_TRUE(monitor_info_is_zero(&info));
    g_context_failure_property = -1;

    for (size_t i = 0; i < sizeof(display_failures) / sizeof(display_failures[0]); i++) {
        g_displays[0].failure_property = display_failures[i];
        ASSERT_EQ(platform_get_monitor_count(platform), 1u);
        memset(&info, 0xa5, sizeof(info));
        ASSERT_FALSE(platform_get_monitor_info(platform, 0u, &info));
        ASSERT_TRUE(monitor_info_is_zero(&info));
    }
    g_displays[0].failure_property = -1;
    g_displays[0].size[0] = 0;
    memset(&info, 0xa5, sizeof(info));
    ASSERT_FALSE(platform_get_monitor_info(platform, 0u, &info));
    ASSERT_TRUE(monitor_info_is_zero(&info));
    ASSERT_FLOAT_EQ(platform_get_dpi(platform), 96.0f, 0.001f);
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

TEST(screen_headless_surface_switch_omits_vulkan_usage)
{
    Platform *platform;

    TEST_SETENV("BREAK_VK_HEADLESS_SURFACE", "1");
    platform = screen_create_default();
    TEST_UNSETENV("BREAK_VK_HEADLESS_SURFACE");
    ASSERT_NOT_NULL(platform);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_READ) != 0);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_WRITE) != 0);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_VULKAN) == 0);
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_post_switch_uses_native_usage_with_headless_surface)
{
    Platform *platform;

    TEST_SETENV("BREAK_VK_HEADLESS_SURFACE", "1");
    TEST_SETENV("BREAK_VK_SCREEN_POST", "1");
    platform = screen_create_default();
    TEST_UNSETENV("BREAK_VK_SCREEN_POST");
    TEST_UNSETENV("BREAK_VK_HEADLESS_SURFACE");
    ASSERT_NOT_NULL(platform);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_READ) != 0);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_WRITE) != 0);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_VULKAN) == 0);
#if defined(ENGINE_VULKAN)
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_NATIVE) != 0);
#else
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_NATIVE) == 0);
#endif
    platform_destroy(platform);
    assert_no_live_handles();
}

TEST(screen_post_switch_alone_keeps_vulkan_usage)
{
    Platform *platform;

    TEST_SETENV("BREAK_VK_SCREEN_POST", "1");
    platform = screen_create_default();
    TEST_UNSETENV("BREAK_VK_SCREEN_POST");
    ASSERT_NOT_NULL(platform);
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_NATIVE) == 0);
#if defined(ENGINE_VULKAN)
    ASSERT_TRUE((g_last_usage & SCREEN_USAGE_VULKAN) != 0);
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
    RUN_TEST(screen_standard_manager_close_subtype_is_cancellable);
    RUN_TEST(screen_size_change_resizes_wsi_surface);
    RUN_TEST(screen_monitor_enumerates_native_display_metadata);
    RUN_TEST(screen_monitor_dpi_falls_back_to_physical_size_then_96);
    RUN_TEST(screen_monitor_extreme_metadata_does_not_overflow);
    RUN_TEST(screen_monitor_optional_metadata_degrades);
    RUN_TEST(screen_monitor_primary_is_the_window_display);
    RUN_TEST(screen_monitor_count_is_bounded);
    RUN_TEST(screen_monitor_errors_fail_closed);
    RUN_TEST(screen_property_failure_cleans_up);
    RUN_TEST(screen_window_usage_matches_build);
    RUN_TEST(screen_headless_surface_switch_omits_vulkan_usage);
    RUN_TEST(screen_post_switch_uses_native_usage_with_headless_surface);
    RUN_TEST(screen_post_switch_alone_keeps_vulkan_usage);
TEST_MAIN_END()
