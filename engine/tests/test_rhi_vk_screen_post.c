#include "test_framework.h"

/* rhi_vk_screen_post.c compiled on the host against the fake Screen SDK
 * (tests/fake_qnx_screen) with an injected readback and allocator: buffer
 * lifecycle, damage save/merge, explicit enqueue, resize, OOM, readback
 * timeout and device loss. No Vulkan device and no QNX target. */

#include "rhi/rhi_vk_screen_post.h"

#include <screen/screen.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define FAKE_MAX_W 32
#define FAKE_MAX_H 32
#define FAKE_BUFFERS 2

struct _screen_context { int unused; };
struct _screen_window { int unused; };
struct _screen_buffer { int index; };
struct _screen_pixmap { int unused; };

static struct _screen_context g_ctx;
static struct _screen_window g_win;
static struct _screen_buffer g_buffers[FAKE_BUFFERS];
static struct _screen_buffer g_capture_buffer;
static struct _screen_pixmap g_pixmap;
static u8 g_buffer_pixels[FAKE_BUFFERS][FAKE_MAX_W * FAKE_MAX_H * 4];
static u8 g_capture_pixels[FAKE_MAX_W * FAKE_MAX_H * 4];
static bool g_dequeued[FAKE_BUFFERS];
static int g_buffer_size[2];
static int g_buffer_count;
static int g_create_calls;
static int g_destroy_calls;
static int g_dequeue_calls;
static int g_enqueue_calls;
static int g_post_calls;
static int g_read_calls;
static int g_pixmap_live;
static int g_last_post_count;
static int g_last_post_rects[4 * 32];
static int g_last_post_flags;
static int g_last_post_buffer;
static int g_fail_dequeue;
static int g_dequeue_errno;
static int g_fail_read;
static int g_fail_post;
static int g_fail_enqueue;
static int g_fail_create;
static int g_size_mismatch;
static bool g_capture_corrupt;
static char g_events[128];
static int g_event_len;

static void fake_event(char e) {
    if (g_event_len < (int)sizeof(g_events) - 1) g_events[g_event_len++] = e;
    g_events[g_event_len] = '\0';
}

static RHIVkScreenReadbackStatus g_readback_status;
static int g_readback_calls;
static u8 g_readback_seed;
static int g_fail_alloc;
static int g_live_allocs;

static int fake_index(screen_buffer_t buf) {
    for (int i = 0; i < FAKE_BUFFERS; i++)
        if (buf == &g_buffers[i]) return i;
    return -1;
}

int screen_create_window_buffers(screen_window_t win, int count) {
    fake_event('C');
    if (win != &g_win || count <= 0 || count > FAKE_BUFFERS) return -1;
    g_create_calls++;
    if (g_fail_create > 0) { g_fail_create--; return -1; }
    g_buffer_count = count;
    memset(g_dequeued, 0, sizeof(g_dequeued));
    return 0;
}

int screen_destroy_window_buffers(screen_window_t win) {
    fake_event('X');
    if (win != &g_win) return -1;
    g_destroy_calls++;
    g_buffer_count = 0;
    memset(g_dequeued, 0, sizeof(g_dequeued));
    return 0;
}

int screen_set_window_property_iv(screen_window_t win, int pname, const int *param) {
    if (win != &g_win || pname != SCREEN_PROPERTY_BUFFER_SIZE) return -1;
    g_buffer_size[0] = param[0];
    g_buffer_size[1] = param[1];
    return 0;
}

int screen_dequeue_window_render_buffer(screen_buffer_t *pbuf, screen_window_t win, int flags) {
    fake_event('D');
    g_dequeue_calls++;
    *pbuf = NULL;
    if (win != &g_win || (flags & SCREEN_DONT_BLOCK) == 0) return -1;
    if (g_fail_dequeue > 0) { g_fail_dequeue--; errno = g_dequeue_errno; return -1; }
    for (int i = 0; i < g_buffer_count; i++) {
        if (!g_dequeued[i]) {
            g_dequeued[i] = true;
            *pbuf = &g_buffers[i];
            return 0;
        }
    }
    return -1;
}

int screen_enqueue_render_buffer(screen_buffer_t buf) {
    int i = fake_index(buf);
    fake_event('E');
    g_enqueue_calls++;
    if (i < 0 || !g_dequeued[i]) return -1;
    if (g_fail_enqueue > 0) { g_fail_enqueue--; return -1; }
    g_dequeued[i] = false;
    return 0;
}

