#pragma once

/* The reference flow graph nodes Camera:ViewShake and Camera:ViewShakeEx
 * (CFlowNode_CameraViewShake / CFlowNode_CameraViewShakeEx in the reference
 * FlowCameraNodes.cpp): their input ports, and what an activation does to
 * the view system's shakes. */

#include <movie/movie_view.h>

/* FLOWGRAPH_SHAKE_ID */
#define MOVIE_VIEW_SHAKE_NODE_ID 24

typedef enum MovieViewShakeRestriction {
    MOVIE_VIEW_SHAKE_ANY = 0,
    MOVIE_VIEW_SHAKE_NO_VEHICLE = 1,
    MOVIE_VIEW_SHAKE_IN_VEHICLE = 2,
} MovieViewShakeRestriction;

typedef enum MovieViewShakeViewType {
    MOVIE_VIEW_SHAKE_FIRST_PERSON = 0,
    MOVIE_VIEW_SHAKE_CURRENT = 1,
} MovieViewShakeViewType;

/* The input port values. angle is in degrees and frequency in shakes per
 * second, as on the ports. duration is ViewShake's; sustain, fade_in,
 * fade_out and preset (0 = none, 1..4) are ViewShakeEx's. */
typedef struct MovieViewShakeNodeInputs {
    MovieViewShakeRestriction restriction;
    MovieViewShakeViewType view;
    bool ground_only;
    MovieVec3 angle;
    MovieVec3 shift;
    f32 duration;
    f32 frequency;
    f32 randomness;
    f32 distance;
    f32 range_min;
    f32 range_max;
    f32 sustain; /* -1 = permanent */
    f32 fade_in;
    f32 fade_out;
    i32 preset;
} MovieViewShakeNodeInputs;

/* What the node asks its host: whether the node's entity is the local
 * player (InputEntityIsLocalPlayer), whether there is a client actor, its
 * view (GetViewByEntityId, 0 = none), whether it rides a vehicle, and the
 * active view. */
typedef struct MovieViewShakeNodeHost {
    bool entity_is_local_player;
    bool has_client_actor;
    bool in_vehicle;
    u32 player_view;
    u32 active_view;
} MovieViewShakeNodeHost;

/* The port defaults of ViewShake (ex false) or ViewShakeEx (ex true). */
void movie_view_shake_node_defaults(MovieViewShakeNodeInputs *in, bool ex);

/* ProcessEvent(eFE_Activate) with the ports that are active: trigger,
 * frequency and (ViewShakeEx) stop. true when a shake was set or stopped
 * on a view. */
bool movie_view_shake_node_activate(MovieViewSystem *vs, const MovieViewShakeNodeHost *host,
                                    const MovieViewShakeNodeInputs *in, bool ex,
                                    bool trigger_active, bool frequency_active, bool stop_active);
