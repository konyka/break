#pragma once

/* The reference Track View event node (CAnimEventNode, the reference
 * EventNode.cpp): its Track Event track (APARAM_TRACKEVENT) triggers the
 * sequence's track events (CAnimSequence::TriggerTrackEvent), which the
 * sequence's listeners receive (ITrackEventListener::OnTrackEvent with
 * TER_TRIGGERED, e.g. the flow graph's TrackEvent node). */

#include "movie_track.h"

/* OnTrackEvent(sequence, TER_TRIGGERED, event, value). */
typedef void (*MovieTrackEventFn)(void *user, u32 sequence, const char *event,
                                  const char *value);

typedef struct MovieEventNode {
    u32 track_mask;
    MovieTrack events; /* MOVIE_KEY_EVENT: event and eventValue */
    i32 last_event_key;
} MovieEventNode;

void movie_event_node_init(MovieEventNode *node);
/* Reset: the last key back to -1. */
void movie_event_node_reset(MovieEventNode *node);
/* Animate: when the active key changes to a key, its event and value go to
 * the listener (none when fn is NULL). No single-frame or resetting check,
 * like the reference. */
void movie_event_node_animate(MovieEventNode *node, f32 time, MovieTrackEventFn fn, void *user,
                              u32 sequence);
