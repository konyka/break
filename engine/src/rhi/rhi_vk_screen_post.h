#pragma once
#include <core/types.h>
#include <rhi/rhi.h>
#include <rhi/rhi_vk_present_recovery.h>

/* QNX P8：Vulkan 图像 CPU readback 后 post 到 Screen 窗口（仅
 * BREAK_VK_HEADLESS_SURFACE=1 + BREAK_VK_SCREEN_POST=1）。兼容/正确性
 * 路径，不代表硬件性能。实现只在 ENGINE_PLATFORM_QNX + ENGINE_QNX_SCREEN
 * 下编译；句柄以 void * 保存，本头不依赖 <screen/screen.h>。
 *
 * readback 写入紧密排列的 width*height*4 字节，字节序与 Screen 窗口缓冲
 * 一致（SCREEN_FORMAT_RGBA8888 在小端内存中为 B,G,R,A）；等待必须有界，
 * 超时返回 TIMEOUT 而不是阻塞。alloc/release 可注入以测试 OOM。 */
typedef RHIVkScreenReadbackStatus (*RHIVkScreenReadbackFn)(void *user, u8 *pixels,
                                                           u32 width, u32 height);

typedef struct {
    RHIVkScreenReadbackFn readback;
    void *(*alloc)(usize bytes);
    void (*release)(void *ptr);
    void *user;
} RHIVkScreenPostOps;

#define RHI_VK_SCREEN_POST_BUFFER_COUNT 2
#define RHI_VK_SCREEN_POST_MAX_DAMAGE RHI_MAX_PRESENT_DAMAGE_RECTS
#define RHI_VK_SCREEN_POST_MAX_VERIFY_ATTEMPTS 3

typedef struct {
    void *window;
    void *context;
    RHIVkScreenPostOps ops;
    bool buffers_created;
    u32 width;
    u32 height;
    u8 *staging;
    usize staging_bytes;
    u64 post_count;
    /* 首帧（及其后直到一次完整成功）以 SCREEN_EXPLICIT_ENQUEUE post，
     * 经 screen_read_window 读回逐字节比较后再归还 buffer。 */
    bool verified;
    u32 verify_attempts;
    /* SCREEN_DONT_BLOCK dequeue found no free buffer: post skipped, damage kept. */
    u64 skipped_count;
    /* 失败日志只在失败阶段变化时打印一次（恢复成功后复位）。 */
    const char *last_failed_stage;
    u32 logged_failures;
    /* 未确认显示的 damage（x,y,w,h），下一次成功 post 时与本帧合并。 */
    i32 saved_damage[RHI_VK_SCREEN_POST_MAX_DAMAGE][4];
    u32 saved_damage_count;
    bool saved_full_damage;
    /* 以 SCREEN_EXPLICIT_ENQUEUE post 或 post 失败后未能归还的 buffer；
     * 下一次 dequeue 之前先 screen_enqueue_render_buffer 归还。 */
    void *outstanding_buffer;
} RHIVkScreenPost;

bool rhi_vk_screen_post_init(RHIVkScreenPost *post, void *window, void *context,
                             const RHIVkScreenPostOps *ops);
void rhi_vk_screen_post_shutdown(RHIVkScreenPost *post);
/* damage 为左上原点的 drawable 像素矩形；count == 0 表示整帧。返回
 * RHI_RESULT_OK、RHI_RESULT_ERROR、RHI_RESULT_DEVICE_LOST 或
 * RHI_RESULT_INVALID_ARGUMENT；失败时保存 damage 供下一帧合并。 */
RHIResult rhi_vk_screen_post_present(RHIVkScreenPost *post, u32 width, u32 height,
                                     const RHIPresentRect *damage, u32 damage_count);
