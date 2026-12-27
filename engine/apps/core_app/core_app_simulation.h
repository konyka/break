#pragma once

#include "core_app_input.h"
#include "core_app_actions.h"
#include "core_app_network.h"

#include <ecs/ecs.h>
#include <physics/character.h>
#include <physics/physics.h>
#include <runtime/runtime_types.h>

#define CORE_APP_FIXED_DT (1.0f / 60.0f)
#define CORE_APP_FIXED_DT_NS 16666667ull
#define CORE_APP_MAX_SUBSTEPS 8u
#define CORE_APP_TOUCH_STICK_RADIUS 0.1f

typedef struct CoreAppSimulationDesc {
    World *world;
    BreakKernel *actor_runtime;
    PhysicsWorld *physics;
    Entity user;
    Vec3 spawn;
    /* Optional action bindings from a loaded asset. An action the file does
     * not name keeps the built-in default, so a partial file never leaves an
     * action unbound. NULL = built-in defaults only. */
    const InputBindings *bindings;
} CoreAppSimulationDesc;

typedef struct CoreAppMoveIntent {
    f32 forward;
    f32 strafe;
    bool jump;
    bool interact;
    BreakKernelStance stance;
} CoreAppMoveIntent;

typedef struct CoreAppAccumulator {
    u64 remainder_ns;
    u64 dropped_ns;
} CoreAppAccumulator;

typedef struct CoreAppSimulation CoreAppSimulation;

/* The first action in `bindings` that core_app does not define, or NULL when
 * every name is known (or `bindings` is NULL). A misspelt action would
 * otherwise be dropped silently and the default kept. */
const char *core_app_simulation_unknown_action(const InputBindings *bindings);
CoreAppSimulation *core_app_simulation_create(const CoreAppSimulationDesc *desc);
void core_app_simulation_destroy(CoreAppSimulation *simulation);
BreakRuntimeError core_app_simulation_intent(CoreAppSimulation *simulation,
                                             const CoreAppInputFrame *frame,
                                             CoreAppMoveIntent *out);
BreakRuntimeError core_app_simulation_tick(CoreAppSimulation *simulation,
                                           const CoreAppInputFrame *frame);
BreakRuntimeError core_app_simulation_user_position(
    const CoreAppSimulation *simulation, Vec3 *out);
BreakRuntimeError core_app_simulation_user_velocity(
    const CoreAppSimulation *simulation, Vec3 *out);
/* Seconds the User has been off the ground: each tick adds the fixed step
 * while ungrounded and resets to 0 when grounded (reference inAir stat). */
BreakRuntimeError core_app_simulation_user_in_air(
    const CoreAppSimulation *simulation, f32 *out);
/* Restores a saved position and velocity. Grounding is recomputed on the
 * next tick. */
BreakRuntimeError core_app_simulation_restore_user(CoreAppSimulation *simulation,
                                                   Vec3 position, Vec3 velocity);
BreakRuntimeError core_app_simulation_place_user(CoreAppSimulation *simulation,
                                                Vec3 position);
u64 core_app_simulation_tick_count(const CoreAppSimulation *simulation);

u32 core_app_accumulator_advance(CoreAppAccumulator *accumulator, u64 elapsed_ns);

/* Remote users in the level: a fixed table of CORE_APP_LEVEL_USERS_MAX
 * slots, each a CharacterController with the local user's radius and
 * height. Pure: it touches only the physics world it is handed, so the same
 * intents in the same order give bitwise identical states. */
typedef struct CoreAppLevelUserSlot {
    u64 session;
    CharacterController character;
    bool live;
    u64 steps;    /* character_update calls since the slot joined */
    i32 last_ax;  /* the last consumed input, reused by frames without one */
    i32 last_ay;
    u32 last_buttons; /* held buttons of the last consumed input */
    /* drives the level vehicle: the input is kept and the step is counted,
     * but the character does not move (core_app places it on the chassis), so
     * the step count still matches the inputs a predicting client sent */
    bool seated;
} CoreAppLevelUserSlot;

