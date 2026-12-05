/*
 * window_screen.c — QNX Screen window layer (ENGINE_QNX_SCREEN).
 *
 * Milestone: COMPILED. The platform creates its own native window through
 * the QNX Screen API (screen_context/screen_window), polls Screen events
 * (cancellable close, pointer, keyboard), and exposes the window/context
 * handles to the Vulkan Screen WSI (vkCreateScreenSurfaceQNX). The default
 * RHI is headless; explicit ENGINE_VULKAN builds add SCREEN_USAGE_VULKAN
 * unless BREAK_VK_HEADLESS_SURFACE=1 selects the offscreen headless surface;
 * adding BREAK_VK_SCREEN_POST=1 switches to SCREEN_USAGE_NATIVE for the
 * CPU readback + screen_post_window path in rhi_vk.c.
 * Runtime receipts require a target running the screen service
 * (docs/qnx_compat.md).
 *
 * Not yet mapped (follow-up with the graphics milestone): text/IME,
 * clipboard, relative mouse mode. Those surface fail-closed
 * exactly like window_mobile.c.
 */

#if defined(ENGINE_PLATFORM_QNX) && defined(ENGINE_QNX_SCREEN)

#include <platform/platform.h>
#include <platform/platform_vk_surface.h>
#include <platform/screen_keymap.h>
#include <screen/screen.h>
#include <sys/keycodes.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <platform/window_mode.h>

/* The keymap mirrors <sys/keycodes.h> as raw integers so it stays
 * host-testable (test_screen_keymap.c); pin the mirror to the real header
 * at compile time on QNX cross builds. */
_Static_assert(KEYCODE_PC_KEYS == SCREEN_KEYMAP_PC_KEYS,
               "screen_keymap PC_KEYS base drifted from sys/keycodes.h");
_Static_assert(KEYCODE_ESCAPE == SCREEN_KEYMAP_PC(0x1B), "ESCAPE drifted");
_Static_assert(KEYCODE_RETURN == SCREEN_KEYMAP_PC(0x0D), "RETURN drifted");
_Static_assert(KEYCODE_LEFT == SCREEN_KEYMAP_PC(0x51), "LEFT drifted");
_Static_assert(KEYCODE_UP == SCREEN_KEYMAP_PC(0x52), "UP drifted");
_Static_assert(KEYCODE_RIGHT == SCREEN_KEYMAP_PC(0x53), "RIGHT drifted");
_Static_assert(KEYCODE_DOWN == SCREEN_KEYMAP_PC(0x54), "DOWN drifted");
_Static_assert(KEYCODE_F1 == SCREEN_KEYMAP_PC(0xBE), "F1 drifted");
_Static_assert(KEYCODE_F12 == SCREEN_KEYMAP_PC(0xC9), "F12 drifted");
_Static_assert(KEYCODE_PG_UP == SCREEN_KEYMAP_PC(0x55), "PG_UP drifted");
_Static_assert(KEYCODE_HOME == SCREEN_KEYMAP_PC(0x50), "HOME drifted");
_Static_assert(KEYCODE_INSERT == SCREEN_KEYMAP_PC(0x63), "INSERT drifted");
_Static_assert(KEYCODE_DELETE == SCREEN_KEYMAP_PC(0xFF), "DELETE drifted");
_Static_assert(KEYCODE_LEFT_SHIFT == SCREEN_KEYMAP_PC(0xE1), "LSHIFT drifted");
_Static_assert(KEYCODE_LEFT_CTRL == SCREEN_KEYMAP_PC(0xE3), "LCTRL drifted");

/* Window-manager close requests arrive as SCREEN_EVENT_MANAGER for
 * SCREEN_PROPERTY_WINDOW with SUBTYPE == SCREEN_EVENT_CLOSE (the stock form,
 * per the Qt QNX plugin's handleManagerEvent; not yet verified on a target)
 * or with the project-private cooperative subtype below ('MYUC', not a QNX
 * Screen constant). Both are handled like SCREEN_EVENT_CLOSE, so they stay
 * cancellable. */
