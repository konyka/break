#pragma once

/* The reference Track View entity node (CAnimEntityNode::Animate, the
 * reference EntityNode.cpp) for the transform, visibility and event tracks.
 * Position and scale are the default compound tracks (three Bezier float
 * sub-tracks, CCompoundSplineTrack), rotation is three Euler-angle
 * sub-tracks in degrees turned into a quaternion with the reference
 * Quat::SetRotationXYZ. */

#include "movie_noise.h"
#include "movie_spline.h"
#include "movie_track.h"

typedef struct MovieEntityNodeTracks {
    MovieFloatTrack position[3];
    MovieFloatTrack rotation[3]; /* degrees */
    MovieFloatTrack scale[3];
    MovieTrack visible; /* MOVIE_KEY_BOOL */
    MovieTrack events;  /* MOVIE_KEY_EVENT */
    /* APARAM_NOISE: position amplitude and frequency, rotation amplitude
     * (degrees) and frequency */
    MovieFloatTrack noise[4];
    bool has_noise;
    MovieTrack look_at; /* MOVIE_KEY_LOOK_AT */
    bool has_look_at;
    bool has_position;
    bool has_rotation;
    bool has_scale;
    bool has_visible;
    bool has_events;
} MovieEntityNodeTracks;

/* What Animate does to the entity, the reference SetPos / SetRotation /
 * SetScale / Hide / ApplyEventKey. */
typedef struct MovieEntityNodeHooks {
    void *user;
    void (*set_position)(void *user, MovieVec3 position);
    void (*set_rotation)(void *user, MovieQuat rotation);
    void (*set_scale)(void *user, MovieVec3 scale);
    void (*set_hidden)(void *user, bool hidden);
    void (*event)(void *user, const MovieKey *key);
    /* The entity's current transform (GetPos / GetRotation / GetScale). */
    void (*get_transform)(void *user, MovieVec3 *position, MovieQuat *rotation, MovieVec3 *scale);
} MovieEntityNodeHooks;

/* ELookAtKeyBoneSet */
typedef enum MovieLookAtBoneSet {
    MOVIE_LOOK_AT_EYES = 0,
    MOVIE_LOOK_AT_HEAD_EYES = 1,
    MOVIE_LOOK_AT_SPINE_HEAD_EYES = 2,
} MovieLookAtBoneSet;

/* The LookAt track's entity calls: FindEntityByName (0 = none) and the
 * look IK of the node's character (SetLookIK, with the AI's
 * SetLookAtPointPos for an AI entity): target 0 switches it off, otherwise
 * it aims at that entity with the five blend weights of the bone set. */
typedef struct MovieLookAtHooks {
    void *user;
    u32 (*find_entity)(void *user, const char *name);
    void (*look_at)(void *user, u32 target, bool allow_additional_transforms,
                    const f32 blends[5]);
} MovieLookAtHooks;

typedef struct MovieEntityNode {
    MovieEntityNodeTracks tracks;
    MovieEntityNodeHooks hooks;
    MovieVec3 pos;
    MovieQuat rotate;
    MovieVec3 scale;
    bool visible;
    f32 time;
    i32 last_event_key;
    /* The system noise generator (GetNoiseGen) the Noise track reads; no
     * noise without it. */
    const MovieNoise *noise;
    /* The LookAt state: m_lookAtTarget, m_lookAtEntityId,
     * m_allowAdditionalTransforms, m_boneSet. */
    MovieLookAtHooks look_at_hooks;
    char look_at_target[MOVIE_SELECT_NAME_SIZE];
    u32 look_at_entity;
    bool look_at_allow_additional;
    MovieLookAtBoneSet look_at_bone_set;
} MovieEntityNode;

/* The reference constructor: pos 0, scale 1, identity rotation, visible,
 * time 0, last event key -1; every track empty. */
void movie_entity_node_init(MovieEntityNode *node, const MovieEntityNodeHooks *hooks);
/* CAnimEntityNode::Reset for the parts here: the last event key back to -1
 * and the LookAt state cleared (no target, additional transforms allowed,
 * head and eyes). */
void movie_entity_node_reset(MovieEntityNode *node);
/* Activate: the LookAt state cleared like Reset. */
void movie_entity_node_activate(MovieEntityNode *node);
/* CAnimEntityNode::Animate at context time. Tracks without keys are
 * skipped; a scale below 0.01 on any axis is ignored; the event and visible
 * tracks are skipped while resetting. When the position, rotation or scale
 * changed (from the node's last value or the entity's), the node keeps the
 * new values and writes only the changed ones to the entity. A Noise track
 * with keys adds Noise1D(time * freq + (15, 55.1, 101.2) * freq) * amp to
 * the position and, in degrees, to the rotation's XYZ angles. A LookAt
 * track with keys aims the look IK (not while resetting). */
void movie_entity_node_animate(MovieEntityNode *node, f32 time, bool resetting);
