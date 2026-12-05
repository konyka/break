#include "rhi_vk_screen_post.h"

#if defined(ENGINE_PLATFORM_QNX) && defined(ENGINE_QNX_SCREEN)

#include <core/log.h>
#include <screen/screen.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int rects[RHI_VK_SCREEN_POST_MAX_DAMAGE][4];
    u32 count;
    bool full;
} VkScreenPostDamage;

static void *vk_screen_post_default_alloc(usize bytes) { return malloc(bytes); }
static void vk_screen_post_default_release(void *ptr) { free(ptr); }

bool rhi_vk_screen_post_init(RHIVkScreenPost *post, void *window, void *context,
                             const RHIVkScreenPostOps *ops) {
    if (post == NULL) return false;
    memset(post, 0, sizeof(*post));
    if (window == NULL || context == NULL || ops == NULL || ops->readback == NULL)
        return false;
    post->window = window;
    post->context = context;
    post->ops = *ops;
    if (post->ops.alloc == NULL || post->ops.release == NULL) {
        post->ops.alloc = vk_screen_post_default_alloc;
        post->ops.release = vk_screen_post_default_release;
    }
    return true;
}

void rhi_vk_screen_post_shutdown(RHIVkScreenPost *post) {
    if (post == NULL || post->window == NULL) return;
    if (post->outstanding_buffer != NULL)
        (void)screen_enqueue_render_buffer((screen_buffer_t)post->outstanding_buffer);
    if (post->buffers_created)
        (void)screen_destroy_window_buffers((screen_window_t)post->window);
    if (post->staging != NULL) post->ops.release(post->staging);
    memset(post, 0, sizeof(*post));
}

static void vk_screen_post_damage_add(VkScreenPostDamage *out, i32 x, i32 y, i64 w,
                                      i64 h, u32 width, u32 height) {
    i64 x0 = x, y0 = y, x1 = (i64)x + w, y1 = (i64)y + h;
    if (out->full) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (i64)width) x1 = (i64)width;
    if (y1 > (i64)height) y1 = (i64)height;
    if (x1 <= x0 || y1 <= y0) return;
    if (out->count == RHI_VK_SCREEN_POST_MAX_DAMAGE) {
        out->full = true;
        out->count = 0u;
        return;
    }
    out->rects[out->count][0] = (int)x0;
    out->rects[out->count][1] = (int)y0;
    out->rects[out->count][2] = (int)(x1 - x0);
    out->rects[out->count][3] = (int)(y1 - y0);
    out->count++;
}

static void vk_screen_post_save_damage(RHIVkScreenPost *post,
                                       const VkScreenPostDamage *damage) {
    post->saved_full_damage = damage->full;
    post->saved_damage_count = damage->full ? 0u : damage->count;
    for (u32 i = 0; i < post->saved_damage_count; i++)
        for (u32 k = 0; k < 4u; k++) post->saved_damage[i][k] = damage->rects[i][k];
}

/* Hands a dequeued buffer back; one Screen refuses is kept outstanding and
 * released before the next dequeue. */
static void vk_screen_post_release_buffer(RHIVkScreenPost *post, screen_buffer_t buffer) {
    if (screen_enqueue_render_buffer(buffer) != 0) post->outstanding_buffer = buffer;
}

static bool vk_screen_post_prepare_buffers(RHIVkScreenPost *post, u32 width, u32 height) {
    int size[2] = { (int)width, (int)height };
    if (post->buffers_created && post->width == width && post->height == height)
        return true;
    if (post->buffers_created) {
        if (screen_destroy_window_buffers((screen_window_t)post->window) != 0) return false;
        post->buffers_created = false;
    }
    if (screen_set_window_property_iv((screen_window_t)post->window,
                                      SCREEN_PROPERTY_BUFFER_SIZE, size) != 0 ||
        screen_create_window_buffers((screen_window_t)post->window,
                                     RHI_VK_SCREEN_POST_BUFFER_COUNT) != 0) {
        return false;
    }
    post->buffers_created = true;
    post->width = width;
    post->height = height;
    return true;
}

static bool vk_screen_post_prepare_staging(RHIVkScreenPost *post, usize bytes) {
    if (post->staging != NULL && post->staging_bytes == bytes) return true;
    if (post->staging != NULL) post->ops.release(post->staging);
    post->staging_bytes = 0u;
    post->staging = (u8 *)post->ops.alloc(bytes);
    if (post->staging == NULL) return false;
    post->staging_bytes = bytes;
    return true;
}

typedef enum {
    VK_SCREEN_POST_VERIFY_MATCH = 0,
    VK_SCREEN_POST_VERIFY_MISMATCH,
    VK_SCREEN_POST_VERIFY_UNAVAILABLE,
} VkScreenPostVerify;