#define PLATFORM_SCREEN_MANAGER_CLOSE_SUBTYPE 0x4d595543
/* Upper bound on SCREEN_PROPERTY_DISPLAY_COUNT before the display list is
 * fetched; larger or negative counts are treated as a failed query. */
#define PLATFORM_SCREEN_MAX_NATIVE_DISPLAYS 64

struct Platform {
    screen_context_t ctx;
    screen_window_t  win;
    screen_event_t   ev;
    InputState       input;
    InputExtended    input_extended;
    u32              width, height;
    bool             close_requested;  /* CLOSE / manager close (cancellable) */
    u64              media_generation;
    PlatformMediaContext media;
    PlatformWsiSurface   wsi;
    PlatformWindowModeState window_mode;
};

static void screen_destroy_handles(Platform *p)
{
    if (p->ev)  (void)screen_destroy_event(p->ev);
    if (p->win) (void)screen_destroy_window(p->win);
    if (p->ctx) (void)screen_destroy_context(p->ctx);
    p->ev = NULL;
    p->win = NULL;
    p->ctx = NULL;
}

Platform *platform_create(const PlatformConfig *cfg)
{
    if (!platform_config_valid(cfg)) return NULL;
    Platform *p = (Platform *)calloc(1, sizeof(*p));
    if (!p) return NULL;
    if (screen_create_context(&p->ctx, SCREEN_APPLICATION_CONTEXT) != 0) {
        free(p);
        return NULL;
    }
    if (screen_create_window(&p->win, p->ctx) != 0 ||
        screen_create_event(&p->ev) != 0) {
        screen_destroy_handles(p);
        free(p);
        return NULL;
    }

    int size[2] = { (int)cfg->width, (int)cfg->height };
    int format = SCREEN_FORMAT_RGBA8888;
    int usage = SCREEN_USAGE_READ | SCREEN_USAGE_WRITE;
#if defined(ENGINE_VULKAN)
    if (platform_vk_screen_post_requested()) usage |= SCREEN_USAGE_NATIVE;
    else if (!platform_vk_headless_surface_requested()) usage |= SCREEN_USAGE_VULKAN;
#endif
    if (screen_set_window_property_iv(p->win, SCREEN_PROPERTY_SIZE, size) != 0 ||
        screen_set_window_property_iv(p->win, SCREEN_PROPERTY_FORMAT, &format) != 0 ||
        screen_set_window_property_iv(p->win, SCREEN_PROPERTY_USAGE, &usage) != 0 ||
        screen_flush_context(p->ctx, 0) != 0) {
        screen_destroy_handles(p);
        free(p);
        return NULL;
    }

    p->width = cfg->width;
    p->height = cfg->height;
    (void)platform_wsi_surface_init(&p->wsi, true, cfg->width, cfg->height,
                                    cfg->width, cfg->height);
    platform_window_mode_init_fixed(&p->window_mode,
                                    PLATFORM_WINDOW_MODE_BORDERLESS_FULLSCREEN);
    p->media_generation = 1u;
    p->media.screen = true;
    p->media.capabilities = PLATFORM_MEDIA_CAP_POINTER_FINE |
                            PLATFORM_MEDIA_CAP_COLOR_SRGB;
    p->media.known = PLATFORM_MEDIA_KNOWN_POINTER |
                     PLATFORM_MEDIA_KNOWN_COLOR_GAMUT;
    input_init(&p->input);
    input_extended_init(&p->input_extended);
    return p;
}

void platform_destroy(Platform *p)
{
    if (!p) return;
    (void)platform_wsi_surface_destroy(&p->wsi);
    screen_destroy_handles(p);
    free(p);
}

bool platform_wsi_surface_query(Platform *p, PlatformWsiSurface *out)
{
    if (p == NULL || out == NULL) return false;
    *out = p->wsi;
    return true;
}

PlatformWsiSurface *platform_wsi_surface(Platform *p)
{
    return p != NULL ? &p->wsi : NULL;
}

