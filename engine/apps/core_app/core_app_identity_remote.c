#include "core_app_identity_remote.h"

#include "crypto/break_crypto.h"
#include "platform/time.h"

#include <stdlib.h>
#include <string.h>

#define REMOTE_MAX_WATCHES 8u
#define REMOTE_MAX_OPERATIONS 8u
#define REMOTE_TERMINAL_CAPACITY 1024u
#define REMOTE_SNAPSHOT_INTERVAL 60u
#define REMOTE_RESOLVE_RUN_LIMIT 8u
#define REMOTE_EVENT_BUDGET 8u
#define REMOTE_BACKOFF_INITIAL_MS UINT64_C(250)
#define REMOTE_BACKOFF_MAX_MS UINT64_C(5000)

typedef struct RemoteWatch {
    bool used;
    u8 key_id[8];
    u64 session_id;
    u32 candidate_slot;
} RemoteWatch;

typedef struct RemoteResolveOperation {
    bool used;
    bool in_flight;
    u8 key_id[8];
    u32 candidate_slot;
    u64 generation;
    u64 correlation;
} RemoteResolveOperation;

typedef struct RemoteSnapshotOperation {
    bool in_flight;
    bool force_full;
    u64 generation;
    u64 correlation;
} RemoteSnapshotOperation;

typedef struct RemoteTerminal {
    bool used;
    BreakIdentityDirectoryEpoch epoch;
    u8 key_id[8];
} RemoteTerminal;

struct CoreAppIdentityRemote {
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectoryCache cache;
    RemoteWatch watches[REMOTE_MAX_WATCHES];
    RemoteResolveOperation operations[REMOTE_MAX_OPERATIONS];
    RemoteSnapshotOperation snapshot;
    RemoteTerminal terminals[REMOTE_TERMINAL_CAPACITY];
    u32 terminal_count;
    CoreAppIdentityRemoteStats statistics;
    BreakIdentityDirectoryClockMsFn clock_ms;
    void *clock_user;
    BreakIdentityDirectoryRandomFn random;
    void *random_user;
    u64 generation;
    u64 tick;
    u32 consecutive_resolves;
    bool bootstrapped;
    bool snapshot_due;
    bool content_conflict;
    bool overloaded;
    bool backoff_active;
    u64 retry_not_before_ms;
    u32 backoff_step;
};

static bool remote_bytes_are_zero(const u8 *bytes, usize size)
{
    for (usize i = 0u; i < size; ++i) {
        if (bytes[i] != 0u) return false;
    }
    return true;
}

static bool remote_now(CoreAppIdentityRemote *remote, u64 *out_ms)
{
    if (remote->clock_ms != NULL) return remote->clock_ms(remote->clock_user, out_ms);
    {
        u64 microseconds;
        if (!time_microseconds_checked(&microseconds)) return false;
        *out_ms = microseconds / 1000u;
        return true;
    }
}

static void remote_schedule_backoff(CoreAppIdentityRemote *remote)
{
    u64 delay = REMOTE_BACKOFF_INITIAL_MS;
    u64 jitter = 0u;
    u64 now_ms;
    u8 random_bytes[8];
    bool random_ok;
    if (remote->backoff_active) return;
    for (u32 i = 0u; i < remote->backoff_step && delay < REMOTE_BACKOFF_MAX_MS; ++i) {
        delay *= 2u;
        if (delay > REMOTE_BACKOFF_MAX_MS) delay = REMOTE_BACKOFF_MAX_MS;
    }
    if (remote->backoff_step < 5u) ++remote->backoff_step;
    random_ok = remote->random != NULL
                    ? remote->random(remote->random_user, random_bytes, sizeof(random_bytes))
                    : break_crypto_random(random_bytes, sizeof(random_bytes));
    if (random_ok) {
        for (u32 i = 0u; i < 8u; ++i) jitter |= (u64)random_bytes[i] << (8u * i);
        jitter %= delay / 4u + 1u;
    }
    delay += jitter;
    if (!remote_now(remote, &now_ms)) {
        remote->retry_not_before_ms = 0u;
    } else {
        remote->retry_not_before_ms = now_ms > UINT64_MAX - delay
                                          ? UINT64_MAX
                                          : now_ms + delay;
    }
    remote->backoff_active = true;
}