/* First-frame check: read the posted window back through a pixmap and
 * compare it byte for byte with the Vulkan readback. A capture that cannot
 * be taken (screen_read_window returns ENOENT on the QNX virtual display)
 * is UNAVAILABLE, not a mismatch. */
static VkScreenPostVerify vk_screen_post_verify(RHIVkScreenPost *post, u32 width,
                                                u32 height) {
    screen_pixmap_t pixmap = NULL;
    screen_buffer_t buffer = NULL;
    u8 *pixels = NULL;
    int stride = 0;
    int size[2] = { (int)width, (int)height };
    int format = SCREEN_FORMAT_RGBA8888;
    int usage = SCREEN_USAGE_READ | SCREEN_USAGE_WRITE | SCREEN_USAGE_NATIVE;
    usize row = (usize)width * 4u;
    VkScreenPostVerify result = VK_SCREEN_POST_VERIFY_MATCH;
    bool ok;
    if (screen_create_pixmap(&pixmap, (screen_context_t)post->context) != 0)
        return VK_SCREEN_POST_VERIFY_UNAVAILABLE;
    ok = screen_set_pixmap_property_iv(pixmap, SCREEN_PROPERTY_BUFFER_SIZE, size) == 0 &&
         screen_set_pixmap_property_iv(pixmap, SCREEN_PROPERTY_FORMAT, &format) == 0 &&
         screen_set_pixmap_property_iv(pixmap, SCREEN_PROPERTY_USAGE, &usage) == 0 &&
         screen_create_pixmap_buffer(pixmap) == 0 &&
         screen_get_pixmap_property_pv(pixmap, SCREEN_PROPERTY_RENDER_BUFFERS,
                                       (void **)&buffer) == 0 &&
         buffer != NULL &&
         screen_get_buffer_property_pv(buffer, SCREEN_PROPERTY_POINTER,
                                       (void **)&pixels) == 0 &&
         screen_get_buffer_property_iv(buffer, SCREEN_PROPERTY_STRIDE, &stride) == 0 &&
         pixels != NULL && stride >= 0 && (usize)stride >= row &&
         screen_read_window((screen_window_t)post->window, buffer, 0, NULL, 0) == 0;
    if (!ok) {
        result = VK_SCREEN_POST_VERIFY_UNAVAILABLE;
        if (post->verify_attempts == 0u)
            LOG_WARN("VK: Screen post first-frame capture unavailable (errno=%d); "
                     "pixel verification skipped", errno);
    }
    for (u32 y = 0; ok && y < height; y++) {
        if (memcmp(pixels + (usize)y * (usize)stride, post->staging + (usize)y * row,
                   row) != 0) {
            LOG_ERROR("VK: Screen post first-frame pixel mismatch at row %u", y);
            result = VK_SCREEN_POST_VERIFY_MISMATCH;
            ok = false;
        }
    }
    (void)screen_destroy_pixmap(pixmap);
    return result;
}

/* Logs a failure only when the failing stage changes; a success re-arms
 * it. errno is meaningful only for failed Screen calls. */
static void vk_screen_post_log_failure(RHIVkScreenPost *post, const char *stage,
                                       bool screen_call, int error) {
    if (post->last_failed_stage == stage) return;
    post->last_failed_stage = stage;
    post->logged_failures++;
    if (screen_call)
        LOG_ERROR("VK: Screen post stage %s failed (errno=%d)", stage, error);
    else
        LOG_ERROR("VK: Screen post stage %s failed", stage);
}

