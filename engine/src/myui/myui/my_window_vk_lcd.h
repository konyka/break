/**
 * @file my_window_vk_lcd.h
 * @brief Pure helpers for mounting an offscreen Vulkan canvas on a PAL lcd.
 *
 * A PAL whose Vulkan provider reports zero instance extensions has no
 * native surface; my_window_enable_gpu(MY_GPU_VULKAN) then renders with the
 * offscreen Vulkan canvas and copies its R,G,B,A readback into the window's
 * B,G,R,A lcd, which presents it through the PAL's software path.
 */
#ifndef MY_WINDOW_VK_LCD_H
#define MY_WINDOW_VK_LCD_H

#include "myc/my_error.h"
#include "myc/my_mem.h"
#include "myr/my_lcd.h"
#include "myr/my_rect.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct my_window_vk_lcd_staging_t {
  uint8_t* pixels; /* width * height * 4 bytes, R,G,B,A */
  int32_t width;
  int32_t height;
} my_window_vk_lcd_staging_t;

/** @brief True when the provider query succeeded with zero extensions. */
bool my_window_vk_lcd_wants_offscreen(my_ret_t provider_result,
                                      uint32_t extension_count);

/** @brief True for lcd formats the readback can be copied into. */
bool my_window_vk_lcd_format_supported(my_pixel_format_t format);

/**
 * @brief Map a logical damage rect to drawable pixels: scale, round outward,
 * clip to width x height. MY_RET_NOT_FOUND when nothing remains.
 */
my_ret_t my_window_vk_lcd_scale_damage(const my_rect_t* logical, float scale,
                                       int32_t width, int32_t height,
                                       my_rect_t* out);

/**
 * @brief Copy rect (clipped to width x height; NULL = whole image) from a
 * tightly packed R,G,B,A image into a B,G,R,A destination with dst_stride.
 */
my_ret_t my_window_vk_lcd_copy_rgba_to_bgra(uint8_t* dst, uint32_t dst_stride,
                                            const uint8_t* rgba, int32_t width,
                                            int32_t height,
                                            const my_rect_t* rect);

/**
 * @brief Make staging hold width x height pixels; reallocates only on a size
 * change. On failure the previous buffer and size are kept.
 */
my_ret_t my_window_vk_lcd_staging_reserve(const my_allocator_t* allocator,
                                          my_window_vk_lcd_staging_t* staging,
                                          int32_t width, int32_t height);

void my_window_vk_lcd_staging_release(const my_allocator_t* allocator,
                                      my_window_vk_lcd_staging_t* staging);

/** @brief Test-only: make the next lcd copy of a mounted Vulkan canvas fail
 * after its lcd frame began (process-wide, not thread-safe). */
void my_window_test_fail_next_vk_lcd_copy(void);

#endif /* MY_WINDOW_VK_LCD_H */