int screen_post_window(screen_window_t win, screen_buffer_t buf, int count,
                       const int *dirty_rects, int flags) {
    int i = fake_index(buf);
    fake_event('P');
    g_post_calls++;
    if (win != &g_win || i < 0 || !g_dequeued[i] || count < 0 || count > 32) return -1;
    g_last_post_count = count;
    g_last_post_flags = flags;
    g_last_post_buffer = i;
    memset(g_last_post_rects, 0, sizeof(g_last_post_rects));
    if (count > 0) memcpy(g_last_post_rects, dirty_rects, (size_t)count * 4u * sizeof(int));
    if (g_fail_post > 0) { g_fail_post--; return -1; }
    if ((flags & SCREEN_EXPLICIT_ENQUEUE) == 0) g_dequeued[i] = false;
    return 0;
}

int screen_get_buffer_property_pv(screen_buffer_t buf, int pname, void **param) {
    int i = fake_index(buf);
    if (pname != SCREEN_PROPERTY_POINTER) return -1;
    if (buf == &g_capture_buffer) { *param = g_capture_pixels; return 0; }
    if (i < 0) return -1;
    *param = g_buffer_pixels[i];
    return 0;
}

int screen_get_buffer_property_iv(screen_buffer_t buf, int pname, int *param) {
    if (fake_index(buf) < 0 && buf != &g_capture_buffer) return -1;
    if (pname == SCREEN_PROPERTY_STRIDE) {
        *param = FAKE_MAX_W * 4;
        return 0;
    }
    if (pname == SCREEN_PROPERTY_BUFFER_SIZE) {
        param[0] = g_buffer_size[0] + g_size_mismatch;
        param[1] = g_buffer_size[1];
        return 0;
    }
    return -1;
}

int screen_create_pixmap(screen_pixmap_t *ppix, screen_context_t ctx) {
    if (ctx != &g_ctx) return -1;
    g_pixmap_live++;
    *ppix = &g_pixmap;
    return 0;
}

int screen_destroy_pixmap(screen_pixmap_t pix) {
    if (pix != &g_pixmap) return -1;
    g_pixmap_live--;
    return 0;
}

int screen_set_pixmap_property_iv(screen_pixmap_t pix, int pname, const int *param) {
    (void)pname;
    (void)param;
    return pix == &g_pixmap ? 0 : -1;
}

int screen_create_pixmap_buffer(screen_pixmap_t pix) {
    return pix == &g_pixmap ? 0 : -1;
}

int screen_get_pixmap_property_pv(screen_pixmap_t pix, int pname, void **param) {
    if (pix != &g_pixmap || pname != SCREEN_PROPERTY_RENDER_BUFFERS) return -1;
    *param = &g_capture_buffer;
    return 0;
}

int screen_read_window(screen_window_t win, screen_buffer_t buf, int count,
                       const int *read_rects, int flags) {
    fake_event('V');
    (void)count;
    (void)read_rects;
    (void)flags;
    if (win != &g_win || buf != &g_capture_buffer) return -1;
    g_read_calls++;
    if (g_fail_read > 0) { g_fail_read--; errno = ENOENT; return -1; }
    memcpy(g_capture_pixels, g_buffer_pixels[g_last_post_buffer], sizeof(g_capture_pixels));
    if (g_capture_corrupt) g_capture_pixels[0] ^= 0xffu;
    return 0;
}

static RHIVkScreenReadbackStatus fake_readback(void *user, u8 *pixels, u32 width,
                                               u32 height) {
    (void)user;
    fake_event('R');
    g_readback_calls++;
    if (g_readback_status == RHI_VK_SCREEN_READBACK_OK) {
        for (usize i = 0; i < (usize)width * height * 4u; i++)
            pixels[i] = (u8)(g_readback_seed + i);
    }
    return g_readback_status;
}

static void *fake_alloc(usize bytes) {
    if (g_fail_alloc > 0) { g_fail_alloc--; return NULL; }
    g_live_allocs++;
    return malloc(bytes);
}

static void fake_release(void *ptr) {
    if (ptr != NULL) g_live_allocs--;
    free(ptr);
}

static const RHIVkScreenPostOps g_ops = { fake_readback, fake_alloc, fake_release, NULL };