RHIResult rhi_vk_screen_post_present(RHIVkScreenPost *post, u32 width, u32 height,
                                     const RHIPresentRect *damage, u32 damage_count) {
    VkScreenPostDamage merged;
    screen_buffer_t buffer = NULL;
    u8 *pixels = NULL;
    int stride = 0;
    int actual[2] = { 0, 0 };
    const char *stage;
    RHIResult result = RHI_RESULT_ERROR;
    bool screen_call = true;
    int error = 0;
    bool resized;
    usize row;

    if (post == NULL || post->window == NULL || width == 0u || height == 0u ||
        width > RHI_MAX_DRAWABLE_DIMENSION || height > RHI_MAX_DRAWABLE_DIMENSION ||
        (damage == NULL && damage_count != 0u) ||
        damage_count > RHI_VK_SCREEN_POST_MAX_DAMAGE) {
        return RHI_RESULT_INVALID_ARGUMENT;
    }
    row = (usize)width * 4u;

    resized = !post->buffers_created || post->width != width || post->height != height;
    if (resized && post->buffers_created) {
        post->saved_damage_count = 0u;
        post->saved_full_damage = false;
    }
    memset(&merged, 0, sizeof(merged));
    merged.full = resized || post->saved_full_damage || damage_count == 0u;
    for (u32 i = 0; i < post->saved_damage_count; i++)
        vk_screen_post_damage_add(&merged, post->saved_damage[i][0], post->saved_damage[i][1],
                                  post->saved_damage[i][2], post->saved_damage[i][3],
                                  width, height);
    for (u32 i = 0; i < damage_count; i++)
        vk_screen_post_damage_add(&merged, damage[i].x, damage[i].y, damage[i].w,
                                  damage[i].h, width, height);
    if (merged.count == 0u) merged.full = true;

    stage = "release_outstanding_buffer";
    if (post->outstanding_buffer != NULL) {
        if (screen_enqueue_render_buffer((screen_buffer_t)post->outstanding_buffer) != 0)
            goto fail;
        post->outstanding_buffer = NULL;
    }
    stage = "window_buffers";
    if (!vk_screen_post_prepare_buffers(post, width, height)) goto fail;
    stage = "staging_allocation";
    screen_call = false;
    if (!vk_screen_post_prepare_staging(post, row * height)) goto fail;

    stage = "readback";
    {
        RHIVkScreenReadbackStatus status =
            post->ops.readback(post->ops.user, post->staging, width, height);
        if (status != RHI_VK_SCREEN_READBACK_OK) {
            result = rhi_vk_screen_readback_result(status);
            if (status == RHI_VK_SCREEN_READBACK_TIMEOUT) stage = "readback_timeout";
            else if (status == RHI_VK_SCREEN_READBACK_DEVICE_LOST) stage = "readback_device_lost";
            goto fail;
        }
    }

    stage = "dequeue_window_render_buffer";
    screen_call = true;
    errno = 0;
    if (screen_dequeue_window_render_buffer(&buffer, (screen_window_t)post->window,
                                            SCREEN_DONT_BLOCK) != 0 || buffer == NULL) {
        error = errno;
        buffer = NULL;
        if (error == EWOULDBLOCK || error == EAGAIN) {
            /* Both buffers still held by Screen: skip this post, keep the
             * damage for the next one (my_pal_screen.c reports PENDING). */
            vk_screen_post_save_damage(post, &merged);
            post->skipped_count++;
            return RHI_RESULT_OK;
        }
        goto fail;
    }
    stage = "buffer_pointer_stride";
    if (screen_get_buffer_property_pv(buffer, SCREEN_PROPERTY_POINTER,
                                      (void **)&pixels) != 0 ||
        screen_get_buffer_property_iv(buffer, SCREEN_PROPERTY_STRIDE, &stride) != 0 ||
        screen_get_buffer_property_iv(buffer, SCREEN_PROPERTY_BUFFER_SIZE, actual) != 0 ||
        pixels == NULL || stride < 0 || (usize)stride < row ||
        actual[0] != (int)width || actual[1] != (int)height) {
        vk_screen_post_release_buffer(post, buffer);
        goto fail;
    }
    for (u32 y = 0; y < height; y++)
        memcpy(pixels + (usize)y * (usize)stride, post->staging + (usize)y * row, row);

    stage = "screen_post_window";
    {
        const bool verify = !post->verified &&
                            post->verify_attempts < RHI_VK_SCREEN_POST_MAX_VERIFY_ATTEMPTS;
        const int flags = verify ? (SCREEN_EXPLICIT_ENQUEUE | SCREEN_DONT_BLOCK)
                                 : SCREEN_DONT_BLOCK;
        if (screen_post_window((screen_window_t)post->window, buffer,
                               merged.full ? 0 : (int)merged.count,
                               merged.full ? NULL : &merged.rects[0][0], flags) != 0) {
            vk_screen_post_release_buffer(post, buffer);
            goto fail;
        }
        if (verify) {
            VkScreenPostVerify verified = vk_screen_post_verify(post, width, height);
            post->verify_attempts++;
            stage = "screen_enqueue_render_buffer";
            vk_screen_post_release_buffer(post, buffer);
            if (post->outstanding_buffer != NULL) goto fail;
            stage = "first_frame_pixel_compare";
            screen_call = false;
            if (verified == VK_SCREEN_POST_VERIFY_MISMATCH) goto fail;
            if (verified == VK_SCREEN_POST_VERIFY_MATCH) post->verified = true;
        }
    }

    post->saved_damage_count = 0u;
    post->saved_full_damage = false;
    post->post_count++;
    post->last_failed_stage = NULL;
    return RHI_RESULT_OK;

fail:
    if (screen_call && error == 0) error = errno;
    vk_screen_post_save_damage(post, &merged);
    vk_screen_post_log_failure(post, stage, screen_call, error);
    return result;
}

#endif