static void remote_content_conflict(CoreAppIdentityRemote *remote)
{
    if (!remote->content_conflict) ++remote->statistics.content_conflicts;
    remote->content_conflict = true;
}

static RemoteWatch *remote_find_watch(CoreAppIdentityRemote *remote, const u8 key_id[8],
                                      u64 session_id)
{
    for (u32 i = 0u; i < REMOTE_MAX_WATCHES; ++i) {
        RemoteWatch *watch = &remote->watches[i];
        if (watch->used && watch->session_id == session_id &&
            memcmp(watch->key_id, key_id, 8u) == 0) {
            return watch;
        }
    }
    return NULL;
}

static void remote_complete_watch(CoreAppIdentityRemote *remote, const u8 key_id[8],
                                  u64 session_id)
{
    for (u32 i = 0u; i < REMOTE_MAX_WATCHES; ++i) {
        RemoteWatch *watch = &remote->watches[i];
        if (watch->used && watch->session_id == session_id &&
            memcmp(watch->key_id, key_id, 8u) == 0) {
            memset(watch, 0, sizeof(*watch));
        }
    }
}

static RemoteResolveOperation *remote_find_operation(CoreAppIdentityRemote *remote,
                                                     const u8 key_id[8])
{
    for (u32 i = 0u; i < REMOTE_MAX_OPERATIONS; ++i) {
        RemoteResolveOperation *operation = &remote->operations[i];
        if (operation->used && memcmp(operation->key_id, key_id, 8u) == 0) return operation;
    }
    return NULL;
}

static bool remote_has_in_flight(const CoreAppIdentityRemote *remote)
{
    if (remote->snapshot.in_flight) return true;
    for (u32 i = 0u; i < REMOTE_MAX_OPERATIONS; ++i) {
        if (remote->operations[i].used && remote->operations[i].in_flight) return true;
    }
    return false;
}

static const RemoteTerminal *remote_find_terminal(const CoreAppIdentityRemote *remote,
                                                  const u8 key_id[8])
{
    if (!remote->cache.base_valid) return NULL;
    for (u32 i = 0u; i < REMOTE_TERMINAL_CAPACITY; ++i) {
        const RemoteTerminal *terminal = &remote->terminals[i];
        if (terminal->used &&
            memcmp(terminal->epoch.bytes, remote->cache.base.epoch.bytes, 16u) == 0 &&
            memcmp(terminal->key_id, key_id, 8u) == 0) {
            return terminal;
        }
    }
    return NULL;
}

static bool remote_add_terminal(CoreAppIdentityRemote *remote,
                                const BreakIdentityDirectoryResolveResult *result)
{
    u32 free_index = REMOTE_TERMINAL_CAPACITY;
    for (u32 i = 0u; i < REMOTE_TERMINAL_CAPACITY; ++i) {
        RemoteTerminal *terminal = &remote->terminals[i];
        if (terminal->used && memcmp(terminal->epoch.bytes, result->epoch.bytes, 16u) == 0 &&
            memcmp(terminal->key_id, result->key_id, 8u) == 0) {
            return true;
        }
        if (!terminal->used && free_index == REMOTE_TERMINAL_CAPACITY) free_index = i;
    }
    if (free_index == REMOTE_TERMINAL_CAPACITY) return false;
    memset(&remote->terminals[free_index], 0, sizeof(remote->terminals[free_index]));
    remote->terminals[free_index].used = true;
    remote->terminals[free_index].epoch = result->epoch;
    memcpy(remote->terminals[free_index].key_id, result->key_id, 8u);
    ++remote->terminal_count;
    ++remote->statistics.capacity_terminal;
    return true;
}

static void remote_request_snapshot(CoreAppIdentityRemote *remote)
{
    remote->tick = REMOTE_SNAPSHOT_INTERVAL;
    remote->snapshot_due = true;
}