bool platform_mobile_resize(Platform *p, u32 logical_width, u32 logical_height,
                            u32 drawable_width, u32 drawable_height, f32 scale) {
    (void)p; (void)logical_width; (void)logical_height;
    (void)drawable_width; (void)drawable_height; (void)scale;
    return false;
}
void platform_mobile_notify_suspend(Platform *p)   { (void)p; }
void platform_mobile_notify_resume(Platform *p)    { (void)p; }
void platform_mobile_notify_surface_lost(Platform *p) { (void)p; }
void platform_mobile_notify_surface_recreated(Platform *p, void *w,
                                              u32 width, u32 height)
{
    (void)p; (void)w; (void)width; (void)height;
}

static void screen_apply_pointer(Platform *p)
{
    int pos[2] = { 0, 0 };
    int buttons[1] = { 0 };
    if (screen_get_event_property_iv(p->ev, SCREEN_PROPERTY_POSITION, pos) == 0) {
        input_set_mouse(&p->input, (f32)pos[0], (f32)pos[1]);
    }
    if (screen_get_event_property_iv(p->ev, SCREEN_PROPERTY_BUTTONS,
                                     buttons) == 0) {
        input_set_key(&p->input, INPUT_MOUSE_LEFT,
                      (buttons[0] & SCREEN_LEFT_MOUSE_BUTTON) != 0);
        input_set_key(&p->input, INPUT_MOUSE_MIDDLE,
                      (buttons[0] & SCREEN_MIDDLE_MOUSE_BUTTON) != 0);
        input_set_key(&p->input, INPUT_MOUSE_RIGHT,
                      (buttons[0] & SCREEN_RIGHT_MOUSE_BUTTON) != 0);
    }
    /* Raw MOUSE_WHEEL is positive for wheel-down (the Qt QNX plugin negates
     * it; not yet verified on a target); engine dy is positive for wheel-up
     * like the Win32 backend, so negate. */
    int wheel[1] = { 0 };
    if (screen_get_event_property_iv(p->ev, SCREEN_PROPERTY_MOUSE_WHEEL,
                                     wheel) == 0 && wheel[0] != 0) {
        input_set_scroll(&p->input, 0.0f, -(f32)wheel[0]);
    }
}

static void screen_apply_keyboard(Platform *p)
{
    int sym[1] = { 0 };
    int flags[1] = { 0 };
    if (screen_get_event_property_iv(p->ev, SCREEN_PROPERTY_SYM, sym) != 0)
        return;
    if (screen_get_event_property_iv(p->ev, SCREEN_PROPERTY_FLAGS, flags) != 0)
        return;
    if ((flags[0] & KEY_SYM_VALID) == 0) return;
    i32 engine_key = screen_keymap_sym_to_engine((u32)sym[0]);
    if (engine_key < 0) return;
    /* KEY_REPEAT keeps the key held; KEY_DOWN alone decides press/release. */
    input_set_key(&p->input, engine_key, (flags[0] & KEY_DOWN) != 0);
}

/* The context also receives events for windows it merely references;
 * only events whose source is this platform's window are translated.
 * Querying SCREEN_PROPERTY_WINDOW allocates a local handle for any other
 * window, which must be released with screen_destroy_window(). */
static bool screen_event_from_window(Platform *p)
{
    screen_window_t source = NULL;
    if (screen_get_event_property_pv(p->ev, SCREEN_PROPERTY_WINDOW,
                                     (void **)&source) != 0) return false;
    if (source == p->win) return true;
    if (source != NULL) (void)screen_destroy_window(source);
    return false;
}

