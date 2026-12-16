#include <rhi/rhi_backend_internal.h>

static _Thread_local unsigned char g_rhi_thread_token;
_Thread_local RHIDevice *g_rhi_frame_device;
_Thread_local bool g_rhi_frame_owner_preclaimed;
static _Thread_local bool g_rhi_destroy_owner_preclaimed;
static _Thread_local RHIDevice *g_rhi_destroy_owner_device;
static _Thread_local bool g_rhi_control_owner_preclaimed;
static _Thread_local RHIDevice *g_rhi_control_owner_device;

#define RHI_FRAME_OWNER_DESTROYING ((uintptr_t)1u)
#define RHI_FRAME_OWNER_CONTROLLING ((uintptr_t)2u)

static uintptr_t rhi_thread_owner_token(void) {
    return (uintptr_t)&g_rhi_thread_token;
}

bool rhi_frame_owner_try_acquire(RHIDevice *dev) {
    uintptr_t expected = 0u;
    if (dev == NULL || g_rhi_frame_device != NULL) return false;
    if (!atomic_compare_exchange_strong_explicit(
        &dev->frame_owner, &expected, rhi_thread_owner_token(),
        memory_order_acquire, memory_order_relaxed)) return false;
    g_rhi_frame_device = dev;
    return true;
}

bool rhi_frame_owner_begin_destroy(RHIDevice *dev) {
    uintptr_t expected = 0u;
    if (g_rhi_destroy_owner_preclaimed && g_rhi_destroy_owner_device == dev) {
        g_rhi_destroy_owner_preclaimed = false;
        g_rhi_destroy_owner_device = NULL;
        return true;
    }
    if (dev == NULL || g_rhi_frame_device == dev) {
        if (g_rhi_destroy_owner_device == dev) {
            g_rhi_destroy_owner_preclaimed = false;
            g_rhi_destroy_owner_device = NULL;
        }
        return false;
    }
    return atomic_compare_exchange_strong_explicit(
        &dev->frame_owner, &expected, RHI_FRAME_OWNER_DESTROYING,
        memory_order_acquire, memory_order_relaxed);
}

bool rhi_frame_owner_preclaim_destroy(RHIDevice *dev) {
    if (!rhi_frame_owner_begin_destroy(dev)) {
        if (g_rhi_destroy_owner_device == dev) {
            g_rhi_destroy_owner_preclaimed = false;
            g_rhi_destroy_owner_device = NULL;
        }
        return false;
    }
    g_rhi_destroy_owner_preclaimed = true;
    g_rhi_destroy_owner_device = dev;
    return true;
}

bool rhi_device_control_try_acquire(RHIDevice *dev) {
    uintptr_t expected = 0u;
    if (g_rhi_control_owner_preclaimed && g_rhi_control_owner_device == dev) {
        g_rhi_control_owner_preclaimed = false;
        g_rhi_control_owner_device = NULL;
        return true;
    }
    if (dev == NULL) return false;
    return atomic_compare_exchange_strong_explicit(
        &dev->frame_owner, &expected, RHI_FRAME_OWNER_CONTROLLING,
        memory_order_acquire, memory_order_relaxed);
}

bool rhi_device_control_preclaim(RHIDevice *dev) {
    if (!rhi_device_control_try_acquire(dev)) return false;
    g_rhi_control_owner_preclaimed = true;
    g_rhi_control_owner_device = dev;
    return true;
}

void rhi_device_control_release(RHIDevice *dev) {
    uintptr_t expected = RHI_FRAME_OWNER_CONTROLLING;
    if (dev == NULL) return;
    (void)atomic_compare_exchange_strong_explicit(
        &dev->frame_owner, &expected, 0u, memory_order_release,
        memory_order_relaxed);
    if (g_rhi_control_owner_device == dev) {
        g_rhi_control_owner_preclaimed = false;
        g_rhi_control_owner_device = NULL;
    }
}

void rhi_frame_owner_clear_preclaims(RHIDevice *dev) {
    uintptr_t expected;
    /* destroy 预声明已把 frame_owner 推到 DESTROYING：回滚必须连同原子
     * 状态一起复位，否则被门控拒绝的销毁会让设备永久卡在 DESTROYING，
     * 之后的 destroy_ex 永远 BUSY。 */
    expected = RHI_FRAME_OWNER_DESTROYING;
    (void)atomic_compare_exchange_strong_explicit(
        &dev->frame_owner, &expected, 0u, memory_order_acq_rel,
        memory_order_relaxed);
    if (g_rhi_destroy_owner_device == dev) {
        g_rhi_destroy_owner_preclaimed = false;
        g_rhi_destroy_owner_device = NULL;
    }
    if (g_rhi_control_owner_device == dev) {
        g_rhi_control_owner_preclaimed = false;
        g_rhi_control_owner_device = NULL;
    }
}

bool rhi_frame_owner_is_current(const RHIDevice *dev) {
    return dev != NULL && g_rhi_frame_device == dev &&
           atomic_load_explicit(&dev->frame_owner, memory_order_acquire) ==
               rhi_thread_owner_token();
}

bool rhi_device_frame_active(const RHIDevice *dev) {
    return dev != NULL &&
           atomic_load_explicit(&dev->frame_owner, memory_order_acquire) != 0u;
}

void rhi_frame_owner_release(RHIDevice *dev) {
    uintptr_t expected;
    if (dev == NULL) return;
    expected = rhi_thread_owner_token();
    if (atomic_compare_exchange_strong_explicit(
            &dev->frame_owner, &expected, 0u, memory_order_release,
            memory_order_relaxed) && g_rhi_frame_device == dev) {
        g_rhi_frame_device = NULL;
        g_rhi_frame_owner_preclaimed = false;
    }
}

bool rhi_frame_owner_begin_backend(RHIDevice *dev) {
    if (g_rhi_frame_owner_preclaimed) {
        g_rhi_frame_owner_preclaimed = false;
        return rhi_frame_owner_is_current(dev);
    }
    return rhi_frame_owner_try_acquire(dev);
}