static void remote_reset_in_flight(CoreAppIdentityRemote *remote, u64 generation)
{
    for (u32 i = 0u; i < REMOTE_MAX_OPERATIONS; ++i) {
        RemoteResolveOperation *operation = &remote->operations[i];
        if (operation->used && operation->in_flight && operation->generation == generation) {
            operation->in_flight = false;
            operation->generation = 0u;
            operation->correlation = 0u;
        }
    }
    if (remote->snapshot.in_flight && remote->snapshot.generation == generation) {
        remote->snapshot.in_flight = false;
        remote->snapshot.generation = 0u;
        remote->snapshot.correlation = 0u;
        remote_request_snapshot(remote);
    }
    remote->generation = 0u;
}

static bool remote_handle_resolve(CoreAppIdentityRemote *remote,
                                  const BreakIdentityDirectoryClientEvent *event)
{
    RemoteResolveOperation *operation = NULL;
    const BreakIdentityDirectoryResolveResult *result = &event->value.resolve;
    BreakIdentityDirectoryCacheResult cache_result;
    for (u32 i = 0u; i < REMOTE_MAX_OPERATIONS; ++i) {
        RemoteResolveOperation *candidate = &remote->operations[i];
        if (candidate->used && candidate->in_flight &&
            candidate->generation == event->generation &&
            candidate->correlation == event->correlation) {
            operation = candidate;
            break;
        }
    }
    if (operation == NULL) {
        ++remote->statistics.cache_stale_dropped;
        return false;
    }
    operation->in_flight = false;
    operation->generation = 0u;
    operation->correlation = 0u;
    if (event->result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) return true;
    if (result->status != BREAK_IDENTITY_DIRECTORY_INVALID &&
        memcmp(operation->key_id, result->key_id, 8u) != 0) {
        memset(operation, 0, sizeof(*operation));
        remote_content_conflict(remote);
        return true;
    }
    if (result->status == BREAK_IDENTITY_DIRECTORY_RETRY_LATER ||
        result->status == BREAK_IDENTITY_DIRECTORY_UNCHANGED) {
        remote_schedule_backoff(remote);
        return false;
    }
    if (result->status == BREAK_IDENTITY_DIRECTORY_INVALID) {
        memset(operation, 0, sizeof(*operation));
        remote_content_conflict(remote);
        return true;
    }
    if (result->status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL) {
        if (!remote->cache.base_valid ||
            memcmp(remote->cache.base.epoch.bytes, result->epoch.bytes, 16u) != 0) {
            memset(operation, 0, sizeof(*operation));
            remote_content_conflict(remote);
        } else if (result->revision < remote->cache.base.revision) {
            ++remote->statistics.cache_stale_dropped;
            memset(operation, 0, sizeof(*operation));
            remote_request_snapshot(remote);
        } else if (!remote_add_terminal(remote, result)) {
            memset(operation, 0, sizeof(*operation));
            remote->overloaded = true;
        } else {
            memset(operation, 0, sizeof(*operation));
        }
        return true;
    }
    cache_result = break_identity_directory_cache_apply_resolve(&remote->cache, result);
    if (cache_result == BREAK_IDENTITY_DIRECTORY_CACHE_OK) {
        ++remote->statistics.resolve_ok;
        remote->backoff_step = 0u;
        memset(operation, 0, sizeof(*operation));
    } else if (cache_result == BREAK_IDENTITY_DIRECTORY_CACHE_STALE) {
        ++remote->statistics.cache_stale_dropped;
        memset(operation, 0, sizeof(*operation));
        remote_request_snapshot(remote);
    } else {
        memset(operation, 0, sizeof(*operation));
        remote_content_conflict(remote);
    }
    return true;
}

