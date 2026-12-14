/* test_movie_sequence.c - the reference Track View sequence (CAnimSequence)
 * driving entity nodes, played by MoviePlayback. */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_sequence.h>
#include <string.h>

typedef struct Entity {
    MovieVec3 pos;
    MovieQuat rot;
    MovieVec3 scale;
    u32 pos_writes;
    u32 events;
} Entity;

static void set_pos(void *u, MovieVec3 p) {
    ((Entity *)u)->pos = p;
    ((Entity *)u)->pos_writes++;
}
static void on_event(void *u, const MovieKey *key) {
    (void)key;
    ((Entity *)u)->events++;
}
static void get_tm(void *u, MovieVec3 *p, MovieQuat *q, MovieVec3 *s) {
    *p = ((Entity *)u)->pos;
    *q = ((Entity *)u)->rot;
    *s = ((Entity *)u)->scale;
}

static void entity_node(MovieEntityNode *node, Entity *e) {
    MovieEntityNodeHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    memset(e, 0, sizeof(*e));
    e->rot.w = 1.0f;
    e->scale.x = e->scale.y = e->scale.z = 1.0f;
    hooks.user = e;
    hooks.set_position = set_pos;
    hooks.event = on_event;
    hooks.get_transform = get_tm;
    movie_entity_node_init(node, &hooks);
}

/* Two keys on the y position sub-track at 0 (value 0) and 2 (value 10).
 * Played with ORT_CONSTANT off and the default GOTO_END_TIME: each update
 * animates at the time before dt, so the entity follows the track; past the
 * end the stop animates a single frame at the range end (y = 10). */
TEST(playback_moves_the_entity_along_the_track_and_stops_at_the_end) {
    static MovieEntityNode node;
    static MovieSequence sequence;
    static MoviePlayback playback;
    Entity e;
    MovieSequence *list[1] = {&sequence};
    MovieSequenceSet set = {list, 1u};
    MoviePlaybackHooks hooks = movie_sequence_playback_hooks(&set);
    MovieSequenceDesc desc;
    entity_node(&node, &e);
    node.tracks.has_position = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[1], 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[1], 2.0f, 10.0f, false));
    movie_sequence_init(&sequence, 7u, 0, 0.0f, 2.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    ASSERT_FALSE(movie_sequence_add_node(&sequence, &node));
    movie_playback_init(&playback, &hooks);
    desc = movie_sequence_desc(&sequence);
    ASSERT_TRUE(movie_playback_play(&playback, &desc, false, NAN, NAN));
    ASSERT_TRUE(sequence.active);
    movie_playback_update(&playback, 1.0f);
    ASSERT_FLOAT_EQ(e.pos.y, 0.0f, 0.0);
    movie_playback_update(&playback, 1.0f);
    ASSERT_TRUE(e.pos.y > 0.0f && e.pos.y < 10.0f);
    movie_playback_update(&playback, 1.0f);
    ASSERT_FLOAT_EQ(e.pos.y, 10.0f, 0.0);
    ASSERT_FALSE(movie_playback_is_playing(&playback, 7u));
    ASSERT_FALSE(sequence.active);
}

/* Deactivate resets the nodes: an event already fired fires again after a
 * deactivate/activate cycle at the same key. Activate twice and deactivate
 * twice are no-ops. */
TEST(deactivate_resets_the_nodes) {
    static MovieEntityNode node;
    static MovieSequence sequence;
    Entity e;
    MovieKey key;
    MovieAnimContext context = {1.5f, 0.0f, 60.0f, false};
    entity_node(&node, &e);
    node.tracks.has_events = true;
    memset(&key, 0, sizeof(key));
    key.time = 1.0f;
    strcpy(key.u.event.event, "go");
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &key), 0);
    movie_sequence_init(&sequence, 1u, 0, 0.0f, 5.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    movie_sequence_activate(&sequence);
    movie_sequence_activate(&sequence);
    movie_sequence_animate(&sequence, &context);
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(e.events, 1u);
    movie_sequence_deactivate(&sequence);
    movie_sequence_deactivate(&sequence);
    ASSERT_FALSE(sequence.active);
    movie_sequence_activate(&sequence);
    movie_sequence_animate(&sequence, &context);
    ASSERT_EQ(e.events, 2u);
}

/* Reset(true) on an inactive sequence: a resetting frame at the range start
 * (transform applied, events skipped), then deactivated again. Reset(false)
 * only resets the nodes. */
TEST(reset_seeks_to_the_start_without_events) {
    static MovieEntityNode node;
    static MovieSequence sequence;
    Entity e;
    MovieKey key;
    entity_node(&node, &e);
    node.tracks.has_position = true;
    node.tracks.has_events = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 1.0f, 4.0f, false));
    memset(&key, 0, sizeof(key));
    key.time = 1.0f;
    ASSERT_EQ(movie_track_add_key(&node.tracks.events, &key), 0);
    movie_sequence_init(&sequence, 1u, 0, 1.0f, 3.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    movie_sequence_reset(&sequence, true);
    ASSERT_FLOAT_EQ(e.pos.x, 4.0f, 0.0);
    ASSERT_EQ(e.events, 0u);
    ASSERT_FALSE(sequence.active);
    node.last_event_key = 5;
    movie_sequence_reset(&sequence, false);
    ASSERT_EQ(node.last_event_key, -1);
}

/* ComputeTimeRange: widened by the first and last key times, start capped at
 * 0. The compound first key is the first sub-track's first key; its last is
 * the last non-empty sub-track's last key. Removing the node removes it. */
TEST(compute_time_range_and_remove) {
    static MovieEntityNode node;
    static MovieSequence sequence;
    Entity e;
    entity_node(&node, &e);
    node.tracks.has_position = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 2.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[0], 9.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[2], 0.5f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.tracks.position[2], 6.0f, 0.0f, false));
    movie_sequence_init(&sequence, 1u, 0, 3.0f, 4.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    movie_sequence_compute_time_range(&sequence);
    /* first key = x[0] = 2 -> min(3, 2) = 2 -> capped at 0; last = z[1] = 6 */
    ASSERT_FLOAT_EQ(sequence.range_start, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(sequence.range_end, 6.0f, 0.0);
    movie_sequence_init(&sequence, 1u, 0, -2.0f, 1.0f);
    ASSERT_TRUE(movie_sequence_add_node(&sequence, &node));
    movie_sequence_compute_time_range(&sequence);
    ASSERT_FLOAT_EQ(sequence.range_start, -2.0f, 0.0);
    movie_sequence_remove_node(&sequence, &node);
    ASSERT_EQ(sequence.node_count, 0u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(playback_moves_the_entity_along_the_track_and_stops_at_the_end);
    RUN_TEST(deactivate_resets_the_nodes);
    RUN_TEST(reset_seeks_to_the_start_without_events);
    RUN_TEST(compute_time_range_and_remove);
TEST_MAIN_END()