static void fake_reset(void) {
    memset(g_buffer_pixels, 0, sizeof(g_buffer_pixels));
    memset(g_capture_pixels, 0, sizeof(g_capture_pixels));
    memset(g_dequeued, 0, sizeof(g_dequeued));
    memset(g_buffer_size, 0, sizeof(g_buffer_size));
    g_buffer_count = 0;
    g_create_calls = g_destroy_calls = g_dequeue_calls = g_enqueue_calls = 0;
    g_post_calls = g_read_calls = g_pixmap_live = 0;
    g_last_post_count = -1;
    g_last_post_flags = 0;
    g_last_post_buffer = 0;
    g_dequeue_errno = EIO;
    g_fail_read = 0;
    g_fail_dequeue = g_fail_post = g_fail_enqueue = g_fail_create = 0;
    g_size_mismatch = 0;
    g_capture_corrupt = false;
    g_events[0] = '\0';
    g_event_len = 0;
    g_readback_status = RHI_VK_SCREEN_READBACK_OK;
    g_readback_calls = 0;
    g_readback_seed = 7u;
    g_fail_alloc = 0;
    g_live_allocs = 0;
}

static void post_open(RHIVkScreenPost *post) {
    fake_reset();
    ASSERT_TRUE(rhi_vk_screen_post_init(post, &g_win, &g_ctx, &g_ops));
}

static void post_close(RHIVkScreenPost *post) {
    rhi_vk_screen_post_shutdown(post);
    ASSERT_EQ(g_live_allocs, 0);
    ASSERT_EQ(g_pixmap_live, 0);
    ASSERT_FALSE(g_dequeued[0]);
    ASSERT_FALSE(g_dequeued[1]);
}

static int dequeued_count(void) {
    return (g_dequeued[0] ? 1 : 0) + (g_dequeued[1] ? 1 : 0);
}

/* Steady state: first frame verified, later frames are plain posts. */
static void post_open_verified(RHIVkScreenPost *post, u32 w, u32 h) {
    post_open(post);
    ASSERT_EQ(rhi_vk_screen_post_present(post, w, h, NULL, 0u), RHI_RESULT_OK);
}

static void events_clear(void) {
    g_events[0] = '\0';
    g_event_len = 0;
}

TEST(init_rejects_missing_handles_and_ops) {
    RHIVkScreenPost post;
    RHIVkScreenPostOps no_readback = g_ops;
    fake_reset();
    no_readback.readback = NULL;
    ASSERT_FALSE(rhi_vk_screen_post_init(NULL, &g_win, &g_ctx, &g_ops));
    ASSERT_FALSE(rhi_vk_screen_post_init(&post, NULL, &g_ctx, &g_ops));
    ASSERT_FALSE(rhi_vk_screen_post_init(&post, &g_win, NULL, &g_ops));
    ASSERT_FALSE(rhi_vk_screen_post_init(&post, &g_win, &g_ctx, NULL));
    ASSERT_FALSE(rhi_vk_screen_post_init(&post, &g_win, &g_ctx, &no_readback));
    ASSERT_EQ(g_create_calls, 0);
}

TEST(buffers_are_created_lazily_and_destroyed_on_shutdown) {
    RHIVkScreenPost post;
    post_open(&post);
    ASSERT_EQ(g_create_calls, 0);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_create_calls, 1);
    ASSERT_EQ(g_buffer_size[0], 16);
    ASSERT_EQ(g_buffer_size[1], 8);
    ASSERT_EQ(g_buffer_count, RHI_VK_SCREEN_POST_BUFFER_COUNT);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_create_calls, 1);
    ASSERT_EQ(g_destroy_calls, 0);
    post_close(&post);
    ASSERT_EQ(g_destroy_calls, 1);
    rhi_vk_screen_post_shutdown(&post);
    ASSERT_EQ(g_destroy_calls, 1);
}

TEST(first_frame_is_verified_with_explicit_enqueue) {
    RHIVkScreenPost post;
    post_open(&post);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_STR_EQ(g_events, "CRDPVE");
    ASSERT_TRUE((g_last_post_flags & SCREEN_EXPLICIT_ENQUEUE) != 0);
    ASSERT_EQ(g_read_calls, 1);
    ASSERT_EQ(dequeued_count(), 0);
    ASSERT_TRUE(post.verified);
    for (u32 y = 0; y < 8u; y++)
        for (u32 x = 0; x < 16u * 4u; x++)
            ASSERT_EQ(g_buffer_pixels[g_last_post_buffer][y * FAKE_MAX_W * 4u + x],
                      (u8)(g_readback_seed + y * 16u * 4u + x));
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_STR_EQ(g_events, "RDP");
    ASSERT_TRUE((g_last_post_flags & SCREEN_EXPLICIT_ENQUEUE) == 0);
    ASSERT_EQ(g_read_calls, 1);
    post_close(&post);
}