static bool remote_handle_snapshot(CoreAppIdentityRemote *remote,
                                   const BreakIdentityDirectoryClientEvent *event)
{
    BreakIdentityDirectoryCacheResult cache_result;
    BreakIdentityDirectoryStatus status = event->value.snapshot.status;
    if (!remote->snapshot.in_flight || remote->snapshot.generation != event->generation ||
        remote->snapshot.correlation != event->correlation) {
        ++remote->statistics.cache_stale_dropped;
        return false;
    }
    remote->snapshot.in_flight = false;
    remote->snapshot.generation = 0u;
    remote->snapshot.correlation = 0u;
    if (event->result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) {
        remote_request_snapshot(remote);
        return false;
    }
    cache_result = break_identity_directory_cache_apply_snapshot(
        &remote->cache, status, &event->value.snapshot.snapshot, remote->snapshot.force_full);
    if (cache_result == BREAK_IDENTITY_DIRECTORY_CACHE_OK) {
        if (status == BREAK_IDENTITY_DIRECTORY_OK) {
            ++remote->statistics.snapshots;
        } else if (status == BREAK_IDENTITY_DIRECTORY_UNCHANGED) {
            ++remote->statistics.unchanged;
        } else {
            remote_request_snapshot(remote);
            remote_schedule_backoff(remote);
            return false;
        }
        remote->backoff_step = 0u;
        return true;
    }
    if (cache_result == BREAK_IDENTITY_DIRECTORY_CACHE_STALE) {
        ++remote->statistics.cache_stale_dropped;
        remote_request_snapshot(remote);
    } else {
        remote_content_conflict(remote);
    }
    return true;
}

static bool remote_send_resolve(CoreAppIdentityRemote *remote)
{
    for (u32 i = 0u; i < REMOTE_MAX_OPERATIONS; ++i) {
        RemoteResolveOperation *operation = &remote->operations[i];
        u64 correlation = 0u;
        if (!operation->used || operation->in_flight) continue;
        if (remote->generation == 0u ||
            !break_identity_directory_client_send_resolve(
                remote->client, operation->key_id, operation->candidate_slot, &correlation)) {
            return false;
        }
        operation->in_flight = true;
        operation->generation = remote->generation;
        operation->correlation = correlation;
        ++remote->consecutive_resolves;
        return true;
    }
    return false;
}

static bool remote_send_snapshot(CoreAppIdentityRemote *remote)
{
    BreakIdentityDirectorySnapshotRequest request;
    u64 correlation = 0u;
    break_identity_directory_cache_make_snapshot_request(&remote->cache, &request);
    if (remote->generation == 0u ||
        !break_identity_directory_client_send_snapshot(remote->client, &request, &correlation)) {
        return false;
    }
    remote->snapshot.in_flight = true;
    remote->snapshot.force_full = request.force_full;
    remote->snapshot.generation = remote->generation;
    remote->snapshot.correlation = correlation;
    remote->snapshot_due = false;
    remote->tick = 0u;
    remote->consecutive_resolves = 0u;
    return true;
}

CoreAppIdentityRemote *core_app_identity_remote_create(
    const BreakIdentityDirectoryClientConfig *config)
{
    CoreAppIdentityRemote *remote;
    if (config == NULL) return NULL;
    remote = calloc(1u, sizeof(*remote));
    if (remote == NULL) return NULL;
    break_identity_directory_cache_init(&remote->cache);
    remote->clock_ms = config->clock_ms;
    remote->clock_user = config->clock_user;
    remote->random = config->random;
    remote->random_user = config->random_user;
    remote->client = break_identity_directory_client_create(config);
    if (remote->client == NULL) {
        free(remote);
        return NULL;
    }
    return remote;
}

void core_app_identity_remote_destroy(CoreAppIdentityRemote *remote)
{
    if (remote == NULL) return;
    break_identity_directory_client_destroy(remote->client);
    free(remote);
}

BreakIdentityDirectoryClientResult core_app_identity_remote_bootstrap(
    CoreAppIdentityRemote *remote)
{
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectoryClientResult result;
    BreakIdentityDirectoryCacheResult cache_result;
    if (remote == NULL || remote->bootstrapped || remote->content_conflict || remote->overloaded) {
        return BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID;
    }
    result = break_identity_directory_client_bootstrap(remote->client, &snapshot);
    if (result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) return result;
    cache_result = break_identity_directory_cache_bootstrap(&remote->cache, &snapshot);
    if (cache_result != BREAK_IDENTITY_DIRECTORY_CACHE_OK) {
        if (cache_result == BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT) {
            remote_content_conflict(remote);
        }
        return BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED;
    }
    remote->bootstrapped = true;
    ++remote->statistics.snapshots;
    return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
}

