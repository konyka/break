#pragma once

/* Host stand-in for the QNX Screen SDK header: just the declarations
 * window_screen.c uses, so test_platform_screen_simulated can compile the
 * real backend on every host. Implemented in test_platform_screen_simulated.c.
 * Values are arbitrary; real cross builds use the SDK's <screen/screen.h>. */

typedef struct _screen_context *screen_context_t;
typedef struct _screen_window *screen_window_t;
typedef struct _screen_event *screen_event_t;

enum {
    SCREEN_APPLICATION_CONTEXT = 0
};

enum {
    SCREEN_EVENT_NONE = 0,
    SCREEN_EVENT_CLOSE = 1,
    SCREEN_EVENT_POINTER = 2,
    SCREEN_EVENT_KEYBOARD = 3
};

enum {
    SCREEN_PROPERTY_TYPE = 1,
    SCREEN_PROPERTY_SIZE,
    SCREEN_PROPERTY_FORMAT,
    SCREEN_PROPERTY_USAGE,
    SCREEN_PROPERTY_VISIBLE,
    SCREEN_PROPERTY_POSITION,
    SCREEN_PROPERTY_BUTTONS,
    SCREEN_PROPERTY_MOUSE_WHEEL,
    SCREEN_PROPERTY_SYM,
    SCREEN_PROPERTY_FLAGS
};

enum {
    SCREEN_FORMAT_RGBA8888 = 8
};

enum {
    SCREEN_USAGE_READ = 1 << 1,
    SCREEN_USAGE_WRITE = 1 << 2,
    SCREEN_USAGE_NATIVE = 1 << 3,
    SCREEN_USAGE_VULKAN = 1 << 12
};

enum {
    SCREEN_LEFT_MOUSE_BUTTON = 1 << 0,
    SCREEN_MIDDLE_MOUSE_BUTTON = 1 << 1,
    SCREEN_RIGHT_MOUSE_BUTTON = 1 << 2
};

int screen_create_context(screen_context_t *pctx, int flags);
int screen_destroy_context(screen_context_t ctx);
int screen_flush_context(screen_context_t ctx, int flags);
int screen_create_window(screen_window_t *pwin, screen_context_t ctx);
int screen_destroy_window(screen_window_t win);
int screen_set_window_property_iv(screen_window_t win, int pname, const int *param);
int screen_get_window_property_iv(screen_window_t win, int pname, int *param);
int screen_create_event(screen_event_t *pev);
int screen_destroy_event(screen_event_t ev);
int screen_get_event(screen_context_t ctx, screen_event_t ev, unsigned long long timeout);
int screen_get_event_property_iv(screen_event_t ev, int pname, int *param);

/* Event source, window-manager events and display enumeration. */
enum {
    SCREEN_EVENT_MANAGER = 4
};

enum {
    SCREEN_PROPERTY_WINDOW = 11,
    SCREEN_PROPERTY_SUBTYPE
};

int screen_get_event_property_pv(screen_event_t ev, int pname, void **param);

typedef struct _screen_display *screen_display_t;

typedef struct _screen_mode {
    unsigned int width;
    unsigned int height;
    unsigned int refresh;
    unsigned int interlaced;
    unsigned int aspect_ratio[2];
    unsigned int flags;
    unsigned int index;
    int format;
    unsigned int reserved[5];
} screen_display_mode_t;

enum {
    SCREEN_PROPERTY_DISPLAY_COUNT = 13,
    SCREEN_PROPERTY_DISPLAYS,
    SCREEN_PROPERTY_DISPLAY,
    SCREEN_PROPERTY_PHYSICAL_SIZE,
    SCREEN_PROPERTY_DPI,
    SCREEN_PROPERTY_MODE,
    SCREEN_PROPERTY_ID_STRING
};

enum {
    SCREEN_DISPLAY_MODE_REFRESH_VALID = 0x4
};

int screen_get_context_property_iv(screen_context_t ctx, int pname, int *param);
int screen_get_context_property_pv(screen_context_t ctx, int pname, void **param);
int screen_get_window_property_pv(screen_window_t win, int pname, void **param);
int screen_get_display_property_iv(screen_display_t disp, int pname, int *param);
int screen_get_display_property_pv(screen_display_t disp, int pname, void **param);
int screen_get_display_property_cv(screen_display_t disp, int pname, int len, char *param);

/* Render buffers, posting and pixmap capture (rhi_vk_screen_post.c,
 * implemented in test_rhi_vk_screen_post.c). */
typedef struct _screen_buffer *screen_buffer_t;
typedef struct _screen_pixmap *screen_pixmap_t;

enum {
    SCREEN_PROPERTY_BUFFER_SIZE = 20,
    SCREEN_PROPERTY_POINTER,
    SCREEN_PROPERTY_STRIDE,
    SCREEN_PROPERTY_RENDER_BUFFERS
};

enum {
    SCREEN_DONT_BLOCK = 1 << 0,
    SCREEN_EXPLICIT_ENQUEUE = 1 << 3
};

int screen_create_window_buffers(screen_window_t win, int count);
int screen_destroy_window_buffers(screen_window_t win);
int screen_dequeue_window_render_buffer(screen_buffer_t *pbuf, screen_window_t win, int flags);
int screen_enqueue_render_buffer(screen_buffer_t buf);
int screen_post_window(screen_window_t win, screen_buffer_t buf, int count,
                       const int *dirty_rects, int flags);
int screen_get_buffer_property_pv(screen_buffer_t buf, int pname, void **param);
int screen_get_buffer_property_iv(screen_buffer_t buf, int pname, int *param);
int screen_create_pixmap(screen_pixmap_t *ppix, screen_context_t ctx);
int screen_destroy_pixmap(screen_pixmap_t pix);
int screen_set_pixmap_property_iv(screen_pixmap_t pix, int pname, const int *param);
int screen_create_pixmap_buffer(screen_pixmap_t pix);
int screen_get_pixmap_property_pv(screen_pixmap_t pix, int pname, void **param);
int screen_read_window(screen_window_t win, screen_buffer_t buf, int count,
                       const int *read_rects, int flags);
