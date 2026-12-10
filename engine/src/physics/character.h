#pragma once
#include <core/types.h>
#include <math/math.h>
#include <physics/physics.h>

typedef struct {
    Vec3  position;
    Vec3  velocity;
    f32   radius;
    f32   height;
    f32   slope_limit;
    f32   step_height;
    bool  grounded;
    bool  jump_requested;
    /* Generation-carrying support from the last vertical resolve; invalid
     * when unsupported. Resolve with physics_body_resolve before use. */
    PhysicsBodyHandle ground_body;
    /* Same layer/mask rule as rigid bodies (physics_body_set_collision_filter):
     * the capsule only resolves against, stands on or pushes a body when each
     * side's layer is in the other's mask. character_create sets 1 / ~0u. */
    u32   collision_layer;
    u32   collision_mask;
} CharacterController;

CharacterController character_create(Vec3 pos, f32 radius, f32 height);
void    character_update(CharacterController *cc, PhysicsWorld *pw, f32 dt,
                          Vec3 move_input, bool jump);
Vec3    character_get_position(const CharacterController *cc);
bool    character_is_grounded(const CharacterController *cc);

bool    physics_sweep_test(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                            PhysicsBodyHandle ignore_body, Vec3 *out_hit_pos, f32 *out_t);
bool    physics_sweep_test_ex(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                               PhysicsBodyHandle ignore_body, Vec3 *out_hit_pos, f32 *out_t,
                               PhysicsBodyHandle *out_body, Vec3 *out_normal);
/* physics_sweep_test_ex that only hits bodies whose collision_layer has a bit
 * in `mask`, the physics_raycast_filtered rule: layer-0 bodies are never hit
 * and mask 0 hits nothing. physics_sweep_test/_ex stay unfiltered. */
bool    physics_sweep_test_filtered(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                                     PhysicsBodyHandle ignore_body, u32 mask, Vec3 *out_hit_pos,
                                     f32 *out_t, PhysicsBodyHandle *out_body, Vec3 *out_normal);
/* physics_sweep_test_ex on behalf of `body`: ignores `body` itself and only
 * hits bodies that pass physics_pair_passes_filter with it, the same two-way
 * layer/mask rule the solver uses. A stale or invalid `body` hits nothing. */
bool    physics_sweep_test_for_body(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                                     PhysicsBodyHandle body, Vec3 *out_hit_pos, f32 *out_t,
                                     PhysicsBodyHandle *out_body, Vec3 *out_normal);
