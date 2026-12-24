#pragma once

#include <core/types.h>
#include <ai/break_ai.h>
#include <kernel/break_kernel.h>
#include <network/break_online_voice.h>
#include <physics/physics.h>
#include <runtime/runtime_types.h>
#include <system/break_cvar.h>

#include <stdio.h>

#include "core_app_network.h"

struct BreakRuntimeBus;
struct BreakRuntimeCoordinator;
struct BreakRuntimeWorldSession;
typedef struct CoreAppConfig CoreAppConfig;
typedef struct CoreApp CoreApp;
typedef struct CoreAppLevelUsers CoreAppLevelUsers;

typedef struct CoreAppCombatBinding {
    BreakKernel *actors;
    PhysicsWorld *physics;
    Entity user;
    Entity chaser;
    u64 level_generation;
    Vec3 user_position;
    Vec3 chaser_position;
    f32 user_in_air; /* seconds the User has been off the ground */
    bool user_in_vehicle; /* the User is seated in the vehicle */
    PhysicsBodyHandle vehicle_body; /* server-owned chassis used only while seated */
    BreakKernelStance user_stance;
} CoreAppCombatBinding;

/* Converts the current physical state to the existing occupancy inputs.
 * User inclusion follows the linked-vehicle navigation rule; the combined
 * form returns walking User first and the chassis second. */
BreakNavError core_app_occupancy_user_candidate(
    Vec3 position, Vec3 velocity, bool linked_vehicle,
    BreakSteerOccupancyCandidate *out, bool *out_include);
BreakNavError core_app_vehicle_occupancy_candidate(
    const RigidBody *body, BreakSteerOccupancyCandidate *out);
BreakNavError core_app_occupancy_candidates(
    Vec3 user_position, Vec3 user_velocity, bool user_linked_vehicle,
    const RigidBody *chassis, BreakSteerOccupancyCandidate out[2], u32 *out_count);

typedef struct CoreAppOccupancySteering {
    PhysicsWorld *physics;       /* borrowed for the duration of the call */
    PhysicsBodyHandle chassis;   /* resolved again on every step */
    BreakSteerOccupancyGather gather;
    BreakSteerOccupancyState state;
} CoreAppOccupancySteering;

/* The production gather/step. out_velocity starts as desired_velocity and
 * stays unchanged when steering is disabled or the call fails early. */
BreakRuntimeError core_app_occupancy_steer(
    CoreAppOccupancySteering *steering, u32 tick,
    Vec3 user_position, Vec3 user_velocity, bool user_linked_vehicle,
    Vec3 chaser_position, Vec3 path_end, Vec3 desired_velocity,
    Vec3 *out_velocity);

typedef enum CoreAppRenderMode {
    CORE_APP_RENDER_RECORD = 0,
    CORE_APP_RENDER_AUTO,
    CORE_APP_RENDER_VULKAN,
    CORE_APP_RENDER_OPENGL
} CoreAppRenderMode;

typedef enum CoreAppAudioMode {
    CORE_APP_AUDIO_RECORD = 0,
    CORE_APP_AUDIO_NULL,
    CORE_APP_AUDIO_DEVICE
} CoreAppAudioMode;

/* Off by default: a run without --voice writes no voice event. FAKE pumps
 * deterministic PCM on the CoreAppThread; DEVICE needs the audio device lane
 * and runs the voice worker on the default capture device. */
typedef enum CoreAppVoiceMode {
    CORE_APP_VOICE_OFF = 0,
    CORE_APP_VOICE_FAKE,
    CORE_APP_VOICE_DEVICE
} CoreAppVoiceMode;

/* Optional network channel, borrowed for the whole run. The runtime library
 * never links a transport: the executable supplies these callbacks only in
 * a build with the authenticated transport, so an offline core_app links no
 * break_net, break_session or snow symbols. Every callback runs on the
 * CoreAppThread. tick
 * receives read-only POD copies plus the physics_state_hash of the live
 * world after the step, and returns nothing, so a network failure
 * can only change network diagnostics, never the simulation. The exceptions
 * are the optional level_user_intents and combat hooks below. The four stop
 * callbacks follow the runtime coordinator phases and must be idempotent
 * because rollback may call them after a partial start. */
