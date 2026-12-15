#include "movie_event_node.h"

#include <math.h>
#include <string.h>

void movie_event_node_init(MovieEventNode *node) {
    if (!node) return;
    memset(node, 0, sizeof(*node));
    movie_track_init(&node->events, MOVIE_KEY_EVENT);
    node->last_event_key = -1;
}

void movie_event_node_reset(MovieEventNode *node) {
    if (node) node->last_event_key = -1;
}

void movie_event_node_animate(MovieEventNode *node, f32 time, MovieTrackEventFn fn, void *user,
                              u32 sequence) {
    MovieKey key;
    i32 index;
    if (!node || !isfinite(time) || !movie_track_type_allowed(node->track_mask, 17)) return;
    index = movie_track_active_key(&node->events, time, &key);
    if (index != node->last_event_key && index >= 0 && fn) {
        fn(user, sequence, key.u.event.event, key.u.event.event_value);
    }
    node->last_event_key = index;
}
