#pragma once

#include <core/types.h>

/* Synchronous system event dispatcher (design:
 * docs/superpowers/specs/2026-12-06-system-events-design.md). Owner-thread
 * only, no locks, no allocation after create. Listeners run in registration
 * order. A callback may remove any listener (a removed listener is not called
 * again, even later in the same dispatch), add listeners (they receive the
 * next dispatch) and dispatch again up to BREAK_SYSTEM_EVENT_MAX_DEPTH levels;
 * it must not destroy the dispatcher. Cross-thread delivery belongs to
 * runtime_bus. */

#define BREAK_SYSTEM_EVENT_MAX_LISTENERS 32u
#define BREAK_SYSTEM_EVENT_MAX_DEPTH 4u

typedef enum BreakSystemEvent {
    BREAK_SYSTEM_EVENT_FOCUS_CHANGED = 1, /* a: 1 focused, 0 not */
    BREAK_SYSTEM_EVENT_RESIZE,            /* a: width, b: height */
    BREAK_SYSTEM_EVENT_LEVEL_LOAD_START,  /* a: generation the load will use */
    BREAK_SYSTEM_EVENT_LEVEL_LOAD_END,    /* a: generation, b: 1 loaded, 0 failed */
    BREAK_SYSTEM_EVENT_LEVEL_UNLOAD,      /* a: generation about to be destroyed */
    BREAK_SYSTEM_EVENT_LEVEL_POST_UNLOAD, /* a: generation that was destroyed */
    BREAK_SYSTEM_EVENT_LANGUAGE_CHANGED,  /* a: language number */
    BREAK_SYSTEM_EVENT_SHUTDOWN,
    BREAK_SYSTEM_EVENT_USER = 0x1000      /* 0x1000..0xFFFF belong to callers */
} BreakSystemEvent;

#define BREAK_SYSTEM_EVENT_USER_LAST 0xFFFFu

typedef struct BreakSystemEventDispatcher BreakSystemEventDispatcher;
typedef u32 BreakSystemEventListenerId; /* 0 is invalid */
typedef void (*BreakSystemEventFn)(u32 event, u64 a, u64 b, void *user);

BreakSystemEventDispatcher *break_system_event_dispatcher_create(void);
void break_system_event_dispatcher_destroy(BreakSystemEventDispatcher *dispatcher);

/* Returns 0 for a NULL dispatcher or fn, a (fn, user) pair that is already
 * registered, or a full table. Ids come from a per-dispatcher counter and are
 * never reused; after 2^32 - 1 registrations every later call returns 0. */
BreakSystemEventListenerId break_system_event_add_listener(
    BreakSystemEventDispatcher *dispatcher, BreakSystemEventFn fn, void *user);
/* False for an unknown or already removed id. */
bool break_system_event_remove_listener(BreakSystemEventDispatcher *dispatcher,
                                        BreakSystemEventListenerId id);
/* Live listeners; 0 for NULL. */
u32 break_system_event_listener_count(const BreakSystemEventDispatcher *dispatcher);

/* Calls every live listener and returns how many were called. Events outside
 * 1..SHUTDOWN and USER..USER_LAST, and dispatches nested deeper than
 * BREAK_SYSTEM_EVENT_MAX_DEPTH, call nobody, return 0 and count as dropped. */
u32 break_system_event_dispatch(BreakSystemEventDispatcher *dispatcher, u32 event, u64 a,
                                u64 b);
u64 break_system_event_dropped(const BreakSystemEventDispatcher *dispatcher);

/* "focus_changed", "level_load_start", ...; "user" for the USER range and
 * "unknown" for anything else. Never NULL. */
const char *break_system_event_name(u32 event);
