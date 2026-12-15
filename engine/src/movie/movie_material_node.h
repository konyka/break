#pragma once

/* The reference Track View material node (CAnimMaterialNode, the reference
 * MaterialNode.cpp): the node's name names a material ("Name", or
 * "Name.[n]" for its sub-material n), and its tracks animate that
 * material's shader resources: opacity, the diffuse, specular and emission
 * colours, the specular shininess and the shader's float parameters. */

#include "movie_spline.h"
#include "movie_track.h"

/* EMaterialNodeParam (APARAM_USER 100 + n). */
typedef enum MovieMaterialParam {
    MOVIE_MATERIAL_OPACITY = 101,
    MOVIE_MATERIAL_AMBIENT = 102,
    MOVIE_MATERIAL_DIFFUSE = 103,
    MOVIE_MATERIAL_SPECULAR = 104,
    MOVIE_MATERIAL_EMISSION = 105,
    MOVIE_MATERIAL_SHININESS = 106,
    /* Shader Param 1..9: 200..208 */
    MOVIE_MATERIAL_SHADER_PARAM_1 = 200,
} MovieMaterialParam;

#define MOVIE_MATERIAL_SHADER_PARAMS 9u
#define MOVIE_MATERIAL_MAX_TRACKS 16u
/* The reference copies the material name before ".[" into 64 bytes. */
#define MOVIE_MATERIAL_NAME_MAX 63u

/* find: FindMaterial(name) (sub < 0) or its GetSubMtl(sub); false when
 * there is no such material or it has no shader resources; on true
 * *out_shader_params is the number of shader parameters. set_float writes
 * opacity, shininess or shader parameter index; set_color writes the
 * diffuse, specular or emission colour (r, g, b from x, y, z). */
typedef struct MovieMaterialNodeHooks {
    void *user;
    bool (*find)(void *user, const char *material, i32 sub, u32 *out_shader_params);
    void (*set_float)(void *user, const char *material, i32 sub, MovieMaterialParam param,
                      u32 index, f32 value);
    void (*set_color)(void *user, const char *material, i32 sub, MovieMaterialParam param,
                      MovieVec3 value);
} MovieMaterialNodeHooks;

/* One track: a float track (tracks[0]) or a colour, the compound of three
 * float sub-tracks. */
typedef struct MovieMaterialTrack {
    i32 param;
    MovieFloatTrack tracks[3];
} MovieMaterialTrack;

typedef struct MovieMaterialNode {
    u32 track_mask;
    char name[MOVIE_SELECT_NAME_SIZE];
    MovieMaterialTrack tracks[MOVIE_MATERIAL_MAX_TRACKS];
    u32 track_count;
    MovieMaterialNodeHooks hooks;
} MovieMaterialNode;

/* GetParamInfoFromId: the node's supported parameters. */
bool movie_material_param_supported(i32 param);
/* The colour parameters (AVALUE_VECTOR), ambient included. */
bool movie_material_param_is_color(i32 param);
void movie_material_node_init(MovieMaterialNode *node, const char *name,
                              const MovieMaterialNodeHooks *hooks);
void movie_material_node_set_hooks(MovieMaterialNode *node, const MovieMaterialNodeHooks *hooks);
/* A new empty track for a supported parameter, in order; NULL when the
 * parameter is not supported or the node is full. */
MovieMaterialTrack *movie_material_node_add_track(MovieMaterialNode *node, i32 param);
/* Animate: nothing without tracks; otherwise the material is looked up and
 * each track, in order, writes its value at time. Ambient is never written
 * (the reference has no case for it); a shader parameter past the
 * material's count is skipped. */
void movie_material_node_animate(MovieMaterialNode *node, f32 time);