TEST(first_frame_pixel_mismatch_fails_and_releases_buffer) {
    RHIVkScreenPost post;
    post_open(&post);
    g_capture_corrupt = true;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_FALSE(post.verified);
    ASSERT_EQ(dequeued_count(), 0);
    g_capture_corrupt = false;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_TRUE(post.verified);
    ASSERT_EQ(g_read_calls, 2);
    post_close(&post);
}

TEST(damage_rects_are_posted_clipped) {
    RHIVkScreenPost post;
    const RHIPresentRect damage[2] = { { 1, 2, 3u, 4u }, { 12, 6, 10u, 10u } };
    post_open_verified(&post, 16u, 8u);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, damage, 2u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 2);
    ASSERT_EQ(g_last_post_rects[0], 1);
    ASSERT_EQ(g_last_post_rects[1], 2);
    ASSERT_EQ(g_last_post_rects[2], 3);
    ASSERT_EQ(g_last_post_rects[3], 4);
    ASSERT_EQ(g_last_post_rects[4], 12);
    ASSERT_EQ(g_last_post_rects[5], 6);
    ASSERT_EQ(g_last_post_rects[6], 4);
    ASSERT_EQ(g_last_post_rects[7], 2);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 0);
    post_close(&post);
}

TEST(failed_post_saves_damage_and_merges_on_next_success) {
    RHIVkScreenPost post;
    const RHIPresentRect first[1] = { { 1, 1, 2u, 2u } };
    const RHIPresentRect second[1] = { { 8, 4, 3u, 3u } };
    post_open_verified(&post, 16u, 8u);
    g_fail_post = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, first, 1u), RHI_RESULT_ERROR);
    ASSERT_EQ(post.saved_damage_count, 1u);
    ASSERT_EQ(dequeued_count(), 0);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, second, 1u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 2);
    ASSERT_EQ(g_last_post_rects[0], 1);
    ASSERT_EQ(g_last_post_rects[1], 1);
    ASSERT_EQ(g_last_post_rects[2], 2);
    ASSERT_EQ(g_last_post_rects[3], 2);
    ASSERT_EQ(g_last_post_rects[4], 8);
    ASSERT_EQ(g_last_post_rects[5], 4);
    ASSERT_EQ(post.saved_damage_count, 0u);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, second, 1u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 1);
    post_close(&post);
}

TEST(saved_full_frame_damage_dominates_partial_damage) {
    RHIVkScreenPost post;
    const RHIPresentRect partial[1] = { { 2, 2, 2u, 2u } };
    post_open_verified(&post, 16u, 8u);
    g_fail_post = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, partial, 1u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 0);
    post_close(&post);
}

TEST(damage_overflow_collapses_to_full_frame) {
    RHIVkScreenPost post;
    RHIPresentRect many[RHI_VK_SCREEN_POST_MAX_DAMAGE];
    for (u32 i = 0; i < RHI_VK_SCREEN_POST_MAX_DAMAGE; i++)
        many[i] = (RHIPresentRect){ (i32)i % 16, 0, 1u, 1u };
    post_open_verified(&post, 16u, 8u);
    g_fail_post = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, many, 4u), RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, many,
                                         RHI_VK_SCREEN_POST_MAX_DAMAGE),
              RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 0);
    post_close(&post);
}

TEST(explicit_enqueue_failure_releases_before_next_dequeue) {
    RHIVkScreenPost post;
    post_open(&post);
    g_fail_enqueue = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_NOT_NULL(post.outstanding_buffer);
    ASSERT_EQ(dequeued_count(), 1);
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_STR_EQ(g_events, "ERDPVE");
    ASSERT_TRUE(post.outstanding_buffer == NULL);
    ASSERT_EQ(dequeued_count(), 0);
    post_close(&post);
}

