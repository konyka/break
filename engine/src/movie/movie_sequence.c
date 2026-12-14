#include "movie_sequence.h"

#include <math.h>
#include <string.h>

void movie_sequence_init(MovieSequence *sequence, u32 id, i32 flags, f32 range_start,
                         f32 range_end) {
    if (!sequence) return;
    memset(sequence, 0, sizeof(*sequence));
    sequence->id = id;
    sequence->flags = flags;
    sequence->range_start = range_start;
    sequence->range_end = range_end;
}

bool movie_sequence_add_node(MovieSequence *sequence, MovieEntityNode *node) {
    if (!sequence || !node || sequence->node_count >= MOVIE_SEQUENCE_MAX_NODES) return false;
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        if (sequence->nodes[i] == node) return false;
    }
    sequence->nodes[sequence->node_count++] = node;
    return true;
}

void movie_sequence_remove_node(MovieSequence *sequence, MovieEntityNode *node) {
    u32 kept = 0u;
    if (!sequence) return;
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        if (sequence->nodes[i] != node) sequence->nodes[kept++] = sequence->nodes[i];
    }
    sequence->node_count = kept;
}

void movie_sequence_activate(MovieSequence *sequence) {
    if (!sequence || sequence->active) return;
    sequence->active = true;
}

void movie_sequence_deactivate(MovieSequence *sequence) {
    if (!sequence || !sequence->active) return;
    for (u32 i = 0u; i < sequence->node_count; ++i) movie_entity_node_reset(sequence->nodes[i]);
    sequence->active = false;
}

static void animate_nodes(MovieSequence *sequence, f32 time, bool resetting) {
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        movie_entity_node_animate(sequence->nodes[i], time, resetting);
    }
}

void movie_sequence_animate(MovieSequence *sequence, const MovieAnimContext *context) {
    if (!sequence || !context) return;
    animate_nodes(sequence, context->time, false);
}

void movie_sequence_reset(MovieSequence *sequence, bool seek_to_start) {
    bool was_active;
    if (!sequence) return;
    if (!seek_to_start) {
        for (u32 i = 0u; i < sequence->node_count; ++i) movie_entity_node_reset(sequence->nodes[i]);
        return;
    }
    was_active = sequence->active;
    if (!was_active) movie_sequence_activate(sequence);
    animate_nodes(sequence, sequence->range_start, true);
    if (!was_active) {
        movie_sequence_deactivate(sequence);
    } else {
        for (u32 i = 0u; i < sequence->node_count; ++i) movie_entity_node_reset(sequence->nodes[i]);
    }
}

/* CCompoundSplineTrack::GetKeyTime over the flattened sub-track keys. */
static f32 compound_key_time(MovieFloatTrack tracks[3], u32 index) {
    for (u32 i = 0u; i < 3u; ++i) {
        const u32 n = movie_float_track_key_count(&tracks[i]);
        if (index < n) return movie_float_track_key(&tracks[i], index)->time;
        index -= n;
    }
    return 0.0f;
}

static void widen_compound(MovieFloatTrack tracks[3], f32 *start, f32 *end) {
    const u32 n = movie_float_track_key_count(&tracks[0]) + movie_float_track_key_count(&tracks[1]) +
                  movie_float_track_key_count(&tracks[2]);
    if (n == 0u) return;
    *start = fminf(*start, compound_key_time(tracks, 0u));
    *end = fmaxf(*end, compound_key_time(tracks, n - 1u));
}

static void widen_track(MovieTrack *track, f32 *start, f32 *end) {
    const u32 n = movie_track_key_count(track);
    if (n == 0u) return;
    *start = fminf(*start, movie_track_key(track, 0u)->time);
    *end = fmaxf(*end, movie_track_key(track, n - 1u)->time);
}

void movie_sequence_compute_time_range(MovieSequence *sequence) {
    f32 start, end;
    if (!sequence) return;
    start = sequence->range_start;
    end = sequence->range_end;
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        MovieEntityNodeTracks *t = &sequence->nodes[i]->tracks;
        if (t->has_position) widen_compound(t->position, &start, &end);
        if (t->has_rotation) widen_compound(t->rotation, &start, &end);
        if (t->has_scale) widen_compound(t->scale, &start, &end);
        if (t->has_visible) widen_track(&t->visible, &start, &end);
        if (t->has_events) widen_track(&t->events, &start, &end);
    }
    if (start > 0) start = 0;
    sequence->range_start = start;
    sequence->range_end = end;
}

MovieSequenceDesc movie_sequence_desc(const MovieSequence *sequence) {
    MovieSequenceDesc desc = {0u, 0, 0.0f, 0.0f};
    if (sequence) {
        desc.id = sequence->id;
        desc.flags = sequence->flags;
        desc.range_start = sequence->range_start;
        desc.range_end = sequence->range_end;
    }
    return desc;
}

static MovieSequence *find(void *user, u32 id) {
    MovieSequenceSet *set = (MovieSequenceSet *)user;
    for (u32 i = 0u; set && i < set->count; ++i) {
        if (set->sequences[i] && set->sequences[i]->id == id) return set->sequences[i];
    }
    return NULL;
}

static void hook_animate(void *user, u32 id, const MovieAnimContext *context) {
    movie_sequence_animate(find(user, id), context);
}

static void hook_activate(void *user, u32 id) { movie_sequence_activate(find(user, id)); }

static void hook_deactivate(void *user, u32 id) { movie_sequence_deactivate(find(user, id)); }

MoviePlaybackHooks movie_sequence_playback_hooks(MovieSequenceSet *set) {
    MoviePlaybackHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.user = set;
    hooks.animate = hook_animate;
    hooks.activate = hook_activate;
    hooks.deactivate = hook_deactivate;
    return hooks;
}
