/**
 * @file my_pal_screen_cursor.h
 * @brief Software cursor for the QNX Screen PAL: 16x16 arrow/text/hand
 * glyphs, window clipping and composition into 32-bit BGRA pixels.
 */
#ifndef MY_PAL_SCREEN_CURSOR_H
#define MY_PAL_SCREEN_CURSOR_H

#include "mypal/my_pal.h"

#define MY_SCREEN_CURSOR_SIZE 16

typedef struct my_screen_cursor_t {
  my_cursor_t shape;
  int32_t x;
  int32_t y;
  bool enabled;
  bool has_position;
} my_screen_cursor_t;

void my_screen_cursor_init(my_screen_cursor_t* cursor);
void my_screen_cursor_set_enabled(my_screen_cursor_t* cursor, bool enabled);
/* Unknown shapes return MY_RET_INVALID_PARAMS and keep the current shape. */
my_ret_t my_screen_cursor_set_shape(my_screen_cursor_t* cursor,
                                    my_cursor_t shape);
/* (x, y) is the hotspot in window coordinates. */
void my_screen_cursor_set_position(my_screen_cursor_t* cursor, int32_t x,
                                   int32_t y);
/* Pixels the cursor covers inside a width x height window; empty when it is
 * disabled, unpositioned, off the window or has an unknown shape. */
my_rect_t my_screen_cursor_rect(const my_screen_cursor_t* cursor,
                                int32_t width, int32_t height);
/* Draws the cursor over pixels (BGRA8888 only, rows stride bytes apart);
 * only my_screen_cursor_rect() is written. */
my_ret_t my_screen_cursor_composite(const my_screen_cursor_t* cursor,
                                    uint8_t* pixels, uint32_t stride,
                                    int32_t width, int32_t height,
                                    my_pixel_format_t format);

#endif /* MY_PAL_SCREEN_CURSOR_H */
