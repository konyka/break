#pragma once

/* The reference Track View camera node (CAnimCameraNode, the reference
 * AnimCameraNode.cpp): an entity node with a field of view track. While its
 * entity is the movie camera, its field of view goes into the movie camera
 * parameters. */

#include "movie_entity_node.h"
#include "movie_scene_node.h"

typedef struct MovieCameraNode {
    MovieEntityNode entity;
    char name[MOVIE_SELECT_NAME_SIZE];
    u32 entity_id; /* the reference m_EntityId */
    MovieFloatTrack fov; /* degrees */
    bool has_fov;
    f32 fov_degrees; /* m_fFOV, 60 by default */
    MovieCameraParams *camera_params;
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
void movie_camera_node_reset(MovieCameraNode *node);
/* GetParamValue(APARAM_FOV): the track's value, else the node's. */
f32 movie_camera_node_fov(MovieCameraNode *node, f32 time);
/* A camera_fov callback for MovieSceneNodeHooks over nodes[0..count). */
typedef struct MovieCameraNodeSet {
    MovieCameraNode **nodes;
    u32 count;
} MovieCameraNodeSet;
bool movie_camera_node_set_fov(void *set, const char *name, f32 time, f32 *out_degrees);
