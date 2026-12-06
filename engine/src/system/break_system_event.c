#include "system/break_system_event.h"

#include <stdlib.h>

typedef struct SystemEventListener {
    BreakSystemEventListenerId id;
    BreakSystemEventFn fn;
    void *user;
} SystemEventListener;

struct BreakSystemEventDispatcher {
    SystemEventListener listeners[BREAK_SYSTEM_EVENT_MAX_LISTENERS];
    u32 count;
    u32 next_id;
    u32 depth;
    u64 dropped;
};

BreakSystemEventDispatcher *break_system_event_dispatcher_create(void) {
    BreakSystemEventDispatcher *dispatcher =
        (BreakSystemEventDispatcher *)calloc(1u, sizeof(*dispatcher));
    if (dispatcher != NULL) dispatcher->next_id = 1u;
    return dispatcher;
}

void break_system_event_dispatcher_destroy(BreakSystemEventDispatcher *dispatcher) {
    free(dispatcher);
}

static SystemEventListener *system_event_find(BreakSystemEventDispatcher *dispatcher,
                                              BreakSystemEventListenerId id) {
    for (u32 i = 0u; i < dispatcher->count; ++i) {
        if (dispatcher->listeners[i].id == id) return &dispatcher->listeners[i];
    }
    return NULL;
}

BreakSystemEventListenerId break_system_event_add_listener(
    BreakSystemEventDispatcher *dispatcher, BreakSystemEventFn fn, void *user) {
    if (dispatcher == NULL || fn == NULL || dispatcher->next_id == 0u) return 0u;
    for (u32 i = 0u; i < dispatcher->count; ++i) {
        const SystemEventListener *listener = &dispatcher->listeners[i];
        if (listener->fn == fn && listener->user == user) return 0u;
    }
    if (dispatcher->count == BREAK_SYSTEM_EVENT_MAX_LISTENERS) return 0u;
    SystemEventListener *slot = &dispatcher->listeners[dispatcher->count++];
    slot->id = dispatcher->next_id++;
    slot->fn = fn;
    slot->user = user;
    return slot->id;
}

bool break_system_event_remove_listener(BreakSystemEventDispatcher *dispatcher,
                                        BreakSystemEventListenerId id) {
    if (dispatcher == NULL || id == 0u) return false;
    for (u32 i = 0u; i < dispatcher->count; ++i) {
        if (dispatcher->listeners[i].id == id) {
            for (u32 j = i + 1u; j < dispatcher->count; ++j) {
                dispatcher->listeners[j - 1u] = dispatcher->listeners[j];
            }
            dispatcher->count--;
            return true;
        }
    }
    return false;
}

u32 break_system_event_listener_count(const BreakSystemEventDispatcher *dispatcher) {
    return dispatcher != NULL ? dispatcher->count : 0u;
}

static bool event_is_valid(u32 event) {
    return (event >= (u32)BREAK_SYSTEM_EVENT_FOCUS_CHANGED &&
            event <= (u32)BREAK_SYSTEM_EVENT_SHUTDOWN) ||
           (event >= (u32)BREAK_SYSTEM_EVENT_USER && event <= BREAK_SYSTEM_EVENT_USER_LAST);
}

u32 break_system_event_dispatch(BreakSystemEventDispatcher *dispatcher, u32 event, u64 a,
                                u64 b) {
    if (dispatcher == NULL) return 0u;
    if (!event_is_valid(event) || dispatcher->depth >= BREAK_SYSTEM_EVENT_MAX_DEPTH) {
        dispatcher->dropped++;
        return 0u;
    }
    /* Iterate over the ids present at entry and look each one up again before
     * calling it: removals during the dispatch shift the table and are then
     * simply not found, and listeners added during it are not in the list. */
    BreakSystemEventListenerId ids[BREAK_SYSTEM_EVENT_MAX_LISTENERS];
    u32 id_count = dispatcher->count;
    for (u32 i = 0u; i < id_count; ++i) ids[i] = dispatcher->listeners[i].id;
    dispatcher->depth++;
    u32 called = 0u;
    for (u32 i = 0u; i < id_count; ++i) {
        const SystemEventListener *slot = system_event_find(dispatcher, ids[i]);
        if (slot == NULL) continue;
        BreakSystemEventFn fn = slot->fn;
        void *user = slot->user;
        fn(event, a, b, user);
        called++;
    }
    dispatcher->depth--;
    return called;
}

u64 break_system_event_dropped(const BreakSystemEventDispatcher *dispatcher) {
    return dispatcher != NULL ? dispatcher->dropped : 0u;
}

const char *break_system_event_name(u32 event) {
    switch (event) {
    case BREAK_SYSTEM_EVENT_FOCUS_CHANGED: return "focus_changed";
    case BREAK_SYSTEM_EVENT_RESIZE: return "resize";
    case BREAK_SYSTEM_EVENT_LEVEL_LOAD_START: return "level_load_start";
    case BREAK_SYSTEM_EVENT_LEVEL_LOAD_END: return "level_load_end";
    case BREAK_SYSTEM_EVENT_LEVEL_UNLOAD: return "level_unload";
    case BREAK_SYSTEM_EVENT_LEVEL_POST_UNLOAD: return "level_post_unload";
    case BREAK_SYSTEM_EVENT_LANGUAGE_CHANGED: return "language_changed";
    case BREAK_SYSTEM_EVENT_SHUTDOWN: return "shutdown";
    default: break;
    }
    if (event >= (u32)BREAK_SYSTEM_EVENT_USER && event <= BREAK_SYSTEM_EVENT_USER_LAST) {
        return "user";
    }
    return "unknown";
}