PlatformEventResult platform_poll(Platform *p)
{
    if (!p) return PLATFORM_EVENT_QUIT;
    input_new_frame(&p->input);
    input_extended_new_frame(&p->input_extended);
    for (;;) {
        if (screen_get_event(p->ctx, p->ev, 0ULL) != 0) break;
        int type = SCREEN_EVENT_NONE;
        if (screen_get_event_property_iv(p->ev, SCREEN_PROPERTY_TYPE, &type) != 0)
            break;
        if (type == SCREEN_EVENT_NONE) break;
        switch (type) {
        case SCREEN_EVENT_CLOSE:
            if (screen_event_from_window(p)) p->close_requested = true;
            break;
        case SCREEN_EVENT_MANAGER: {
            int subtype = 0;
            if (screen_event_from_window(p) &&
                screen_get_event_property_iv(p->ev, SCREEN_PROPERTY_SUBTYPE,
                                             &subtype) == 0 &&
                (subtype == SCREEN_EVENT_CLOSE ||
                 subtype == PLATFORM_SCREEN_MANAGER_CLOSE_SUBTYPE))
                p->close_requested = true;
            break;
        }
        case SCREEN_EVENT_POINTER:
            if (screen_event_from_window(p)) screen_apply_pointer(p);
            break;
        case SCREEN_EVENT_KEYBOARD:
            if (screen_event_from_window(p)) screen_apply_keyboard(p);
            break;
        default:
            /* Remaining metadata events are drained but not translated;
             * see the file header. */
            break;
        }
    }
    return p->close_requested ? PLATFORM_EVENT_QUIT : PLATFORM_EVENT_NONE;
}

void platform_cancel_close(Platform *p)
{
    if (p != NULL) p->close_requested = false;
}
bool platform_set_window_title(Platform *p, const char *utf8)
{
    (void)p; (void)utf8; return false; /* QNX screen: no title bar */
}
u32 platform_poll_text(Platform *p, PlatformTextEvent *out, u32 max_events)
{
    (void)p; (void)out; (void)max_events;
    return 0u;
}
void platform_ime_set_enabled(Platform *p, bool enabled) { (void)p; (void)enabled; }
bool platform_ime_is_enabled(Platform *p) { (void)p; return false; }
void platform_ime_set_surrounding(Platform *p, const char *s, i32 c, i32 a)
{
    (void)p; (void)s; (void)c; (void)a;
}
void platform_ime_set_spot(Platform *p, i32 x, i32 y) { (void)p; (void)x; (void)y; }
InputState *platform_input(Platform *p) { return p ? &p->input : NULL; }
InputExtended *platform_input_extended(Platform *p) { return p ? &p->input_extended : NULL; }

/* WSI consumers pair the window with the Screen context: Vulkan's
 * vkCreateScreenSurfaceQNX takes (screen_context, screen_window). */
void *platform_window_native(Platform *p)   { return p ? (void *)p->win  : NULL; }
void *platform_display_native(Platform *p)  { return p ? (void *)p->ctx  : NULL; }
void *platform_surface_native(Platform *p)  { return p ? (void *)p->win  : NULL; }

void platform_window_show(Platform *p)
{
    if (!p) return;
    int visible = 1;
    (void)screen_set_window_property_iv(p->win, SCREEN_PROPERTY_VISIBLE, &visible);
    (void)screen_flush_context(p->ctx, 0);
}
void platform_window_hide(Platform *p)
{
    if (!p) return;
    int visible = 0;
    (void)screen_set_window_property_iv(p->win, SCREEN_PROPERTY_VISIBLE, &visible);
}

static void screen_size(Platform *p, u32 *w, u32 *h)
{
    u32 cw = p ? p->width : 0u;
    u32 ch = p ? p->height : 0u;
    if (p && p->win) {
        int size[2] = { 0, 0 };
        if (screen_get_window_property_iv(p->win, SCREEN_PROPERTY_SIZE, size) == 0 &&
            size[0] > 0 && size[1] > 0) {
            cw = (u32)size[0];
            ch = (u32)size[1];
            p->width = cw;
            p->height = ch;
            if (p->wsi.logical_width != cw || p->wsi.logical_height != ch ||
                p->wsi.drawable_width != cw || p->wsi.drawable_height != ch)
                (void)platform_wsi_surface_resize(&p->wsi, cw, ch, cw, ch);
        }
    }
    if (w) *w = cw;
    if (h) *h = ch;
}
void platform_get_size(Platform *p, u32 *w, u32 *h)         { screen_size(p, w, h); }
void platform_get_logical_size(Platform *p, u32 *w, u32 *h) { screen_size(p, w, h); }
void platform_get_drawable_size(Platform *p, u32 *w, u32 *h){ screen_size(p, w, h); }

