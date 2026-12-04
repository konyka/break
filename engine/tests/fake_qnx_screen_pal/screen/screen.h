#pragma once

/* Host stand-in for the QNX Screen SDK header used by the myui Screen PAL
 * host simulation (mypal/screen/my_pal_screen.c). Implemented in
 * tests/fake_qnx_screen_pal/fake_screen_pal.c. Numeric values are arbitrary;
 * real cross builds use the SDP's <screen/screen.h>. */

#include <stdint.h>
#include <sys/types.h>

typedef struct _screen_context *screen_context_t;
typedef struct _screen_window *screen_window_t;
typedef struct _screen_event *screen_event_t;
typedef struct _screen_buffer *screen_buffer_t;

enum {
    SCREEN_APPLICATION_CONTEXT = 0,
    SCREEN_WINDOW_MANAGER_CONTEXT = 1 << 0
};

enum {
    SCREEN_EVENT_NONE = 0,
    SCREEN_EVENT_CLOSE = 1,
    SCREEN_EVENT_POINTER = 2,
    SCREEN_EVENT_KEYBOARD = 3,
    SCREEN_EVENT_PROPERTY = 4,
    SCREEN_EVENT_USER = 5,
    SCREEN_EVENT_MANAGER = 6
};

enum {
    SCREEN_PROPERTY_TYPE = 1,
    SCREEN_PROPERTY_SIZE,
    SCREEN_PROPERTY_BUFFER_SIZE,
    SCREEN_PROPERTY_FORMAT,
    SCREEN_PROPERTY_USAGE,
    SCREEN_PROPERTY_VISIBLE,
    SCREEN_PROPERTY_POSITION,
    SCREEN_PROPERTY_SOURCE_POSITION,
    SCREEN_PROPERTY_BUTTONS,
    SCREEN_PROPERTY_MOUSE_WHEEL,
    SCREEN_PROPERTY_SYM,
    SCREEN_PROPERTY_KEY_CAP,
    SCREEN_PROPERTY_FLAGS,
    SCREEN_PROPERTY_MODIFIERS,
    SCREEN_PROPERTY_WINDOW,
    SCREEN_PROPERTY_USER_DATA,
    SCREEN_PROPERTY_SUBTYPE,
    SCREEN_PROPERTY_NAME,
    SCREEN_PROPERTY_ID_STRING,
    SCREEN_PROPERTY_RENDER_BUFFERS,
    SCREEN_PROPERTY_RENDER_BUFFER_COUNT,
    SCREEN_PROPERTY_POINTER,
    SCREEN_PROPERTY_STRIDE,
    SCREEN_PROPERTY_SWAP_INTERVAL,
    SCREEN_PROPERTY_DISPLACEMENT
};

enum {
    SCREEN_FLAG_POSITION_VALID = 1 << 0,
    SCREEN_FLAG_SOURCE_POSITION_VALID = 1 << 1,
    SCREEN_FLAG_DISPLACEMENT_VALID = 1 << 2
};

/* Packed native-endian 32-bit words: RGBA8888 = 0xAARRGGBB, RGBX8888 =
 * 0xXXRRGGBB (Qt QNX plugin qqnxbuffer.cpp maps them to
 * QImage::Format_ARGB32_Premultiplied / Format_RGB32). */
enum {
    SCREEN_FORMAT_RGBA8888 = 8,
    SCREEN_FORMAT_RGBX8888 = 9
};

enum {
    SCREEN_USAGE_READ = 1 << 1,
    SCREEN_USAGE_WRITE = 1 << 2,
    SCREEN_USAGE_VULKAN = 1 << 12
};

enum {
    SCREEN_LEFT_MOUSE_BUTTON = 1 << 0,
    SCREEN_MIDDLE_MOUSE_BUTTON = 1 << 1,
    SCREEN_RIGHT_MOUSE_BUTTON = 1 << 2
};

enum {
    SCREEN_DONT_BLOCK = 1 << 0
};

int screen_create_context(screen_context_t *pctx, int flags);
int screen_destroy_context(screen_context_t ctx);
int screen_flush_context(screen_context_t ctx, int flags);

int screen_create_window(screen_window_t *pwin, screen_context_t ctx);
int screen_destroy_window(screen_window_t win);
int screen_set_window_property_iv(screen_window_t win, int pname, const int *param);
int screen_get_window_property_iv(screen_window_t win, int pname, int *param);
int screen_set_window_property_cv(screen_window_t win, int pname, int len, const char *param);
int screen_get_window_property_cv(screen_window_t win, int pname, int len, char *param);
int screen_get_window_property_pv(screen_window_t win, int pname, void **param);
int screen_create_window_buffers(screen_window_t win, int count);
int screen_destroy_window_buffers(screen_window_t win);
int screen_dequeue_window_render_buffer(screen_buffer_t *pbuf, screen_window_t win, int flags);
int screen_enqueue_render_buffer(screen_buffer_t buf);
int screen_post_window(screen_window_t win, screen_buffer_t buf, int count,
                       const int *dirty_rects, int flags);

int screen_get_buffer_property_iv(screen_buffer_t buf, int pname, int *param);
int screen_get_buffer_property_pv(screen_buffer_t buf, int pname, void **param);

int screen_create_event(screen_event_t *pev);
int screen_destroy_event(screen_event_t ev);
int screen_set_event_property_iv(screen_event_t ev, int pname, const int *param);
int screen_get_event_property_iv(screen_event_t ev, int pname, int *param);
int screen_set_event_property_pv(screen_event_t ev, int pname, void **param);
int screen_get_event_property_pv(screen_event_t ev, int pname, void **param);
int screen_send_event(screen_context_t ctx, screen_event_t ev, pid_t pid);
int screen_get_event(screen_context_t ctx, screen_event_t ev, uint64_t timeout);