typedef struct CoreAppNetworkHooks {
    void *user;
    BreakRuntimeError (*start)(void *user, FILE *trace);
    void (*tick)(void *user, u32 tick, u64 level_generation,
                 const CoreAppSnapshotEntity *entities, u32 entity_count, u64 physics_hash);
    BreakRuntimeError (*stop_admission)(void *user);
    BreakRuntimeError (*stop_producers)(void *user);
    BreakRuntimeError (*drain)(void *user);
    BreakRuntimeError (*destroy)(void *user);
    /* Optional. After tick, the runtime asks whether a peer reported a
     * physics desync; if so it encodes a physics_sync correction of the live
     * world and hands the bytes over, borrowed for the call only. */
    bool (*physics_correction_wanted)(void *user);
    void (*physics_correction)(void *user, u32 tick, const u8 *data, usize size);
    /* Optional. Each PCM voice frame the CoreAppThread pops, borrowed for
     * the call only. The transport encodes it (BRV2, IMA ADPCM), so the
     * runtime links no codec; real time: it sends now or drops the frame,
     * and returns nothing. */
    void (*voice_frame)(void *user, const BreakVoiceFrame *frame);
    /* Optional. Called once before start with a bus the runtime owns; the
     * transport then publishes one CORE_APP_NET_EVENT_KIND notice per
     * network event on it, which the CoreAppThread drains after every tick
     * and totals at stop ("event=network_events"). */
    BreakRuntimeError (*attach_bus)(void *user, struct BreakRuntimeBus *bus);
    /* Optional World control adapter. A half pair is INVALID in every build;
     * without the concrete transport, any non-NULL pair is also INVALID. Two
     * NULL hooks keep the original five-subsystem composition. With the real
     * transport, an empty adapter after paired registration also falls back
     * to the original five subsystems. */
    BreakRuntimeError (*world_adapter_register)(void *user, struct BreakRuntimeBus *bus,
                                                struct BreakRuntimeCoordinator *coordinator);
    struct BreakRuntimeWorldSession *(*world_adapter)(void *user);
    /* Optional level users pair; a half pair is INVALID. level_user_intents
     * runs once per level tick, right after the local user moves, and
     * returns how many intents it wrote to out (at most capacity). This is
     * the only path by which the network changes the simulation. It is
     * bounded to CORE_APP_LEVEL_USERS_MAX intents per tick. The runtime
     * validates them again (core_app_level_users_apply), applies only what
     * passes and records exactly that to level_users_record_path, so the
     * run replays offline line for line. level_user_states receives that
     * tick's live slots, borrowed for the call only, before tick. */
    u32 (*level_user_intents)(void *user, u32 tick, CoreAppLevelUserIntent *out,
                              u32 capacity);
    void (*level_user_states)(void *user, u32 tick, u64 generation,
                              const CoreAppLevelUserState *states, u32 count);
    /* Optional canonical collision context for the level-user path. Both hooks
     * run on CoreAppThread; unbind precedes destruction of the old level. */
    void (*prediction_context)(void *user, u32 tick, u64 level_generation,
                               const PhysicsWorld *physics);
    void (*prediction_context_unbind)(void *user, u64 level_generation);
    /* Optional character snapshots after the level users actually step. The
     * users and physics are borrowed for this CoreAppThread call only. */
    void (*character_prediction)(void *user, u64 level_generation,
                                 const CoreAppLevelUsers *users,
                                 const PhysicsWorld *physics);
    /* Optional authoritative combat pair, enabled only by config.combat. Bind
     * receives the current level's owner-owned Actor/physics objects; unbind
     * runs before those objects are destroyed. Both run on CoreAppThread. */
    bool (*combat_bind)(void *user, const struct CoreAppCombatBinding *binding);
    void (*combat_unbind)(void *user, u64 level_generation);
} CoreAppNetworkHooks;

/* The network event notice kind (core_app_net_transport.h has the layout). */
#define CORE_APP_NET_EVENT_KIND 0x0702u

