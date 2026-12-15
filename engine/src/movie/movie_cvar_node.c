#include "movie_cvar_node.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define MOVIE_CVAR_NODE_UNSET (-1e-20f)

void movie_cvar_node_set_hooks(MovieCVarNode *node, const MovieCVarNodeHooks *hooks) {
    f32 value;
    if (!node) return;
    memset(&node->hooks, 0, sizeof(node->hooks));
    if (hooks) node->hooks = *hooks;
    node->value = MOVIE_CVAR_NODE_UNSET;
    if (node->hooks.get && node->hooks.get(node->hooks.user, node->name, &value)) {
        node->value = value;
    }
}

void movie_cvar_node_init(MovieCVarNode *node, const char *name, const MovieCVarNodeHooks *hooks) {
    if (!node) return;
    memset(node, 0, sizeof(*node));
    snprintf(node->name, sizeof(node->name), "%s", name ? name : "");
    movie_float_track_init(&node->track);
    movie_cvar_node_set_hooks(node, hooks);
}

void movie_cvar_node_reset(MovieCVarNode *node) {
    if (node) node->value = MOVIE_CVAR_NODE_UNSET;
}

void movie_cvar_node_animate(MovieCVarNode *node, f32 time) {
    f32 value;
    if (!node || !isfinite(time) || !movie_track_type_allowed(node->track_mask, 4)) return;
    value = node->value;
    if (node->has_value) (void)movie_float_track_get_value(&node->track, time, &value);
    if (value != node->value) {
        node->value = value;
        if (node->hooks.set) (void)node->hooks.set(node->hooks.user, node->name, node->value);
    }
}