typedef struct CoreAppLevelUsers CoreAppLevelUsers;
struct CoreAppLevelUsers {
    CoreAppLevelUserSlot slots[CORE_APP_LEVEL_USERS_MAX];
    Vec3 spawn;
};

typedef struct CoreAppLevelUserActors {
    Entity entities[CORE_APP_LEVEL_USERS_MAX];
    u64 sessions[CORE_APP_LEVEL_USERS_MAX];
} CoreAppLevelUserActors;

BreakRuntimeError core_app_level_user_actors_sync(CoreAppLevelUserActors *actors, World *world,
                                                  BreakKernel *kernel, u32 class_id,
                                                  const CoreAppLevelUsers *users);
BreakRuntimeError core_app_level_user_actors_clear(CoreAppLevelUserActors *actors,
                                                   BreakKernel *kernel);

/* What one apply did, each list in ascending slot order. applied holds the
 * kept present intents as given (what a record file stores); states[i]
 * stepped with stepped_ax/ay[i], the slot's last input; joins
 * hold the spawn position with flags LIVE; leaves hold the last position and
 * old session with flags 0; states hold every live slot after its step, in
 * step order. rejected counts the intents that were dropped. */
typedef struct CoreAppLevelUserEvents {
    CoreAppLevelUserIntent applied[CORE_APP_LEVEL_USERS_MAX];
    u32 applied_count;
    CoreAppLevelUserState joins[CORE_APP_LEVEL_USERS_MAX];
    u32 join_count;
    CoreAppLevelUserState leaves[CORE_APP_LEVEL_USERS_MAX];
    u32 leave_count;
    CoreAppLevelUserState states[CORE_APP_LEVEL_USERS_MAX];
    i32 stepped_ax[CORE_APP_LEVEL_USERS_MAX];
    i32 stepped_ay[CORE_APP_LEVEL_USERS_MAX];
    u32 state_count;
    /* slots whose interact button went from released to held this tick */
    u32 interact_slots[CORE_APP_LEVEL_USERS_MAX];
    u32 interact_count;
    u32 rejected;
} CoreAppLevelUserEvents;

/* Clears every slot and sets the spawn point; a non-finite spawn is INVALID
 * and leaves the table untouched. */
BreakRuntimeError core_app_level_users_reset(CoreAppLevelUsers *users, Vec3 spawn);

bool core_app_level_user_view_target_allows(
    const CoreAppLevelUserIntent *intent, Vec3 eye, Vec3 target);
bool core_app_level_user_view_segment_aabb_allows(
    const CoreAppLevelUserIntent *intent, Vec3 eye,
    f32 reach, AABB bounds);

/* One level tick. An intent is dropped (counted in rejected, otherwise as if
 * absent) when its slot is >= CORE_APP_LEVEL_USERS_MAX or not above the last
 * kept slot, when it is present with session 0, or when |ax| or |ay| exceeds
 * CORE_APP_PREDICTION_MAX_ACCEL. A live slot leaves when no present intent
 * names it or its session changed; then every present slot that is not live
 * joins at spawn + (0.9 * (slot + 1), 0, 0). Finally each live slot, in
 * ascending order, steps once by CORE_APP_FIXED_DT through
 * break_kernel_move_wish (strafe = ax / 8, forward = ay / 8, camera_yaw 0,
 * no jump) and character_update, and counts the step in `steps`. An intent
 * with has_input sets the slot's last input; one without it steps with the
 * last input (zero after a join), as the reference's network input handler
 * reuses its current input every frame. The buttons follow the same rule;
 * a slot whose interact button goes from released to held is listed in
 * interact_slots. Buttons other than CORE_APP_LEVEL_USER_BUTTON_INTERACT
 * reject the intent. A seated slot keeps its input, counts the step and is
 * listed in states, but its character does not move.
 * intents may be NULL only when count is 0. NULL users, physics or events
 * are INVALID and change nothing. */
BreakRuntimeError core_app_level_users_apply(CoreAppLevelUsers *users, PhysicsWorld *physics,
                                             const CoreAppLevelUserIntent *intents, u32 count,
                                             CoreAppLevelUserEvents *events);
