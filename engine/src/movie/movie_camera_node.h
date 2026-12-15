#pragma once

/* The reference Track View camera node (CAnimCameraNode, the reference
 * AnimCameraNode.cpp): an entity node with a field of view track and the
 * Shake track. While its entity is the movie camera, its field of view goes
 * into the movie camera parameters. */

#include "movie_entity_node.h"
#include "movie_noise.h"
#include "movie_scene_node.h"

#define MOVIE_CAMERA_SHAKE_COUNT 2u

/* The reference AnimParamType values accepted by the camera's Vec3 / Vec4
 * SetParamValue and GetParamValue overloads. */
typedef enum MovieCameraParam {
    MOVIE_CAMERA_SHAKE_AMP_A = 23,
    MOVIE_CAMERA_SHAKE_AMP_B = 24,
    MOVIE_CAMERA_SHAKE_FREQ_A = 25,
    MOVIE_CAMERA_SHAKE_FREQ_B = 26,
    MOVIE_CAMERA_SHAKE_MULT = 27,
    MOVIE_CAMERA_SHAKE_NOISE = 28,
    MOVIE_CAMERA_SHAKE_WORKING = 29,
} MovieCameraParam;

typedef struct MovieVec4 {
    f32 x;
    f32 y;
    f32 z;
    f32 w;
} MovieVec4;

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
    /* The depth of field track (APARAM_DEPTH_OF_FIELD): focus distance,
     * focus range, blur amount; dof_value is m_fDOF. */
    MovieFloatTrack dof[3];
    bool has_dof;
    MovieVec3 dof_value;
    /* SetPostEffectParam(name, value); none set when NULL. */
    void (*post_effect)(void *user, const char *name, f32 value);
    void *post_effect_user;
    /* The FocusEntity select track and the entity it picked
     * (m_focusEntityId, FindEntityByName; 0 = none). */
    MovieTrack focus;
    bool has_focus;
    i32 last_focus_key;
    u32 focus_entity;
    u32 (*find_entity)(void *user, const char *name);
    void *find_entity_user;
} MovieCameraNode;

void movie_camera_node_init(MovieCameraNode *node, const char *name, u32 entity_id,
                            const MovieEntityNodeHooks *hooks, MovieCameraParams *camera_params);
/* CreateTrack(APARAM_FOV): the new track's default is the node's field of
 * view. */
void movie_camera_node_create_fov_track(MovieCameraNode *node);
/* CAnimCameraNode::Animate for the entity tracks, the field of view and
 * the depth of field: the field of view is the track's (or the node's when
 * it has none); when the node's entity is the movie camera the movie camera
 * fov is set to it in radians (a node with entity 0 has none and never is),
 * and Dof_Active is set to 1 with Dof_FocusDistance, Dof_FocusRange and
 * Dof_BlurAmount from the depth of field track, or to 0 without one. The
 * node keeps the field of view and the depth of field. */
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
/* CAnimCameraNode::Reset: the entity node's reset, and the focus track's
 * last key back to -1. */
void movie_camera_node_reset(MovieCameraNode *node);
/* The FocusEntity part of Animate: a new active key (on a single frame only
 * one exactly at time) sets the focus entity by name, 0 for an empty or
 * unknown name. The reference then only asserts that camera focus is not
 * supported, so nothing more happens. */
void movie_camera_node_animate_focus(MovieCameraNode *node, f32 time, bool single_frame);
/* SetParamValue(Vec3 / Vec4): the shake values are written, but the return
 * is the entity node's false for these parameters. A value with a
 * non-finite component changes nothing. Frequencies reset their
 * own phase; working resets both and reads back with z = w = 0. The other
 * setters do not reset a phase. GetParamValue returns true only for the
 * overload's supported parameters. */
bool movie_camera_node_set_param_vec3(MovieCameraNode *node, f32 time, MovieCameraParam param,
                                      MovieVec3 value);
bool movie_camera_node_get_param_vec3(const MovieCameraNode *node, f32 time,
                                      MovieCameraParam param, MovieVec3 *out_value);
bool movie_camera_node_set_param_vec4(MovieCameraNode *node, f32 time, MovieCameraParam param,
                                      MovieVec4 value);
bool movie_camera_node_get_param_vec4(const MovieCameraNode *node, f32 time,
                                      MovieCameraParam param, MovieVec4 *out_value);
/* GetParamValue(APARAM_FOV): the track's value, else the node's. */
f32 movie_camera_node_fov(MovieCameraNode *node, f32 time);
/* A camera_fov callback for MovieSceneNodeHooks over nodes[0..count). */
typedef struct MovieCameraNodeSet {
    MovieCameraNode **nodes;
    u32 count;
} MovieCameraNodeSet;
bool movie_camera_node_set_fov(void *set, const char *name, f32 time, f32 *out_degrees);
