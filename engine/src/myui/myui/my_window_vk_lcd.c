/**
 * @file my_window_vk_lcd.c
 * @brief Pure helpers for the offscreen Vulkan canvas -> lcd mount.
 */
#include "myui/my_window_vk_lcd.h"

#include <math.h>
#include <stddef.h>

bool my_window_vk_lcd_wants_offscreen(my_ret_t provider_result,
                                      uint32_t extension_count) {
  return provider_result == MY_RET_OK && extension_count == 0u;
}

bool my_window_vk_lcd_format_supported(my_pixel_format_t format) {
  return format == MY_PIXEL_FORMAT_BGRA8888;
}

static bool vk_lcd_size_valid(int32_t width, int32_t height) {
  return width > 0 && height > 0 && width <= INT32_MAX / 4 &&
         (size_t)(uint32_t)height <= SIZE_MAX / ((size_t)(uint32_t)width * 4u);
}

my_ret_t my_window_vk_lcd_scale_damage(const my_rect_t* logical, float scale,
                                       int32_t width, int32_t height,
                                       my_rect_t* out) {
  double x0, y0, x1, y1;
  my_rect_t bounds;
  my_rect_t scaled;
  if (logical == NULL || out == NULL || !(scale > 0.0f) || width <= 0 ||
      height <= 0) {
    return MY_RET_INVALID_PARAMS;
  }
  x0 = floor((double)logical->x * scale);
  y0 = floor((double)logical->y * scale);
  x1 = ceil(((double)logical->x + (double)logical->w) * scale);
  y1 = ceil(((double)logical->y + (double)logical->h) * scale);
  if (x0 < 0.0) x0 = 0.0;
  if (y0 < 0.0) y0 = 0.0;
  if (x1 > (double)width) x1 = (double)width;
  if (y1 > (double)height) y1 = (double)height;
  if (x1 <= x0 || y1 <= y0) return MY_RET_NOT_FOUND;
  bounds = my_rect_init(0, 0, width, height);
  scaled = my_rect_init((int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0),
                        (int32_t)(y1 - y0));
  if (!my_rect_intersect(&scaled, &bounds, out)) return MY_RET_NOT_FOUND;
  return MY_RET_OK;
}

my_ret_t my_window_vk_lcd_copy_rgba_to_bgra(uint8_t* dst, uint32_t dst_stride,
                                            const uint8_t* rgba, int32_t width,
                                            int32_t height,
                                            const my_rect_t* rect) {
  my_rect_t bounds;
  my_rect_t area;
  int32_t row;
  int32_t col;
  if (dst == NULL || rgba == NULL || !vk_lcd_size_valid(width, height) ||
      dst_stride < (uint32_t)width * 4u) {
    return MY_RET_INVALID_PARAMS;
  }
  bounds = my_rect_init(0, 0, width, height);
  if (rect == NULL) {
    area = bounds;
  } else if (!my_rect_intersect(rect, &bounds, &area)) {
    return MY_RET_OK;
  }
  for (row = area.y; row < area.y + area.h; ++row) {
    const uint8_t* src = rgba + ((size_t)(uint32_t)row * (size_t)(uint32_t)width +
                                 (size_t)(uint32_t)area.x) * 4u;
    uint8_t* out = dst + (size_t)(uint32_t)row * dst_stride +
                   (size_t)(uint32_t)area.x * 4u;
    for (col = 0; col < area.w; ++col) {
      out[0] = src[2];
      out[1] = src[1];
      out[2] = src[0];
      out[3] = src[3];
      src += 4;
      out += 4;
    }
  }
  return MY_RET_OK;
}

my_ret_t my_window_vk_lcd_staging_reserve(const my_allocator_t* allocator,
                                          my_window_vk_lcd_staging_t* staging,
                                          int32_t width, int32_t height) {
  uint8_t* pixels;
  if (staging == NULL || !vk_lcd_size_valid(width, height)) {
    return MY_RET_INVALID_PARAMS;
  }
  if (staging->pixels != NULL && staging->width == width &&
      staging->height == height) {
    return MY_RET_OK;
  }
  pixels = (uint8_t*)my_mem_alloc(
      allocator, (size_t)(uint32_t)width * (size_t)(uint32_t)height * 4u);
  if (pixels == NULL) return MY_RET_OOM;
  my_mem_free(allocator, staging->pixels);
  staging->pixels = pixels;
  staging->width = width;
  staging->height = height;
  return MY_RET_OK;
}

void my_window_vk_lcd_staging_release(const my_allocator_t* allocator,
                                      my_window_vk_lcd_staging_t* staging) {
  if (staging == NULL) return;
  my_mem_free(allocator, staging->pixels);
  staging->pixels = NULL;
  staging->width = 0;
  staging->height = 0;
}