void core_app_identity_remote_step(CoreAppIdentityRemote *remote)
{
    bool defer_send = false;
    if (remote == NULL) return;
    if (remote->tick < REMOTE_SNAPSHOT_INTERVAL) ++remote->tick;
    if (remote->tick >= REMOTE_SNAPSHOT_INTERVAL) remote->snapshot_due = true;
    if (remote->content_conflict || remote->overloaded || !remote->bootstrapped) return;
    if (remote->backoff_active) {
        u64 now_ms;
        if (remote_now(remote, &now_ms)) {
            if (now_ms < remote->retry_not_before_ms) return;
            remote->backoff_active = false;
        } else {
            remote->backoff_active = false;
        }
    }
    (void)break_identity_directory_client_step(remote->client);
    for (u32 budget = 0u; budget < REMOTE_EVENT_BUDGET; ++budget) {
        BreakIdentityDirectoryClientEvent event;
        if (!break_identity_directory_client_poll_event(remote->client, &event)) break;
        if (event.type == BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_READY) {
            remote->generation = event.generation;
            remote->backoff_active = false;
            remote->backoff_step = 0u;
        } else if (event.type == BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE) {
            if (!remote_handle_resolve(remote, &event)) defer_send = true;
        } else if (event.type == BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_SNAPSHOT) {
            if (!remote_handle_snapshot(remote, &event)) defer_send = true;
        } else if (event.type == BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED) {
            remote_reset_in_flight(remote, event.generation);
            remote_schedule_backoff(remote);
            defer_send = true;
        }
    }
    if (defer_send || remote->content_conflict || remote->overloaded ||
        remote->backoff_active || remote_has_in_flight(remote)) {
        return;
    }
    if (remote->snapshot_due && remote->consecutive_resolves >= REMOTE_RESOLVE_RUN_LIMIT) {
        (void)remote_send_snapshot(remote);
        return;
    }
    if (break_identity_directory_cache_overlay_count(&remote->cache) <
            BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS &&
        remote_send_resolve(remote)) {
        return;
    }
    if (remote->snapshot_due) (void)remote_send_snapshot(remote);
}

CoreAppIdentityRemoteResolution core_app_identity_remote_resolve(
    CoreAppIdentityRemote *remote, const u8 key_id[8], u32 candidate_slot,
    u64 session_id, u32 *out_preferred_slot)
{
    RemoteWatch *watch;
    RemoteResolveOperation *operation;
    u32 preferred;
    u32 free_watch = REMOTE_MAX_WATCHES;
    u32 free_operation = REMOTE_MAX_OPERATIONS;
    bool new_watch = false;
    if (remote == NULL || key_id == NULL || session_id == 0u || candidate_slot >= 8u ||
        remote_bytes_are_zero(key_id, 8u)) {
        return CORE_APP_IDENTITY_REMOTE_OVERLOAD;
    }
    if (break_identity_directory_cache_lookup(&remote->cache, key_id, &preferred)) {
        remote_complete_watch(remote, key_id, session_id);
        if (out_preferred_slot != NULL) *out_preferred_slot = preferred;
        return CORE_APP_IDENTITY_REMOTE_OK;
    }
    if (remote_find_terminal(remote, key_id) != NULL) {
        remote_complete_watch(remote, key_id, session_id);
        return CORE_APP_IDENTITY_REMOTE_CAPACITY_FULL;
    }
    if (remote->content_conflict) return CORE_APP_IDENTITY_REMOTE_CONTENT_CONFLICT;
    if (remote->overloaded) return CORE_APP_IDENTITY_REMOTE_OVERLOAD;
    watch = remote_find_watch(remote, key_id, session_id);
    if (watch == NULL) {
        for (u32 i = 0u; i < REMOTE_MAX_WATCHES; ++i) {
            if (!remote->watches[i].used) {
                free_watch = i;
                break;
            }
        }
        if (free_watch == REMOTE_MAX_WATCHES) return CORE_APP_IDENTITY_REMOTE_OVERLOAD;
        watch = &remote->watches[free_watch];
        memset(watch, 0, sizeof(*watch));
        watch->used = true;
        memcpy(watch->key_id, key_id, 8u);
        watch->session_id = session_id;
        watch->candidate_slot = candidate_slot;
        new_watch = true;
    }
    operation = remote_find_operation(remote, key_id);
    if (operation == NULL) {
        for (u32 i = 0u; i < REMOTE_MAX_OPERATIONS; ++i) {
            if (!remote->operations[i].used) {
                free_operation = i;
                break;
            }
        }
        if (free_operation == REMOTE_MAX_OPERATIONS) {
            if (new_watch) memset(watch, 0, sizeof(*watch));
            return CORE_APP_IDENTITY_REMOTE_OVERLOAD;
        }
        operation = &remote->operations[free_operation];
        memset(operation, 0, sizeof(*operation));
        operation->used = true;
        memcpy(operation->key_id, key_id, 8u);
        operation->candidate_slot = watch->candidate_slot;
    }
    ++remote->statistics.pending;
    return CORE_APP_IDENTITY_REMOTE_PENDING;
}