TEST(post_failure_with_enqueue_failure_keeps_buffer_outstanding) {
    RHIVkScreenPost post;
    post_open_verified(&post, 16u, 8u);
    g_fail_post = 1;
    g_fail_enqueue = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_NOT_NULL(post.outstanding_buffer);
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_STR_EQ(g_events, "ERDP");
    ASSERT_EQ(dequeued_count(), 0);
    post_close(&post);
}

TEST(outstanding_buffer_still_stuck_fails_without_dequeue) {
    RHIVkScreenPost post;
    post_open(&post);
    g_fail_enqueue = 2;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_STR_EQ(g_events, "E");
    ASSERT_NOT_NULL(post.outstanding_buffer);
    post_close(&post);
}

TEST(dequeue_failure_never_enqueues_and_saves_damage) {
    RHIVkScreenPost post;
    const RHIPresentRect damage[1] = { { 3, 3, 2u, 2u } };
    post_open_verified(&post, 16u, 8u);
    g_fail_dequeue = 1;
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, damage, 1u), RHI_RESULT_ERROR);
    ASSERT_STR_EQ(g_events, "RD");
    ASSERT_EQ(post.saved_damage_count, 1u);
    ASSERT_EQ(g_readback_calls, 2);
    ASSERT_EQ(g_post_calls, 1);
    post_close(&post);
}

TEST(resize_recreates_buffers_and_forces_full_frame) {
    RHIVkScreenPost post;
    const RHIPresentRect damage[1] = { { 1, 1, 2u, 2u } };
    post_open_verified(&post, 16u, 8u);
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 24u, 12u, damage, 1u), RHI_RESULT_OK);
    ASSERT_EQ(g_events[0], 'X');
    ASSERT_EQ(g_events[1], 'C');
    ASSERT_EQ(g_create_calls, 2);
    ASSERT_EQ(g_destroy_calls, 1);
    ASSERT_EQ(g_buffer_size[0], 24);
    ASSERT_EQ(g_buffer_size[1], 12);
    ASSERT_EQ(g_last_post_count, 0);
    ASSERT_EQ(post.staging_bytes, (usize)24u * 12u * 4u);
    post_close(&post);
}

TEST(resize_drops_damage_saved_for_the_old_size) {
    RHIVkScreenPost post;
    const RHIPresentRect damage[1] = { { 1, 1, 2u, 2u } };
    post_open_verified(&post, 16u, 8u);
    g_fail_post = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, damage, 1u), RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 8u, 8u, damage, 1u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 0);
    ASSERT_EQ(post.saved_damage_count, 0u);
    ASSERT_FALSE(post.saved_full_damage);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 8u, 8u, damage, 1u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 1);
    post_close(&post);
}

TEST(resize_releases_outstanding_buffer_first) {
    RHIVkScreenPost post;
    post_open(&post);
    g_fail_enqueue = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 20u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_events[0], 'E');
    ASSERT_EQ(g_events[1], 'X');
    ASSERT_TRUE(post.outstanding_buffer == NULL);
    post_close(&post);
}

TEST(buffer_creation_failure_is_retried_next_frame) {
    RHIVkScreenPost post;
    post_open(&post);
    g_fail_create = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_FALSE(post.buffers_created);
    ASSERT_EQ(g_dequeue_calls, 0);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_create_calls, 2);
    post_close(&post);
}

TEST(mismatched_native_buffer_size_fails_and_releases) {
    RHIVkScreenPost post;
    post_open_verified(&post, 16u, 8u);
    g_size_mismatch = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(dequeued_count(), 0);
    ASSERT_TRUE(post.outstanding_buffer == NULL);
    post_close(&post);
}

TEST(staging_oom_fails_without_screen_calls_and_recovers) {
    RHIVkScreenPost post;
    post_open(&post);
    g_fail_alloc = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(g_readback_calls, 0);
    ASSERT_EQ(g_dequeue_calls, 0);
    ASSERT_EQ(g_live_allocs, 0);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_live_allocs, 1);
    post_close(&post);
}

TEST(staging_is_reused_and_reallocated_on_resize) {
    RHIVkScreenPost post;
    post_open_verified(&post, 16u, 8u);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_live_allocs, 1);
    g_fail_alloc = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 32u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(g_live_allocs, 0);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 32u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_live_allocs, 1);
    post_close(&post);
}

