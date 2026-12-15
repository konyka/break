#pragma once

/* The reference Track View script variable node (CAnimScriptVarNode, the
 * reference ScriptVarNode.cpp): the node's name is a script variable, a
 * global or "table.key", and its one float track (APARAM_FLOAT_1) sets it
 * while the sequence plays. */

#include "movie_spline.h"
#include "movie_track.h"

/* IScriptSystem::SetGlobalValue(name, value), and for "table.key"
 * GetGlobalValue(table) followed by table->SetValue(key, value); the
 * second returns false when there is no such global table. */
typedef struct MovieScriptVarNodeHooks {
    void *user;
    void (*set_global)(void *user, const char *name, f32 value);
    bool (*set_in_table)(void *user, const char *table, const char *key, f32 value);
} MovieScriptVarNodeHooks;

typedef struct MovieScriptVarNode {
    u32 track_mask;
    char name[MOVIE_SELECT_NAME_SIZE];
    MovieFloatTrack track; /* the Value track */
    bool has_value;
    f32 value; /* m_value: the last value set, -1e-20 after a reset */
    MovieScriptVarNodeHooks hooks;
} MovieScriptVarNode;

/* The constructor: m_value -1e-20 (the script value is not read). */
void movie_script_var_node_init(MovieScriptVarNode *node, const char *name,
                                const MovieScriptVarNodeHooks *hooks);
void movie_script_var_node_set_hooks(MovieScriptVarNode *node,
                                     const MovieScriptVarNodeHooks *hooks);
/* Reset (and Resume): m_value back to -1e-20. */
void movie_script_var_node_reset(MovieScriptVarNode *node);
/* Animate: the track's value at time (the node's without a track); when it
 * differs from the node's value the node keeps it and sets the variable
 * (SetScriptValue): a name without a dot is a global, otherwise the part
 * before the first dot names a global table and the rest the key. */
void movie_script_var_node_animate(MovieScriptVarNode *node, f32 time);