/* A Screen application window always covers the display. */
bool platform_set_window_mode(Platform *p, PlatformWindowMode mode)
{
    if (!p || !platform_window_mode_valid(mode)) return false;
    return platform_window_mode_request(&p->window_mode, mode) ==
           PLATFORM_WINDOW_MODE_ACTION_NONE;
}
PlatformWindowMode platform_get_window_mode(Platform *p)
{
    return p ? p->window_mode.current : PLATFORM_WINDOW_MODE_WINDOWED;
}
void platform_toggle_fullscreen(Platform *p)
{
    if (p) (void)platform_set_window_mode(p, platform_window_mode_toggle_target(&p->window_mode));
}
/* No window frame exists: only "undecorated" is accepted. */
bool platform_set_window_decorated(Platform *p, bool decorated)
{
    return p && platform_window_mode_set_decorated(&p->window_mode, decorated) ==
                    PLATFORM_DECORATION_ACTION_NONE;
}
bool platform_get_window_decorated(Platform *p) { return p && p->window_mode.decorated; }
bool platform_window_title_bar_visible(Platform *p)
{
    return p && platform_window_mode_title_bar_visible(&p->window_mode);
}
void platform_mouse_capture(Platform *p, bool v) { (void)p; (void)v; }
void platform_mouse_set_visible(Platform *p, bool v) { (void)p; (void)v; }
void platform_mouse_set_relative(Platform *p, bool v) { (void)p; (void)v; }
bool platform_cursor_set(Platform *p, PlatformCursor c) { (void)p; (void)c; return false; }
bool platform_window_begin_move(Platform *p) { (void)p; return false; }
bool platform_needs_client_decoration(Platform *p) { (void)p; return false; }
bool platform_clipboard_set_text(Platform *p, const char *s) { (void)p; (void)s; return false; }
bool platform_clipboard_get_text(Platform *p, char *s, usize n) { (void)p; (void)s; (void)n; return false; }
PlatformClipboardResult platform_clipboard_get_text_alloc(Platform *p, char **out)
{
    (void)p;
    if (out) *out = NULL;
    return PLATFORM_CLIPBOARD_EMPTY;
}
f32 platform_get_content_scale(Platform *p){ (void)p; return 1.0f; }
f32 platform_get_input_scale(Platform *p)  { (void)p; return 1.0f; }
i32 platform_get_scale_factor(Platform *p) { (void)p; return 1; }
bool platform_get_media_context(Platform *p, PlatformMediaContext *out)
{
    if (!p || !out) { if (out) memset(out, 0, sizeof(*out)); return false; }
    *out = p->media;
    return true;
}
u64 platform_get_media_generation(Platform *p) { return p ? p->media_generation : 0u; }

/* Fills displays with the context's display list; *count is the native count
 * clamped to PLATFORM_MAX_MONITORS. */
static bool screen_monitor_displays(
    Platform *p, screen_display_t displays[PLATFORM_SCREEN_MAX_NATIVE_DISPLAYS],
    u32 *count)
{
    int native_count = 0;
    *count = 0u;
    if (p == NULL ||
        screen_get_context_property_iv(p->ctx, SCREEN_PROPERTY_DISPLAY_COUNT,
                                       &native_count) != 0 ||
        native_count < 0 || native_count > PLATFORM_SCREEN_MAX_NATIVE_DISPLAYS)
        return false;
    if (native_count == 0) return true;
    memset(displays, 0, sizeof(displays[0]) * PLATFORM_SCREEN_MAX_NATIVE_DISPLAYS);
    if (screen_get_context_property_pv(p->ctx, SCREEN_PROPERTY_DISPLAYS,
                                       (void **)displays) != 0)
        return false;
    for (int i = 0; i < native_count; i++) {
        if (displays[i] == NULL) return false;
    }
    *count = native_count > PLATFORM_MAX_MONITORS ? PLATFORM_MAX_MONITORS
                                                  : (u32)native_count;
    return true;
}

/* DPI from SCREEN_PROPERTY_DPI, else pixel size over SCREEN_PROPERTY_PHYSICAL_SIZE
 * (millimetres), else 96. */
