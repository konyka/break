#pragma once

/* Control surface of the host fake Screen service used by the myui Screen
 * PAL host simulation. Models contexts, windows, double render buffers with
 * dequeue/post/enqueue states, a displayed image that is only updated inside
 * posted dirty rects, and a per-context event queue whose screen_get_event
 * blocks until an event arrives or the timeout (nanoseconds) expires.
 * Buffer bytes are packed native-endian 32-bit words (see screen/screen.h). */

#include <screen/screen.h>

#include <stdbool.h>
#include <stdint.h>

typedef enum fake_screen_op_t {
    FAKE_SCREEN_OP_CREATE_CONTEXT = 0,
    FAKE_SCREEN_OP_DESTROY_CONTEXT,
    FAKE_SCREEN_OP_FLUSH_CONTEXT,
    FAKE_SCREEN_OP_CREATE_WINDOW,
    FAKE_SCREEN_OP_DESTROY_WINDOW,
    FAKE_SCREEN_OP_SET_WINDOW_IV,
    FAKE_SCREEN_OP_SET_WINDOW_CV,
    FAKE_SCREEN_OP_GET_WINDOW_IV,
    FAKE_SCREEN_OP_GET_WINDOW_PV,
    FAKE_SCREEN_OP_CREATE_BUFFERS,
    FAKE_SCREEN_OP_DESTROY_BUFFERS,
    FAKE_SCREEN_OP_DEQUEUE,
    FAKE_SCREEN_OP_ENQUEUE,
    FAKE_SCREEN_OP_POST,
    FAKE_SCREEN_OP_GET_BUFFER_IV,
    FAKE_SCREEN_OP_GET_BUFFER_PV,
    FAKE_SCREEN_OP_CREATE_EVENT,
    FAKE_SCREEN_OP_DESTROY_EVENT,
    FAKE_SCREEN_OP_SET_EVENT_IV,
    FAKE_SCREEN_OP_SEND_EVENT,
    FAKE_SCREEN_OP_GET_EVENT,
    FAKE_SCREEN_OP_COUNT
} fake_screen_op_t;

typedef struct fake_screen_call_t {
    fake_screen_op_t op;
    int property;
    int flags;
    int count;
    const int *rects;
    const void *handle;
} fake_screen_call_t;

/* Called before every fake Screen operation, outside the fake's lock and
 * possibly from several threads. Return 0 to run the operation or an errno
 * value to make it fail with -1 and that errno. */
typedef int (*fake_screen_hook_fn)(void *context, const fake_screen_call_t *call);

void fake_screen_set_hook(fake_screen_hook_fn hook, void *context);
void fake_screen_reset_counters(void);
uint64_t fake_screen_calls(fake_screen_op_t op);
uint64_t fake_screen_successes(fake_screen_op_t op);
int fake_screen_live_contexts(void);
int fake_screen_live_windows(void);
int fake_screen_live_events(void);
int fake_screen_live_buffer_sets(void);
int fake_screen_pending_events(screen_context_t ctx);
/* Queue a copy of ev on ctx regardless of its window's owning context, as
 * libscreen does for events about windows ctx merely references. */
int fake_screen_inject_event(screen_context_t ctx, screen_event_t ev);

/* Copy the four raw memory bytes of one displayed pixel; false outside the
 * displayed image. */
bool fake_screen_displayed_pixel(screen_window_t win, int x, int y, uint8_t out[4]);
/* Decode one displayed pixel as the packed native-endian 0xAARRGGBB /
 * 0xXXRRGGBB word the window format describes; alpha is 0xFF for RGBX8888. */
bool fake_screen_displayed_rgba(screen_window_t win, int x, int y, uint8_t *r,
                                uint8_t *g, uint8_t *b, uint8_t *a);