/* Corrections above the net payload cap are never encoded. */
#define CORE_APP_PHYSICS_CORRECTION_MAX_BYTES (64u * 1024u)

/* Diagnostics hooks are borrowed for the whole run. Each snapshot and its
 * rhi_backend/gpu_name strings are borrowed only for the publish callback,
 * which runs synchronously on the CoreAppThread; copy them in the callback to
 * retain them. */
typedef struct CoreAppDiagnosticsSnapshot {
    u32 tick;
    const char *rhi_backend;
    const char *gpu_name;
    bool network_live;
    u64 network_events_seen;
    u64 network_events_dropped;
    u32 key_down_count;
    u32 pad_connected_count;
    u32 touch_count;
    u32 gesture_count;
    u32 touch_status;
    u32 haptic_status;
} CoreAppDiagnosticsSnapshot;

typedef void (*CoreAppDiagnosticsPublishFn)(
    void *user, const CoreAppDiagnosticsSnapshot *snapshot);
typedef struct CoreAppDiagnosticsHooks {
    void *user;
    CoreAppDiagnosticsPublishFn publish;
} CoreAppDiagnosticsHooks;

struct CoreAppConfig {
    const char *asset_root;
    const char *scenario_path;
    const char *checkpoint_dir;
    const char *trace_path;
    const char *screenshot_path;
    /* When set, every file the run opens through its VFS is recorded and
     * written here at exit (vfs_access_list format), also after a rollback;
     * a write failure is reported on stderr and leaves the exit code. */
    const char *vfs_access_log_path;
    /* Optional action-bindings asset (input_bindings format). Actions the
     * file does not name keep their built-in defaults; a bad file is a
     * configuration error and the run does not start. */
    const char *input_bindings_path;
    CoreAppRenderMode render_mode;
    CoreAppAudioMode audio_mode;
    CoreAppVoiceMode voice_mode;
    /* Forces AUDIO_BACKEND_NULL for the voice capture device, so the
     * "no microphone" path is reachable on a host that has one. */
    bool voice_null_capture;
    /* Voice aligner modes (CoreAppVoiceConfig aligner_sinc and
     * aligner_crossfade_frames); both off by default. */
    bool voice_aligner_sinc;
    u32 voice_aligner_crossfade_frames;
    /* Voice processor stages to skip (AUDIO_VOICE_PROCESSOR_STAGE_*); 0 runs
     * all of them. */
    u32 voice_bypass_stages;
    /* Device names as the audio device lists report them; NULL or "" opens
     * the default. A name no device has ends the run with REJECTED (exit 2),
     * never with the "no device" result, even without require_device. */
    const char *audio_device_name;
    const char *voice_capture_device_name;
    bool fixed_step;
    bool require_device;
    bool network;
    bool combat;
    /* The Chaser steers around the User with the reference radial
     * occupancy map; off keeps the existing steering. */
    bool ai_occupancy_steering;
    /* Optional CShake source. Programmatic callers leave the override flags
     * false to keep script properties; the CLI sets them for explicit values. */
    bool environment_shake;
    Vec3 environment_shake_position;
    f32 environment_shake_radius;
    f32 environment_shake_amount;
    bool environment_shake_radius_override;
    bool environment_shake_amount_override;
    /* A reference Track View sequence (XML) to play from the first level
     * tick: its User and Chaser nodes drive those actors and its director
     * camera replaces the follow camera while it plays. NULL = none. */
    const char *movie_path;
    /* The console variables the movie's CVar nodes set (float, int and
     * bool variables; a missing one is left alone). NULL = none. */
    BreakCVarRegistry *cvars;
    const CoreAppNetworkHooks *network_hooks;
    /* Level user input log (core_app_level_user_log_parse has the format).
     * The record path needs network with the level user hook pair; the
     * replay path drives the level users from such a log and needs network
     * off. Both NULL leave the run without level users. */
    const char *level_users_record_path;
    const char *level_users_replay_path;
    u32 max_frames;
    const CoreAppDiagnosticsHooks *diagnostics;
};

BreakRuntimeError core_app_run(const CoreAppConfig *config, int *out_exit_code);
