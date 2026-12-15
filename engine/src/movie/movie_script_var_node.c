#include "movie_script_var_node.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define MOVIE_SCRIPT_VAR_UNSET (-1e-20f)

void movie_script_var_node_init(MovieScriptVarNode *node, const char *name,
                                const MovieScriptVarNodeHooks *hooks) {
    if (!node) return;
    memset(node, 0, sizeof(*node));
    snprintf(node->name, sizeof(node->name), "%s", name ? name : "");
    movie_float_track_init(&node->track);
    movie_script_var_node_set_hooks(node, hooks);
    node->value = MOVIE_SCRIPT_VAR_UNSET;
}

void movie_script_var_node_set_hooks(MovieScriptVarNode *node,
                                     const MovieScriptVarNodeHooks *hooks) {
    if (!node) return;
    memset(&node->hooks, 0, sizeof(node->hooks));
    if (hooks) node->hooks = *hooks;
}

void movie_script_var_node_reset(MovieScriptVarNode *node) {
    if (node) node->value = MOVIE_SCRIPT_VAR_UNSET;
}

/* SetScriptValue */
static void set_script_value(const MovieScriptVarNode *node) {
    const char *dot = strchr(node->name, '.');
    if (!dot) {
        if (node->hooks.set_global) node->hooks.set_global(node->hooks.user, node->name, node->value);
        return;
    }
    {
        char table[MOVIE_SELECT_NAME_SIZE];
        const usize length = (usize)(dot - node->name);
        memcpy(table, node->name, length);
        table[length] = '\0';
        if (node->hooks.set_in_table) {
            (void)node->hooks.set_in_table(node->hooks.user, table, dot + 1, node->value);
        }
    }
}

void movie_script_var_node_animate(MovieScriptVarNode *node, f32 time) {
    f32 value;
    if (!node || !isfinite(time) || !movie_track_type_allowed(node->track_mask, 4)) return;
    value = node->value;
    if (node->has_value) (void)movie_float_track_get_value(&node->track, time, &value);
    if (value != node->value) {
        node->value = value;
        set_script_value(node);
    }
}
