#pragma once

/* The reference Track View sequence (CAnimSequence, the reference
 * AnimSequence.cpp) over the node kinds ported so far (entity nodes): node
 * order, activation, Animate, Reset and the time range. Plays through
 * MoviePlayback with movie_sequence_playback_hooks. */

#include "movie_entity_node.h"
#include "movie_playback.h"

#define MOVIE_SEQUENCE_MAX_NODES 64u

typedef struct MovieSequence {
    u32 id;
    i32 flags;
    f32 range_start;
    f32 range_end;
    bool active;
    MovieEntityNode *nodes[MOVIE_SEQUENCE_MAX_NODES];
    u32 node_count;
} MovieSequence;

void movie_sequence_init(MovieSequence *sequence, u32 id, i32 flags, f32 range_start,
                         f32 range_end);
/* AddNode: a node already in the sequence is refused. The node is the
 * caller's and must outlive its membership. */
bool movie_sequence_add_node(MovieSequence *sequence, MovieEntityNode *node);
/* RemoveNode: every occurrence. */
void movie_sequence_remove_node(MovieSequence *sequence, MovieEntityNode *node);
/* Activate / Deactivate: no-ops when already in that state; Deactivate
 * resets every node. */
void movie_sequence_activate(MovieSequence *sequence);
void movie_sequence_deactivate(MovieSequence *sequence);
/* Animate: every node in order at the context time. */
void movie_sequence_animate(MovieSequence *sequence, const MovieAnimContext *context);
/* Reset(bSeekToStart): without seeking, resets every node. With seeking, a
 * resetting single frame at the range start (activating around it if the
 * sequence was inactive, else resetting the nodes after). */
void movie_sequence_reset(MovieSequence *sequence, bool seek_to_start);
/* ComputeTimeRange: widens the range to the tracks' first and last key times
 * (a compound track's first key is its first sub-track's first key and its
 * last key is its last non-empty sub-track's last key), then a start above 0
 * becomes 0. */
void movie_sequence_compute_time_range(MovieSequence *sequence);
MovieSequenceDesc movie_sequence_desc(const MovieSequence *sequence);
/* Playback hooks that route Animate / Activate / Deactivate to the sequence
 * with that id among sequences[0..count). event is left NULL. */
typedef struct MovieSequenceSet {
    MovieSequence **sequences;
    u32 count;
} MovieSequenceSet;
MoviePlaybackHooks movie_sequence_playback_hooks(MovieSequenceSet *set);
