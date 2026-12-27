#pragma once

#include "core_app_network.h"

#include <network/break_combat_wire.h>

typedef struct CoreAppRemoteInput CoreAppRemoteInput;
typedef struct CoreAppRemoteInputStats {
    u64 fire_edges;
    u64 fire_requests_sent;
    u64 fire_shot_acks;
    u64 fire_view_waits;
    u64 fire_pending;
    u32 quit_requested;
    u64 fire_repeats;
    u64 fire_backpressure;
} CoreAppRemoteInputStats;

BreakRuntimeError core_app_remote_input_open(
    CoreAppRemoteInput **out, const char *scenario_path, const char *bindings_path);
CoreAppRemoteInput *core_app_remote_input_create(
    const char *scenario_path, const char *bindings_path);
void core_app_remote_input_destroy(CoreAppRemoteInput *input);
BreakRuntimeError core_app_remote_input_accept_snapshot(
    CoreAppRemoteInput *input, const CoreAppSnapshot *snapshot);
BreakRuntimeError core_app_remote_input_prepare(
    CoreAppRemoteInput *input, u64 accepted_level,
    u64 presented_level, u64 presented_tick,
    BreakCombatFireRequest *out_request, bool *out_ready);
BreakRuntimeError core_app_remote_input_mark_sent(
    CoreAppRemoteInput *input, const BreakCombatFireRequest *request);
void core_app_remote_input_acknowledge(
    CoreAppRemoteInput *input, const BreakCombatEvent *event);
/* True once quit has been applied, every scenario event consumed, every fire
 * request acknowledged and, when interact presses are latched, every press
 * sent with its released input after it. */
bool core_app_remote_input_done(const CoreAppRemoteInput *input);
/* The level-user movement input for the scenario state the snapshots have
 * applied so far, in the prediction wire layout: little-endian i32 ax, ay,
 * az, where the server moves with strafe = ax / 8 and forward = ay / 8.
 * The held actions and the first active touch stick give the same
 * forward/strafe intent as core_app_simulation_intent, clamped to [-1, 1]
 * and rounded to the nearest eighth. With the interact latch on, az is
 * CORE_APP_LEVEL_USER_BUTTON_INTERACT for one input per interact press seen
 * since the previous input, and 0 on the input after it, so the server sees
 * every press as one released-to-held edge; with the latch off az is 0.
 * INVALID (and zeroed output) on NULL. */
BreakRuntimeError core_app_remote_input_move(
    CoreAppRemoteInput *input, u8 out[CORE_APP_PREDICTION_INPUT_BYTES]);
/* The local view yaw in 1/65536 turns (wrapping): the reference rotateyaw
 * integration, each accepted snapshot frame adding the rotate_yaw delta
 * times 0.00333 * 45 radians (mouseSensitivity with the default
 * cl_sensitivity). INVALID on NULL. */
BreakRuntimeError core_app_remote_input_view_yaw(const CoreAppRemoteInput *input,
                                                 u32 *out_yaw);
/* The local view pitch in radians: rotate_pitch integrated like the yaw and
 * clamped to the reference stance limits (stand and crouch +-80 degrees,
 * prone -35..45 degrees; the reference stance angle limits). Positive looks
 * up. INVALID on NULL. */
BreakRuntimeError core_app_remote_input_view_pitch(const CoreAppRemoteInput *input,
                                                   f64 *out_pitch);
/* The reference cl_invertMouse: negates the rotate_pitch delta before it
 * integrates into the view pitch; the yaw is unchanged. INVALID on NULL. */
BreakRuntimeError core_app_remote_input_set_invert_mouse(CoreAppRemoteInput *input,
                                                         bool invert);
/* Latch interact presses for core_app_remote_input_move. Only a client that
 * produces movement inputs (a level user) should enable it: nothing else
 * drains the latch, and a pending press keeps the scenario from being done.
 * Off by default. INVALID on NULL. */
BreakRuntimeError core_app_remote_input_set_latch_interact(CoreAppRemoteInput *input,
                                                           bool latch);
/* Repeat the held fire action at most once per accepted snapshot. Off by
 * default; disabling leaves already queued requests available for ACK. */
BreakRuntimeError core_app_remote_input_set_automatic_fire(CoreAppRemoteInput *input,
                                                           bool enabled);
void core_app_remote_input_stats(
    const CoreAppRemoteInput *input, CoreAppRemoteInputStats *out);
