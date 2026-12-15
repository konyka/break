/* test_movie_event_node.c - the reference Track View event node
 * (CAnimEventNode, the reference EventNode.cpp) and the sequence's track
 * events (CAnimSequence::TriggerTrackEvent / its listeners). */

#include "test_framework.h"

#include <movie/movie_sequence.h>
#include <stdio.h>
#include <string.h>

typedef struct Listener {
    char log[512];
    u32 sequence;
} Listener;

static void on_track_event(void *user, u32 sequence, const char *event, const char *value) {
    Listener *l = (Listener *)user;
    char line[160];
    l->sequence = sequence;
    snprintf(line, sizeof(line), "%s=%s;", event, value);
    strncat(l->log, line, sizeof(l->log) - strlen(l->log) - 1u);
}

static MovieKey event_key(f32 time, const char *event, const char *value) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    snprintf(key.u.event.event, sizeof(key.u.event.event), "%s", event);
    snprintf(key.u.event.event_value, sizeof(key.u.event.event_value), "%s", value);
    return key;
}

/* Animate triggers the active key's event once each time the active key
 * changes to a key (on single frames too: the reference does not check);
 * Reset forgets the last key. The sequence notifies its listener with its
 * id. */
TEST(the_event_node_triggers_track_events) {
    static MovieSequence sequence;
    static MovieEventNode node;
    Listener l;
    MovieAnimContext context;
    MovieKey key;
    memset(&l, 0, sizeof(l));
    movie_event_node_init(&node);
    key = event_key(0.5f, "door_open", "left");
    ASSERT_EQ(movie_track_add_key(&node.events, &key), 0);
    key = event_key(1.0f, "door_close", "");
    ASSERT_EQ(movie_track_add_key(&node.events, &key), 1);
    movie_sequence_init(&sequence, 7u, 0, 0.0f, 2.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_EVENT, &node));
    movie_sequence_set_track_event_listener(&sequence, on_track_event, &l);
    memset(&context, 0, sizeof(context));
    context.time = 0.25f;
    movie_sequence_animate(&sequence, &context);
    ASSERT_STR_EQ(l.log, "");
    context.time = 0.5f;
    movie_sequence_animate(&sequence, &context);
    ASSERT_STR_EQ(l.log, "door_open=left;");
    ASSERT_EQ(l.sequence, 7u);
    context.time = 0.75f;
    movie_sequence_animate(&sequence, &context);
    ASSERT_STR_EQ(l.log, "door_open=left;");
    context.time = 1.5f;
    context.single_frame = true;
    movie_sequence_animate(&sequence, &context);
    ASSERT_STR_EQ(l.log, "door_open=left;door_close=;");
    /* back before the first key: -1, nothing triggered */
    context.time = 0.0f;
    context.single_frame = false;
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(node.last_event_key, -1);
    context.time = 1.5f;
    movie_sequence_animate(&sequence, &context);
    ASSERT_STR_EQ(l.log, "door_open=left;door_close=;door_close=;");
    /* the deactivate resets the node: the same key fires again */
    movie_sequence_activate(&sequence);
    movie_sequence_deactivate(&sequence);
    ASSERT_EQ(node.last_event_key, -1);
    movie_sequence_animate(&sequence, &context);
    ASSERT_STR_EQ(l.log, "door_open=left;door_close=;door_close=;door_close=;");
}

/* Without a listener nothing is notified and nothing breaks. The
 * resetting pass of Reset(seek to start) animates the nodes at the range
 * start, and CAnimEventNode::Animate does not look at bResetting, so a key
 * at the start fires there. */
TEST(events_without_a_listener_and_on_reset) {
    static MovieSequence sequence;
    static MovieEventNode node;
    Listener l;
    MovieAnimContext context;
    MovieKey key;
    memset(&l, 0, sizeof(l));
    movie_event_node_init(&node);
    key = event_key(0.0f, "start", "1");
    ASSERT_EQ(movie_track_add_key(&node.events, &key), 0);
    movie_sequence_init(&sequence, 3u, 0, 0.0f, 1.0f);
    ASSERT_TRUE(movie_sequence_add(&sequence, MOVIE_NODE_EVENT, &node));
    memset(&context, 0, sizeof(context));
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(node.last_event_key, 0);
    movie_sequence_set_track_event_listener(&sequence, on_track_event, &l);
    movie_event_node_reset(&node);
    movie_sequence_reset(&sequence, true);
    ASSERT_STR_EQ(l.log, "start=1;");
    movie_event_node_animate(NULL, 0.0f, NULL, NULL, 0u);
    movie_event_node_reset(NULL);
}
TEST(track_mask_controls_track_events) {
    static MovieEventNode node;
    Listener l;
    MovieKey key = event_key(0.0f, "bell", "x");
    memset(&l, 0, sizeof(l));
    movie_event_node_init(&node);
    ASSERT_EQ(movie_track_add_key(&node.events, &key), 0);
    node.track_mask = 1u << 8;
    movie_event_node_animate(&node, 0.0f, on_track_event, &l, 4u);
    ASSERT_STR_EQ(l.log, "");
    ASSERT_EQ(node.last_event_key, -1);
    node.track_mask = 0u;
    movie_event_node_animate(&node, 0.0f, on_track_event, &l, 4u);
    ASSERT_STR_EQ(l.log, "bell=x;");
}

TEST_MAIN_BEGIN()
    RUN_TEST(the_event_node_triggers_track_events);
    RUN_TEST(events_without_a_listener_and_on_reset);
    RUN_TEST(track_mask_controls_track_events);
TEST_MAIN_END()
