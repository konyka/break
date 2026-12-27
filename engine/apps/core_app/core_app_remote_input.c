#include "core_app_remote_input.h"

#include "core_app_actions.h"
#include "core_app_input.h"
#include "core_app_simulation.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct RemoteFireSlot {
    BreakCombatFireRequest request;
    bool sent;
    bool acknowledged;
} RemoteFireSlot;

struct CoreAppRemoteInput {
    CoreAppScenario scenario;
    CoreAppInput *replay;
    BreakKernelActionMap *actions;
    CoreAppSnapshot latest;
    RemoteFireSlot fire[CORE_APP_SCENARIO_MAX_EVENTS];
    CoreAppRemoteInputStats stats;
    u32 fire_count;
    u32 cursor;
    u64 next_sequence;
    bool enabled;
    bool automatic_fire;
    bool fire_held;
    bool deferred_fire_edge;
    bool has_snapshot;
    bool sequence_exhausted;
    bool invert_mouse;
    /* Local view yaw and pitch in radians, integrated once per scenario
     * tick. */
    f64 view_yaw;
    f64 view_pitch;
    /* Interact presses seen since the last movement input. Inputs go out one
     * per received snapshot, many ticks apart, so the held state alone would
     * drop a tap between two inputs and merge a long hold into one. */
    u32 interact_presses;
    bool interact_sent;
    bool latch_interact;
};

/* The reference stance angle limits in radians (GetStanceAngleLimits): stand
 * and crouch -80..80 degrees, prone -35..45 degrees. */
#define CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT (80.0 * 3.14159265358979323846 / 180.0)
#define CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT (45.0 * 3.14159265358979323846 / 180.0)
#define CORE_APP_REMOTE_VIEW_PITCH_PRONE_DOWN_LIMIT (-35.0 * 3.14159265358979323846 / 180.0)

/* The reference mouseSensitivity with the default cl_sensitivity (45). */
#define CORE_APP_REMOTE_VIEW_YAW_SCALE (0.00333 * 45.0)

