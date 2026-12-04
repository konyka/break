#include "test_framework.h"
#include <asset/async_loader.h>
#include <asset/vfs.h>
#include <asset/async_loader_private.h>

#include <stdatomic.h>

#if defined(ENGINE_PLATFORM_WINDOWS)
static u64 test_now_us(void) {
    static LARGE_INTEGER frequency = {0};
    LARGE_INTEGER counter;
    if (frequency.QuadPart == 0) QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    u64 c = (u64)counter.QuadPart;
    u64 f = (u64)frequency.QuadPart;
    return (c / f) * 1000000ULL + ((c % f) * 1000000ULL) / f;
}
#else
#include <time.h>
static u64 test_now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000000ULL + (u64)ts.tv_nsec / 1000ULL;
}
#endif

#define TEST_WAIT_BUDGET_US 10000000ULL
#define TEST_REQUEST_COUNT 1024u

typedef struct {
    VFS vfs;
    AsyncMutex lock;
    AsyncCond cond;
    bool gate_entered;
    bool gate_released;
} FakeVfs;

static void fake_vfs_init(FakeVfs *fake) {
    memset(fake, 0, sizeof(*fake));
    async_mutex_init(&fake->lock);
    async_cond_init(&fake->cond);
}

static void fake_vfs_destroy(FakeVfs *fake) {
    async_cond_destroy(&fake->cond);
    async_mutex_destroy(&fake->lock);
}

VFSFile *vfs_open(VFS *vfs, const char *path) {
    (void)vfs;
    (void)path;
    return NULL;
}

void vfs_close(VFSFile *file) {
    (void)file;
}

u8 *vfs_read_all(VFS *vfs, const char *path, usize *out_size) {
    FakeVfs *fake = (FakeVfs *)vfs;
    if (out_size) *out_size = 0;

    if (strcmp(path, "gate") == 0) {
        async_mutex_lock(&fake->lock);
        fake->gate_entered = true;
        async_cond_broadcast(&fake->cond);
        while (!fake->gate_released) {
            async_cond_wait(&fake->cond, &fake->lock);
        }
        async_mutex_unlock(&fake->lock);
    }

    u8 *data = (u8 *)malloc(1u);
    if (data) {
        data[0] = 0x5au;
        if (out_size) *out_size = 1u;
    }
    return data;
}

static bool wait_until_gate_entered(FakeVfs *fake) {
    u64 deadline = test_now_us() + TEST_WAIT_BUDGET_US;
    bool entered = false;
    for (;;) {
        async_mutex_lock(&fake->lock);
        entered = fake->gate_entered;
        async_mutex_unlock(&fake->lock);
        if (entered || test_now_us() >= deadline) break;
        platform_thread_yield();
    }
    return entered;
}

static _Atomic u32 g_callback_count;

static void capacity_callback(void *user_data, void *data, u32 size) {
    (void)user_data;
    (void)size;
    atomic_fetch_add_explicit(&g_callback_count, 1u, memory_order_relaxed);
    free(data);
}

static bool release_gate_and_drain_before_assert(FakeVfs *fake, u32 accepted) {
    async_mutex_lock(&fake->lock);
    fake->gate_released = true;
    async_cond_broadcast(&fake->cond);
    async_mutex_unlock(&fake->lock);

    u64 deadline = test_now_us() + TEST_WAIT_BUDGET_US;
    for (;;) {
        async_loader_tick();
        if (atomic_load_explicit(&g_callback_count, memory_order_relaxed) >= accepted &&
            async_loader_pending_count() == 0u) {
            return true;
        }
        if (test_now_us() >= deadline) return false;
        platform_thread_yield();
    }
}

static bool all_ids_nonzero_and_unique(const u64 *ids, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        if (ids[i] == 0u) return false;
        for (u32 j = i + 1u; j < count; ++j) {
            if (ids[i] == ids[j]) return false;
        }
    }
    return true;
}

TEST(async_loader_request_heap_accepts_every_request_slot) {
    FakeVfs fake;
    fake_vfs_init(&fake);
    atomic_store_explicit(&g_callback_count, 0u, memory_order_relaxed);

    u64 ids[TEST_REQUEST_COUNT] = {0};
    u32 contexts[TEST_REQUEST_COUNT] = {0};
    u32 accepted = 0u;
    bool gate_entered = false;
    bool drained = false;
    bool initialized = async_loader_init(1u, &fake.vfs);

    if (initialized) {
        u64 gate_id = async_loader_request("gate", capacity_callback, &contexts[0]);
        if (gate_id != 0u) ids[accepted++] = gate_id;

        gate_entered = wait_until_gate_entered(&fake);
        if (gate_entered) {
            for (u32 i = 0; i < 1023u; ++i) {
                u64 id = async_loader_request("payload", capacity_callback, &contexts[i + 1u]);
                if (id != 0u) ids[accepted++] = id;
            }
        }
        drained = release_gate_and_drain_before_assert(&fake, accepted);
    } else {
        async_mutex_lock(&fake.lock);
        fake.gate_released = true;
        async_cond_broadcast(&fake.cond);
        async_mutex_unlock(&fake.lock);
    }

    async_loader_shutdown();
    u32 callback_count = atomic_load_explicit(&g_callback_count, memory_order_relaxed);
    u32 pending = async_loader_pending_count();
    bool ids_valid = all_ids_nonzero_and_unique(ids, accepted);
    fake_vfs_destroy(&fake);

    printf("\n  heap capacity: gate=%d accepted=%u callbacks=%u pending=%u drained=%d\n",
           gate_entered ? 1 : 0, accepted, callback_count, pending, drained ? 1 : 0);
    ASSERT_TRUE(initialized);
    ASSERT_TRUE(gate_entered);
    ASSERT_TRUE(drained);
    ASSERT_EQ(accepted, 1024u);
    ASSERT_TRUE(ids_valid);
    ASSERT_EQ(callback_count, accepted);
    ASSERT_EQ(pending, 0u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(async_loader_request_heap_accepts_every_request_slot);
TEST_MAIN_END()