TEST(readback_timeout_is_an_error_without_screen_calls) {
    RHIVkScreenPost post;
    const RHIPresentRect damage[1] = { { 4, 4, 1u, 1u } };
    post_open_verified(&post, 16u, 8u);
    g_readback_status = RHI_VK_SCREEN_READBACK_TIMEOUT;
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, damage, 1u), RHI_RESULT_ERROR);
    ASSERT_STR_EQ(g_events, "R");
    ASSERT_EQ(post.saved_damage_count, 1u);
    g_readback_status = RHI_VK_SCREEN_READBACK_OK;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    post_close(&post);
}

TEST(readback_device_lost_is_reported) {
    RHIVkScreenPost post;
    post_open_verified(&post, 16u, 8u);
    g_readback_status = RHI_VK_SCREEN_READBACK_DEVICE_LOST;
    events_clear();
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u),
              RHI_RESULT_DEVICE_LOST);
    ASSERT_STR_EQ(g_events, "R");
    ASSERT_EQ(dequeued_count(), 0);
    post_close(&post);
}

TEST(readback_failure_is_an_error) {
    RHIVkScreenPost post;
    post_open(&post);
    g_readback_status = RHI_VK_SCREEN_READBACK_FAILED;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_FALSE(post.verified);
    post_close(&post);
}

TEST(invalid_sizes_are_rejected_without_native_calls) {
    RHIVkScreenPost post;
    post_open(&post);
    ASSERT_EQ(rhi_vk_screen_post_present(NULL, 16u, 8u, NULL, 0u),
              RHI_RESULT_INVALID_ARGUMENT);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 0u, 8u, NULL, 0u),
              RHI_RESULT_INVALID_ARGUMENT);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 0u, NULL, 0u),
              RHI_RESULT_INVALID_ARGUMENT);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, RHI_MAX_DRAWABLE_DIMENSION + 1u, 8u,
                                         NULL, 0u),
              RHI_RESULT_INVALID_ARGUMENT);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 1u),
              RHI_RESULT_INVALID_ARGUMENT);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, (const RHIPresentRect *)&g_ctx,
                                         RHI_VK_SCREEN_POST_MAX_DAMAGE + 1u),
              RHI_RESULT_INVALID_ARGUMENT);
    ASSERT_EQ(g_event_len, 0);
    post_close(&post);
}

TEST(dequeue_would_block_skips_post_and_keeps_damage) {
    RHIVkScreenPost post;
    const RHIPresentRect first[1] = { { 3, 3, 2u, 2u } };
    const RHIPresentRect second[1] = { { 9, 1, 2u, 2u } };
    post_open_verified(&post, 16u, 8u);
    g_fail_dequeue = 1;
    g_dequeue_errno = EWOULDBLOCK;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, first, 1u), RHI_RESULT_OK);
    ASSERT_EQ(post.saved_damage_count, 1u);
    ASSERT_EQ(post.skipped_count, 1u);
    ASSERT_EQ(g_post_calls, 1);
    g_fail_dequeue = 1;
    g_dequeue_errno = EAGAIN;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, second, 1u), RHI_RESULT_OK);
    ASSERT_EQ(post.saved_damage_count, 2u);
    ASSERT_EQ(post.skipped_count, 2u);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 0);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, first, 1u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 1);
    post_close(&post);
}

TEST(dequeue_would_block_merges_saved_damage_into_next_post) {
    RHIVkScreenPost post;
    const RHIPresentRect first[1] = { { 3, 3, 2u, 2u } };
    const RHIPresentRect second[1] = { { 9, 1, 2u, 2u } };
    post_open_verified(&post, 16u, 8u);
    g_fail_dequeue = 1;
    g_dequeue_errno = EWOULDBLOCK;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, first, 1u), RHI_RESULT_OK);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, second, 1u), RHI_RESULT_OK);
    ASSERT_EQ(g_last_post_count, 2);
    ASSERT_EQ(g_last_post_rects[0], 3);
    ASSERT_EQ(g_last_post_rects[4], 9);
    ASSERT_EQ(post.saved_damage_count, 0u);
    post_close(&post);
}

TEST(read_window_failure_skips_verification_without_error) {
    RHIVkScreenPost post;
    post_open(&post);
    g_fail_read = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_FALSE(post.verified);
    ASSERT_EQ(post.verify_attempts, 1u);
    ASSERT_EQ(dequeued_count(), 0);
    ASSERT_EQ(post.post_count, 1u);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_TRUE(post.verified);
    ASSERT_EQ(g_read_calls, 2);
    post_close(&post);
}