void core_app_identity_remote_cancel(CoreAppIdentityRemote *remote, const u8 key_id[8],
                                     u64 session_id)
{
    if (remote == NULL || key_id == NULL) return;
    remote_complete_watch(remote, key_id, session_id);
}

bool core_app_identity_remote_lookup(const CoreAppIdentityRemote *remote, const u8 key_id[8],
                                     u32 *out_preferred_slot)
{
    return remote != NULL &&
           break_identity_directory_cache_lookup(&remote->cache, key_id, out_preferred_slot);
}

CoreAppIdentityRemoteStats core_app_identity_remote_stats(const CoreAppIdentityRemote *remote)
{
    CoreAppIdentityRemoteStats statistics;
    memset(&statistics, 0, sizeof(statistics));
    if (remote != NULL) {
        statistics = remote->statistics;
        statistics.client = break_identity_directory_client_stats(remote->client);
    }
    return statistics;
}

#ifdef CORE_APP_IDENTITY_REMOTE_TESTING
void core_app_identity_remote_view_for_test(const CoreAppIdentityRemote *remote,
                                            CoreAppIdentityRemoteTestView *out_view)
{
    if (out_view == NULL) return;
    memset(out_view, 0, sizeof(*out_view));
    if (remote == NULL) return;
    for (u32 i = 0u; i < REMOTE_MAX_WATCHES; ++i) {
        out_view->watches[i].used = remote->watches[i].used;
        memcpy(out_view->watches[i].key_id, remote->watches[i].key_id, 8u);
        out_view->watches[i].candidate_slot = remote->watches[i].candidate_slot;
        out_view->watches[i].session_id = remote->watches[i].session_id;
        if (remote->watches[i].used) ++out_view->watch_count;
    }
    for (u32 i = 0u; i < REMOTE_MAX_OPERATIONS; ++i) {
        out_view->operations[i].used = remote->operations[i].used;
        out_view->operations[i].in_flight = remote->operations[i].in_flight;
        memcpy(out_view->operations[i].key_id, remote->operations[i].key_id, 8u);
        out_view->operations[i].candidate_slot = remote->operations[i].candidate_slot;
        out_view->operations[i].generation = remote->operations[i].generation;
        out_view->operations[i].correlation = remote->operations[i].correlation;
        if (remote->operations[i].used) ++out_view->operation_count;
    }
    out_view->terminal_count = remote->terminal_count;
    out_view->tick = remote->tick;
    out_view->consecutive_resolves = remote->consecutive_resolves;
    out_view->snapshot_due = remote->snapshot_due;
    out_view->snapshot_in_flight = remote->snapshot.in_flight;
    out_view->snapshot_force_full = remote->snapshot.force_full;
    out_view->snapshot_generation = remote->snapshot.generation;
    out_view->snapshot_correlation = remote->snapshot.correlation;
    out_view->content_conflict = remote->content_conflict;
    out_view->overloaded = remote->overloaded;
    out_view->backoff_active = remote->backoff_active;
    out_view->retry_not_before_ms = remote->retry_not_before_ms;
}

BreakIdentityDirectoryClient *core_app_identity_remote_client_for_test(
    CoreAppIdentityRemote *remote)
{
    return remote != NULL ? remote->client : NULL;
}

BreakIdentityDirectoryCache *core_app_identity_remote_cache_for_test(
    CoreAppIdentityRemote *remote)
{
    return remote != NULL ? &remote->cache : NULL;
}
#endif
