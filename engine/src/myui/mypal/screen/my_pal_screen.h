/**
 * @file my_pal_screen.h
 * @brief QNX Screen PAL port: software RGBX8888 windows and a Screen loop.
 *
 * Minimal port (P7): two Screen render buffers per window behind a CPU
 * shadow, non-blocking dequeue/post with damage rects, run/quit/post_event/
 * timers/commands, keyboard (with KEY_CAP Unicode commits), pointer, wheel
 * and close, plus an opt-in software cursor (P9a). GLES, Vulkan surfaces, a
 * native Screen cursor and system clipboard/IME are not provided. The PAL
 * registers a Vulkan provider with zero instance extensions, so
 * my_window_enable_gpu(MY_GPU_VULKAN) renders with the offscreen Vulkan
 * canvas and presents its readback through this lcd (P9c); the software
 * canvas stays the default.
 *
 * Each acquired buffer is refreshed from the shadow only inside the damage
 * posted from the other buffer since it last matched (plus any software
 * cursor it presented itself), so the dirty rect
 * passed to begin_frame must bound every pixel the frame modifies (NULL
 * means the whole window); my_window_paint passes the union of its dirty
 * rects and clips drawing to them.
 */
#ifndef MY_PAL_SCREEN_H
#define MY_PAL_SCREEN_H

#include "mypal/my_pal.h"

/** Project-private SCREEN_EVENT_MANAGER close subtype ('MYUC'). The PAL also
 * accepts the stock subtype SCREEN_EVENT_CLOSE (Qt QNX plugin). */
#define MY_PAL_SCREEN_MANAGER_CLOSE 0x4d595543u

typedef struct my_pal_screen_ime_state_t {
  bool enabled;
  const char* surrounding;
  int32_t cursor;
  int32_t anchor;
  int32_t spot_x;
  int32_t spot_y;
} my_pal_screen_ime_state_t;

/* Threading: only my_pal_main_loop_post_event / my_ui_command_submit and
 * my_pal_main_loop_quit may be called from other threads. Every other call,
 * including my_pal_window_destroy, my_pal_main_loop_destroy and
 * my_pal_destroy, must run on the thread that runs the loop (or, before or
 * after run, the thread that owns the PAL). */
my_pal_t* my_pal_screen_create(const my_allocator_t* allocator);
void* my_pal_screen_native_context(my_pal_t* pal);
void* my_pal_screen_native_window(my_pal_window_t* win);

typedef struct my_pal_screen_cursor_state_t {
  bool enabled;
  bool has_position;
  my_cursor_t shape;
  int32_t x;
  int32_t y;
  my_rect_t posted; /* cursor pixels the last accepted post displayed */
  bool pending;     /* a cursor change no post has shown yet */
} my_pal_screen_cursor_state_t;

/* Opt in (default off) to a 16x16 cursor composited into each posted
 * buffer at the last pointer position; the CPU shadow never contains it.
 * Pointer motion, shape and enable changes only mark the cursor pending;
 * the run loop posts it once per native event batch, at most every 16 ms,
 * and any application frame shows it too. While disabled,
 * my_pal_window_set_cursor only records the shape and returns
 * MY_RET_NOT_SUPPORTED. */
my_ret_t my_pal_screen_software_cursor_set_enabled(my_pal_window_t* win,
                                                   bool enabled);

/* Clipboard text is stored per PAL instance in this process, never by Screen. */
bool my_pal_screen_clipboard_is_process_local(void);
/* Screen has no native preedit/surrounding/spot protocol in this port; the
 * IME setters only record state. Text arrives as KEY_CAP commits. */
bool my_pal_screen_has_native_ime(void);

/* surrounding is borrowed until the next IME setter or window destruction. */
my_ret_t my_pal_screen_test_ime_state(my_pal_window_t* win,
                                      my_pal_screen_ime_state_t* out);
my_ret_t my_pal_screen_test_cursor_state(my_pal_window_t* win,
                                         my_pal_screen_cursor_state_t* out);
uint32_t my_pal_screen_test_post_count(my_pal_window_t* win);
/* Bytes copied from the CPU shadow into acquired Screen buffers so far. */
uint64_t my_pal_screen_test_restored_bytes(my_pal_window_t* win);

#endif /* MY_PAL_SCREEN_H */
