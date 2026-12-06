#include "test_framework.h"

#include <system/break_system_event.h>

#include <string.h>

typedef struct Call {
    u32 listener;
    u32 event;
    u64 a;
    u64 b;
} Call;

typedef struct Recorder {
    Call calls[64];
    u32 count;
} Recorder;

typedef struct Listener {
    Recorder *recorder;
    u32 tag;
    BreakSystemEventDispatcher *dispatcher;
    BreakSystemEventListenerId remove_on_call;
    BreakSystemEventListenerId *self;
    BreakSystemEventFn add_fn;
    void *add_user;
    u32 nest_event;
} Listener;

static void record(u32 event, u64 a, u64 b, void *user) {
    Listener *listener = (Listener *)user;
    Recorder *recorder = listener->recorder;
    if (recorder->count < 64u) {
        Call *call = &recorder->calls[recorder->count++];
        call->listener = listener->tag;
        call->event = event;
        call->a = a;
        call->b = b;
    }
    if (listener->remove_on_call != 0u) {
        ASSERT_TRUE(break_system_event_remove_listener(listener->dispatcher,
                                                       listener->remove_on_call));
        listener->remove_on_call = 0u;
    }
    if (listener->add_fn != NULL) {
        ASSERT_TRUE(break_system_event_add_listener(listener->dispatcher, listener->add_fn,
                                                    listener->add_user) != 0u);
        listener->add_fn = NULL;
    }
}

static void other(u32 event, u64 a, u64 b, void *user) {
    record(event, a, b, user);
}

static void nest(u32 event, u64 a, u64 b, void *user) {
    Listener *listener = (Listener *)user;
    record(event, a, b, user);
    if (listener->nest_event != 0u) {
        (void)break_system_event_dispatch(listener->dispatcher, listener->nest_event, a + 1u, b);
    }
}

static Listener make(Recorder *recorder, u32 tag, BreakSystemEventDispatcher *dispatcher) {
    Listener listener;
    memset(&listener, 0, sizeof(listener));
    listener.recorder = recorder;
    listener.tag = tag;
    listener.dispatcher = dispatcher;
    return listener;
}

TEST(registration_is_validated_and_ids_are_not_reused) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener a;
    Listener b;
    BreakSystemEventListenerId id_a;
    BreakSystemEventListenerId id_b;
    BreakSystemEventListenerId id_c;
    ASSERT_TRUE(d != NULL);
    memset(&recorder, 0, sizeof(recorder));
    a = make(&recorder, 1u, d);
    b = make(&recorder, 2u, d);
    ASSERT_EQ(break_system_event_add_listener(NULL, record, &a), 0u);
    ASSERT_EQ(break_system_event_add_listener(d, NULL, &a), 0u);
    id_a = break_system_event_add_listener(d, record, &a);
    ASSERT_TRUE(id_a != 0u);
    ASSERT_EQ(break_system_event_add_listener(d, record, &a), 0u);
    id_b = break_system_event_add_listener(d, record, &b);
    ASSERT_TRUE(id_b != 0u && id_b != id_a);
    ASSERT_TRUE(break_system_event_add_listener(d, other, &a) != 0u);
    ASSERT_EQ(break_system_event_listener_count(d), 3u);
    ASSERT_TRUE(break_system_event_remove_listener(d, id_b));
    ASSERT_TRUE(!break_system_event_remove_listener(d, id_b));
    ASSERT_TRUE(!break_system_event_remove_listener(d, 0u));
    ASSERT_TRUE(!break_system_event_remove_listener(NULL, id_a));
    id_c = break_system_event_add_listener(d, record, &b);
    ASSERT_TRUE(id_c != 0u && id_c != id_a && id_c != id_b);
    ASSERT_EQ(break_system_event_listener_count(d), 3u);
    ASSERT_EQ(break_system_event_listener_count(NULL), 0u);
    break_system_event_dispatcher_destroy(d);
    break_system_event_dispatcher_destroy(NULL);
}

TEST(table_is_bounded) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener listeners[BREAK_SYSTEM_EVENT_MAX_LISTENERS + 1u];
    u32 i;
    memset(&recorder, 0, sizeof(recorder));
    for (i = 0u; i < BREAK_SYSTEM_EVENT_MAX_LISTENERS + 1u; ++i) {
        listeners[i] = make(&recorder, i, d);
    }
    for (i = 0u; i < BREAK_SYSTEM_EVENT_MAX_LISTENERS; ++i) {
        ASSERT_TRUE(break_system_event_add_listener(d, record, &listeners[i]) != 0u);
    }
    ASSERT_EQ(break_system_event_add_listener(d, record, &listeners[i]), 0u);
    ASSERT_EQ(break_system_event_listener_count(d), BREAK_SYSTEM_EVENT_MAX_LISTENERS);
    break_system_event_dispatcher_destroy(d);
}

