#pragma once

/* The reference Track View camera node (CAnimCameraNode, the reference
 * AnimCameraNode.cpp): an entity node with a field of view track and the
 * Shake track. While its entity is the movie camera, its field of view goes
 * into the movie camera parameters. */

#include "movie_entity_node.h"
#include "movie_noise.h"
#include "movie_scene_node.h"

#define MOVIE_CAMERA_SHAKE_COUNT 2u

/* CAnimCameraNode::ShakeParam. Amplitudes are in degrees. */
typedef struct MovieCameraShake {
    MovieVec3 amplitude;  /* (1, 1, 1) */
    f32 amplitude_mult;   /* 0: off */
    MovieVec3 frequency;  /* (1, 1, 1) */
    f32 frequency_mult;
    f32 noise_amp_mult;
    f32 noise_freq_mult;
    f32 time_offset;
    bool reset_phase;     /* true */
    MovieVec3 phase;
    MovieVec3 phase_noise;
} MovieCameraShake;

typedef struct MovieCameraNode {
    MovieEntityNode entity;
    char name[MOVIE_SELECT_NAME_SIZE];
    u32 entity_id; /* the reference m_EntityId */
    MovieFloatTrack fov; /* degrees */
    bool has_fov;
    f32 fov_degrees; /* m_fFOV, 60 by default */
    MovieCameraParams *camera_params;
    /* The Shake track (APARAM_SHAKEMULT): four sub-tracks, amplitude A and
     * B, frequency A and B multipliers. */
    MovieFloatTrack shake_mult[4];
    bool has_shake_mult;
    MovieCameraShake shake[MOVIE_CAMERA_SHAKE_COUNT];
    f32 prev_time; /* m_prevTime */
    /* The system noise generator (GetNoiseGen); no shake without it. */
    const MovieNoise *noise;
} MovieCameraNode;

void movie_camera_node_init(MovieCameraNode *node, const char *name, u32 entity_id,
                            const MovieEntityNodeHooks *hooks, MovieCameraParams *camera_params);
/* CreateTrack(APARAM_FOV): the new track's default is the node's field of
 * view. */
void movie_camera_node_create_fov_track(MovieCameraNode *node);
/* CAnimCameraNode::Animate for the entity tracks and the field of view:
 * the field of view is the track's (or the node's when it has none); when
 * the node's entity is the movie camera the movie camera fov is set to it in
 * radians (a node with entity 0 has none and never is). The node keeps the
 * field of view. */
void movie_camera_node_animate(MovieCameraNode *node, f32 time, bool resetting);
/* CreateTrack(APARAM_SHAKEMULT): each sub-track's default is the node's
 * multiplier. */
void movie_camera_node_create_shake_track(MovieCameraNode *node);
/* The Shake part of CAnimCameraNode::Animate, after the entity tracks and
 * the field of view. The track's multipliers at time replace the node's.
 * When the node has the track, an entity, a noise generator, a non-zero
 * amplitude multiplier and the frame is not a single frame, each shake on
 * adds its noise angles (ApplyCameraShake, phases from frame_time, the
 * frame start time in seconds) to the entity's angles, and the rotation is
 * written to the node and the entity. true when the node was animated (a
 * multiplier changed or the rotation was written: OnNodeAnimated). */
bool movie_camera_node_animate_shake(MovieCameraNode *node, f32 time, f32 frame_time,
                                     bool single_frame);
void movie_camera_node_reset(MovieCameraNode *node);
/* GetParamValue(APARAM_FOV): the track's value, else the node's. */
f32 movie_camera_node_fov(MovieCameraNode *node, f32 time);
/* A camera_fov callback for MovieSceneNodeHooks over nodes[0..count). */
typedef struct MovieCameraNodeSet {
    MovieCameraNode **nodes;
    u32 count;
} MovieCameraNodeSet;
bool movie_camera_node_set_fov(void *set, const char *name, f32 time, f32 *out_degrees);
