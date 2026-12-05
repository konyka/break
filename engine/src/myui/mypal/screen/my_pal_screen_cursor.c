/**
 * @file my_pal_screen_cursor.c
 * @brief Software cursor glyphs and BGRA composition for the Screen PAL.
 */
#include "mypal/screen/my_pal_screen_cursor.h"

#include <string.h>

typedef char my_screen_glyph_t[MY_SCREEN_CURSOR_SIZE][MY_SCREEN_CURSOR_SIZE + 1];

/* '#' is the black outline, '.' the white fill, anything else transparent. */
static const my_screen_glyph_t s_arrow = {
    "#",          "##",          "#.#",        "#..#",
    "#...#",      "#....#",      "#.....#",    "#......#",
    "#.......#",  "#........#",  "#.....#####", "#..#..#",
    "#.# #..#",   "##   #..#",   "#    #..#",  "      ##"};

static const my_screen_glyph_t s_text = {
    "   #### ####", "   #...#...#", "   ####.####", "      #.#",
    "      #.#",    "      #.#",    "      #.#",    "      #.#",
    "      #.#",    "      #.#",    "      #.#",    "      #.#",
    "      #.#",    "   ####.####", "   #...#...#", "   #### ####"};

static const my_screen_glyph_t s_hand = {
    "    ##",         "   #..#",        "   #..#",       "   #..###",
    "   #..#..##",    "   #..#..#.##",  "## #..#..#.#.#", "#.##........#",
    "#..#........#",  " #..........#",  "  #.........#",  "  #........#",
    "   #.......#",   "    #.....#",    "    #######",    ""};

static const my_screen_glyph_t* screen_cursor_glyph(my_cursor_t shape,
                                                    int32_t* hotspot_x,
                                                    int32_t* hotspot_y) {
  switch (shape) {
    case MY_CURSOR_ARROW:
      *hotspot_x = 0;
      *hotspot_y = 0;
      return &s_arrow;
    case MY_CURSOR_TEXT:
      *hotspot_x = 7;
      *hotspot_y = 7;
      return &s_text;
    case MY_CURSOR_HAND:
      *hotspot_x = 5;
      *hotspot_y = 0;
      return &s_hand;
    default:
      return NULL;
  }
}

void my_screen_cursor_init(my_screen_cursor_t* cursor) {
  if (cursor == NULL) return;
  memset(cursor, 0, sizeof(*cursor));
  cursor->shape = MY_CURSOR_ARROW;
}

void my_screen_cursor_set_enabled(my_screen_cursor_t* cursor, bool enabled) {
  if (cursor != NULL) cursor->enabled = enabled;
}

my_ret_t my_screen_cursor_set_shape(my_screen_cursor_t* cursor,
                                    my_cursor_t shape) {
  int32_t hotspot_x;
  int32_t hotspot_y;
  if (cursor == NULL ||
      screen_cursor_glyph(shape, &hotspot_x, &hotspot_y) == NULL) {
    return MY_RET_INVALID_PARAMS;
  }
  cursor->shape = shape;
  return MY_RET_OK;
}

void my_screen_cursor_set_position(my_screen_cursor_t* cursor, int32_t x,
                                   int32_t y) {
  if (cursor == NULL) return;
  cursor->x = x;
  cursor->y = y;
  cursor->has_position = true;
}

/* Fills *origin with the unclipped top-left corner of the glyph. */
static const my_screen_glyph_t* screen_cursor_place(
    const my_screen_cursor_t* cursor, int32_t width, int32_t height,
    my_rect_t* clipped, int64_t origin[2]) {
  const my_screen_glyph_t* glyph;
  int32_t hotspot_x;
  int32_t hotspot_y;
  int64_t x0;
  int64_t y0;
  int64_t x1;
  int64_t y1;
  *clipped = my_rect_init(0, 0, 0, 0);
  if (cursor == NULL || !cursor->enabled || !cursor->has_position ||
      width <= 0 || height <= 0) {
    return NULL;
  }
  glyph = screen_cursor_glyph(cursor->shape, &hotspot_x, &hotspot_y);
  if (glyph == NULL) return NULL;
  origin[0] = (int64_t)cursor->x - hotspot_x;
  origin[1] = (int64_t)cursor->y - hotspot_y;
  x0 = origin[0] > 0 ? origin[0] : 0;
  y0 = origin[1] > 0 ? origin[1] : 0;
  x1 = origin[0] + MY_SCREEN_CURSOR_SIZE;
  y1 = origin[1] + MY_SCREEN_CURSOR_SIZE;
  if (x1 > width) x1 = width;
  if (y1 > height) y1 = height;
  if (x1 <= x0 || y1 <= y0) return NULL;
  *clipped = my_rect_init((int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0),
                          (int32_t)(y1 - y0));
  return glyph;
}

my_rect_t my_screen_cursor_rect(const my_screen_cursor_t* cursor,
                                int32_t width, int32_t height) {
  my_rect_t clipped;
  int64_t origin[2];
  (void)screen_cursor_place(cursor, width, height, &clipped, origin);
  return clipped;
}

my_ret_t my_screen_cursor_composite(const my_screen_cursor_t* cursor,
                                    uint8_t* pixels, uint32_t stride,
                                    int32_t width, int32_t height,
                                    my_pixel_format_t format) {
  const my_screen_glyph_t* glyph;
  my_rect_t clipped;
  int64_t origin[2];
  int32_t hotspot_x;
  int32_t hotspot_y;
  int32_t row;
  if (cursor == NULL || pixels == NULL || width < 0 || height < 0 ||
      (uint64_t)stride < (uint64_t)(uint32_t)width * 4u) {
    return MY_RET_INVALID_PARAMS;
  }
  if (format != MY_PIXEL_FORMAT_BGRA8888) return MY_RET_NOT_SUPPORTED;
  if (screen_cursor_glyph(cursor->shape, &hotspot_x, &hotspot_y) == NULL) {
    return MY_RET_INVALID_PARAMS;
  }
  glyph = screen_cursor_place(cursor, width, height, &clipped, origin);
  if (glyph == NULL) return MY_RET_OK;
  for (row = 0; row < clipped.h; ++row) {
    int32_t y = clipped.y + row;
    const char* line = (*glyph)[(int64_t)y - origin[1]];
    uint8_t* out = pixels + (size_t)(uint32_t)y * stride;
    int32_t column;
    for (column = 0; column < clipped.w; ++column) {
      int32_t x = clipped.x + column;
      char cell = line[(int64_t)x - origin[0]];
      uint8_t value;
      uint8_t* pixel;
      if (cell != '#' && cell != '.') continue;
      value = cell == '#' ? 0u : 255u;
      pixel = out + (size_t)(uint32_t)x * 4u;
      pixel[0] = value;
      pixel[1] = value;
      pixel[2] = value;
      pixel[3] = 255u;
    }
  }
  return MY_RET_OK;
}