static f32 screen_display_dpi(screen_display_t display, const int size[2])
{
    int dpi[2] = { 0, 0 };
    int physical[2] = { 0, 0 };
    if (screen_get_display_property_iv(display, SCREEN_PROPERTY_DPI, dpi) == 0 &&
        dpi[0] > 0)
        return (f32)dpi[0];
    if (screen_get_display_property_iv(display, SCREEN_PROPERTY_PHYSICAL_SIZE,
                                       physical) == 0) {
        if (physical[0] > 0) return (f32)size[0] * 25.4f / (f32)physical[0];
        if (physical[1] > 0) return (f32)size[1] * 25.4f / (f32)physical[1];
    }
    return 96.0f;
}

static i32 screen_dpi_scale(f32 dpi)
{
    if (dpi >= (f32)INT32_MAX * 96.0f) return INT32_MAX;
    i32 scale = (i32)((dpi + 48.0f) / 96.0f);
    return scale < 1 ? 1 : scale;
}

static bool screen_monitor_fill(Platform *p, screen_display_t display, u32 index,
                                MonitorInfo *out)
{
    int size[2] = { 0, 0 };
    int position[2] = { 0, 0 };
    screen_display_mode_t mode;
    screen_display_t current = NULL;
    if (screen_get_display_property_iv(display, SCREEN_PROPERTY_SIZE, size) != 0 ||
        size[0] <= 0 || size[1] <= 0 ||
        screen_get_display_property_iv(display, SCREEN_PROPERTY_POSITION,
                                       position) != 0)
        return false;
    out->x = position[0];
    out->y = position[1];
    out->width = (u32)size[0];
    out->height = (u32)size[1];
    if (screen_get_display_property_cv(display, SCREEN_PROPERTY_ID_STRING,
                                       (int)sizeof(out->name), out->name) != 0)
        out->name[0] = '\0';
    out->name[sizeof(out->name) - 1u] = '\0';
    if (out->name[0] == '\0') {
        memcpy(out->name, "Screen ", 7u);
        out->name[7] = (char)('1' + index);
        out->name[8] = '\0';
    }
    memset(&mode, 0, sizeof(mode));
    if (screen_get_display_property_pv(display, SCREEN_PROPERTY_MODE,
                                       (void **)&mode) == 0 &&
        (mode.flags & SCREEN_DISPLAY_MODE_REFRESH_VALID) != 0u)
        out->refresh_rate = mode.refresh;
    out->dpi = screen_display_dpi(display, size);
    out->scale = screen_dpi_scale(out->dpi);
    /* Primary = the display this window is on; the first display when the
     * window has not been placed yet. */
    if (screen_get_window_property_pv(p->win, SCREEN_PROPERTY_DISPLAY,
                                      (void **)&current) == 0 && current != NULL)
        out->primary = current == display;
    else
        out->primary = index == 0u;
    return true;
}

u32 platform_get_monitor_count(Platform *p)
{
    screen_display_t displays[PLATFORM_SCREEN_MAX_NATIVE_DISPLAYS];
    u32 count;
    return screen_monitor_displays(p, displays, &count) ? count : 0u;
}

bool platform_get_monitor_info(Platform *p, u32 i, MonitorInfo *out)
{
    screen_display_t displays[PLATFORM_SCREEN_MAX_NATIVE_DISPLAYS];
    u32 count;
    if (out == NULL) return false;
    memset(out, 0, sizeof(*out));
    if (!screen_monitor_displays(p, displays, &count) || i >= count ||
        !screen_monitor_fill(p, displays[i], i, out)) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    return true;
}

/* DPI of the monitor holding the window; 96 when no display answers. */
f32 platform_get_dpi(Platform *p)
{
    u32 count = platform_get_monitor_count(p);
    MonitorInfo info;
    for (u32 i = 0; i < count; i++) {
        if (platform_get_monitor_info(p, i, &info) && info.primary) return info.dpi;
    }
    return 96.0f;
}

#endif /* ENGINE_PLATFORM_QNX && ENGINE_QNX_SCREEN */