TEST(dispatch_runs_in_registration_order_with_arguments) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener a;
    Listener b;
    memset(&recorder, 0, sizeof(recorder));
    a = make(&recorder, 1u, d);
    b = make(&recorder, 2u, d);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &b) != 0u);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &a) != 0u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_RESIZE, 640u, 480u), 2u);
    ASSERT_EQ(recorder.count, 2u);
    ASSERT_EQ(recorder.calls[0].listener, 2u);
    ASSERT_EQ(recorder.calls[1].listener, 1u);
    ASSERT_EQ(recorder.calls[0].event, (u32)BREAK_SYSTEM_EVENT_RESIZE);
    ASSERT_EQ(recorder.calls[1].a, 640u);
    ASSERT_EQ(recorder.calls[1].b, 480u);
    ASSERT_EQ(break_system_event_dropped(d), 0u);
    break_system_event_dispatcher_destroy(d);
}

TEST(invalid_events_are_dropped_and_user_range_is_delivered) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener a;
    memset(&recorder, 0, sizeof(recorder));
    a = make(&recorder, 1u, d);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &a) != 0u);
    ASSERT_EQ(break_system_event_dispatch(d, 0u, 0u, 0u), 0u);
    ASSERT_EQ(break_system_event_dispatch(d, (u32)BREAK_SYSTEM_EVENT_SHUTDOWN + 1u, 0u, 0u), 0u);
    ASSERT_EQ(break_system_event_dispatch(d, (u32)BREAK_SYSTEM_EVENT_USER - 1u, 0u, 0u), 0u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_USER_LAST + 1u, 0u, 0u), 0u);
    ASSERT_EQ(recorder.count, 0u);
    ASSERT_EQ(break_system_event_dropped(d), 4u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_USER, 1u, 2u), 1u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_USER_LAST, 1u, 2u), 1u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_FOCUS_CHANGED, 1u, 0u), 1u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 1u);
    ASSERT_EQ(recorder.count, 4u);
    ASSERT_EQ(break_system_event_dropped(d), 4u);
    ASSERT_EQ(break_system_event_dispatch(NULL, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 0u);
    ASSERT_EQ(break_system_event_dropped(NULL), 0u);
    break_system_event_dispatcher_destroy(d);
}

TEST(listener_can_remove_itself_during_dispatch) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener a;
    Listener b;
    BreakSystemEventListenerId id_a;
    memset(&recorder, 0, sizeof(recorder));
    a = make(&recorder, 1u, d);
    b = make(&recorder, 2u, d);
    id_a = break_system_event_add_listener(d, record, &a);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &b) != 0u);
    a.remove_on_call = id_a;
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 2u);
    ASSERT_EQ(break_system_event_listener_count(d), 1u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 1u);
    ASSERT_EQ(recorder.count, 3u);
    ASSERT_EQ(recorder.calls[2].listener, 2u);
    break_system_event_dispatcher_destroy(d);
}

TEST(removing_a_later_listener_skips_it_in_the_same_dispatch) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener a;
    Listener b;
    Listener c;
    BreakSystemEventListenerId id_b;
    memset(&recorder, 0, sizeof(recorder));
    a = make(&recorder, 1u, d);
    b = make(&recorder, 2u, d);
    c = make(&recorder, 3u, d);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &a) != 0u);
    id_b = break_system_event_add_listener(d, record, &b);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &c) != 0u);
    a.remove_on_call = id_b;
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 2u);
    ASSERT_EQ(recorder.count, 2u);
    ASSERT_EQ(recorder.calls[0].listener, 1u);
    ASSERT_EQ(recorder.calls[1].listener, 3u);
    ASSERT_EQ(break_system_event_listener_count(d), 2u);
    break_system_event_dispatcher_destroy(d);
}

TEST(removing_an_earlier_listener_keeps_the_rest_in_order) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener a;
    Listener b;
    Listener c;
    BreakSystemEventListenerId id_a;
    memset(&recorder, 0, sizeof(recorder));
    a = make(&recorder, 1u, d);
    b = make(&recorder, 2u, d);
    c = make(&recorder, 3u, d);
    id_a = break_system_event_add_listener(d, record, &a);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &b) != 0u);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &c) != 0u);
    b.remove_on_call = id_a;
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 3u);
    recorder.count = 0u;
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 2u);
    ASSERT_EQ(recorder.calls[0].listener, 2u);
    ASSERT_EQ(recorder.calls[1].listener, 3u);
    break_system_event_dispatcher_destroy(d);
}

