#pragma once

/* The reference Track View console variable node (CAnimCVarNode, the
 * reference CVarNode.cpp): the node's name is a console variable, and its
 * one float track (APARAM_FLOAT_1) sets that variable while the sequence
 * plays. */

#include "movie_spline.h"
#include "movie_track.h"

/* The console variables, by name: GetCVar(name)->GetFVal() and Set(float).
 * Both return false when there is no such variable. */
typedef struct MovieCVarNodeHooks {
    void *user;
    bool (*get)(void *user, const char *name, f32 *out_value);
    bool (*set)(void *user, const char *name, f32 value);
} MovieCVarNodeHooks;

typedef struct MovieCVarNode {
    u32 track_mask;
    char name[MOVIE_SELECT_NAME_SIZE];
    MovieFloatTrack track; /* the Value track */
    bool has_value;
    f32 value; /* m_value: the last value set, -1e-20 after a reset */
    MovieCVarNodeHooks hooks;
} MovieCVarNode;

/* The constructor and SetName: m_value starts at -1e-20, then takes the
 * variable's current value when it exists. */
void movie_cvar_node_init(MovieCVarNode *node, const char *name, const MovieCVarNodeHooks *hooks);
/* New hooks for a loaded node: SetName again, so m_value is the variable's
 * current value (or -1e-20 when there is none); the track is kept. */
void movie_cvar_node_set_hooks(MovieCVarNode *node, const MovieCVarNodeHooks *hooks);
/* Reset (and Resume): m_value back to -1e-20. */
void movie_cvar_node_reset(MovieCVarNode *node);
/* Animate: the track's value at time (the node's value without a track);
 * when it differs from the node's value the node keeps it and sets the
 * variable. */
void movie_cvar_node_animate(MovieCVarNode *node, f32 time);