/* Adds this tick's rotate_yaw delta to the view yaw. */
static BreakRuntimeError remote_input_integrate_yaw(CoreAppRemoteInput *input) {
    CoreAppInputFrame frame;
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    BreakRuntimeError result = core_app_input_frame(input->replay, &frame);
    if (result != BREAK_RUNTIME_OK) return result;
    if (break_kernel_action_map_eval(input->actions, &frame.state, values,
                                     CORE_APP_ACTION_COUNT) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    input->view_yaw += (f64)values[CORE_APP_ACTION_ROTATE_YAW].delta *
                       CORE_APP_REMOTE_VIEW_YAW_SCALE;
    input->view_pitch += (f64)values[CORE_APP_ACTION_ROTATE_PITCH].delta *
                         (input->invert_mouse ? -CORE_APP_REMOTE_VIEW_YAW_SCALE
                                              : CORE_APP_REMOTE_VIEW_YAW_SCALE);
    {
        /* The reference resolves the stance crouch first (FigureOutStance),
         * so crouch and prone held together keep the crouch range. */
        const bool prone = !values[CORE_APP_ACTION_CROUCH].down &&
                           values[CORE_APP_ACTION_PRONE].down;
        const f64 upper = prone ? CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT
                                : CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT;
        const f64 lower = prone ? CORE_APP_REMOTE_VIEW_PITCH_PRONE_DOWN_LIMIT
                                : -CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT;
        if (input->view_pitch > upper) {
            input->view_pitch = upper;
        } else if (input->view_pitch < lower) {
            input->view_pitch = lower;
        }
    }
    return BREAK_RUNTIME_OK;
}

static bool remote_command_supported(CoreAppScenarioKind kind) {
    switch (kind) {
    case CORE_APP_SCENARIO_KEY:
    case CORE_APP_SCENARIO_TOUCH:
    case CORE_APP_SCENARIO_PAD:
    case CORE_APP_SCENARIO_PAD_BUTTON:
    case CORE_APP_SCENARIO_MOUSE_MOVE:
    case CORE_APP_SCENARIO_QUIT:
        return true;
    default:
        return false;
    }
}

static BreakRuntimeError remote_input_load_scenario(CoreAppRemoteInput *input,
                                                    const char *path) {
    CoreAppScenarioStatus status = core_app_scenario_load(path, &input->scenario);
    u32 i;
    if (status != CORE_APP_SCENARIO_OK) {
        fprintf(stderr, "core_app: --scenario %s: %s\n", path,
                status == CORE_APP_SCENARIO_IO ? "cannot read scenario file"
                                               : "invalid scenario");
        return BREAK_RUNTIME_INVALID;
    }
    if (input->scenario.fixed_dt_ns != CORE_APP_FIXED_DT_NS) {
        fprintf(stderr, "core_app: --scenario %s: fixed-dt-ns %llu must be %llu\n", path,
                (unsigned long long)input->scenario.fixed_dt_ns,
                (unsigned long long)CORE_APP_FIXED_DT_NS);
        return BREAK_RUNTIME_INVALID;
    }
    for (i = 0u; i < input->scenario.event_count; ++i) {
        if (!remote_command_supported(input->scenario.events[i].kind)) {
            fprintf(stderr,
                    "core_app: --scenario %s: tick %u uses a command --connect does not"
                    " support\n",
                    path, input->scenario.events[i].tick);
            return BREAK_RUNTIME_INVALID;
        }
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_input_load_bindings(const char *path,
                                                    InputBindings *bindings) {
    const char *error = NULL;
    const char *unknown_action;
    u32 line = 0u;
    memset(bindings, 0, sizeof(*bindings));
    if (!input_bindings_load_file(path, bindings, &error, &line)) {
        fprintf(stderr, "core_app: --input-bindings %s: %s", path, error ? error : "invalid");
        if (line) fprintf(stderr, " (line %u)", line);
        fputc('\n', stderr);
        return BREAK_RUNTIME_INVALID;
    }
    unknown_action = core_app_actions_unknown_action(bindings);
    if (unknown_action) {
        fprintf(stderr, "core_app: --input-bindings %s: unknown action '%s'\n", path,
                unknown_action);
        return BREAK_RUNTIME_INVALID;
    }
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_remote_input_open(
    CoreAppRemoteInput **out, const char *scenario_path, const char *bindings_path) {
    CoreAppRemoteInput *input;
    InputBindings bindings;
    const InputBindings *override = NULL;
    BreakRuntimeError result;
    if (out) *out = NULL;
    if (!out || (!scenario_path && !bindings_path)) return BREAK_RUNTIME_INVALID;
    input = (CoreAppRemoteInput *)calloc(1u, sizeof(*input));
    if (!input) return BREAK_RUNTIME_OOM;
    input->next_sequence = 1u;
    input->enabled = scenario_path != NULL;
    if (bindings_path) {
        result = remote_input_load_bindings(bindings_path, &bindings);
        if (result != BREAK_RUNTIME_OK) {
            core_app_remote_input_destroy(input);
            return result;
        }
        override = &bindings;
    }
    if (scenario_path) {
        result = remote_input_load_scenario(input, scenario_path);
        if (result != BREAK_RUNTIME_OK) {
            core_app_remote_input_destroy(input);
            return result;
        }
    }
    input->replay = core_app_input_create();
    input->actions = break_kernel_action_map_create();
    if (!input->replay || !input->actions) {
        core_app_remote_input_destroy(input);
        return BREAK_RUNTIME_OOM;
    }
    if (core_app_actions_bind(input->actions, override) != BREAK_KERNEL_OK) {
        core_app_remote_input_destroy(input);
        return BREAK_RUNTIME_INVALID;
    }
    *out = input;
    return BREAK_RUNTIME_OK;
}

CoreAppRemoteInput *core_app_remote_input_create(
    const char *scenario_path, const char *bindings_path) {
    CoreAppRemoteInput *input = NULL;
    (void)core_app_remote_input_open(&input, scenario_path, bindings_path);
    return input;
}

void core_app_remote_input_destroy(CoreAppRemoteInput *input) {
    if (!input) return;
    free(input->scenario.events);
    core_app_input_destroy(input->replay);
    break_kernel_action_map_destroy(input->actions);
    free(input);
}

static BreakRuntimeError append_fire(CoreAppRemoteInput *input, bool automatic_repeat) {
    RemoteFireSlot *slot;
    if (input->fire_count == CORE_APP_SCENARIO_MAX_EVENTS) {
        return BREAK_RUNTIME_OVERLOAD;
    }
    slot = &input->fire[input->fire_count++];
    memset(slot, 0, sizeof(*slot));
    if (automatic_repeat) {
        input->stats.fire_repeats++;
    } else {
        input->stats.fire_edges++;
    }
    input->stats.fire_pending++;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError apply_event(CoreAppRemoteInput *input,
                                     const CoreAppScenarioEvent *event,
                                     bool *tick_started, u64 time_ms) {
    CoreAppInputFrame before_frame;
    CoreAppInputFrame after_frame;
    BreakRuntimeError result;
    if (event->kind == CORE_APP_SCENARIO_QUIT) {
        input->stats.quit_requested = 1u;
        return BREAK_RUNTIME_OK;
    }
    if (!*tick_started) {
        result = core_app_input_begin_tick(input->replay, event->tick, time_ms);
        if (result != BREAK_RUNTIME_OK) return result;
        *tick_started = true;
    }
    if (event->kind == CORE_APP_SCENARIO_KEY ||
        event->kind == CORE_APP_SCENARIO_PAD_BUTTON) {
        bool pressed = false;
        result = core_app_input_frame(input->replay, &before_frame);
        if (result != BREAK_RUNTIME_OK) return result;
        result = core_app_input_apply(input->replay, event);
        if (result != BREAK_RUNTIME_OK) return result;
        result = core_app_input_frame(input->replay, &after_frame);
        if (result != BREAK_RUNTIME_OK) return result;
        result = core_app_actions_interact_pressed(input->actions, event,
                                                   &before_frame.state, &after_frame.state,
                                                   &pressed);
        if (result != BREAK_RUNTIME_OK) return result;
        if (pressed && input->latch_interact && input->interact_presses < UINT32_MAX) {
            input->interact_presses++;
        }
        result = core_app_actions_fire_pressed(input->actions, event,
                                               &before_frame.state, &after_frame.state,
                                               &pressed);
        if (result != BREAK_RUNTIME_OK) return result;
        if (input->automatic_fire) {
            result = core_app_actions_fire_down(input->actions, &after_frame.state,
                                                &input->fire_held);
            if (result != BREAK_RUNTIME_OK) return result;
            if (pressed) input->deferred_fire_edge = true;
            return BREAK_RUNTIME_OK;
        }
        return pressed ? append_fire(input, false) : BREAK_RUNTIME_OK;
    }
    return core_app_input_apply(input->replay, event);
}

BreakRuntimeError core_app_remote_input_accept_snapshot(
    CoreAppRemoteInput *input, const CoreAppSnapshot *snapshot) {
    bool tick_started = false;
    u32 started_tick = 0u;
    if (!input || !snapshot) return BREAK_RUNTIME_INVALID;
    if (!input->enabled) return BREAK_RUNTIME_OK;
    if (snapshot->frame_id == 0u) return BREAK_RUNTIME_INVALID;
    if (input->has_snapshot && snapshot->frame_id <= input->latest.frame_id) {
        return BREAK_RUNTIME_STALE;
    }
    while (!input->has_snapshot && input->cursor < input->scenario.event_count &&
           input->scenario.events[input->cursor].tick < snapshot->frame_id) {
        const CoreAppScenarioEvent *event = &input->scenario.events[input->cursor++];
        if (event->kind == CORE_APP_SCENARIO_QUIT) input->stats.quit_requested = 1u;
    }
    while (input->cursor < input->scenario.event_count &&
           input->scenario.events[input->cursor].tick <= snapshot->frame_id) {
        const CoreAppScenarioEvent *event = &input->scenario.events[input->cursor];
        u64 time_ms = (u64)event->tick * input->scenario.fixed_dt_ns / 1000000u;
        BreakRuntimeError result;
        if (tick_started && event->tick != started_tick) {
            result = remote_input_integrate_yaw(input);
            if (result != BREAK_RUNTIME_OK) return result;
            tick_started = false;
        }
        result = apply_event(input, event, &tick_started, time_ms);
        if (result != BREAK_RUNTIME_OK) return result;
        if (tick_started) started_tick = event->tick;
        input->cursor++;
    }
    if (tick_started) {
        BreakRuntimeError result = remote_input_integrate_yaw(input);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (input->automatic_fire) {
        bool appended = false;
        if (input->deferred_fire_edge) {
            BreakRuntimeError result = append_fire(input, false);
            if (result != BREAK_RUNTIME_OK) return result;
            input->deferred_fire_edge = false;
            appended = true;
        }
        if (!appended && input->fire_held && !input->stats.quit_requested) {
            if (input->fire_count == CORE_APP_SCENARIO_MAX_EVENTS) {
                input->stats.fire_backpressure++;
            } else {
                BreakRuntimeError result = append_fire(input, true);
                if (result != BREAK_RUNTIME_OK) return result;
            }
        }
    }
    input->latest = *snapshot;
    input->has_snapshot = true;
    return BREAK_RUNTIME_OK;
}

static bool finite_vec3(Vec3 value) {
    return isfinite(value.e[0]) && isfinite(value.e[1]) && isfinite(value.e[2]);
}

static bool snapshot_entity(const CoreAppSnapshot *snapshot, u32 index, u32 flags,
                            CoreAppSnapshotEntity *out) {
    u32 i;
    u32 matches = 0u;
    for (i = 0u; i < snapshot->entity_count; ++i) {
        const CoreAppSnapshotEntity *entity = &snapshot->entities[i];
        if (entity->index == index && entity->generation == 1u &&
            entity->flags == flags) {
            *out = *entity;
            matches++;
        }
    }
    return matches == 1u;
}

static bool build_request(const CoreAppRemoteInput *input, u64 sequence,
                          BreakCombatFireRequest *out) {
    CoreAppSnapshotEntity user;
    CoreAppSnapshotEntity chaser;
    Vec3 origin;
    Vec3 target;
    Vec3 direction;
    u8 encoded[BREAK_COMBAT_FIRE_BYTES];
    if (input->latest.schema_hash != core_app_snapshot_schema_hash() ||
        input->latest.entity_count != 2u ||
        !snapshot_entity(&input->latest, 2u, 1u, &user) ||
        !snapshot_entity(&input->latest, 3u, 2u, &chaser)) {
        return false;
    }
    origin = vec3(user.x, user.y + 0.25f, user.z);
    target = vec3(chaser.x, chaser.y + 0.25f, chaser.z);
    const f64 cos_pitch = cos(input->view_pitch);
    direction = vec3((f32)(sin(input->view_yaw) * cos_pitch),
                     (f32)sin(input->view_pitch),
                     (f32)(cos(input->view_yaw) * cos_pitch));
    if (!finite_vec3(origin) || !finite_vec3(target) || !finite_vec3(direction)) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->sequence = sequence;
    out->level_generation = input->latest.level_generation;
    out->view_tick = input->latest.frame_id;
    out->origin = origin;
    out->direction = direction;
    out->max_distance = 2000.0f;
    out->prediction_handle = 0u;
    return break_combat_fire_encode(out, encoded, sizeof(encoded)) == BREAK_COMBAT_WIRE_OK;
}

static u32 sent_unacknowledged_fire(const CoreAppRemoteInput *input) {
    u32 count = 0u;
    for (u32 i = 0u; i < input->fire_count; ++i) {
        if (input->fire[i].sent && !input->fire[i].acknowledged) ++count;
    }
    return count;
}

BreakRuntimeError core_app_remote_input_prepare(
    CoreAppRemoteInput *input, u64 accepted_level,
    u64 presented_level, u64 presented_tick,
    BreakCombatFireRequest *out_request, bool *out_ready) {
    RemoteFireSlot *slot = NULL;
    BreakCombatFireRequest staged;
    u32 i;
    if (out_request) memset(out_request, 0, sizeof(*out_request));
    if (out_ready) *out_ready = false;
    if (!input || !out_request || !out_ready) return BREAK_RUNTIME_INVALID;
    if (!input->enabled) return BREAK_RUNTIME_OK;
    if (sent_unacknowledged_fire(input) >= BREAK_COMBAT_FIRE_QUEUE_CAPACITY) {
        return BREAK_RUNTIME_OK;
    }
    for (i = 0u; i < input->fire_count; ++i) {
        if (!input->fire[i].sent) {
            slot = &input->fire[i];
            break;
        }
    }
    if (!slot) return BREAK_RUNTIME_OK;
    if (input->sequence_exhausted) return BREAK_RUNTIME_OVERLOAD;
    if (!input->has_snapshot || input->latest.level_generation == 0u ||
        input->latest.level_generation != accepted_level ||
        accepted_level != presented_level || presented_tick != input->latest.frame_id ||
        !build_request(input, input->next_sequence, &staged)) {
        input->stats.fire_view_waits++;
        return BREAK_RUNTIME_OK;
    }
    slot->request = staged;
    *out_request = staged;
    *out_ready = true;
    return BREAK_RUNTIME_OK;
}

static bool requests_equal(const BreakCombatFireRequest *a,
                           const BreakCombatFireRequest *b) {
    u32 i;
    if (a->sequence != b->sequence || a->level_generation != b->level_generation ||
        a->view_tick != b->view_tick || a->max_distance != b->max_distance ||
        a->prediction_handle != b->prediction_handle) {
        return false;
    }
    for (i = 0u; i < 3u; ++i) {
        if (a->origin.e[i] != b->origin.e[i] ||
            a->direction.e[i] != b->direction.e[i]) {
            return false;
        }
    }
    return true;
}

BreakRuntimeError core_app_remote_input_mark_sent(
    CoreAppRemoteInput *input, const BreakCombatFireRequest *request) {
    u32 i;
    if (!input || !request) return BREAK_RUNTIME_INVALID;
    for (i = 0u; i < input->fire_count; ++i) {
        RemoteFireSlot *slot = &input->fire[i];
        if (slot->sent || slot->request.sequence == 0u ||
            !requests_equal(&slot->request, request)) {
            continue;
        }
        if (request->sequence != input->next_sequence) return BREAK_RUNTIME_INVALID;
        slot->sent = true;
        input->stats.fire_requests_sent++;
        if (request->sequence == UINT64_MAX) {
            input->sequence_exhausted = true;
        } else {
            input->next_sequence++;
        }
        return BREAK_RUNTIME_OK;
    }
    return BREAK_RUNTIME_INVALID;
}

static void compact_fire_prefix(CoreAppRemoteInput *input) {
    u32 prefix = 0u;
    u32 remaining;
    while (prefix < input->fire_count && input->fire[prefix].sent &&
           input->fire[prefix].acknowledged) {
        prefix++;
    }
    if (prefix == 0u) return;
    remaining = input->fire_count - prefix;
    if (remaining != 0u) {
        memmove(input->fire, input->fire + prefix, remaining * sizeof(input->fire[0]));
    }
    input->fire_count = remaining;
    memset(input->fire + remaining, 0, prefix * sizeof(input->fire[0]));
}

void core_app_remote_input_acknowledge(
    CoreAppRemoteInput *input, const BreakCombatEvent *event) {
    u32 i;
    if (!input || !event || event->kind != BREAK_COMBAT_EVENT_SHOT ||
        event->source != 4294967297u) {
        return;
    }
    for (i = 0u; i < input->fire_count; ++i) {
        RemoteFireSlot *slot = &input->fire[i];
        if (!slot->sent || slot->acknowledged ||
            event->level_generation != slot->request.level_generation ||
            event->transaction != slot->request.sequence) {
            continue;
        }
        slot->acknowledged = true;
        input->stats.fire_shot_acks++;
        input->stats.fire_pending--;
        compact_fire_prefix(input);
        return;
    }
}

bool core_app_remote_input_done(const CoreAppRemoteInput *input) {
    return input && input->enabled && input->stats.quit_requested != 0u &&
           input->cursor == input->scenario.event_count && input->stats.fire_pending == 0u &&
           input->interact_presses == 0u && !input->interact_sent;
}

BreakRuntimeError core_app_remote_input_view_yaw(const CoreAppRemoteInput *input,
                                                 u32 *out_yaw) {
    f64 units;
    if (out_yaw) *out_yaw = 0u;
    if (!input || !out_yaw) return BREAK_RUNTIME_INVALID;
    /* round to 1/65536 turn, then wrap modulo 2^32 */
    units = fmod(input->view_yaw / (2.0 * 3.14159265358979323846) * 65536.0, 4294967296.0);
    *out_yaw = (u32)(u64)(i64)llround(units);
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_remote_input_set_invert_mouse(CoreAppRemoteInput *input,
                                                         bool invert) {
    if (!input) return BREAK_RUNTIME_INVALID;
    input->invert_mouse = invert;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_remote_input_set_latch_interact(CoreAppRemoteInput *input,
                                                           bool latch) {
    if (!input) return BREAK_RUNTIME_INVALID;
    input->latch_interact = latch;
    if (!latch) {
        input->interact_presses = 0u;
        input->interact_sent = false;
    }
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_remote_input_set_automatic_fire(CoreAppRemoteInput *input,
                                                           bool enabled) {
    if (!input) return BREAK_RUNTIME_INVALID;
    input->automatic_fire = enabled;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_remote_input_view_pitch(const CoreAppRemoteInput *input,
                                                   f64 *out_pitch) {
    if (out_pitch) *out_pitch = 0.0;
    if (!input || !out_pitch) return BREAK_RUNTIME_INVALID;
    *out_pitch = input->view_pitch;
    return BREAK_RUNTIME_OK;
}

void core_app_remote_input_stats(
    const CoreAppRemoteInput *input, CoreAppRemoteInputStats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (input) *out = input->stats;
}

static i32 move_eighths(f32 value) {
    if (value > 1.0f) value = 1.0f;
    if (value < -1.0f) value = -1.0f;
    return (i32)lroundf(value * 8.0f);
}

static void put_i32(u8 *out, i32 value) {
    u32 bits = (u32)value;
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(bits >> (8u * i));
}

BreakRuntimeError core_app_remote_input_move(
    CoreAppRemoteInput *input, u8 out[CORE_APP_PREDICTION_INPUT_BYTES]) {
    CoreAppInputFrame frame;
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    f32 forward;
    f32 strafe;
    if (out) memset(out, 0, CORE_APP_PREDICTION_INPUT_BYTES);
    if (!input || !out) return BREAK_RUNTIME_INVALID;
    if (core_app_input_frame(input->replay, &frame) != BREAK_RUNTIME_OK) {
        return BREAK_RUNTIME_OK;
    }
    if (break_kernel_action_map_eval(input->actions, &frame.state, values,
                                     CORE_APP_ACTION_COUNT) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    forward = values[CORE_APP_ACTION_FORWARD].axis - values[CORE_APP_ACTION_BACK].axis;
    strafe = values[CORE_APP_ACTION_RIGHT].axis - values[CORE_APP_ACTION_LEFT].axis;
    for (u32 i = 0u; i < frame.touch_count; ++i) {
        const InputTouch *touch = &frame.touches[i];
        if (touch->phase == INPUT_TOUCH_RELEASE || touch->phase == INPUT_TOUCH_CANCEL) {
            continue;
        }
        forward += (touch->start_y - touch->y) / CORE_APP_TOUCH_STICK_RADIUS;
        strafe += (touch->x - touch->start_x) / CORE_APP_TOUCH_STICK_RADIUS;
        break;
    }
    forward = forward > 1.0f ? 1.0f : (forward < -1.0f ? -1.0f : forward);
    strafe = strafe > 1.0f ? 1.0f : (strafe < -1.0f ? -1.0f : strafe);
    {
        /* Send world axes, as the reference client rotates its local
         * movement by its base rotation before sending (keeping the
         * length); break_kernel_move_wish's yaw transform with this
         * view yaw, so the server and the prediction step with yaw 0. */
        const f64 sy = sin(input->view_yaw);
        const f64 cy = cos(input->view_yaw);
        const f32 world_strafe = (f32)(forward * sy + strafe * cy);
        const f32 world_forward = (f32)(forward * cy - strafe * sy);
        strafe = world_strafe;
        forward = world_forward;
    }
    put_i32(out, move_eighths(strafe));
    put_i32(out + 4u, move_eighths(forward));
    /* The third axis carries the interact button. The server takes a press
     * from a released input followed by a held one, so each press since the
     * last input goes out as held, and the input after it as released; a
     * second press waiting behind it is sent on the input after that. */
    if (input->interact_sent) {
        input->interact_sent = false;
    } else if (input->interact_presses != 0u) {
        input->interact_presses--;
        input->interact_sent = true;
        put_i32(out + 8u, (i32)CORE_APP_LEVEL_USER_BUTTON_INTERACT);
    }
    return BREAK_RUNTIME_OK;
}