TEST(listener_added_during_dispatch_starts_with_the_next_one) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener a;
    Listener b;
    memset(&recorder, 0, sizeof(recorder));
    a = make(&recorder, 1u, d);
    b = make(&recorder, 2u, d);
    ASSERT_TRUE(break_system_event_add_listener(d, record, &a) != 0u);
    a.add_fn = record;
    a.add_user = &b;
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 1u);
    ASSERT_EQ(recorder.count, 1u);
    ASSERT_EQ(break_system_event_listener_count(d), 2u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u), 2u);
    ASSERT_EQ(recorder.calls[2].listener, 2u);
    break_system_event_dispatcher_destroy(d);
}

TEST(slot_freed_during_dispatch_is_reused_only_after_it) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener listeners[BREAK_SYSTEM_EVENT_MAX_LISTENERS];
    Listener extra;
    BreakSystemEventListenerId first = 0u;
    u32 i;
    memset(&recorder, 0, sizeof(recorder));
    for (i = 0u; i < BREAK_SYSTEM_EVENT_MAX_LISTENERS; ++i) {
        BreakSystemEventListenerId id;
        listeners[i] = make(&recorder, i, d);
        id = break_system_event_add_listener(d, record, &listeners[i]);
        ASSERT_TRUE(id != 0u);
        if (i == 0u) first = id;
    }
    extra = make(&recorder, 99u, d);
    listeners[0].remove_on_call = first;
    listeners[0].add_fn = record;
    listeners[0].add_user = &extra;
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u),
              BREAK_SYSTEM_EVENT_MAX_LISTENERS);
    ASSERT_EQ(break_system_event_listener_count(d), BREAK_SYSTEM_EVENT_MAX_LISTENERS);
    recorder.count = 0u;
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u),
              BREAK_SYSTEM_EVENT_MAX_LISTENERS);
    ASSERT_EQ(recorder.calls[0].listener, 1u);
    ASSERT_EQ(recorder.calls[BREAK_SYSTEM_EVENT_MAX_LISTENERS - 1u].listener, 99u);
    break_system_event_dispatcher_destroy(d);
}

TEST(nested_dispatch_is_bounded) {
    BreakSystemEventDispatcher *d = break_system_event_dispatcher_create();
    Recorder recorder;
    Listener a;
    memset(&recorder, 0, sizeof(recorder));
    a = make(&recorder, 1u, d);
    a.nest_event = BREAK_SYSTEM_EVENT_USER;
    ASSERT_TRUE(break_system_event_add_listener(d, nest, &a) != 0u);
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_USER, 0u, 0u), 1u);
    ASSERT_EQ(recorder.count, BREAK_SYSTEM_EVENT_MAX_DEPTH);
    ASSERT_EQ(recorder.calls[BREAK_SYSTEM_EVENT_MAX_DEPTH - 1u].a,
              (u64)(BREAK_SYSTEM_EVENT_MAX_DEPTH - 1u));
    ASSERT_EQ(break_system_event_dropped(d), 1u);
    recorder.count = 0u;
    ASSERT_EQ(break_system_event_dispatch(d, BREAK_SYSTEM_EVENT_USER, 0u, 0u), 1u);
    ASSERT_EQ(recorder.count, BREAK_SYSTEM_EVENT_MAX_DEPTH);
    break_system_event_dispatcher_destroy(d);
}

TEST(names_cover_every_event) {
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_FOCUS_CHANGED), "focus_changed");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_RESIZE), "resize");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_LEVEL_LOAD_START), "level_load_start");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_LEVEL_LOAD_END), "level_load_end");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_LEVEL_UNLOAD), "level_unload");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_LEVEL_POST_UNLOAD),
                  "level_post_unload");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_LANGUAGE_CHANGED),
                  "language_changed");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_SHUTDOWN), "shutdown");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_USER), "user");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_USER_LAST), "user");
    ASSERT_STR_EQ(break_system_event_name(0u), "unknown");
    ASSERT_STR_EQ(break_system_event_name((u32)BREAK_SYSTEM_EVENT_SHUTDOWN + 1u), "unknown");
    ASSERT_STR_EQ(break_system_event_name(BREAK_SYSTEM_EVENT_USER_LAST + 1u), "unknown");
}

TEST_MAIN_BEGIN()
    RUN_TEST(registration_is_validated_and_ids_are_not_reused);
    RUN_TEST(table_is_bounded);
    RUN_TEST(dispatch_runs_in_registration_order_with_arguments);
    RUN_TEST(invalid_events_are_dropped_and_user_range_is_delivered);
    RUN_TEST(listener_can_remove_itself_during_dispatch);
    RUN_TEST(removing_a_later_listener_skips_it_in_the_same_dispatch);
    RUN_TEST(removing_an_earlier_listener_keeps_the_rest_in_order);
    RUN_TEST(listener_added_during_dispatch_starts_with_the_next_one);
    RUN_TEST(slot_freed_during_dispatch_is_reused_only_after_it);
    RUN_TEST(nested_dispatch_is_bounded);
    RUN_TEST(names_cover_every_event);
TEST_MAIN_END()