TEST(read_window_always_failing_stops_after_capped_attempts) {
    RHIVkScreenPost post;
    post_open(&post);
    g_fail_read = 1000;
    for (int i = 0; i < 10; i++)
        ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_read_calls, RHI_VK_SCREEN_POST_MAX_VERIFY_ATTEMPTS);
    ASSERT_EQ(post.verify_attempts, (u32)RHI_VK_SCREEN_POST_MAX_VERIFY_ATTEMPTS);
    ASSERT_FALSE(post.verified);
    ASSERT_TRUE((g_last_post_flags & SCREEN_EXPLICIT_ENQUEUE) == 0);
    ASSERT_EQ(dequeued_count(), 0);
    post_close(&post);
}

TEST(pixel_mismatch_is_retried_only_up_to_the_cap) {
    RHIVkScreenPost post;
    post_open(&post);
    g_capture_corrupt = true;
    for (int i = 0; i < RHI_VK_SCREEN_POST_MAX_VERIFY_ATTEMPTS; i++)
        ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    ASSERT_EQ(g_read_calls, RHI_VK_SCREEN_POST_MAX_VERIFY_ATTEMPTS);
    ASSERT_FALSE(post.verified);
    post_close(&post);
}

TEST(repeated_identical_failures_log_once) {
    RHIVkScreenPost post;
    post_open_verified(&post, 16u, 8u);
    g_fail_post = 3;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(post.logged_failures, 1u);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(post.logged_failures, 1u);
    g_readback_status = RHI_VK_SCREEN_READBACK_TIMEOUT;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(post.logged_failures, 2u);
    g_readback_status = RHI_VK_SCREEN_READBACK_OK;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_OK);
    g_fail_post = 1;
    ASSERT_EQ(rhi_vk_screen_post_present(&post, 16u, 8u, NULL, 0u), RHI_RESULT_ERROR);
    ASSERT_EQ(post.logged_failures, 3u);
    post_close(&post);
}

TEST_MAIN_BEGIN()
    RUN_TEST(init_rejects_missing_handles_and_ops);
    RUN_TEST(buffers_are_created_lazily_and_destroyed_on_shutdown);
    RUN_TEST(first_frame_is_verified_with_explicit_enqueue);
    RUN_TEST(first_frame_pixel_mismatch_fails_and_releases_buffer);
    RUN_TEST(damage_rects_are_posted_clipped);
    RUN_TEST(failed_post_saves_damage_and_merges_on_next_success);
    RUN_TEST(saved_full_frame_damage_dominates_partial_damage);
    RUN_TEST(damage_overflow_collapses_to_full_frame);
    RUN_TEST(explicit_enqueue_failure_releases_before_next_dequeue);
    RUN_TEST(post_failure_with_enqueue_failure_keeps_buffer_outstanding);
    RUN_TEST(outstanding_buffer_still_stuck_fails_without_dequeue);
    RUN_TEST(dequeue_failure_never_enqueues_and_saves_damage);
    RUN_TEST(resize_recreates_buffers_and_forces_full_frame);
    RUN_TEST(resize_drops_damage_saved_for_the_old_size);
    RUN_TEST(resize_releases_outstanding_buffer_first);
    RUN_TEST(buffer_creation_failure_is_retried_next_frame);
    RUN_TEST(mismatched_native_buffer_size_fails_and_releases);
    RUN_TEST(staging_oom_fails_without_screen_calls_and_recovers);
    RUN_TEST(staging_is_reused_and_reallocated_on_resize);
    RUN_TEST(readback_timeout_is_an_error_without_screen_calls);
    RUN_TEST(readback_device_lost_is_reported);
    RUN_TEST(readback_failure_is_an_error);
    RUN_TEST(invalid_sizes_are_rejected_without_native_calls);
    RUN_TEST(dequeue_would_block_skips_post_and_keeps_damage);
    RUN_TEST(dequeue_would_block_merges_saved_damage_into_next_post);
    RUN_TEST(read_window_failure_skips_verification_without_error);
    RUN_TEST(read_window_always_failing_stops_after_capped_attempts);
    RUN_TEST(pixel_mismatch_is_retried_only_up_to_the_cap);
    RUN_TEST(repeated_identical_failures_log_once);
TEST_MAIN_END()
