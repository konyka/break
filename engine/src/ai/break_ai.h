#pragma once
/*
 * Navigation, sight, and a small behavior tree.
 * Formal optional library: not linked into engine, engine_demo, or dxx_break.
 * The baker takes a plain heightfield. It does not include the renderer.
 */
#include <core/types.h>
#include <ecs/ecs.h>
#include <math/math.h>

#ifdef __cplusplus
extern "C" {
#endif


#define BREAK_NAV_MAX_POINTS 256u
#define BREAK_SIGHT_MAX_TARGETS 8u
#define BREAK_STEER_MAX_NEIGHBORS 16u
#define BREAK_NAV_TILE_METERS 32.0f

typedef struct BreakNavHeightfield {
    const f32 *heights; /* row-major, index = z * width + x */
    u32 width;
    u32 depth;
    f32 origin_x;
    f32 origin_z;
    f32 cell;
    f32 height_scale;
} BreakNavHeightfield;

typedef struct BreakNavMesh BreakNavMesh;

BreakNavMesh *break_nav_bake_heightfield(const BreakNavHeightfield *field,
                                         f32 walkable_slope_deg,
                                         f32 agent_radius);
void          break_nav_mesh_destroy(BreakNavMesh *mesh);
bool          break_nav_same_component(const BreakNavMesh *mesh, Vec3 a, Vec3 b);

typedef struct BreakNavPath {
    Vec3 points[BREAK_NAV_MAX_POINTS];
    u32 count;
} BreakNavPath;

typedef enum BreakNavError {
    BREAK_NAV_OK = 0,
    BREAK_NAV_INVALID,
    BREAK_NAV_OVERLOAD,
    BREAK_NAV_FAILED,
    BREAK_NAV_STALE,
    BREAK_NAV_REJECTED
} BreakNavError;

#define BREAK_AI_MAX_OBSTACLES 4096u
#define BREAK_AI_MAX_AGENTS 1024u
#define BREAK_AI_MAX_CACHED_PATHS 256u
#define BREAK_AI_MAX_SMART_OBJECTS 1024u
#define BREAK_AI_MAX_FORMATIONS 256u
#define BREAK_AI_MAX_FORMATION_MEMBERS 32u

typedef struct BreakAiRuntime BreakAiRuntime;

typedef struct BreakAiRuntimeDesc {
    u32 max_obstacles;
    u32 max_agents;
    u32 max_cached_paths;
    u32 max_smart_objects;
    u32 max_formations;
} BreakAiRuntimeDesc;

typedef struct BreakAiObstacleHandle {
    u32 index;
    u32 generation;
} BreakAiObstacleHandle;

typedef struct BreakAiObstacleDesc {
    f32 min_x;
    f32 min_z;
    f32 max_x;
    f32 max_z;
} BreakAiObstacleDesc;

typedef struct BreakAiPath {
    BreakNavPath path;
    u32 nav_version;
} BreakAiPath;

BreakAiRuntime *break_ai_runtime_create(BreakNavMesh *mesh, const BreakAiRuntimeDesc *desc);
void break_ai_runtime_destroy(BreakAiRuntime *runtime);
BreakNavError break_ai_obstacle_add(BreakAiRuntime *runtime, const BreakAiObstacleDesc *desc,
                                    BreakAiObstacleHandle *out);
BreakNavError break_ai_obstacle_update(BreakAiRuntime *runtime, BreakAiObstacleHandle handle,
                                       const BreakAiObstacleDesc *desc);
BreakNavError break_ai_obstacle_remove(BreakAiRuntime *runtime, BreakAiObstacleHandle handle);
u32 break_ai_nav_version(const BreakAiRuntime *runtime);
BreakNavError break_ai_find_path(BreakAiRuntime *runtime, Vec3 start, Vec3 end,
                                 u32 expected_version, BreakAiPath *out);
bool break_ai_path_is_current(const BreakAiRuntime *runtime, const BreakAiPath *path);

BreakNavError break_nav_find_path(const BreakNavMesh *mesh, Vec3 start, Vec3 end,
                                  BreakNavPath *out);

typedef struct BreakNavFollower {
    BreakNavPath path;
    u32 cursor;
    f32 arrive_radius;
} BreakNavFollower;

/* A path with count > BREAK_NAV_MAX_POINTS is rejected and the follower is
 * left empty (arrived). wish returns zero for such a follower. */
void break_nav_follow_reset(BreakNavFollower *follower, const BreakNavPath *path, f32 arrive_radius);
Vec3 break_nav_follow_wish(BreakNavFollower *follower, Vec3 position, f32 speed, f32 dt);
bool break_nav_follow_arrived(const BreakNavFollower *follower);

typedef struct BreakSight {
    Vec3 eye;
    Vec3 forward; /* must be approximately unit length */
    f32 distance;
    f32 half_angle_rad;
} BreakSight;

typedef struct BreakSightTarget {
    Entity entity;
    Vec3 point;
} BreakSightTarget;

typedef bool (*BreakSightRayFn)(void *user, Vec3 from, Vec3 to);

/* A non-finite eye or target point returns BREAK_NAV_INVALID before any ray
 * test and leaves *out_count unchanged. A target whose offset from the eye
 * overflows makes the cone test NaN and is treated as not visible. */

BreakNavError break_sight_query(const BreakSight *sight,
                                const BreakSightTarget *targets, u32 target_count,
                                BreakSightRayFn ray_clear, void *user,
                                Entity *out_visible, u32 cap, u32 *out_count);

typedef struct BreakBlackboard {
    Entity target;
    Vec3 last_seen;
    bool seen;
    bool attack;
} BreakBlackboard;

typedef enum BreakNodeKind {
    BREAK_NODE_SELECTOR = 1,
    BREAK_NODE_SEQUENCE,
    BREAK_NODE_LEAF
} BreakNodeKind;

typedef enum BreakLeafKind {
    BREAK_LEAF_IDLE = 1,
    BREAK_LEAF_CHASE,
    BREAK_LEAF_ATTACK
} BreakLeafKind;

typedef struct BreakNode {
    BreakNodeKind kind;
    BreakLeafKind leaf;
    u16 child_begin;
    u16 child_count;
} BreakNode;

typedef enum BreakBehaveStatus {
    BREAK_BEHAVE_SUCCESS = 1,
    BREAK_BEHAVE_FAILURE,
    BREAK_BEHAVE_RUNNING
} BreakBehaveStatus;

typedef struct BreakBehaveResult {
    BreakBehaveStatus status;
    Vec3 wish;
    bool attack;
} BreakBehaveResult;

BreakBehaveStatus break_behavior_tick(const BreakNode *nodes, u32 node_count, u32 root,
                                      BreakBlackboard *board,
                                      BreakNavFollower *follower,
                                      Vec3 self_position, f32 dt,
                                      BreakBehaveResult *out);

typedef struct BreakSteerNeighbor {
    Vec3 position;
    f32 radius;
} BreakSteerNeighbor;

Vec3 break_steer_avoid(Vec3 self, f32 self_radius, Vec3 wish,
                       const BreakSteerNeighbor *neighbors, u32 count);

/* CAIRadialOccypancy: blocked angular spans around an agent on the XZ
 * plane, measured from axis_x towards axis_y, each within [-pi, pi]. */
#define BREAK_STEER_OCCUPANCY_MAX_SPANS 32u

typedef struct BreakSteerOccupancySpan {
    f32 smin;
    f32 smax;
} BreakSteerOccupancySpan;

typedef struct BreakSteerOccupancy {
    Vec3 center;
    Vec3 axis_x;
    Vec3 axis_y;
    f32 radius;
    u32 span_count;
    BreakSteerOccupancySpan spans[BREAK_STEER_OCCUPANCY_MAX_SPANS];
} BreakSteerOccupancy;

/* Reset: axis_x is forward flattened to XZ and normalized; a forward with no
 * horizontal part or a non-finite/non-positive radius is INVALID. */
BreakNavError break_steer_occupancy_reset(BreakSteerOccupancy *occupancy, Vec3 center,
                                          Vec3 forward, f32 radius);
/* The add calls return OVERLOAD and leave the spans unchanged when the merged
 * table would exceed BREAK_STEER_OCCUPANCY_MAX_SPANS. */
BreakNavError break_steer_occupancy_add_circle(BreakSteerOccupancy *occupancy, Vec3 position,
                                               f32 radius);
BreakNavError break_steer_occupancy_add_line(BreakSteerOccupancy *occupancy, Vec3 p0, Vec3 p1);
BreakNavError break_steer_occupancy_add_direction(BreakSteerOccupancy *occupancy,
                                                  Vec3 direction);
/* GetNearestUnoccupiedDirection: a direction inside a span turns to the
 * nearer edge, weighted by *bias (left 0.4 when bias < -0.1, right 0.4 when
 * bias > 0.1, otherwise right 0.75), and *bias becomes -1 or +1; a free
 * direction is returned unchanged and *bias becomes 0. */
BreakNavError break_steer_occupancy_nearest(const BreakSteerOccupancy *occupancy, Vec3 direction,
                                            f32 *bias, Vec3 *out_direction);

/* CPuppet::NavigateAroundObjects, ground puppet branch: the agent's move
 * direction is steered on an occupancy map of radius 2*avoidance_radius
 * built from its neighbours, and the desired speed slows towards min_speed
 * by 1 - (dot(old, new) + 1) / 2. The caller gathers the neighbours (the
 * reference takes up to 10 living entities within 2.5 m every 0.5 s and
 * filters by height). Vehicle neighbours block their floor rectangle,
 * grown by a quarter of their velocity and by the agent radius; 3D
 * navigation is not covered. */
#define BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS 10u

typedef struct BreakSteerOccupancyState {
    f32 bias;        /* m_steeringOccupancyBias */
    f32 adjust_time; /* m_steeringAdjustTime, in [0, 3] */
} BreakSteerOccupancyState;

typedef struct BreakSteerOccupancyAgent {
    Vec3 position;
    Vec3 body_dir;
    Vec3 move_dir;
    f32 desired_speed;
    f32 min_speed;
    f32 path_radius;
    f32 avoidance_radius;
} BreakSteerOccupancyAgent;

/* A vehicle neighbour is an oriented box: axis_right/forward/up are its
 * local x/y/z axes (reference convention: y forward, z up) in Break world
 * coordinates, local_min/max its local bounds; body_dir and path_radius are
 * not used for it. */
typedef struct BreakSteerOccupancyNeighbor {
    Vec3 position;
    Vec3 body_dir;
    Vec3 velocity;
    f32 path_radius;
    bool vehicle;
    Vec3 axis_right;
    Vec3 axis_forward;
    Vec3 axis_up;
    Vec3 local_min;
    Vec3 local_max;
} BreakSteerOccupancyNeighbor;

typedef struct BreakSteerOccupancyResult {
    Vec3 move_dir;
    f32 desired_speed;
    bool steering;
} BreakSteerOccupancyResult;

/* Without motion (|move_dir| <= 0.01 or desired_speed <= 0.01) nothing is
 * steered and the state is kept. Invalid input or more than
 * BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS neighbours is INVALID and changes
 * nothing. */
BreakNavError break_steer_occupancy_step(BreakSteerOccupancyState *state,
                                         const BreakSteerOccupancyAgent *agent,
                                         const BreakSteerOccupancyNeighbor *neighbors,
                                         u32 count, f32 dt, BreakSteerOccupancyResult *out);

/* The gather half of NavigateAroundObjects: while steering is enabled the
 * neighbour list is rebuilt when more than 0.5 s passed since the last
 * gather or steering was just enabled. A candidate is kept when its
 * vertical extent overlaps [agent.y, agent.y + 2.5] and its centre is within
 * min(2.5, distance to the path end) plus its own radius on XZ (the
 * reference intersects a physics cylinder with entity geometry); the agent
 * itself is skipped and at most BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS are kept
 * in candidate order. Enabled/hostility checks are the caller's. */
typedef struct BreakSteerOccupancyCandidate {
    BreakSteerOccupancyNeighbor neighbor;
    f32 radius;
    f32 bottom;
    f32 top;
    bool is_self;
} BreakSteerOccupancyCandidate;

typedef struct BreakSteerOccupancyGather {
    f64 last_time;
    bool last_enabled;
    u32 count;
    BreakSteerOccupancyNeighbor neighbors[BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS];
} BreakSteerOccupancyGather;

BreakNavError break_steer_occupancy_gather(BreakSteerOccupancyGather *gather, bool enabled,
                                           f64 now, Vec3 position, Vec3 path_end,
                                           const BreakSteerOccupancyCandidate *candidates,
                                           u32 count, bool *out_gathered);

/* CPuppet::GetNavInteraction with GetObjectType: whether a navigator steers
 * around an obstacle. Kinds map to the reference object types: PUPPET
 * (AIOBJECT_PUPPET, small agent), VEHICLE (AIOBJECT_VEHICLE, medium agent),
 * CONTROLLED (AIOBJECT_PLAYER, an actor not driven by the AI) and OTHER
 * (unknown). */
typedef enum BreakSteerObjectKind {
    BREAK_STEER_OBJECT_OTHER = 0,
    BREAK_STEER_OBJECT_PUPPET,
    BREAK_STEER_OBJECT_VEHICLE,
    BREAK_STEER_OBJECT_CONTROLLED
} BreakSteerObjectKind;

typedef struct BreakSteerObstacleInfo {
    BreakSteerObjectKind kind;
    bool hostile;          /* navigator->IsHostile(obstacle) */
    bool has_proxy;        /* the obstacle has an AI actor proxy */
    bool linked_vehicle;   /* the obstacle is inside a vehicle */
} BreakSteerObstacleInfo;

bool break_steer_nav_interaction(BreakSteerObjectKind navigator,
                                 const BreakSteerObstacleInfo *obstacle);

typedef struct BreakSteerAgent {
    Vec3 position;
    Vec3 velocity;
    f32 radius;
} BreakSteerAgent;

typedef struct BreakAiAgentDesc {
    Vec3 position;
    Vec3 velocity;
    f32 radius;
    f32 max_speed;
} BreakAiAgentDesc;

BreakNavError break_steer_avoid_velocity(Vec3 self, Vec3 self_velocity,
                                         f32 self_radius, f32 max_speed,
                                         Vec3 desired_velocity,
                                         const BreakSteerAgent *neighbors,
                                         u32 count, f32 horizon, Vec3 *out_velocity);
BreakNavError break_ai_agent_add(BreakAiRuntime *runtime, Entity entity,
                                 const BreakAiAgentDesc *desc);
BreakNavError break_ai_agent_update(BreakAiRuntime *runtime, Entity entity,
                                    const BreakAiAgentDesc *desc);
BreakNavError break_ai_agent_remove(BreakAiRuntime *runtime, Entity entity);
BreakNavError break_ai_agent_avoid(BreakAiRuntime *runtime, Entity self,
                                   Vec3 desired_velocity, f32 horizon,
                                   Vec3 *out_velocity);

typedef struct BreakAiFormationHandle {
    u32 index;
    u32 generation;
} BreakAiFormationHandle;

BreakNavError break_ai_formation_create(BreakAiRuntime *runtime, const Entity *members,
                                        u32 member_count, f32 spacing,
                                        BreakAiFormationHandle *out);
BreakNavError break_ai_formation_destroy(BreakAiRuntime *runtime,
                                         BreakAiFormationHandle handle);
BreakNavError break_ai_formation_slots(BreakAiRuntime *runtime,
                                       BreakAiFormationHandle handle,
                                       Vec3 leader_position, Vec3 leader_forward,
                                       Vec3 *out_slots, u32 cap, u32 *out_count);
BreakNavError break_ai_formation_tick(BreakAiRuntime *runtime,
                                      BreakAiFormationHandle handle, f32 dt,
                                      Vec3 *out_velocities, u32 cap, u32 *out_count);

typedef struct BreakAiSmartObjectHandle {
    u32 index;
    u32 generation;
} BreakAiSmartObjectHandle;

BreakNavError break_ai_smart_object_add(BreakAiRuntime *runtime, Vec3 position,
                                        BreakAiSmartObjectHandle *out);
BreakNavError break_ai_smart_object_remove(BreakAiRuntime *runtime,
                                           BreakAiSmartObjectHandle handle);
BreakNavError break_ai_smart_object_reserve(BreakAiRuntime *runtime,
                                            BreakAiSmartObjectHandle handle,
                                            Entity agent);
BreakNavError break_ai_smart_object_release(BreakAiRuntime *runtime,
                                            BreakAiSmartObjectHandle handle,
                                            Entity agent);
BreakNavError break_ai_smart_object_owner(BreakAiRuntime *runtime,
                                          BreakAiSmartObjectHandle handle,
                                          Entity *out_owner);

#ifdef __cplusplus
} /* extern "C" */
#endif
