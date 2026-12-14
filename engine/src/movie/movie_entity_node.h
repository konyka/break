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

#define MOVIE_ENTITY_SOUND_TRACKS 4u
#define MOVIE_ENTITY_EXPRESSION_TRACKS 4u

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
    /* Sound tracks (APARAM_SOUND1, several allowed) */
    MovieTrack sounds[MOVIE_ENTITY_SOUND_TRACKS]; /* MOVIE_KEY_SOUND */
    u32 sound_count;
    /* Expression tracks (APARAM_EXPRESSION1, several allowed) */
    MovieTrack expressions[MOVIE_ENTITY_EXPRESSION_TRACKS]; /* MOVIE_KEY_EXPRESSION */
    u32 expression_count;
    /* APARAM_FACE_SEQUENCE: MOVIE_KEY_SELECT keys naming the sequence, the
     * duration its length */
    MovieTrack face;
    bool has_face;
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

/* The Sound track's sound system calls. create: CreateSound for the key
 * (flags from its loop / voice / 3D settings), 0 when it cannot be loaded,
 * *out_length_ms its GetLengthMs; stop: Stop; start: set the volume (an
 * event sound), the 3D position and radii or the 2D pan from the key, seek
 * to offset_ms when it is >= 0, and play when play is set (the entity's
 * sound proxy); update: the per-frame position update of a 3D sound. */
typedef struct MovieSoundHooks {
    void *user;
    u32 (*create)(void *user, const MovieKey *key, i32 *out_length_ms);
    void (*stop)(void *user, u32 sound);
    void (*start)(void *user, u32 sound, const MovieKey *key, i32 offset_ms, bool play);
    void (*update)(void *user, u32 sound);
} MovieSoundHooks;

/* The Expression track's morphing (IMorphing of the entity's character):
 * StopMorph, StartMorph with the key's amplitude and blend times started
 * at start_time seconds into the key, then SetMorphSpeed 0. */
typedef struct MovieExpressionHooks {
    void *user;
    void (*morph)(void *user, const MovieKey *key, f32 start_time);
} MovieExpressionHooks;

/* The Facial Sequence track's facial instance on the Track View layer:
 * load is LoadFacialSequence (false when it cannot be loaded, *out_length
 * its time range length), is_playing IsPlaySequence of that sequence,
 * play_paused PlaySequence then PauseSequence, seek SeekSequence, stop
 * StopSequence. */
typedef struct MovieFaceHooks {
    void *user;
    bool (*load)(void *user, const char *name, f32 *out_length);
    bool (*is_playing)(void *user, const char *name);
    void (*play_paused)(void *user, const char *name);
    void (*seek)(void *user, f32 t);
    void (*stop)(void *user);
} MovieFaceHooks;

/* SSoundInfo */
typedef struct MovieEntitySound {
    i32 last_key;
    char last_filename[MOVIE_SELECT_NAME_SIZE];
    u32 sound; /* 0 = none */
    i32 length_ms;
    bool is_3d;
} MovieEntitySound;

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
    MovieSoundHooks sound_hooks;
    MovieExpressionHooks expression_hooks;
    MovieFaceHooks face_hooks;
    MovieEntitySound sounds[MOVIE_ENTITY_SOUND_TRACKS];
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
/* A new empty Sound track; its index, or -1 when the node is full. */
i32 movie_entity_node_add_sound_track(MovieEntityNode *node);
/* A new empty Expression track; its index, or -1 when the node is full. */
i32 movie_entity_node_add_expression_track(MovieEntityNode *node);
/* CAnimEntityNode::Animate at context time. Tracks without keys are
 * skipped; a scale below 0.01 on any axis is ignored; the event and visible
 * tracks are skipped while resetting. When the position, rotation or scale
 * changed (from the node's last value or the entity's), the node keeps the
 * new values and writes only the changed ones to the entity. A Noise track
 * with keys adds Noise1D(time * freq + (15, 55.1, 101.2) * freq) * amp to
 * the position and, in degrees, to the rotation's XYZ angles. A LookAt
 * track with keys aims the look IK, and each Sound track plays its active
 * key's sound (neither while resetting). The Facial Sequence track plays
 * its active key's sequence paused and seeks it to the time into the key
 * until its length, then stops it (not while resetting). Reset also stops the sounds. */
void movie_entity_node_animate(MovieEntityNode *node, f32 time, bool resetting);
/* The same with the frame's single_frame flag, which the Sound track reads
 * (a single frame applies the active key again). */
void movie_entity_node_animate_frame(MovieEntityNode *node, f32 time, bool single_frame,
                                     bool resetting);
