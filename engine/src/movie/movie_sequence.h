#pragma once

/* The reference Track View sequence (CAnimSequence, the reference
 * AnimSequence.cpp) over the node kinds ported so far (entity, camera and
 * director nodes): node order, activation, Animate, Reset and the time
 * range. Plays through MoviePlayback with movie_sequence_playback_hooks. */

#include "movie_camera_node.h"
#include "movie_cvar_node.h"
#include "movie_entity_node.h"
#include "movie_event_node.h"
#include "movie_material_node.h"
#include "movie_playback.h"
#include "movie_scene_node.h"
#include "movie_script_var_node.h"

#define MOVIE_SEQUENCE_MAX_NODES 64u

/* The reference EAnimNodeType values for the ported kinds. */
typedef enum MovieNodeKind {
    MOVIE_NODE_ENTITY = 0x01,
    MOVIE_NODE_CAMERA = 0x03,
    MOVIE_NODE_SCENE = 0x02,
    MOVIE_NODE_CVAR = 0x04,
    MOVIE_NODE_SCRIPT_VAR = 0x05,
    MOVIE_NODE_MATERIAL = 0x06,
    MOVIE_NODE_EVENT = 0x07,
    /* CAnimNodeGroup: no parameters, only a parent for other nodes */
    MOVIE_NODE_GROUP = 0x08,
} MovieNodeKind;

/* CAnimNodeGroup: a folder in the Track View tree; nothing to animate. */
typedef struct MovieGroupNode {
    u8 unused;
} MovieGroupNode;

typedef struct MovieNodeRef {
    MovieNodeKind kind;
    void *node; /* MovieEntityNode, MovieCameraNode, MovieSceneNode, MovieCVarNode,
                 * MovieScriptVarNode, MovieMaterialNode, MovieEventNode or
                 * MovieGroupNode */
} MovieNodeRef;

typedef struct MovieSequence {
    u32 id;
    i32 flags;
    f32 range_start;
    f32 range_end;
    bool active;
    MovieNodeRef nodes[MOVIE_SEQUENCE_MAX_NODES];
    u32 node_count;
    /* The host's frame start time in seconds (the reference
     * gEnv->pTimer->GetFrameStartTime()), read by the camera nodes' Shake
     * track; 0 until the host sets it. */
    f32 frame_time;
    /* The track event listener (AddTrackEventListener; one here). */
    MovieTrackEventFn track_event;
    void *track_event_user;
} MovieSequence;

void movie_sequence_init(MovieSequence *sequence, u32 id, i32 flags, f32 range_start,
                         f32 range_end);
/* AddTrackEventListener: the one listener the sequence's event nodes
 * notify; NULL removes it. */
void movie_sequence_set_track_event_listener(MovieSequence *sequence, MovieTrackEventFn fn,
                                             void *user);
/* AddNode: a node already in the sequence is refused. The node is the
 * caller's and must outlive its membership. movie_sequence_add_node adds an
 * entity node. */
bool movie_sequence_add(MovieSequence *sequence, MovieNodeKind kind, void *node);
bool movie_sequence_add_node(MovieSequence *sequence, MovieEntityNode *node);
/* RemoveNode: every occurrence. */
void movie_sequence_remove_node(MovieSequence *sequence, void *node);
/* Activate / Deactivate: no-ops when already in that state; Activate
 * activates the director nodes (their Sequence key durations) and prepares
 * entity animations, Deactivate resets every node. */
void movie_sequence_activate(MovieSequence *sequence);
void movie_sequence_deactivate(MovieSequence *sequence);
/* StillUpdate: forward to entity and camera nodes (only their LookAt is
 * re-evaluated), without changing the context time. */
void movie_sequence_still_update(MovieSequence *sequence);
/* Animate: every node in order at the context time. */
void movie_sequence_animate(MovieSequence *sequence, const MovieAnimContext *context);
/* Reset(bSeekToStart): without seeking, resets every node. With seeking, a
 * resetting single frame at the range start (activating around it if the
 * sequence was inactive, else resetting the nodes after). */
void movie_sequence_reset(MovieSequence *sequence, bool seek_to_start);
/* ComputeTimeRange: widens the range to the tracks' first and last key times
 * (a compound track's first key is its first non-empty sub-track's first key and its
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
