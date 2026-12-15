#include "movie_material_node.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool movie_material_param_supported(i32 param) {
    return (param >= MOVIE_MATERIAL_OPACITY && param <= MOVIE_MATERIAL_SHININESS) ||
           (param >= MOVIE_MATERIAL_SHADER_PARAM_1 &&
            param < MOVIE_MATERIAL_SHADER_PARAM_1 + (i32)MOVIE_MATERIAL_SHADER_PARAMS);
}

bool movie_material_param_is_color(i32 param) {
    return param >= MOVIE_MATERIAL_AMBIENT && param <= MOVIE_MATERIAL_EMISSION;
}

void movie_material_node_set_hooks(MovieMaterialNode *node, const MovieMaterialNodeHooks *hooks) {
    if (!node) return;
    memset(&node->hooks, 0, sizeof(node->hooks));
    if (hooks) node->hooks = *hooks;
}

void movie_material_node_init(MovieMaterialNode *node, const char *name,
                              const MovieMaterialNodeHooks *hooks) {
    if (!node) return;
    memset(node, 0, sizeof(*node));
    snprintf(node->name, sizeof(node->name), "%s", name ? name : "");
    movie_material_node_set_hooks(node, hooks);
}

MovieMaterialTrack *movie_material_node_add_track(MovieMaterialNode *node, i32 param) {
    MovieMaterialTrack *t;
    if (!node || !movie_material_param_supported(param) ||
        node->track_count >= MOVIE_MATERIAL_MAX_TRACKS) {
        return NULL;
    }
    t = &node->tracks[node->track_count++];
    memset(t, 0, sizeof(*t));
    t->param = param;
    for (u32 i = 0u; i < 3u; ++i) movie_float_track_init(&t->tracks[i]);
    return t;
}

/* The material name and sub-material index from the node name: "Name" is
 * (Name, -1); "Name.[n]" is (Name, n - 1) where n is the decimal number
 * the rest starts with. false when the reference returns without a
 * material, or when n does not fit an i32. */
static bool material_of(const MovieMaterialNode *node, char *material, i32 *sub) {
    const char *bracket = strstr(node->name, ".[");
    if (!bracket) {
        snprintf(material, MOVIE_SELECT_NAME_SIZE, "%s", node->name);
        *sub = -1;
        return true;
    }
    {
        const usize length = (usize)(bracket - node->name);
        if (length > MOVIE_MATERIAL_NAME_MAX) return false;
        memcpy(material, node->name, length);
        material[length] = '\0';
    }
    /* an empty index parses as 0 like atoi(""), so the bound covers it
     * (the reference checks it first) */
    {
        const long long n = strtoll(bracket + 2, NULL, 10);
        if (n < 1 || n > INT32_MAX) return false;
        *sub = (i32)(n - 1);
    }
    return true;
}

void movie_material_node_animate(MovieMaterialNode *node, f32 time) {
    char material[MOVIE_SELECT_NAME_SIZE];
    i32 sub = -1;
    u32 shader_params = 0u;
    if (!node || node->track_count == 0u || !isfinite(time)) return;
    if (!material_of(node, material, &sub)) return;
    if (!node->hooks.find || !node->hooks.find(node->hooks.user, material, sub, &shader_params)) {
        return;
    }
    for (u32 i = 0u; i < node->track_count; ++i) {
        MovieMaterialTrack *t = &node->tracks[i];
        if (t->param == MOVIE_MATERIAL_AMBIENT) continue;
        if (!movie_track_type_allowed(node->track_mask,
                                      movie_material_param_is_color(t->param) ? 5 : 4)) {
            continue;
        }
        if (movie_material_param_is_color(t->param)) {
            /* CCompoundSplineTrack::GetValue(Vec3): each sub-track over the
             * value, which starts uninitialised in the reference; an empty
             * sub-track gives its default (0) */
            f32 v[3] = {0.0f, 0.0f, 0.0f};
            MovieVec3 color;
            for (u32 k = 0u; k < 3u; ++k) (void)movie_float_track_get_value(&t->tracks[k], time, &v[k]);
            color.x = v[0];
            color.y = v[1];
            color.z = v[2];
            if (node->hooks.set_color) {
                node->hooks.set_color(node->hooks.user, material, sub,
                                      (MovieMaterialParam)t->param, color);
            }
        } else {
            f32 value = 0.0f;
            u32 index = 0u;
            if (t->param >= MOVIE_MATERIAL_SHADER_PARAM_1) {
                index = (u32)(t->param - MOVIE_MATERIAL_SHADER_PARAM_1);
                if (index >= shader_params) continue;
            }
            (void)movie_float_track_get_value(&t->tracks[0], time, &value);
            if (node->hooks.set_float) {
                node->hooks.set_float(node->hooks.user, material, sub,
                                      t->param >= MOVIE_MATERIAL_SHADER_PARAM_1
                                          ? MOVIE_MATERIAL_SHADER_PARAM_1
                                          : (MovieMaterialParam)t->param,
                                      index, value);
            }
        }
    }
}
