#include "core_app.h"

#include "core_app_audio.h"
#include "core_app_checkpoint.h"
#include "core_app_gpu.h"
#include "core_app_mesh.h"
#include "core_app_movie.h"
#include "core_app_render.h"
#include "core_app_simulation.h"
#include "core_app_voice.h"

#include <ai/break_ai.h>
#include <core/log.h>
#include <core/trace_core_app.h>
#include <animation/anim_compression.h>
#include <animation/animation.h>
#include <animation/facial.h>
#include <renderer/lod_skin.h>
#include <asset/scene_manifest_graph.h>
#include <asset/vfs.h>
#include <asset/vfs_access_list.h>
#include <input/input_bindings.h>
#include <audio/audio_extended.h>
#include <kernel/break_flow.h>
#include <movie/movie_environment_shake.h>
#include <kernel/break_kernel_internal.h>
#include <kernel/break_kernel_lua.h>
#include <physics/physics.h>
#include <physics/physics_sync.h>
#include <physics/ragdoll.h>
#include <physics/vehicle.h>
#include <platform/platform_fs.h>
#include <platform/platform_memory.h>
#include <runtime/runtime_coordinator.h>
#include <runtime/runtime_bus.h>
#include <runtime/runtime_io.h>
#include <scene/scene_serial.h>
#include <script/break_lua.h>
#include <system/break_system_event.h>

#include <inttypes.h>
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(CORE_APP_TESTING)
#include "core_app_test_hooks.h"

static CoreAppTestLuaHooks g_core_app_test_lua_hooks;
static CoreAppTestGpuHooks g_core_app_test_gpu_hooks;

void core_app_test_lua_hooks_set(const CoreAppTestLuaHooks *hooks) {
    if (hooks) g_core_app_test_lua_hooks = *hooks;
    else memset(&g_core_app_test_lua_hooks, 0, sizeof(g_core_app_test_lua_hooks));
}

void core_app_test_gpu_hooks_set(const CoreAppTestGpuHooks *hooks) {
    if (hooks) g_core_app_test_gpu_hooks = *hooks;
    else memset(&g_core_app_test_gpu_hooks, 0, sizeof(g_core_app_test_gpu_hooks));
}
#endif

#define CORE_APP_TEXT_FILE_MAX_BYTES (1u << 20)
#define CORE_APP_IO_TIMEOUT_MS 5000u
#define CORE_APP_USER_ENTITY_INDEX 2u
/* The User's scene node; its world object id is this + 1. */
#define CORE_APP_USER_NODE_INDEX 1u
#define CORE_APP_CHASER_ENTITY_INDEX 3u
#define CORE_APP_SHAKE_NODE_INDEX 7u
#define CORE_APP_SHAKE_ENTITY_INDEX 8u
#define CORE_APP_SHAKE_CLASS_ID 8u
#define CORE_APP_VEHICLE_NODE_INDEX 4u
#define CORE_APP_VEHICLE_REACH 3.0f
#define CORE_APP_VEHICLE_SETTLE_STEPS 120u
#define CORE_APP_CHAIN_JOINTS 3u
#define CORE_APP_KEY_RAGDOLL 'r'
#define CORE_APP_WORLD_OBJECTS 9u
#define CORE_APP_STREAM_OBJECT_ID 100u
#define CORE_APP_VEGETATION_CAPACITY 4u
#define CORE_APP_DAY_SECONDS 2.0f
#define CORE_APP_SKINNED_OBJECTS 2u
#define CORE_APP_IO_LATENCY_TICKS 2u
#define CORE_APP_IO_QUEUE 8u
#define CORE_APP_RUNTIME_STATE_VERSION 6u
#define CORE_APP_RUNTIME_HEADER_BYTES 16u
#define CORE_APP_RUNTIME_BODY_BYTES 528u
#define CORE_APP_RUNTIME_FILE_BYTES (CORE_APP_RUNTIME_HEADER_BYTES + CORE_APP_RUNTIME_BODY_BYTES)
#define CORE_APP_RUNTIME_FLAG_WALL_ADDED 1u
#define CORE_APP_RUNTIME_FLAG_WALL_REMOVED 2u
#define CORE_APP_RUNTIME_FLAG_TARGET_IN_SIGHT 4u
#define CORE_APP_RUNTIME_FLAG_SEEN 8u
#define CORE_APP_RUNTIME_FLAG_VEHICLE_OCCUPIED 16u
#define CORE_APP_RUNTIME_FLAG_VEHICLE_SLEEPING 32u
#define CORE_APP_RUNTIME_FLAG_INTERACT_DOWN 64u
#define CORE_APP_RUNTIME_FLAG_RAGDOLL_ACTIVE 128u
#define CORE_APP_RUNTIME_FLAGS 255u
#define CORE_APP_RUNTIME_POSE_OFFSET 124u
#define CORE_APP_RUNTIME_BONE_OFFSET 316u
#define CORE_APP_RUNTIME_BONE_BYTES 60u
#define CORE_APP_AREA_FLOW_EVENT 1001u
#define CORE_APP_FLOW_ITEM 1u
#define CORE_APP_MAX_PENDING_AREA_ENTERS 8u
#define CORE_APP_LEVEL_USER_AREA_EVENT_CAP (CORE_APP_LEVEL_USERS_MAX * 4u)
#define CORE_APP_HAPTIC_PAD 0u
#define CORE_APP_HAPTIC_STRENGTH 0.6f
#define CORE_APP_HAPTIC_DURATION_MS 120u

static const char *const k_core_app_class_names[] = {
    "Ground", "User", "Chaser", "DynamicWall", "Vehicle",
    "VisibleColor", "HiddenColor", "Shake"
};
#define CORE_APP_CLASS_COUNT (sizeof(k_core_app_class_names) / sizeof(k_core_app_class_names[0]))

typedef struct CoreAppPendingLevelUserArea {
    u32 slot;
    u32 area_id;
    BreakKernelAreaEvent kind;
    Entity entity;
} CoreAppPendingLevelUserArea;

typedef struct CoreLevel {
    /* Borrowed VFS (when --vfs-access-log records) and the level asset root
     * its log is relative to: files read directly (not through the VFS) from
     * that root are reported with vfs_note_access, which takes the VFS lock
     * the IO worker's opens use. NULL = not recording. */
    VFS *access_vfs;
    const char *access_root;
    /* Borrowed --input-bindings (owned by CoreApp); NULL = built-in defaults. */
    const InputBindings *input_bindings;
    World *world;
    Scene scene;
    BreakKernel *actor_runtime;
    BreakFlowGraph *flow_graph;
    BreakFlowRuntime *flow;
    BreakLuaRuntime *lua;
    BreakKernelLuaAdapter *adapter;
    PhysicsWorld *physics;
    BreakNavMesh *nav_mesh;
    BreakAiRuntime *ai;
    AnimClip animations[2];
    CoreAppRenderLevel render;
    /* The scene's asset dependency graph, built from its RESOURCES manifest. */
    BreakAssetGraph *deps;
    BreakSceneManifestGraphStats deps_stats;
    BreakRuntimeIoRequest *request;
    PhysicsBodyHandle ground_body;
    CoreAppSimulation *simulation;
    /* Remote users, reset at the user's feet when the level is staged; a
     * new level starts empty, so its users join again with its generation.
     * level_user_events holds what this tick's apply did. */
    CoreAppLevelUsers level_users;
    CoreAppLevelUserEvents level_user_events;
    CoreAppLevelUserActors level_user_actors;
    u32 level_user_class_id;
    CoreAppPendingLevelUserArea level_user_area_events[CORE_APP_LEVEL_USER_AREA_EVENT_CAP];
    u32 level_user_area_event_count;
    u32 dropped_level_user_area_events;
    u32 level_user_items[CORE_APP_LEVEL_USERS_MAX];
    bool level_user_item_valid[CORE_APP_LEVEL_USERS_MAX];
    Entity user;
    Entity chaser;
    u32 user_items;
    u32 trigger_area;
    /* A cut scene with NO_TRIGGERS is playing: area enters are dropped
     * (the reference es_DisableTriggers). Set by app_tick_level each tick. */
    bool triggers_disabled;
    /* A cut scene with the controlled-actor flag is playing: the AI does
     * not count the User as hostile (the reference AI ignore CVar). */
    bool ai_ignores_user;
    u32 pending_area_enters;
    u32 dropped_area_enters;
    bool sound_live;
    /* The item pick-up sound was started at the user and still owns a slot. */
    bool item_sound_live;
    f32 nav_heights[64];
    Vec3 chaser_position;
    Vec3 chaser_spawn;
    bool chaser_was_dead;
    BreakAiPath chase_path;
    BreakNavFollower follower;
    CoreAppOccupancySteering occupancy;
    BreakBlackboard board;
    BreakAiObstacleHandle wall;
    CharacterController chaser_character;
    PhysicsBodyHandle wall_body;
    bool wall_added;
    bool wall_removed;
    u32 chase_nav_version;
    u32 sight_area;
    bool target_in_sight;
    AnimBlendState locomotion;
    AnimLoco1D loco;
    bool movie_animation_active;
    bool movie_animation_layers[3];
    f32 movie_locomotion_time[2];
    Vec3 previous_user_position;
    bool previous_user_position_valid;
    bool camera_flow_active;
    MovieEnvironmentShake environment_shake;
    u32 environment_shake_enabled;
    bool environment_shake_from_level;
    AnimFacialLibrary facial;
    AnimMorphSet face_morphs;
    Vec3 face_delta;
    u8 face_bind[64];
    u8 face_morphed[64];
    f32 face_skinned[3];
    Vehicle vehicle;
    bool vehicle_live;
    /* level-user slot + 1 of a remote driver; 0 when the vehicle is free or
     * the local user drives it. The driver's session is kept beside it: a
     * slot can be left and rejoined in one tick, which only the session
     * tells apart from the same driver. */
    u32 vehicle_remote_driver;
    u64 vehicle_remote_session;
    bool interact_was_down;
    Skeleton chain;
    IKSystem ik;
    Ragdoll ragdoll;
    Mat4 ragdoll_pose[CORE_APP_CHAIN_JOINTS];
    Vec3 chain_position[CORE_APP_CHAIN_JOINTS];
    Quat chain_rotation[CORE_APP_CHAIN_JOINTS];
    Vec3 chain_scale[CORE_APP_CHAIN_JOINTS];
    Mat4 chain_world[CORE_APP_CHAIN_JOINTS];
    WorldObject world_objects[CORE_APP_WORLD_OBJECTS];
    u32 world_object_count;
    /* Device handles exist only when the GPU lane is live; record mode leaves
     * them zeroed and never calls into the RHI. */
    MeshGpu gpu_meshes[CORE_APP_WORLD_OBJECTS];
    bool gpu_meshes_live;
    MeshGpu vegetation_prototype_gpu;
    MeshDrawDesc vegetation_prototype_draw;
    bool vegetation_prototype_gpu_live;
    RHIDevice *mesh_device;
    u32 visible_ids[CORE_APP_WORLD_OBJECTS];
    u32 visible_count;
    MeshBuffer stream_mesh;
    VegetationInstance vegetation_instances[CORE_APP_VEGETATION_CAPACITY];
    VegetationBuild vegetation;
    WorldVegetationPrototype vegetation_prototype;
    u8 lod_levels[CORE_APP_VEGETATION_CAPACITY];
    u32 lod_tags[CORE_APP_VEGETATION_CAPACITY];
    LodInstanceState lod_state;
    WorldFrameSnapshot world_snapshots[2];
    u32 skin_slot[CORE_APP_SKINNED_OBJECTS];
    u8 *scene_bytes;
    usize scene_size;
    u8 *flow_bytes;
    usize flow_size;
    u8 *actor_bytes;
    usize actor_size;
    u64 generation;
    bool actor_level_open;
} CoreLevel;

typedef struct CoreAppRagdollBodyState {
    Vec3 position;
    Vec3 velocity;
    Quat orientation;
    Vec3 angular_velocity;
    u32 rest_frames;
    u32 body_flags;
} CoreAppRagdollBodyState;

typedef struct CoreAppRuntimeState {
    Vec3 user_position;
    Vec3 user_velocity;
    Vec3 chaser_position;
    Vec3 chaser_velocity;
    Vec3 last_seen;
    f32 locomotion_time[2];
    u32 flags;
    u32 items;
    Vec3 chassis_position;
    Vec3 chassis_velocity;
    Quat chassis_orientation;
    Vec3 chassis_angular_velocity;
    u32 chassis_rest_frames;
    MovieEnvironmentShake environment_shake;
    u32 environment_shake_enabled;
    Mat4 ragdoll_pose[CORE_APP_CHAIN_JOINTS];
    CoreAppRagdollBodyState ragdoll_bodies[CORE_APP_CHAIN_JOINTS];
} CoreAppRuntimeState;

typedef struct CoreAppLevelSource {
    const char *asset_root;
    const char *scene_root;
    const char *scene_name;
    const char *flow_root;
    const char *flow_name;
    const char *actor_root;
    const char *actor_name;
} CoreAppLevelSource;

typedef struct CoreAppIoCompletion {
    bool used;
    u32 due_tick;
    u32 slot;
    u64 request;
    u64 generation;
    u32 byte_count;
    u8 bytes[CORE_APP_RESOURCE_MAX_BYTES];
} CoreAppIoCompletion;

/* --voice lane. FAKE owns a private FAKE playback system as the reference
 * source and is pumped on the CoreAppThread; DEVICE borrows the audio device
 * lane's playback system and runs the voice worker. The CoreAppThread pops
 * every frame, checks sequence continuity and hands the frame to the
 * optional network voice_frame hook. */
typedef struct CoreAppVoiceLane {
    CoreAppVoice *voice;
    AudioSystem *fake_playback;
    u64 tone_frame;
    u64 consumed;
    u64 sequence_gaps;
    u32 next_sequence;
    u32 peak;
    bool live;
    bool stopped;
    /* The accepted capture switch whose result is not traced yet, and the
     * switch counters already reported. */
    bool switch_requested;
    char switch_name[128];
    /* Device events from the voice's pumping thread (the lane's own bus and
     * queue); app_voice_report_switch drains them on the CoreAppThread. */
    BreakRuntimeBus *bus;
    BreakRuntimeQueue *events;
    u32 subscriber;
} CoreAppVoiceLane;

struct CoreApp {
    CoreAppConfig config;
    CoreAppScenario scenario;
    CoreAppInput *input;
    BreakRuntimeCoordinator *coordinator;
    VFS *vfs;
    VFSMountId level_root_mount; /* the level root directory; 0 before the first level */
    CoreLevel *level;
    CoreLevel *retired_level;
    FILE *trace;
    BreakSystemEventDispatcher *events;
    VFSAccessList *vfs_access; /* outlives app->vfs; NULL without the option */
    /* Loaded --input-bindings, owned for the run; NULL = built-in defaults. */
    InputBindings *input_bindings;
    CoreAppRender render;
    CoreAppAudio audio;
    CoreAppResourceTable resources;
    CoreAppIoCompletion io[CORE_APP_IO_QUEUE];
    CoreAppVoiceLane voice;
    /* Only --render=vulkan|opengl|auto with a real device creates this; the
     * record lane never touches it, which keeps a headless host a valid record
     * host. auto uses the compiled chain (Vulkan, then OpenGL on failure). */
    CoreAppGpu gpu;
    WorldFrameSnapshot gpu_snapshot;
    const char *screenshot_path;
    bool screenshot_next;
    u32 tick;
    /* --movie: loaded at start, played from the first level tick. */
    CoreAppMovie *movie;
    BreakCVarRegistry *movie_cvars;
    bool movie_started;
    bool movie_waits_for_play;
    /* A cut scene with the world-sound flag set the world volume to 0. */
    bool world_sounds_muted;
    const char *level_asset_root;
    u64 save_generation;
    u64 next_generation;
    bool io_running;
    bool render_live;
    bool audio_live;
    bool network_live;
    bool network_world;
    /* Network event notices (CORE_APP_NET_EVENT_KIND) the transport
     * publishes on the run's bus; drained on the CoreAppThread after every
     * tick, totalled at destroy. */
    /* IO completion notices on the run's own bus: the CoreAppThread drains
     * them every tick and checks each names a scene read it waited for. */
    BreakRuntimeBus *io_bus;
    BreakRuntimeQueue *io_notices;
    u32 io_subscriber;
    u64 io_finished_ids[8];
    u32 io_finished_count;
    u64 io_finished_total;
    u64 io_notices_seen;
    u64 io_notices_unknown;
    BreakRuntimeBus *net_bus;
    BreakRuntimeQueue *net_events;
    u32 net_subscriber;
    u64 net_events_seen;
    u64 net_events_reactor_dropped;
    /* Level users: driven by the network hook pair or by the replay log,
     * never both. */
    bool level_users_from_network;
    bool level_users_replaying;
    FILE *level_users_record;
    CoreAppLevelUserLogStream level_users_replay;
    CoreAppLevelUserLogEntry level_users_replay_pending;
    bool level_users_replay_pending_valid;
};

static bool app_gpu_upload_live(const CoreApp *app) {
#if defined(CORE_APP_TESTING)
    if (g_core_app_test_gpu_hooks.upload_mesh) return true;
#endif
    return app->gpu.live;
}

static RHIDevice *app_gpu_mesh_device(CoreApp *app) {
#if defined(CORE_APP_TESTING)
    if (g_core_app_test_gpu_hooks.upload_mesh) {
        return (RHIDevice *)(void *)&g_core_app_test_gpu_hooks;
    }
#endif
    return app->gpu.device;
}

static BreakRuntimeError app_upload_mesh(CoreApp *app, const u8 *vertices, u32 vertex_count,
                                         const u32 *indices, u32 index_count, MeshGpu *out_gpu,
                                         MeshDrawDesc *out_draw) {
#if defined(CORE_APP_TESTING)
    if (g_core_app_test_gpu_hooks.upload_mesh) {
        return g_core_app_test_gpu_hooks.upload_mesh(g_core_app_test_gpu_hooks.user, vertices,
                                                     vertex_count, indices, index_count, out_gpu,
                                                     out_draw);
    }
#endif
    return core_app_gpu_upload_mesh(&app->gpu, vertices, vertex_count, indices, index_count,
                                    out_gpu, out_draw);
}

static void app_level_mesh_destroy(CoreLevel *level, MeshGpu *gpu) {
#if defined(CORE_APP_TESTING)
    if (level->mesh_device == (RHIDevice *)(void *)&g_core_app_test_gpu_hooks &&
        g_core_app_test_gpu_hooks.destroy_mesh) {
        g_core_app_test_gpu_hooks.destroy_mesh(g_core_app_test_gpu_hooks.user, gpu);
        memset(gpu, 0, sizeof(*gpu));
        return;
    }
#endif
    mesh_gpu_destroy(level->mesh_device, gpu);
}

static void app_diagnostics_publish(CoreApp *app) {
    const CoreAppDiagnosticsHooks *hooks = app->config.diagnostics;
    CoreAppInputFrame frame;
    CoreAppInputDiagnostics input;
    CoreAppDiagnosticsSnapshot snapshot;
    if (!hooks) return;
    memset(&snapshot, 0, sizeof(snapshot));
    if (core_app_input_frame(app->input, &frame) != BREAK_RUNTIME_OK) return;
    core_app_input_diagnostics(&frame, &input);
    snapshot.tick = input.tick;
    snapshot.rhi_backend = app->gpu.live ? app->gpu.backend_name : "record";
    snapshot.gpu_name = app->gpu.live ? app->gpu.device_name : "none";
    snapshot.network_live = app->network_live;
    snapshot.network_events_seen = app->net_events_seen;
    snapshot.network_events_dropped = app->net_events_reactor_dropped;
    snapshot.key_down_count = input.key_down_count;
    snapshot.pad_connected_count = input.pad_connected_count;
    snapshot.touch_count = input.touch_count;
    snapshot.gesture_count = input.gesture_count;
    snapshot.touch_status = input.touch_status;
    snapshot.haptic_status = input.haptic_status;
    hooks->publish(hooks->user, &snapshot);
}

static BreakRuntimeError app_request_skins(CoreApp *app, CoreLevel *level);

static const u8 k_runtime_magic[8] = {'C', 'O', 'R', 'E', 'R', 'U', 'N', '1'};

static void app_put32(u8 *p, u32 value) {
    p[0] = (u8)value;
    p[1] = (u8)(value >> 8);
    p[2] = (u8)(value >> 16);
    p[3] = (u8)(value >> 24);
}

static u32 app_get32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void app_put_f32(u8 *p, f32 value) {
    u32 bits;
    memcpy(&bits, &value, sizeof(bits));
    app_put32(p, bits);
}

static bool app_get_f32(const u8 *p, f32 *out) {
    const u32 bits = app_get32(p);
    memcpy(out, &bits, sizeof(bits));
    return isfinite(*out);
}

static void app_put_vec3(u8 *p, Vec3 value) {
    for (u32 i = 0u; i < 3u; ++i) {
        u32 bits;
        memcpy(&bits, &value.e[i], sizeof(bits));
        app_put32(p + i * 4u, bits);
    }
}

static bool app_get_vec3(const u8 *p, Vec3 *out) {
    for (u32 i = 0u; i < 3u; ++i) {
        u32 bits = app_get32(p + i * 4u);
        memcpy(&out->e[i], &bits, sizeof(bits));
        if (!isfinite(out->e[i])) return false;
    }
    return true;
}

static void app_put_quat(u8 *p, Quat value) {
    for (u32 i = 0u; i < 4u; ++i) {
        u32 bits;
        memcpy(&bits, &value.e[i], sizeof(bits));
        app_put32(p + i * 4u, bits);
    }
}

static bool app_get_quat(const u8 *p, Quat *out) {
    f32 length2 = 0.0f;
    for (u32 i = 0u; i < 4u; ++i) {
        u32 bits = app_get32(p + i * 4u);
        memcpy(&out->e[i], &bits, sizeof(bits));
        if (!isfinite(out->e[i])) return false;
        length2 += out->e[i] * out->e[i];
    }
    return length2 > 0.5f && length2 < 2.0f;
}

static bool app_get_quat_finite(const u8 *p, Quat *out) {
    for (u32 i = 0u; i < 4u; ++i) {
        u32 bits = app_get32(p + i * 4u);
        memcpy(&out->e[i], &bits, sizeof(bits));
        if (!isfinite(out->e[i])) return false;
    }
    return true;
}

static void app_put_mat4(u8 *p, const Mat4 *value) {
    for (u32 c = 0u; c < 4u; ++c) {
        for (u32 r = 0u; r < 4u; ++r) {
            u32 bits;
            memcpy(&bits, &value->e[c][r], sizeof(bits));
            app_put32(p + c * 16u + r * 4u, bits);
        }
    }
}

static bool app_get_mat4(const u8 *p, Mat4 *out) {
    for (u32 c = 0u; c < 4u; ++c) {
        for (u32 r = 0u; r < 4u; ++r) {
            u32 bits = app_get32(p + c * 16u + r * 4u);
            memcpy(&out->e[c][r], &bits, sizeof(bits));
            if (!isfinite(out->e[c][r])) return false;
        }
    }
    return true;
}

static void app_runtime_encode_body(const CoreAppRuntimeState *state,
                                    u8 body[CORE_APP_RUNTIME_BODY_BYTES]) {
    memset(body, 0, CORE_APP_RUNTIME_BODY_BYTES);
    app_put_vec3(body + 0u, state->user_position);
    app_put_vec3(body + 12u, state->user_velocity);
    app_put_vec3(body + 24u, state->chaser_position);
    app_put_vec3(body + 36u, state->chaser_velocity);
    app_put_vec3(body + 48u, state->last_seen);
    app_put32(body + 60u, state->flags);
    app_put32(body + 64u, state->items);
    app_put_vec3(body + 68u, state->chassis_position);
    app_put_vec3(body + 80u, state->chassis_velocity);
    app_put_quat(body + 92u, state->chassis_orientation);
    app_put_vec3(body + 108u, state->chassis_angular_velocity);
    app_put32(body + 120u, state->chassis_rest_frames);
    for (u32 j = 0u; j < CORE_APP_CHAIN_JOINTS; ++j) {
        app_put_mat4(body + CORE_APP_RUNTIME_POSE_OFFSET + j * 64u, &state->ragdoll_pose[j]);
        const CoreAppRagdollBodyState *bone = &state->ragdoll_bodies[j];
        u8 *at = body + CORE_APP_RUNTIME_BONE_OFFSET + j * CORE_APP_RUNTIME_BONE_BYTES;
        app_put_vec3(at + 0u, bone->position);
        app_put_vec3(at + 12u, bone->velocity);
        app_put_quat(at + 24u, bone->orientation);
        app_put_vec3(at + 40u, bone->angular_velocity);
        app_put32(at + 52u, bone->rest_frames);
        app_put32(at + 56u, bone->body_flags);
    }
    app_put_f32(body + 496u, state->locomotion_time[0]);
    app_put_f32(body + 500u, state->locomotion_time[1]);
    app_put_vec3(body + 504u, vec3(state->environment_shake.position.x,
                                      state->environment_shake.position.y,
                                      state->environment_shake.position.z));
    app_put_f32(body + 516u, state->environment_shake.radius);
    app_put_f32(body + 520u, state->environment_shake.shake);
    app_put32(body + 524u, state->environment_shake_enabled);
}

static u64 app_fnv1a64(const u8 *bytes, usize size) {
    u64 hash = 14695981039346656037ULL;
    for (usize i = 0u; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static BreakRuntimeError app_runtime_decode(const u8 *bytes, usize size,
                                            CoreAppRuntimeState *out) {
    if (!bytes || !out || size < CORE_APP_RUNTIME_HEADER_BYTES) return BREAK_RUNTIME_INVALID;
    const u32 version = app_get32(bytes + 8u);
    const u32 body_bytes = app_get32(bytes + 12u);
    if (!bytes || !out || size != CORE_APP_RUNTIME_HEADER_BYTES + (usize)body_bytes ||
        memcmp(bytes, k_runtime_magic, sizeof(k_runtime_magic)) != 0 ||
        (version != 5u && version != 6u) ||
        (version == 5u ? body_bytes != 504u : body_bytes != CORE_APP_RUNTIME_BODY_BYTES)) {
        return BREAK_RUNTIME_INVALID;
    }
    const u8 *body = bytes + CORE_APP_RUNTIME_HEADER_BYTES;
    CoreAppRuntimeState state;
    memset(&state, 0, sizeof(state));
    if (!app_get_vec3(body + 0u, &state.user_position) ||
        !app_get_vec3(body + 12u, &state.user_velocity) ||
        !app_get_vec3(body + 24u, &state.chaser_position) ||
        !app_get_vec3(body + 36u, &state.chaser_velocity) ||
        !app_get_vec3(body + 48u, &state.last_seen) ||
        !app_get_vec3(body + 68u, &state.chassis_position) ||
        !app_get_vec3(body + 80u, &state.chassis_velocity) ||
        !app_get_quat(body + 92u, &state.chassis_orientation) ||
        !app_get_vec3(body + 108u, &state.chassis_angular_velocity)) {
        return BREAK_RUNTIME_INVALID;
    }
    state.chassis_rest_frames = app_get32(body + 120u);
    state.flags = app_get32(body + 60u);
    state.items = app_get32(body + 64u);
    if ((state.flags & ~CORE_APP_RUNTIME_FLAGS) != 0u ||
        ((state.flags & CORE_APP_RUNTIME_FLAG_WALL_REMOVED) != 0u &&
         (state.flags & CORE_APP_RUNTIME_FLAG_WALL_ADDED) == 0u)) {
        return BREAK_RUNTIME_INVALID;
    }
    bool ragdoll_active = (state.flags & CORE_APP_RUNTIME_FLAG_RAGDOLL_ACTIVE) != 0u;
    for (u32 j = 0u; j < CORE_APP_CHAIN_JOINTS; ++j) {
        CoreAppRagdollBodyState *bone = &state.ragdoll_bodies[j];
        const u8 *at = body + CORE_APP_RUNTIME_BONE_OFFSET + j * CORE_APP_RUNTIME_BONE_BYTES;
        if (!app_get_mat4(body + CORE_APP_RUNTIME_POSE_OFFSET + j * 64u,
                          &state.ragdoll_pose[j]) ||
            !app_get_vec3(at + 0u, &bone->position) ||
            !app_get_vec3(at + 12u, &bone->velocity) ||
            !(ragdoll_active ? app_get_quat(at + 24u, &bone->orientation)
                             : app_get_quat_finite(at + 24u, &bone->orientation)) ||
            !app_get_vec3(at + 40u, &bone->angular_velocity)) {
            return BREAK_RUNTIME_INVALID;
        }
        bone->rest_frames = app_get32(at + 52u);
        bone->body_flags = app_get32(at + 56u);
        if (bone->body_flags > 1u) return BREAK_RUNTIME_INVALID;
    }
    if (!app_get_f32(body + 496u, &state.locomotion_time[0]) ||
        !app_get_f32(body + 500u, &state.locomotion_time[1])) {
        return BREAK_RUNTIME_INVALID;
    }
    if (version >= 6u) {
        Vec3 shake_position;
        if (!app_get_vec3(body + 504u, &shake_position) ||
            !app_get_f32(body + 516u, &state.environment_shake.radius) ||
            !app_get_f32(body + 520u, &state.environment_shake.shake)) {
            return BREAK_RUNTIME_INVALID;
        }
        state.environment_shake.position = (MovieVec3){shake_position.e[0], shake_position.e[1],
                                                       shake_position.e[2]};
        state.environment_shake_enabled = app_get32(body + 524u);
        if (state.environment_shake_enabled > 1u) return BREAK_RUNTIME_INVALID;
    }
    *out = state;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_audio_drain(CoreApp *app, u32 budget);
static BreakRuntimeError app_audio_stop_level(CoreApp *app, const CoreLevel *level);

static BreakRuntimeError app_trace(CoreApp *app, const char *format, ...) {
    if (!app || !app->trace || !format) return BREAK_RUNTIME_INVALID;
    va_list args;
    va_start(args, format);
    int written = break_trace_core_app_vfprintf(app->trace, format, args);
    va_end(args);
    if (written < 0 || fflush(app->trace) != 0) return BREAK_RUNTIME_FAILED;
    return BREAK_RUNTIME_OK;
}

/* One process memory sample; a host without a backend (or a failed query)
 * still writes the line, as result=unavailable. */
static BreakRuntimeError app_trace_memory(CoreApp *app, const char *stage) {
    PlatformMemoryInfo memory;
    if (!platform_memory_query(&memory)) {
        return app_trace(app, "COREAPPTRACE version=1 event=memory stage=%s result=unavailable\n",
                         stage);
    }
    return app_trace(app,
        "COREAPPTRACE version=1 event=memory stage=%s rss=%" PRIu64 " peak=%" PRIu64
        " virtual=%" PRIu64 "\n",
        stage, memory.resident_bytes, memory.peak_resident_bytes, memory.virtual_bytes);
}

static void core_app_level_destroy(CoreLevel *level);

static void app_log_system_event(u32 event, u64 a, u64 b, void *user) {
    (void)user;
    LOG_DEBUG("system event: %s a=%" PRIu64 " b=%" PRIu64, break_system_event_name(event), a, b);
}

static void app_event(CoreApp *app, BreakSystemEvent event, u64 a, u64 b) {
    (void)break_system_event_dispatch(app->events, (u32)event, a, b);
}

/* Destroys a level that is no longer app->level, between LEVEL_UNLOAD and
 * LEVEL_POST_UNLOAD. */
static void app_destroy_level(CoreApp *app, CoreLevel *level) {
    u64 generation = level->generation;
    app_event(app, BREAK_SYSTEM_EVENT_LEVEL_UNLOAD, generation, 0u);
    if (app->config.combat && app->config.network_hooks &&
        app->config.network_hooks->combat_unbind) {
        app->config.network_hooks->combat_unbind(app->config.network_hooks->user, generation);
    }
    if (app->config.network_hooks && app->config.network_hooks->prediction_context_unbind) {
        app->config.network_hooks->prediction_context_unbind(app->config.network_hooks->user,
                                                              generation);
    }
    core_app_movie_reset_shaking(app->movie);
    core_app_level_destroy(level);
    app_event(app, BREAK_SYSTEM_EVENT_LEVEL_POST_UNLOAD, generation, 0u);
}

static BreakRuntimeError app_trace_flow_discard(CoreApp *app, const CoreLevel *level) {
    u32 pending = break_flow_runtime_pending_count(level->flow);
    if (pending == 0u) return BREAK_RUNTIME_OK;
    return app_trace(app,
        "COREAPPTRACE version=1 event=flow kind=discarded generation=%" PRIu64
        " pending=%u\n", level->generation, pending);
}

static bool app_path(char out[PLATFORM_FS_PATH_CAPACITY], const char *root,
                      const char *name) {
    if (!root || !name) return false;
    int written = snprintf(out, PLATFORM_FS_PATH_CAPACITY, "%s/%s", root, name);
    return written > 0 && (usize)written < PLATFORM_FS_PATH_CAPACITY;
}

static bool app_read_file(const char *path, usize maximum, u8 **out_bytes,
                           usize *out_size) {
    if (!path || !out_bytes || !out_size || maximum == 0u) return false;
    *out_bytes = NULL;
    *out_size = 0u;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    long end = ftell(file);
    if (end <= 0 || (u64)end > (u64)maximum || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    usize size = (usize)end;
    u8 *bytes = (u8 *)malloc(size + 1u);
    if (!bytes) {
        fclose(file);
        return false;
    }
    usize got = fread(bytes, 1, size, file);
    int extra = fgetc(file);
    int close_result = fclose(file);
    bool ok = got == size && extra == EOF && close_result == 0;
    if (!ok) {
        free(bytes);
        return false;
    }
    bytes[size] = 0u;
    *out_bytes = bytes;
    *out_size = size;
    return true;
}

static bool app_read_asset(const char *root, const char *name, usize maximum,
                            u8 **out_bytes, usize *out_size) {
    char path[PLATFORM_FS_PATH_CAPACITY];
    return app_path(path, root, name) &&
           app_read_file(path, maximum, out_bytes, out_size);
}

/* Level files read without the VFS still belong in the access list when
 * they come from the level asset root (checkpoint files do not). */
static void level_note_read(const CoreLevel *level, const char *root, const char *name,
                            usize size) {
    if (level && level->access_vfs && level->access_root && root && name &&
        strcmp(root, level->access_root) == 0) {
        vfs_note_access(level->access_vfs, name, VFS_ACCESS_DIR, size);
    }
}

static bool level_read_asset(const CoreLevel *level, const char *root, const char *name,
                             usize maximum, u8 **out_bytes, usize *out_size) {
    if (!app_read_asset(root, name, maximum, out_bytes, out_size)) return false;
    level_note_read(level, root, name, *out_size);
    return true;
}

static void core_app_level_destroy(CoreLevel *level) {
    if (!level) return;
    /* Device handles die with the level that uploaded them. mesh_device is
     * only set when the GPU lane is live, so record mode never touches the
     * RHI here. */
    if (level->gpu_meshes_live && level->mesh_device) {
        for (u32 i = 0u; i < level->world_object_count; ++i) {
            if (rhi_handle_valid(level->gpu_meshes[i].vertex) ||
                rhi_handle_valid(level->gpu_meshes[i].index)) {
                app_level_mesh_destroy(level, &level->gpu_meshes[i]);
            }
        }
    }
    if (level->vegetation_prototype_gpu_live && level->mesh_device) {
        app_level_mesh_destroy(level, &level->vegetation_prototype_gpu);
    }
    level->vegetation_prototype_gpu_live = false;
    memset(level->gpu_meshes, 0, sizeof(level->gpu_meshes));
    level->gpu_meshes_live = false;
    level->mesh_device = NULL;
    break_runtime_io_request_release(level->request);
    level->request = NULL;
    core_app_simulation_destroy(level->simulation);
    level->simulation = NULL;
    anim_blend_state_destroy(&level->locomotion);
    if (level->ai) break_ai_runtime_destroy(level->ai);
    if (level->nav_mesh) break_nav_mesh_destroy(level->nav_mesh);
    if (level->ragdoll.active && level->physics) ragdoll_deactivate(&level->ragdoll, level->physics);
    if (level->vehicle_live && level->physics) vehicle_destroy(&level->vehicle, level->physics);
    if (level->physics) physics_world_destroy(level->physics);
    if (level->actor_runtime) {
        (void)core_app_level_user_actors_clear(&level->level_user_actors, level->actor_runtime);
    }
    if (level->actor_level_open && level->actor_runtime) {
        (void)break_kernel_level_close(level->actor_runtime);
    }
    if (level->adapter) break_kernel_lua_destroy(level->adapter);
    if (level->lua) break_lua_runtime_destroy(level->lua);
    if (level->flow) break_flow_runtime_destroy(level->flow);
    if (level->flow_graph) break_flow_graph_destroy(level->flow_graph);
    if (level->actor_runtime) break_kernel_destroy(level->actor_runtime);
    free(level->scene.materials);
    level->scene.materials = NULL;
    level->scene.material_count = 0u;
    break_asset_graph_destroy(level->deps);
    scene_serial_free(&level->scene);
    if (level->world) world_destroy(level->world);
    free(level->scene_bytes);
    free(level->flow_bytes);
    free(level->actor_bytes);
    free(level);
}

static BreakKernelError app_level_hook_load(void *user, World *world,
                                           const char *scene_path) {
    CoreLevel *level = (CoreLevel *)user;
    if (!level || level->world != world || !scene_path || scene_path[0] == '\0') {
        return BREAK_KERNEL_INVALID;
    }
    return level->scene.node_count > 0u ? BREAK_KERNEL_OK : BREAK_KERNEL_FAILED;
}

static void app_level_hook_unload(void *user, World *world) {
    (void)user;
    (void)world;
}

/* A finished scene read, by request id, so the notice for it is
 * recognised; a small ring is enough because notices are drained every
 * tick and the facade runs at most four requests. */
static void app_io_remember_finished(CoreApp *app, u64 request_id) {
    app->io_finished_ids[app->io_finished_total % 8u] = request_id;
    if (app->io_finished_count < 8u) app->io_finished_count++;
    app->io_finished_total++;
}

static void app_io_drain_notices(CoreApp *app) {
    if (!app->io_notices) return;
    for (;;) {
        BreakRuntimeOwnedMessage *message = NULL;
        BreakRuntimeIoNotice notice;
        bool known = false;
        if (break_runtime_queue_poll(app->io_notices, &message) != BREAK_RUNTIME_OK || !message)
            return;
        if (break_runtime_io_notice_view(message, &notice) == BREAK_RUNTIME_OK) {
            app->io_notices_seen++;
            for (u32 i = 0u; i < app->io_finished_count; ++i)
                if (app->io_finished_ids[i] == notice.request_id) known = true;
            if (!known) app->io_notices_unknown++;
        }
        break_runtime_message_release(message);
    }
}

static BreakRuntimeError app_io_open_notices(CoreApp *app) {
    const BreakRuntimeQueueConfig queue_config = {32u, 8u};
    const u16 kind = BREAK_RUNTIME_IO_NOTICE_KIND;
    BreakRuntimeError result = break_runtime_bus_create(&app->io_bus);
    if (result == BREAK_RUNTIME_OK)
        result = break_runtime_queue_create(&queue_config, &app->io_notices);
    if (result == BREAK_RUNTIME_OK) result = break_runtime_io_attach_bus(app->io_bus);
    if (result == BREAK_RUNTIME_OK) {
        result = break_runtime_bus_subscribe(app->io_bus, "core_app.io", app->io_notices, &kind,
                                             1u, &app->io_subscriber);
    }
    return result;
}

/* After IO shut down (its workers publish until then). */
static void app_io_close_notices(CoreApp *app) {
    if (!app->io_bus) return;
    (void)break_runtime_io_attach_bus(NULL);
    if (app->io_subscriber) (void)break_runtime_bus_unsubscribe(app->io_bus, app->io_subscriber);
    break_runtime_queue_destroy(app->io_notices);
    break_runtime_bus_destroy(app->io_bus);
    app->io_notices = NULL;
    app->io_bus = NULL;
    app->io_subscriber = 0u;
}

static BreakRuntimeError stage_bscn(CoreApp *app, CoreLevel *candidate,
                                         const char *root, const char *name,
                                         bool *runtime_fatal) {
    /* The level root is the VFS's only mount; replace it, never stack it. */
    if (vfs_mount_count(app->vfs) != (app->level_root_mount != 0u ? 1u : 0u)) {
        return BREAK_RUNTIME_FAILED;
    }
    if (app->level_root_mount != 0u) {
        if (!vfs_unmount(app->vfs, app->level_root_mount)) return BREAK_RUNTIME_FAILED;
        app->level_root_mount = 0u;
    }
    app->level_root_mount = vfs_mount_dir_priority(app->vfs, root, 0);
    if (app->level_root_mount == 0u) return BREAK_RUNTIME_FAILED;
    BreakRuntimeError result = break_runtime_io_submit(&candidate->request,
                                                       name, 0u, 0u);
    if (result != BREAK_RUNTIME_OK) return result;
    BreakRuntimeOwnedMessage *message = NULL;
    result = break_runtime_io_wait_completion(candidate->request,
                                              CORE_APP_IO_TIMEOUT_MS, &message);
    if (result == BREAK_RUNTIME_TIMEOUT) {
        result = break_runtime_io_wait_completion(candidate->request,
                                                  CORE_APP_IO_TIMEOUT_MS, &message);
        if (result != BREAK_RUNTIME_OK || !message) {
            break_runtime_message_release(message);
            *runtime_fatal = true;
            return result != BREAK_RUNTIME_OK ? result : BREAK_RUNTIME_FAILED;
        }
        break_runtime_message_release(message);
        break_runtime_io_request_release(candidate->request);
        candidate->request = NULL;
        result = app_trace(app, "COREAPPTRACE version=1 event=io_quiesced\n");
        if (result != BREAK_RUNTIME_OK) *runtime_fatal = true;
        return result != BREAK_RUNTIME_OK ? result : BREAK_RUNTIME_TIMEOUT;
    }
    if (result != BREAK_RUNTIME_OK || !message) {
        break_runtime_message_release(message);
        return result != BREAK_RUNTIME_OK ? result : BREAK_RUNTIME_FAILED;
    }
    BreakRuntimeIoCompletion completion;
    memset(&completion, 0, sizeof(completion));
    result = break_runtime_io_completion_view(message, &completion);
    if (result == BREAK_RUNTIME_OK) app_io_remember_finished(app, completion.request_id);
    if (result != BREAK_RUNTIME_OK ||
        completion.state != BREAK_RUNTIME_IO_COMPLETED ||
        completion.byte_size == 0u || completion.byte_size > BSCN_MAX_FILE_BYTES ||
        !completion.bytes) {
        break_runtime_message_release(message);
        return BREAK_RUNTIME_FAILED;
    }
    candidate->scene_bytes = (u8 *)malloc((usize)completion.byte_size);
    if (!candidate->scene_bytes) {
        break_runtime_message_release(message);
        return BREAK_RUNTIME_OOM;
    }
    memcpy(candidate->scene_bytes, completion.bytes, (usize)completion.byte_size);
    candidate->scene_size = (usize)completion.byte_size;

    candidate->world = world_create();
    if (!candidate->world) {
        break_runtime_message_release(message);
        return BREAK_RUNTIME_OOM;
    }
    world_register_component(candidate->world, BREAK_KERNEL_POSITION_COMPONENT,
                             sizeof(Vec3));
    world_register_component(candidate->world, 1u, sizeof(f32) * 3u);
    world_register_component(candidate->world, 3u, sizeof(u32));
    bool loaded = scene_load_binary_memory(candidate->world, &candidate->scene,
                                           completion.bytes,
                                           (usize)completion.byte_size);
    break_runtime_message_release(message);
    break_runtime_io_request_release(candidate->request);
    candidate->request = NULL;
    if (!loaded) return BREAK_RUNTIME_FAILED;

    BreakKernelConfig config = {16u, 64u};
    candidate->actor_runtime = break_kernel_create(candidate->world, &config);
    if (!candidate->actor_runtime) return BREAK_RUNTIME_OOM;
    for (u32 i = 0u; i < CORE_APP_CLASS_COUNT; ++i) {
        BreakKernelClassDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.name = k_core_app_class_names[i];
        if (i == 1u) desc.lua_module = "user";
        if (i == 2u) desc.lua_module = "chaser";
        u32 class_id = 0u;
        if (break_kernel_register_class(candidate->actor_runtime, &desc, &class_id) !=
                BREAK_KERNEL_OK ||
            class_id == 0u) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    BreakKernelClassDesc level_user_class;
    memset(&level_user_class, 0, sizeof(level_user_class));
    level_user_class.name = "RemoteUser";
    if (break_kernel_register_class(candidate->actor_runtime, &level_user_class,
                                    &candidate->level_user_class_id) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    BreakKernelItemDesc item = {1u, 1000000u};
    if (break_kernel_item_define(candidate->actor_runtime, &item) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError stage_flow(CoreLevel *candidate, const char *root,
                                    const char *name) {
    u8 *bytes = NULL;
    usize size = 0u;
    if (!level_read_asset(candidate, root, name, CORE_APP_TEXT_FILE_MAX_BYTES, &bytes, &size)) {
        return BREAK_RUNTIME_FAILED;
    }
    candidate->flow_bytes = bytes;
    candidate->flow_size = size;
    BreakFlowError flow_result = break_flow_deserialize(bytes, size,
                                                        &candidate->flow_graph);
    if (flow_result != BREAK_FLOW_OK ||
        break_flow_graph_validate(candidate->flow_graph) != BREAK_FLOW_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    u32 node_count = break_flow_graph_node_count(candidate->flow_graph);
    for (u32 ordinal = 0u; ordinal < node_count; ++ordinal) {
        u32 id = 0u;
        BreakFlowNodeDesc desc;
        if (break_flow_node_at(candidate->flow_graph, ordinal, &id, &desc) !=
            BREAK_FLOW_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        if ((desc.type == BREAK_FLOW_NODE_ENTITY_SET_POSITION ||
             desc.type == BREAK_FLOW_NODE_ENTITY_ADD_ITEM) &&
            !world_entity_exists(candidate->world, desc.entity)) {
            return BREAK_RUNTIME_STALE;
        }
        if (desc.type == BREAK_FLOW_NODE_ENTITY_ADD_ITEM && desc.item_id != 1u) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    BreakFlowRuntimeConfig config = {64u, 64u, 256u, NULL, {0}};
    candidate->flow = break_flow_runtime_create(candidate->flow_graph,
                                                candidate->actor_runtime, &config);
    return candidate->flow ? BREAK_RUNTIME_OK : BREAK_RUNTIME_OOM;
}

static BreakRuntimeError stage_lua(CoreLevel *candidate,
                                        const char *asset_root) {
    BreakLuaRuntimeConfig config;
    memset(&config, 0, sizeof(config));
    config.max_modules = 4u;
    config.instruction_budget = 1000000u;
    config.memory_budget = 8u * 1024u * 1024u;
    candidate->lua = break_lua_runtime_create(&config);
    if (!candidate->lua) return BREAK_RUNTIME_OOM;
    static const char *const modules[] = {"director", "user", "chaser", "shake"};
    for (u32 i = 0u; i < sizeof(modules) / sizeof(modules[0]); ++i) {
        char filename[64];
        int written = snprintf(filename, sizeof(filename), "%s.lua", modules[i]);
        if (written < 0 || (usize)written >= sizeof(filename)) {
            return BREAK_RUNTIME_FAILED;
        }
        u8 *source = NULL;
        usize source_size = 0u;
        if (!level_read_asset(candidate, asset_root, filename, BREAK_LUA_MAX_MODULE_BYTES,
                              &source, &source_size)) {
            return BREAK_RUNTIME_FAILED;
        }
        BreakLuaError result = break_lua_runtime_load_module(
            candidate->lua, modules[i], source, source_size);
        free(source);
        if (result != BREAK_LUA_OK) return BREAK_RUNTIME_FAILED;
    }
#if defined(CORE_APP_TESTING)
    if (g_core_app_test_lua_hooks.modules_loaded) {
        g_core_app_test_lua_hooks.modules_loaded(g_core_app_test_lua_hooks.user,
                                                candidate->lua);
    }
#endif
    candidate->adapter = break_kernel_lua_create(candidate->actor_runtime, candidate->lua);
    return candidate->adapter ? BREAK_RUNTIME_OK : BREAK_RUNTIME_OOM;
}

static BreakRuntimeError stage_actor(CoreLevel *candidate,
                                     const CoreAppLevelSource *source) {
    char scene_path[PLATFORM_FS_PATH_CAPACITY];
    char sidecar_path[PLATFORM_FS_PATH_CAPACITY];
    if (!app_path(scene_path, source->scene_root, source->scene_name) ||
        !app_path(sidecar_path, source->actor_root, source->actor_name)) {
        return BREAK_RUNTIME_INVALID;
    }
    if (!app_read_file(sidecar_path, CORE_APP_TEXT_FILE_MAX_BYTES, &candidate->actor_bytes,
                       &candidate->actor_size)) {
        return BREAK_RUNTIME_FAILED;
    }
    level_note_read(candidate, source->actor_root, source->actor_name, candidate->actor_size);
    BreakKernelLevelHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.load = app_level_hook_load;
    hooks.unload = app_level_hook_unload;
    hooks.user = candidate;
    if (break_kernel_level_open(candidate->actor_runtime, &hooks, scene_path, sidecar_path) !=
        BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    candidate->actor_level_open = true;
    return BREAK_RUNTIME_OK;
}

static Vec3 app_node_position(const SceneNode *node) {
    return vec3(node->world_transform.e[3][0], node->world_transform.e[3][1],
                node->world_transform.e[3][2]);
}

static BreakRuntimeError stage_physics(CoreLevel *candidate) {
    if (candidate->scene.node_count < 2u || !candidate->scene.nodes) {
        return BREAK_RUNTIME_FAILED;
    }
    candidate->physics = physics_world_create(32u);
    if (!candidate->physics) return BREAK_RUNTIME_OOM;
    const SceneNode *ground = &candidate->scene.nodes[0];
    Vec3 ground_extent = vec3(fabsf(ground->world_transform.e[0][0]),
                              fabsf(ground->world_transform.e[1][1]),
                              fabsf(ground->world_transform.e[2][2]));
    candidate->ground_body = physics_body_create(candidate->physics,
        app_node_position(ground), ground_extent, 0.0f, true, 0u);
    if (!physics_body_handle_is_valid(candidate->ground_body)) {
        return BREAK_RUNTIME_FAILED;
    }
    if (candidate->scene.node_count <= CORE_APP_VEHICLE_NODE_INDEX) return BREAK_RUNTIME_FAILED;
    Vec3 spawn = app_node_position(&candidate->scene.nodes[CORE_APP_VEHICLE_NODE_INDEX]);
    spawn.e[1] += 0.25f;
    if (!vehicle_create(&candidate->vehicle, candidate->physics, spawn)) {
        return BREAK_RUNTIME_FAILED;
    }
    candidate->vehicle_live = true;
    VehicleInput idle = {0.0f, 0.0f, 0.0f};
    for (u32 step = 0u; step < CORE_APP_VEHICLE_SETTLE_STEPS; ++step) {
        vehicle_step(&candidate->vehicle, candidate->physics, &idle, CORE_APP_FIXED_DT);
        physics_step(candidate->physics, CORE_APP_FIXED_DT);
    }
    static const Vec3 bind_world[CORE_APP_CHAIN_JOINTS] = {
        {{6.0f, 3.0f, -4.0f}}, {{6.0f, 2.0f, -4.0f}}, {{6.0f, 1.0f, -4.0f}}
    };
    const u32 parents[CORE_APP_CHAIN_JOINTS] = {UINT32_MAX, 0u, 1u};
    Mat4 inverse_bind[CORE_APP_CHAIN_JOINTS];
    for (u32 joint = 0u; joint < CORE_APP_CHAIN_JOINTS; ++joint) {
        inverse_bind[joint] = mat4_translation(-bind_world[joint].e[0],
                                               -bind_world[joint].e[1],
                                               -bind_world[joint].e[2]);
    }
    skeleton_init(&candidate->chain, NULL);
    skeleton_set_joints(&candidate->chain, CORE_APP_CHAIN_JOINTS, parents, inverse_bind);
    anim_ik_init(&candidate->ik);
    anim_ik_set_target(&candidate->ik, 0u, 0u, 1u, 2u, vec3(6.6f, 1.6f, -4.0f),
                       vec3(7.0f, 2.0f, -4.0f));
    anim_ik_set_weight(&candidate->ik, 0u, 1.0f);
    return BREAK_RUNTIME_OK;
}

static void app_chain_bind_pose(CoreLevel *level) {
    level->chain_position[0] = vec3(6.0f, 3.0f, -4.0f);
    level->chain_position[1] = vec3(0.0f, -1.0f, 0.0f);
    level->chain_position[2] = vec3(0.0f, -1.0f, 0.0f);
    for (u32 joint = 0u; joint < CORE_APP_CHAIN_JOINTS; ++joint) {
        level->chain_rotation[joint] = QUAT_IDENTITY;
        level->chain_scale[joint] = vec3(1.0f, 1.0f, 1.0f);
    }
}

static BreakRuntimeError app_tick_ragdoll(CoreApp *app, u32 tick,
                                          const CoreAppInputFrame *frame) {
    CoreLevel *level = app->level;
    BreakRuntimeError result;
    if (input_key_pressed(&frame->state, CORE_APP_KEY_RAGDOLL)) {
        bool ok;
        if (level->ragdoll.active) {
            ragdoll_deactivate(&level->ragdoll, level->physics);
            ok = !level->ragdoll.active;
        } else {
            memcpy(level->ragdoll_pose, level->chain.current_pose, sizeof(level->ragdoll_pose));
            ok = ragdoll_activate(&level->ragdoll, level->physics, &level->chain, &level->ik);
        }
        result = app_trace(app,
            "COREAPPTRACE version=1 event=ragdoll tick=%u generation=%" PRIu64
            " active=%u ok=%u\n", tick, level->generation,
            level->ragdoll.active ? 1u : 0u, ok ? 1u : 0u);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    bool ragdoll_active = level->ragdoll.active;
    if (ragdoll_active) {
        if (!ragdoll_write_local_trs(&level->ragdoll, level->physics, &level->chain,
                                     level->chain_position, level->chain_rotation,
                                     level->chain_scale)) {
            return BREAK_RUNTIME_FAILED;
        }
    } else {
        app_chain_bind_pose(level);
    }
    skeleton_compute_world_transforms(&level->chain, level->chain_position,
                                      level->chain_rotation, level->chain_scale,
                                      level->chain_world);
    bool solved = anim_ik_solve_unless_ragdoll(&level->ik, level->chain_position,
                                               level->chain_rotation, level->chain_world,
                                               CORE_APP_CHAIN_JOINTS, ragdoll_active);
    skeleton_compute_world_transforms(&level->chain, level->chain_position,
                                      level->chain_rotation, level->chain_scale,
                                      level->chain_world);
    skeleton_apply_local_trs(&level->chain, level->chain_position, level->chain_rotation,
                             level->chain_scale);
    return app_trace(app,
        "COREAPPTRACE version=1 event=ik tick=%u generation=%" PRIu64
        " ragdoll=%u solved=%u owned=%u tip_x=%.9g tip_y=%.9g\n", tick, level->generation,
        ragdoll_active ? 1u : 0u, solved ? 1u : 0u, level->ik.physics_ragdoll_count,
        (double)level->chain_world[2].e[3][0], (double)level->chain_world[2].e[3][1]);
}

static void app_area_event(u32 area_id, Entity entity, BreakKernelAreaEvent event,
                           void *user) {
    CoreLevel *level = (CoreLevel *)user;
    if (!level) return;
    if (entity.index == level->user.index && entity.generation == level->user.generation) {
        if (event != BREAK_KERNEL_AREA_ENTER) return;
        if (area_id == level->sight_area) {
            level->target_in_sight = true;
            return;
        }
        if (area_id != level->trigger_area || level->triggers_disabled) return;
        if (level->pending_area_enters < CORE_APP_MAX_PENDING_AREA_ENTERS) {
            level->pending_area_enters++;
        } else {
            level->dropped_area_enters++;
        }
        return;
    }
    if ((event != BREAK_KERNEL_AREA_ENTER && event != BREAK_KERNEL_AREA_LEAVE) ||
        (area_id != level->trigger_area && area_id != level->sight_area)) {
        return;
    }
    for (u32 slot = 0u; slot < CORE_APP_LEVEL_USERS_MAX; ++slot) {
        const Entity remote = level->level_user_actors.entities[slot];
        if (remote.index != entity.index || remote.generation != entity.generation) continue;
        if (level->level_user_area_event_count >= CORE_APP_LEVEL_USER_AREA_EVENT_CAP) {
            level->dropped_level_user_area_events++;
            return;
        }
        CoreAppPendingLevelUserArea *pending =
            &level->level_user_area_events[level->level_user_area_event_count++];
        pending->slot = slot;
        pending->area_id = area_id;
        pending->kind = event;
        pending->entity = entity;
        return;
    }
}

static BreakRuntimeError app_trace_level_user_areas(CoreApp *app, u32 tick) {
    CoreLevel *level = app->level;
    if (level->dropped_level_user_area_events != 0u) return BREAK_RUNTIME_OVERLOAD;
    for (u32 i = 0u; i < level->level_user_area_event_count; ++i) {
        const CoreAppPendingLevelUserArea *pending = &level->level_user_area_events[i];
        BreakRuntimeError result = app_trace(app,
            "COREAPPTRACE version=1 event=level_user_area tick=%u generation=%" PRIu64
            " slot=%u area=%s kind=%s\n", tick, level->generation, pending->slot,
            pending->area_id == level->trigger_area ? "trigger" : "sight",
            pending->kind == BREAK_KERNEL_AREA_ENTER ? "enter" : "leave");
        if (result != BREAK_RUNTIME_OK) return result;
        if (pending->area_id != level->trigger_area ||
            pending->kind != BREAK_KERNEL_AREA_ENTER || level->triggers_disabled) {
            continue;
        }
        Entity current = level->level_user_actors.entities[pending->slot];
        BreakFlowError flow = BREAK_FLOW_STALE;
        if (current.index == pending->entity.index &&
            current.generation == pending->entity.generation) {
            flow = break_flow_runtime_post_targeted(level->flow, CORE_APP_AREA_FLOW_EVENT,
                                                   pending->entity, 1.0f);
        }
        result = app_trace(app,
            "COREAPPTRACE version=1 event=level_user_flow kind=%s tick=%u generation=%" PRIu64
            " slot=%u key=%u status=%u\n", flow == BREAK_FLOW_OK ? "post" : "post_failed",
            tick, level->generation, pending->slot, CORE_APP_AREA_FLOW_EVENT, (unsigned)flow);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    level->level_user_area_event_count = 0u;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_shake_properties(CoreLevel *candidate,
                                               const CoreAppConfig *config) {
    movie_environment_shake_init(&candidate->environment_shake);
    candidate->environment_shake_from_level = false;
    candidate->environment_shake_enabled = config->environment_shake ? 1u : 0u;
    if (config->environment_shake) {
        candidate->environment_shake.position = (MovieVec3){
            config->environment_shake_position.e[0], config->environment_shake_position.e[1],
            config->environment_shake_position.e[2]};
        candidate->environment_shake.radius = config->environment_shake_radius;
        candidate->environment_shake.shake = config->environment_shake_amount;
        static const char *const functions[] = {"get_radius", "get_shake"};
        for (u32 i = 0u; i < 2u; ++i) {
            if ((i == 0u && config->environment_shake_radius_override) ||
                (i == 1u && config->environment_shake_amount_override)) {
                continue;
            }
            BreakLuaValue result;
            memset(&result, 0, sizeof(result));
            BreakLuaError error = break_lua_runtime_call(candidate->lua, "shake", functions[i],
                                                        NULL, 0u, &result, 1u);
            if (error != BREAK_LUA_OK || result.type != BREAK_LUA_VALUE_NUMBER ||
                !isfinite(result.as.n) || result.as.n > FLT_MAX || result.as.n < -FLT_MAX) {
                if (error == BREAK_LUA_OK && result.type == BREAK_LUA_VALUE_USERDATA) {
                    (void)break_lua_runtime_unref_userdata(candidate->lua,
                                                           result.as.userdata_ref);
                }
#if defined(CORE_APP_TESTING)
                if (g_core_app_test_lua_hooks.shake_rejected) {
                    g_core_app_test_lua_hooks.shake_rejected(g_core_app_test_lua_hooks.user,
                                                            candidate->lua);
                }
#endif
                return BREAK_RUNTIME_FAILED;
            }
            if (i == 0u) candidate->environment_shake.radius = (f32)result.as.n;
            else candidate->environment_shake.shake = (f32)result.as.n;
        }
        return BREAK_RUNTIME_OK;
    }
    if (candidate->scene.node_count <= CORE_APP_SHAKE_NODE_INDEX) return BREAK_RUNTIME_OK;
    if (candidate->world->entity_count <= CORE_APP_SHAKE_ENTITY_INDEX) return BREAK_RUNTIME_STALE;
    Entity source = candidate->world->entities[CORE_APP_SHAKE_ENTITY_INDEX];
    if (!world_entity_exists(candidate->world, source)) return BREAK_RUNTIME_STALE;
    const u32 actor_slot = break_kernel_actor_slot(candidate->actor_runtime, source);
    if (actor_slot == UINT32_MAX ||
        candidate->actor_runtime->actors[actor_slot].class_id != CORE_APP_SHAKE_CLASS_ID) {
        return BREAK_RUNTIME_FAILED;
    }
    const Vec3 position = app_node_position(&candidate->scene.nodes[CORE_APP_SHAKE_NODE_INDEX]);
    candidate->environment_shake.position =
        (MovieVec3){position.e[0], position.e[1], position.e[2]};
    candidate->environment_shake_enabled = 1u;
    candidate->environment_shake_from_level = true;
    static const char *properties_path[] = {"Shake", "Properties"};
    static const char *radius_path[] = {"Shake", "Properties", "Radius"};
    static const char *shake_path[] = {"Shake", "Properties", "Shake"};
    BreakLuaPathValue table;
    if (break_lua_runtime_get_module_path_value(candidate->lua, "shake", properties_path, 2u,
                                                &table) != BREAK_LUA_OK ||
        table.type != BREAK_LUA_PATH_TABLE) {
        return BREAK_RUNTIME_FAILED;
    }
    for (u32 i = 0u; i < 2u; ++i) {
        const char *const *path = i == 0u ? radius_path : shake_path;
        BreakLuaPathValue value;
        if (break_lua_runtime_get_module_path_value(candidate->lua, "shake", path, 3u,
                                                    &value) != BREAK_LUA_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        if (value.type == BREAK_LUA_PATH_NUMBER) {
            if (!isfinite(value.number) || value.number > FLT_MAX || value.number < -FLT_MAX) {
                return BREAK_RUNTIME_FAILED;
            }
            if (i == 0u) candidate->environment_shake.radius = (f32)value.number;
            else candidate->environment_shake.shake = (f32)value.number;
        }
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError stage_simulation(CoreLevel *candidate,
                                             const CoreAppConfig *config) {
    if (candidate->scene.node_count < 2u ||
        candidate->world->entity_count <= CORE_APP_USER_ENTITY_INDEX) {
        return BREAK_RUNTIME_FAILED;
    }
    Entity user = candidate->world->entities[CORE_APP_USER_ENTITY_INDEX];
    if (!world_entity_exists(candidate->world, user)) return BREAK_RUNTIME_STALE;
    const SceneNode *node = &candidate->scene.nodes[CORE_APP_USER_NODE_INDEX];
    Vec3 center = app_node_position(node);
    Vec3 feet = vec3(center.e[0], center.e[1] - fabsf(node->world_transform.e[1][1]),
                     center.e[2]);
    Vec3 *position = (Vec3 *)world_add_component(candidate->world, user,
                                                 BREAK_KERNEL_POSITION_COMPONENT);
    if (!position) return BREAK_RUNTIME_FAILED;
    *position = feet;
    CoreAppSimulationDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.world = candidate->world;
    desc.actor_runtime = candidate->actor_runtime;
    desc.physics = candidate->physics;
    desc.user = user;
    desc.spawn = feet;
    desc.bindings = candidate->input_bindings;
    candidate->simulation = core_app_simulation_create(&desc);
    if (!candidate->simulation) return BREAK_RUNTIME_FAILED;
    BreakRuntimeError shake_properties = app_shake_properties(candidate, config);
    if (shake_properties != BREAK_RUNTIME_OK) return shake_properties;
    BreakRuntimeError reset = core_app_level_users_reset(&candidate->level_users, feet);
    if (reset != BREAK_RUNTIME_OK) return reset;
    candidate->user = user;
    if (candidate->world->entity_count <= CORE_APP_CHASER_ENTITY_INDEX) {
        return BREAK_RUNTIME_FAILED;
    }
    candidate->chaser = candidate->world->entities[CORE_APP_CHASER_ENTITY_INDEX];
    if (!world_entity_exists(candidate->world, candidate->chaser)) return BREAK_RUNTIME_STALE;
    BreakKernelAreaDesc area;
    memset(&area, 0, sizeof(area));
    area.center = vec3(feet.e[0], feet.e[1] + 1.0f, feet.e[2] + 3.0f);
    area.half_extent = vec3(1.5f, 2.0f, 0.5f);
    if (break_kernel_area_add(candidate->actor_runtime, &area,
                            &candidate->trigger_area) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    break_kernel_set_area_callback(candidate->actor_runtime, app_area_event, candidate);
    if (candidate->scene.node_count < 3u || !candidate->scene.nodes) {
        return BREAK_RUNTIME_FAILED;
    }
    BreakKernelAreaDesc sight;
    memset(&sight, 0, sizeof(sight));
    sight.center = app_node_position(&candidate->scene.nodes[2]);
    sight.half_extent = vec3(6.0f, 3.0f, 6.0f);
    if (break_kernel_area_add(candidate->actor_runtime, &sight,
                            &candidate->sight_area) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    if (!anim_loco1d_init(&candidate->loco, 0u, samples, 2u)) return BREAK_RUNTIME_FAILED;
    anim_blend_state_init(&candidate->locomotion, 3u);
    candidate->previous_user_position_valid = false;
    if (!anim_morph_init(&candidate->face_morphs, 1u)) return BREAK_RUNTIME_FAILED;
    candidate->face_delta = vec3(0.0f, 2.0f, 0.0f);
    if (!anim_morph_add_target(&candidate->face_morphs, "lift", &candidate->face_delta)) {
        return BREAK_RUNTIME_FAILED;
    }
    anim_facial_library_init(&candidate->facial);
    if (!anim_facial_add_expression(&candidate->facial, "lift")) return BREAK_RUNTIME_FAILED;
    {
        const f32 times[2] = {0.0f, 1.0f};
        const f32 values[2] = {0.0f, 1.0f};
        if (!anim_facial_add_curve(&candidate->facial, "lift", "up", "lift",
                                   2u, times, values)) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    memset(candidate->face_bind, 0, sizeof(candidate->face_bind));
    {
        f32 weights[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        memcpy(candidate->face_bind + 48, weights, sizeof(weights));
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_tick_vehicle(CoreApp *app, u32 tick,
                                          const CoreAppInputFrame *frame) {
    CoreLevel *level = app->level;
    CoreAppMoveIntent intent;
    BreakRuntimeError result = core_app_simulation_intent(level->simulation, frame, &intent);
    if (result != BREAK_RUNTIME_OK) return result;
    bool pressed = intent.interact && !level->interact_was_down;
    level->interact_was_down = intent.interact;
    RigidBody *chassis = physics_body_resolve(level->physics, level->vehicle.chassis);
    if (!chassis) return BREAK_RUNTIME_STALE;
    if (pressed && level->vehicle_remote_driver != 0u) {
        result = app_trace(app,
            "COREAPPTRACE version=1 event=vehicle_enter tick=%u generation=%" PRIu64
            " ok=0\n", tick, level->generation);
        if (result != BREAK_RUNTIME_OK) return result;
    } else if (pressed && !level->vehicle.occupied) {
        Vec3 user_position;
        result = core_app_simulation_user_position(level->simulation, &user_position);
        if (result != BREAK_RUNTIME_OK) return result;
        f32 dx = user_position.e[0] - chassis->position.e[0];
        f32 dz = user_position.e[2] - chassis->position.e[2];
        bool ok = dx * dx + dz * dz <= CORE_APP_VEHICLE_REACH * CORE_APP_VEHICLE_REACH &&
                  vehicle_enter(&level->vehicle);
        result = app_trace(app,
            "COREAPPTRACE version=1 event=vehicle_enter tick=%u generation=%" PRIu64
            " ok=%u\n", tick, level->generation, ok ? 1u : 0u);
        if (result != BREAK_RUNTIME_OK) return result;
    } else if (pressed) {
        Vec3 feet;
        bool ok = vehicle_exit(&level->vehicle, level->physics, &feet);
        if (ok) {
            result = core_app_simulation_place_user(level->simulation, feet);
            if (result != BREAK_RUNTIME_OK) return result;
        }
        result = app_trace(app,
            "COREAPPTRACE version=1 event=vehicle_exit tick=%u generation=%" PRIu64
            " ok=%u\n", tick, level->generation, ok ? 1u : 0u);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    VehicleInput input = {0.0f, 0.0f, 0.0f};
    if (level->vehicle.occupied && level->vehicle_remote_driver == 0u) {
        input.throttle = intent.forward;
        input.steer = intent.strafe;
    } else if (level->vehicle_remote_driver != 0u) {
        const CoreAppLevelUserSlot *driver =
            &level->level_users.slots[level->vehicle_remote_driver - 1u];
        input.throttle = (f32)driver->last_ay / 8.0f;
        input.steer = (f32)driver->last_ax / 8.0f;
    }
    vehicle_step(&level->vehicle, level->physics, &input, CORE_APP_FIXED_DT);
    return BREAK_RUNTIME_OK;
}

static bool app_local_drives(const CoreLevel *level) {
    return level->vehicle.occupied && level->vehicle_remote_driver == 0u;
}

/* A remote level user's interact press, with the local rules: a free
 * vehicle within reach takes the slot as its driver; the driver's press
 * leaves it at the exit point. A slot that left while driving frees it. */
static BreakRuntimeError app_level_users_vehicle(CoreApp *app, u32 tick,
                                                 const CoreAppLevelUserEvents *events) {
    CoreLevel *level = app->level;
    BreakRuntimeError result;
    if (level->vehicle_remote_driver != 0u) {
        const CoreAppLevelUserSlot *driver =
            &level->level_users.slots[level->vehicle_remote_driver - 1u];
        if (!driver->live || driver->session != level->vehicle_remote_session) {
            level->vehicle.occupied = false;
            level->vehicle_remote_driver = 0u;
            level->vehicle_remote_session = 0u;
        }
    }
    for (u32 n = 0u; n < events->interact_count; ++n) {
        const u32 slot_index = events->interact_slots[n];
        CoreAppLevelUserSlot *slot = &level->level_users.slots[slot_index];
        RigidBody *chassis = physics_body_resolve(level->physics, level->vehicle.chassis);
        bool ok = false;
        bool exit = level->vehicle_remote_driver == slot_index + 1u;
        if (exit && level->vehicle_remote_session != slot->session) exit = false;
        if (!chassis) return BREAK_RUNTIME_STALE;
        if (exit) {
            Vec3 feet;
            ok = vehicle_exit(&level->vehicle, level->physics, &feet);
            if (ok) {
                level->vehicle_remote_driver = 0u;
                level->vehicle_remote_session = 0u;
                slot->seated = false;
                slot->character.position = feet;
                slot->character.velocity = vec3(0.0f, 0.0f, 0.0f);
                slot->character.grounded = false;
                slot->character.ground_body = PHYSICS_BODY_HANDLE_INVALID;
            }
        } else if (!level->vehicle.occupied) {
            const CoreAppLevelUserIntent *intent = NULL;
            bool allowed = false;
            const f32 dx = slot->character.position.e[0] - chassis->position.e[0];
            const f32 dz = slot->character.position.e[2] - chassis->position.e[2];
            const bool reach = dx * dx + dz * dz <=
                               CORE_APP_VEHICLE_REACH * CORE_APP_VEHICLE_REACH;
            Vec3 eye = slot->character.position;
            for (u32 i = 0u; i < events->applied_count; ++i) {
                if (events->applied[i].slot == slot_index) {
                    intent = &events->applied[i];
                    break;
                }
            }
            eye.e[1] += 0.25f;
            if (reach) {
                allowed = core_app_level_user_view_target_allows(intent, eye, chassis->position);
                if (!allowed && intent &&
                    intent->view_flags ==
                        (CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID)) {
                    AABB bounds;
                    allowed = vehicle_chassis_world_aabb(chassis, &bounds) &&
                              core_app_level_user_view_segment_aabb_allows(
                                  intent, eye, CORE_APP_VEHICLE_REACH, bounds);
                }
            }
            ok = allowed && vehicle_enter(&level->vehicle);
            if (ok) {
                level->vehicle_remote_driver = slot_index + 1u;
                level->vehicle_remote_session = slot->session;
                slot->seated = true;
            }
        }
        result = app_trace(app,
            "COREAPPTRACE version=1 event=level_user_vehicle_%s tick=%u generation=%" PRIu64
            " slot=%u ok=%u\n", exit ? "exit" : "enter", tick, level->generation, slot_index,
            ok ? 1u : 0u);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    return BREAK_RUNTIME_OK;
}

static bool app_chaser_sees_user(void *user, Vec3 from, Vec3 to) {
    CoreLevel *level = (CoreLevel *)user;
    Vec3 delta = vec3(to.e[0] - from.e[0], to.e[1] - from.e[1], to.e[2] - from.e[2]);
    f32 distance = sqrtf(delta.e[0] * delta.e[0] + delta.e[1] * delta.e[1] +
                         delta.e[2] * delta.e[2]);
    if (distance <= 1.0e-6f) return true;
    Vec3 dir = vec3(delta.e[0] / distance, delta.e[1] / distance, delta.e[2] / distance);
    PhysicsBodyHandle hit;
    f32 t = 0.0f;
    if (!physics_raycast(level->physics, from, dir, distance, &hit, &t)) return true;
    return hit.index == level->wall_body.index && hit.generation == level->wall_body.generation
               ? false
               : true;
}

static BreakRuntimeError app_trace_chaser(CoreApp *app, u32 tick) {
    const CoreLevel *level = app->level;
    return app_trace(app,
        "COREAPPTRACE version=1 event=sim tick=%u generation=%" PRIu64
        " chaser_x=%.9g chaser_z=%.9g nav_version=%u path_current=%u\n",
        tick, level->generation, (double)level->chaser_position.e[0],
        (double)level->chaser_position.e[2], break_ai_nav_version(level->ai),
        break_ai_path_is_current(level->ai, &level->chase_path) ? 1u : 0u);
}

/* The dynamic wall appears once the User has entered the sight area. It is
 * level logic, so it does not depend on the Chaser being alive. */
static BreakRuntimeError app_add_sight_wall(CoreLevel *level) {
    if (level->wall_added || !level->target_in_sight) return BREAK_RUNTIME_OK;
    BreakAiObstacleDesc wall = {1.0f, 1.0f, 4.0f, 2.0f};
    if (break_ai_obstacle_add(level->ai, &wall, &level->wall) != BREAK_NAV_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    level->wall_body = physics_body_create(level->physics,
        vec3(2.5f, 1.0f, 1.5f), vec3(1.5f, 1.0f, 0.5f), 0.0f, true, 0u);
    if (!physics_body_handle_is_valid(level->wall_body)) return BREAK_RUNTIME_FAILED;
    level->wall_added = true;
    return BREAK_RUNTIME_OK;
}

#define CORE_APP_CHASER_PATH_RADIUS 0.4f
#define CORE_APP_CHASER_AVOIDANCE_RADIUS 1.5f
#define CORE_APP_STEER_USER_RADIUS 0.4f
#define CORE_APP_STEER_USER_HEIGHT 2.0f

static bool occupancy_finite_vec3(Vec3 value) {
    return isfinite(value.e[0]) && isfinite(value.e[1]) && isfinite(value.e[2]);
}

BreakNavError core_app_occupancy_user_candidate(
    Vec3 position, Vec3 velocity, bool linked_vehicle,
    BreakSteerOccupancyCandidate *out, bool *out_include) {
    if (out) memset(out, 0, sizeof(*out));
    if (out_include) *out_include = false;
    if (!out || !out_include || !occupancy_finite_vec3(position) ||
        !occupancy_finite_vec3(velocity) || !isfinite(position.e[1] + CORE_APP_STEER_USER_HEIGHT)) {
        return BREAK_NAV_INVALID;
    }
    out->neighbor.position = position;
    out->neighbor.body_dir = vec3(0.0f, 0.0f, 1.0f);
    out->neighbor.velocity = velocity;
    out->neighbor.path_radius = CORE_APP_STEER_USER_RADIUS;
    out->radius = CORE_APP_STEER_USER_RADIUS;
    out->bottom = position.e[1];
    out->top = position.e[1] + CORE_APP_STEER_USER_HEIGHT;
    BreakSteerObstacleInfo info = {BREAK_STEER_OBJECT_CONTROLLED, true, true, linked_vehicle};
    *out_include = break_steer_nav_interaction(BREAK_STEER_OBJECT_PUPPET, &info);
    return BREAK_NAV_OK;
}

BreakNavError core_app_vehicle_occupancy_candidate(
    const RigidBody *body, BreakSteerOccupancyCandidate *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!out || !body || body->shape != SHAPE_BOX || !occupancy_finite_vec3(body->position) ||
        !occupancy_finite_vec3(body->velocity) || !occupancy_finite_vec3(body->half_extent)) {
        return BREAK_NAV_INVALID;
    }
    for (u32 axis = 0u; axis < 3u; ++axis) {
        if (!(body->half_extent.e[axis] > 0.0f)) return BREAK_NAV_INVALID;
    }
    f32 orientation_length = 0.0f;
    for (u32 axis = 0u; axis < 4u; ++axis) {
        if (!isfinite(body->orientation.e[axis])) return BREAK_NAV_INVALID;
        orientation_length += body->orientation.e[axis] * body->orientation.e[axis];
    }
    if (!isfinite(orientation_length)) return BREAK_NAV_INVALID;
    Quat orientation = QUAT_IDENTITY;
    if (orientation_length > 1e-12f) orientation = quat_normalize(body->orientation);
    Vec3 axis_right = quat_rotate_vec3(orientation, vec3(1.0f, 0.0f, 0.0f));
    Vec3 axis_forward = quat_rotate_vec3(orientation, vec3(0.0f, 0.0f, 1.0f));
    Vec3 axis_up = quat_rotate_vec3(orientation, vec3(0.0f, 1.0f, 0.0f));
    f32 vertical_half = fabsf(axis_right.e[1]) * body->half_extent.e[0] +
                        fabsf(axis_forward.e[1]) * body->half_extent.e[2] +
                        fabsf(axis_up.e[1]) * body->half_extent.e[1];
    f32 radius_squared = body->half_extent.e[0] * body->half_extent.e[0] +
                         body->half_extent.e[1] * body->half_extent.e[1] +
                         body->half_extent.e[2] * body->half_extent.e[2];
    f32 bottom = body->position.e[1] - vertical_half;
    f32 top = body->position.e[1] + vertical_half;
    if (!isfinite(vertical_half) || !isfinite(radius_squared) ||
        !isfinite(bottom) || !isfinite(top)) {
        return BREAK_NAV_INVALID;
    }
    out->neighbor.position = body->position;
    out->neighbor.vehicle = true;
    out->neighbor.velocity = body->velocity;
    out->neighbor.axis_right = axis_right;
    out->neighbor.axis_forward = axis_forward;
    out->neighbor.axis_up = axis_up;
    out->neighbor.body_dir = out->neighbor.axis_forward;
    out->neighbor.local_min = vec3(-body->half_extent.e[0], -body->half_extent.e[2],
                                   -body->half_extent.e[1]);
    out->neighbor.local_max = vec3(body->half_extent.e[0], body->half_extent.e[2],
                                   body->half_extent.e[1]);
    out->bottom = bottom;
    out->top = top;
    out->radius = sqrtf(radius_squared);
    return BREAK_NAV_OK;
}

BreakNavError core_app_occupancy_candidates(
    Vec3 user_position, Vec3 user_velocity, bool user_linked_vehicle,
    const RigidBody *chassis, BreakSteerOccupancyCandidate out[2], u32 *out_count) {
    if (out) memset(out, 0, 2u * sizeof(*out));
    if (out_count) *out_count = 0u;
    if (!out || !out_count) return BREAK_NAV_INVALID;
    bool include = false;
    BreakNavError result = core_app_occupancy_user_candidate(
        user_position, user_velocity, user_linked_vehicle, &out[0], &include);
    if (result != BREAK_NAV_OK) return result;
    u32 count = include ? 1u : 0u;
    result = core_app_vehicle_occupancy_candidate(chassis, &out[count]);
    if (result != BREAK_NAV_OK) return result;
    *out_count = count + 1u;
    return BREAK_NAV_OK;
}

/* CPuppet::NavigateAroundObjects for the Chaser with the User and the current
 * chassis: gather on the reference period and cylinder, then steer the wish
 * on the occupancy map. The avoidance radius is the BasicAITable value. */
BreakRuntimeError core_app_occupancy_steer(
    CoreAppOccupancySteering *steering, u32 tick,
    Vec3 user_position, Vec3 user_velocity, bool user_linked_vehicle,
    Vec3 chaser_position, Vec3 path_end, Vec3 desired_velocity,
    Vec3 *out_velocity) {
    if (out_velocity) *out_velocity = desired_velocity;
    if (!steering || !steering->physics || !out_velocity ||
        !occupancy_finite_vec3(user_position) || !occupancy_finite_vec3(user_velocity) ||
        !occupancy_finite_vec3(chaser_position) || !occupancy_finite_vec3(path_end) ||
        !occupancy_finite_vec3(desired_velocity)) {
        return BREAK_RUNTIME_INVALID;
    }
    f32 speed = sqrtf(desired_velocity.e[0] * desired_velocity.e[0] +
                      desired_velocity.e[2] * desired_velocity.e[2]);
    if (!isfinite(speed)) return BREAK_RUNTIME_INVALID;
    Vec3 move_dir = speed > 0.0f ? vec3(desired_velocity.e[0] / speed, 0.0f,
                                       desired_velocity.e[2] / speed)
                                 : vec3(0.0f, 0.0f, 0.0f);
    bool enabled = speed > 0.01f;
    RigidBody *chassis = physics_body_resolve(steering->physics, steering->chassis);
    if (!chassis) return BREAK_RUNTIME_STALE;
    BreakSteerOccupancyCandidate candidates[2];
    u32 candidate_count = 0u;
    if (core_app_occupancy_candidates(user_position, user_velocity,
                                      user_linked_vehicle, chassis,
                                      candidates, &candidate_count) != BREAK_NAV_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    bool gathered = false;
    if (break_steer_occupancy_gather(&steering->gather, enabled,
                                     (f64)tick * (f64)CORE_APP_FIXED_DT, chaser_position,
                                     path_end, candidates, candidate_count, &gathered) !=
        BREAK_NAV_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    if (!enabled) return BREAK_RUNTIME_OK;
    BreakSteerOccupancyAgent agent;
    memset(&agent, 0, sizeof(agent));
    agent.position = chaser_position;
    agent.body_dir = move_dir;
    agent.move_dir = move_dir;
    agent.desired_speed = speed;
    agent.min_speed = 0.0f;
    agent.path_radius = CORE_APP_CHASER_PATH_RADIUS;
    agent.avoidance_radius = CORE_APP_CHASER_AVOIDANCE_RADIUS;
    BreakSteerOccupancyResult steered;
    if (break_steer_occupancy_step(&steering->state, &agent,
                                   steering->gather.neighbors,
                                   steering->gather.count, CORE_APP_FIXED_DT,
                                   &steered) != BREAK_NAV_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    *out_velocity = vec3(steered.move_dir.e[0] * steered.desired_speed, 0.0f,
                         steered.move_dir.e[2] * steered.desired_speed);
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_chaser_occupancy_steer(CoreLevel *level, u32 tick,
                                                    Vec3 user_position, Vec3 *velocity) {
    Vec3 user_velocity = vec3(0.0f, 0.0f, 0.0f);
    if (core_app_simulation_user_velocity(level->simulation, &user_velocity) !=
        BREAK_RUNTIME_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    Vec3 path_end = level->follower.path.count > 0u
                        ? level->follower.path.points[level->follower.path.count - 1u]
                        : level->chaser_position;
    level->occupancy.physics = level->physics;
    level->occupancy.chassis = level->vehicle.chassis;
    return core_app_occupancy_steer(&level->occupancy, tick, user_position, user_velocity,
                                    app_local_drives(level), level->chaser_position,
                                    path_end, *velocity, velocity);
}

/* A dead Chaser is a disabled AI agent: it keeps its last position and no
 * longer perceives, plans or steers. Once revived it restarts from its level
 * spawn. */
static BreakRuntimeError app_tick_chaser(CoreApp *app, u32 tick) {
    CoreLevel *level = app->level;
    i32 chaser_health = 0;
    if (break_kernel_combat_health(level->actor_runtime, level->chaser, &chaser_health) !=
        BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_STALE;
    }
    if (chaser_health <= 0) {
        level->chaser_was_dead = true;
        BreakRuntimeError wall_result = app_add_sight_wall(level);
        if (wall_result != BREAK_RUNTIME_OK) return wall_result;
        return app_trace_chaser(app, tick);
    }
    if (level->chaser_was_dead) {
        /* revived: back to the level spawn with a fresh chase */
        level->chaser_was_dead = false;
        level->chaser_position = level->chaser_spawn;
        level->chaser_character = character_create(level->chaser_spawn, 0.4f, 1.0f);
        memset(&level->chase_path, 0, sizeof(level->chase_path));
        memset(&level->follower, 0, sizeof(level->follower));
        memset(&level->occupancy, 0, sizeof(level->occupancy));
    }
    Vec3 user_position;
    BreakRuntimeError result = core_app_simulation_user_position(level->simulation,
                                                                   &user_position);
    if (result != BREAK_RUNTIME_OK) return result;
    BreakSight sight;
    memset(&sight, 0, sizeof(sight));
    sight.eye = level->chaser_position;
    sight.forward = vec3(-0.707106781f, 0.0f, -0.707106781f);
    sight.distance = 12.0f;
    sight.half_angle_rad = 1.2f;
    BreakSightTarget target;
    memset(&target, 0, sizeof(target));
    target.entity = level->user;
    target.point = user_position;
    Entity visible;
    u32 visible_count = 0u;
    /* CAIActor::IsHostile is false for an ignored controlled actor, and the
     * perception pass skips non-hostile targets before line of sight. */
    if (!level->ai_ignores_user &&
        break_sight_query(&sight, &target, 1u, app_chaser_sees_user, level,
                          &visible, 1u, &visible_count) != BREAK_NAV_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    if (visible_count == 1u) {
        level->board.seen = true;
        level->board.last_seen = user_position;
        level->board.target = level->user;
    }
    u32 nav_version = break_ai_nav_version(level->ai);
    bool first_path = level->board.seen && level->chase_path.path.count == 0u;
    if (level->board.seen && (first_path || nav_version != level->chase_nav_version)) {
        Vec3 goal = level->board.last_seen;
        if (goal.e[0] < -0.5f) goal.e[0] = -0.5f;
        if (goal.e[0] > 6.5f) goal.e[0] = 6.5f;
        if (goal.e[2] < -0.5f) goal.e[2] = -0.5f;
        if (goal.e[2] > 6.5f) goal.e[2] = 6.5f;
        BreakAiPath fresh;
        BreakNavError path = break_ai_find_path(level->ai, level->chaser_position, goal,
                                                nav_version, &fresh);
        if (path == BREAK_NAV_OK) {
            level->chase_path = fresh;
            break_nav_follow_reset(&level->follower, &fresh.path, 0.2f);
        } else if (path != BREAK_NAV_FAILED) {
            return BREAK_RUNTIME_FAILED;
        }
        level->chase_nav_version = nav_version;
    }

    result = app_add_sight_wall(level);
    if (result != BREAK_RUNTIME_OK) return result;
    BreakNode nodes[2];
    memset(nodes, 0, sizeof(nodes));
    nodes[0].kind = BREAK_NODE_SELECTOR;
    nodes[0].child_begin = 1u;
    nodes[0].child_count = 1u;
    nodes[1].kind = BREAK_NODE_LEAF;
    nodes[1].leaf = BREAK_LEAF_CHASE;
    BreakBehaveResult behave;
    memset(&behave, 0, sizeof(behave));
    break_behavior_tick(nodes, 2u, 0u, &level->board, &level->follower,
                        level->chaser_position, CORE_APP_FIXED_DT, &behave);
    Vec3 velocity;
    if (break_steer_avoid_velocity(level->chaser_position, vec3(0, 0, 0), 0.4f, 3.0f,
                                   vec3(behave.wish.e[0] / CORE_APP_FIXED_DT, 0.0f,
                                        behave.wish.e[2] / CORE_APP_FIXED_DT),
                                   NULL, 0u, 1.0f, &velocity) != BREAK_NAV_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    if (app->config.ai_occupancy_steering) {
        result = app_chaser_occupancy_steer(level, tick, user_position, &velocity);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    character_update(&level->chaser_character, level->physics, CORE_APP_FIXED_DT,
                     vec3(velocity.e[0] / 6.0f, 0.0f, velocity.e[2] / 6.0f), false);
    level->chaser_position = character_get_position(&level->chaser_character);
    if (level->wall_added && !level->wall_removed && level->board.seen &&
        level->chaser_position.e[2] < 1.5f &&
        level->chaser_position.e[0] < 1.0f) {
        if (break_ai_obstacle_remove(level->ai, level->wall) != BREAK_NAV_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        level->wall_removed = true;
    }
    return app_trace_chaser(app, tick);
}

/* The movie's CVar nodes read and set console variables by name: a float
 * variable takes the value, an int one its truncation and a bool one
 * value != 0 (the reference ICVar::Set(float) converts the same way). A
 * value the variable refuses (out of range, read-only) or, for an int
 * variable, one outside i64 is not set. Each
 * set is traced as event=movie_cvar. */
static bool app_movie_get_cvar(void *user, const char *name, f32 *out_value) {
    const BreakCVarRegistry *cvars = ((const CoreApp *)user)->movie_cvars;
    BreakCVarValue value;
    if (break_cvar_get(cvars, name, BREAK_CVAR_FLOAT, &value) == BREAK_CVAR_OK) {
        *out_value = (f32)value.number;
    } else if (break_cvar_get(cvars, name, BREAK_CVAR_INT, &value) == BREAK_CVAR_OK) {
        *out_value = (f32)value.integer;
    } else if (break_cvar_get(cvars, name, BREAK_CVAR_BOOL, &value) == BREAK_CVAR_OK) {
        *out_value = value.boolean ? 1.0f : 0.0f;
    } else {
        return false;
    }
    return true;
}

static bool app_movie_set_cvar(void *user, const char *name, f32 number) {
    CoreApp *app = (CoreApp *)user;
    BreakCVarRegistry *cvars = app->movie_cvars;
    BreakCVarValue value;
    bool set;
    bool representable = true;
    if (break_cvar_get(cvars, name, BREAK_CVAR_FLOAT, &value) == BREAK_CVAR_OK) {
        value.number = number;
    } else if (break_cvar_get(cvars, name, BREAK_CVAR_INT, &value) == BREAK_CVAR_OK) {
        representable = number >= -9223372036854775808.0f && number < 9223372036854775808.0f;
        value.integer = representable ? (i64)number : 0;
    } else if (break_cvar_get(cvars, name, BREAK_CVAR_BOOL, &value) == BREAK_CVAR_OK) {
        value.boolean = number != 0.0f;
    } else {
        return false;
    }
    set = representable && break_cvar_set(cvars, name, value, false) == BREAK_CVAR_OK;
    (void)app_trace(app, "COREAPPTRACE version=1 event=movie_cvar tick=%u name=%s value=%.9g set=%u\n",
                    app->tick, name, (double)number, set ? 1u : 0u);
    return set;
}

/* ScriptVar nodes write the current level's director module. The callback
 * looks the level up at write time so a later level generation is never
 * accessed through a stale Lua runtime. */
static void app_movie_set_global(void *user, const char *name, f32 value) {
    CoreApp *app = (CoreApp *)user;
    BreakLuaRuntime *lua = app->level ? app->level->lua : NULL;
    const bool set = lua && break_lua_runtime_set_module_number(lua, "director", name, value) ==
                               BREAK_LUA_OK;
    (void)app_trace(app,
                    "COREAPPTRACE version=1 event=movie_script tick=%u name=%s key=- value=%.9g set=%u\n",
                    app->tick, name, (double)value, set ? 1u : 0u);
}

static bool app_movie_set_in_table(void *user, const char *table, const char *key, f32 value) {
    CoreApp *app = (CoreApp *)user;
    BreakLuaRuntime *lua = app->level ? app->level->lua : NULL;
    const bool set = lua && break_lua_runtime_set_module_table_number(lua, "director", table, key,
                                                                       value) == BREAK_LUA_OK;
    (void)app_trace(app,
                    "COREAPPTRACE version=1 event=movie_script tick=%u name=%s key=%s value=%.9g set=%u\n",
                    app->tick, table, key, (double)value, set ? 1u : 0u);
    return set;
}

static bool app_movie_animation_known(const char *name) {
    return strcmp(name, "walk") == 0 || strcmp(name, "run") == 0;
}

static bool app_movie_animation_duration(void *user, const char *name, f32 *out_seconds) {
    CoreApp *app = (CoreApp *)user;
    if (!app->level || !app_movie_animation_known(name)) return false;
    *out_seconds = app->level->animations[strcmp(name, "run") == 0 ? 1u : 0u].duration;
    return true;
}

static bool app_movie_animation_driven_motion(void *user) {
    (void)user;
    return false;
}

static void app_movie_animation_start(void *user, const MovieKey *key, i32 layer) {
    CoreApp *app = (CoreApp *)user;
    CoreLevel *level = app->level;
    AnimationLayer *target;
    if (!level || layer < 0 || layer >= 3 || !app_movie_animation_known(key->u.character.animation)) {
        return;
    }
    if (!level->movie_animation_active) {
        for (u32 i = 0u; i < 2u; ++i) {
            level->movie_locomotion_time[i] = level->locomotion.layers[i].time;
        }
        for (u32 i = 0u; i < 3u; ++i) level->locomotion.layers[i].active = false;
        level->movie_animation_active = true;
    }
    level->movie_animation_layers[layer] = true;
    anim_crossfade(&level->locomotion, (u32)layer,
                  strcmp(key->u.character.animation, "run") == 0 ? 1u : 0u,
                  key->u.character.blend_time);
    target = &level->locomotion.layers[layer];
    target->speed = 0.0f;
    target->weight = 1.0f;
    target->looping = key->u.character.loop;
    target->active = true;
}

static void app_movie_animation_seek(void *user, i32 layer, f32 normalized, bool manual) {
    CoreApp *app = (CoreApp *)user;
    CoreLevel *level = app->level;
    (void)manual;
    if (!level || layer < 0 || layer >= 3 || !level->movie_animation_active ||
        !level->movie_animation_layers[layer]) {
        return;
    }
    for (i32 i = layer; i < layer + 3 && i < 3; ++i) {
        const u32 clip = level->locomotion.layers[i].clip_index <= 1u
            ? level->locomotion.layers[i].clip_index : 0u;
        level->locomotion.layers[i].time = normalized * level->animations[clip].duration;
    }
}

static void app_movie_animation_stop(void *user, bool driven_motion) {
    CoreApp *app = (CoreApp *)user;
    CoreLevel *level = app->level;
    (void)driven_motion;
    if (!level || !level->movie_animation_active) return;
    level->movie_animation_active = false;
    memset(level->movie_animation_layers, 0, sizeof(level->movie_animation_layers));
    for (u32 i = 0u; i < 3u; ++i) level->locomotion.layers[i].active = false;
    level->locomotion.crossfade.active = false;
    for (u32 i = 0u; i < 2u; ++i) {
        level->locomotion.layers[i].time = level->movie_locomotion_time[i];
        level->locomotion.layers[i].speed = 1.0f;
    }
}

static bool app_movie_material_slot(CoreApp *app, const char *name, u32 *out_slot) {
    if (!app || !app->level || !name) return false;
    for (u32 i = 0u; i < CORE_APP_CLASS_COUNT; ++i) {
        if (strcmp(name, k_core_app_class_names[i]) == 0) {
            if (i >= app->level->scene.material_count) return false;
            *out_slot = i;
            return true;
        }
    }
    return false;
}

static bool app_movie_material_find(void *user, const char *material, i32 sub,
                                    u32 *out_shader_params) {
    CoreApp *app = (CoreApp *)user;
    u32 slot = 0u;
    if (sub >= 0 || !out_shader_params || !app_movie_material_slot(app, material, &slot)) {
        return false;
    }
    *out_shader_params = 9u;
    return true;
}

static void app_movie_material_float(void *user, const char *material, i32 sub,
                                     MovieMaterialParam param, u32 index, f32 value) {
    CoreApp *app = (CoreApp *)user;
    u32 slot = 0u;
    if (sub >= 0 || !app_movie_material_slot(app, material, &slot)) return;
    Material *material_state = &app->level->scene.materials[slot];
    if (param == MOVIE_MATERIAL_OPACITY) {
        material_state->base_color[3] = value;
        if (slot < app->level->world_object_count &&
            app->level->world_objects[slot].id == slot + 1u) {
            app->level->world_objects[slot].material.opacity = value;
            app->level->world_objects[slot].material.has_opacity = true;
        }
    } else if (param == MOVIE_MATERIAL_SHININESS) {
        material_state->shininess = value;
    } else if (param >= MOVIE_MATERIAL_SHADER_PARAM_1 &&
               param < MOVIE_MATERIAL_SHADER_PARAM_1 + (i32)9 && index < 9u) {
        material_state->shader_params[index] = value;
    } else {
        return;
    }
    (void)app_trace(app,
        "COREAPPTRACE version=1 event=movie_material name=%s sub=%d param=%d index=%u"
        " value=%.9g\n", material, (int)sub, (int)param, index, (double)value);
}

static void app_movie_material_color(void *user, const char *material, i32 sub,
                                     MovieMaterialParam param, MovieVec3 value) {
    CoreApp *app = (CoreApp *)user;
    u32 slot = 0u;
    if (sub >= 0 || !app_movie_material_slot(app, material, &slot)) return;
    Material *material_state = &app->level->scene.materials[slot];
    if (param == MOVIE_MATERIAL_DIFFUSE) {
        material_state->base_color[0] = value.x;
        material_state->base_color[1] = value.y;
        material_state->base_color[2] = value.z;
        if (slot < app->level->world_object_count &&
            app->level->world_objects[slot].id == slot + 1u) {
            app->level->world_objects[slot].material.base_color = vec3(value.x, value.y, value.z);
        }
    } else if (param == MOVIE_MATERIAL_SPECULAR) {
        material_state->specular_factor[0] = value.x;
        material_state->specular_factor[1] = value.y;
        material_state->specular_factor[2] = value.z;
    } else if (param == MOVIE_MATERIAL_EMISSION) {
        material_state->emissive_factor[0] = value.x;
        material_state->emissive_factor[1] = value.y;
        material_state->emissive_factor[2] = value.z;
        if (slot < app->level->world_object_count &&
            app->level->world_objects[slot].id == slot + 1u) {
            app->level->world_objects[slot].material.emissive = vec3(value.x, value.y, value.z);
        }
    } else {
        return;
    }
    (void)app_trace(app,
        "COREAPPTRACE version=1 event=movie_material name=%s sub=%d param=%d index=0"
        " value=%.9g,%.9g,%.9g\n", material, (int)sub, (int)param,
        (double)value.x, (double)value.y, (double)value.z);
}

static void app_movie_material_hooks(CoreApp *app) {
    MovieMaterialNodeHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.user = app;
    hooks.find = app_movie_material_find;
    hooks.set_float = app_movie_material_float;
    hooks.set_color = app_movie_material_color;
    core_app_movie_set_material_hooks(app->movie, &hooks);
}

/* Starts the --movie sequence on the first level tick unless the scenario
 * starts it with movie-play. It runs before the level update, so the cut
 * scene's flags hold from that tick on (the reference PlaySequence calls
 * BeginCutScene before any update). */
static BreakRuntimeError app_start_movie(CoreApp *app) {
    BreakRuntimeError result;
    if (!app->movie || app->movie_started || app->movie_waits_for_play) return BREAK_RUNTIME_OK;
    result = core_app_movie_play(app->movie);
    if (result != BREAK_RUNTIME_OK) return result;
    app->movie_started = true;
    return BREAK_RUNTIME_OK;
}

/* The cut-scene flags of the --movie sequence in effect this tick. */
static i32 app_movie_flags(const CoreApp *app) {
    CoreAppMovieStats stats;
    if (!app->movie) return 0;
    core_app_movie_stats(app->movie, &stats);
    return stats.cut_scene_flags;
}

/* The world-sound flag of a cut scene: the reference BeginCutScene sets the
 * movie fade-out volume to 0 and EndCutScene sets it back to 1, so the
 * world is muted from the tick the cut scene starts to the tick it ends. */
static BreakRuntimeError app_sync_world_volume(CoreApp *app) {
    const bool muted = (app_movie_flags(app) & MOVIE_SEQUENCE_NO_WORLD_SOUNDS) != 0;
    BreakRuntimeError result;
    if (muted == app->world_sounds_muted) return BREAK_RUNTIME_OK;
    result = core_app_audio_set_world_volume(&app->audio, muted ? 0.0f : 1.0f);
    if (result != BREAK_RUNTIME_OK) return result;
    app->world_sounds_muted = muted;
    return BREAK_RUNTIME_OK;
}

/* Plays the --movie sequence: starts on the first level tick, advances one
 * fixed step, and puts the actors the sequence moved where it says (the
 * reference entity node writes SetPos directly). The Chaser line is traced
 * again so event=sim shows the sequence's position for this tick. */
static BreakRuntimeError app_tick_movie(CoreApp *app, u32 tick) {
    CoreLevel *level = app->level;
    Vec3 positions[3];
    bool moved[3];
    CoreAppMovieStats stats;
    BreakRuntimeError result;
    u64 track_events_before;
    if (!app->movie) return BREAK_RUNTIME_OK;
    core_app_movie_stats(app->movie, &stats);
    track_events_before = stats.track_events;
    result = core_app_movie_update(app->movie, CORE_APP_FIXED_DT, positions, moved);
    if (result != BREAK_RUNTIME_OK) return result;
    core_app_movie_stats(app->movie, &stats);
    /* the reference flow graph's TrackEvent node is the listener; core_app
     * traces the events (the last one when several fire in one tick) */
    if (stats.track_events != track_events_before) {
        result = app_trace(app,
            "COREAPPTRACE version=1 event=movie_track_event tick=%u count=%" PRIu64
            " name=%s value=%s\n",
            tick, stats.track_events - track_events_before, stats.last_track_event,
            stats.last_track_event_value[0] ? stats.last_track_event_value : "-");
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (stats.playing && moved[CORE_APP_MOVIE_ACTOR_USER]) {
        result = core_app_simulation_place_user(level->simulation,
                                                positions[CORE_APP_MOVIE_ACTOR_USER]);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (stats.playing && moved[CORE_APP_MOVIE_ACTOR_CHASER]) {
        level->chaser_position = positions[CORE_APP_MOVIE_ACTOR_CHASER];
        level->chaser_character =
            character_create(level->chaser_position, 0.4f, 1.0f);
        result = app_trace_chaser(app, tick);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    return app_trace(app,
        "COREAPPTRACE version=1 event=movie tick=%u playing=%u camera=%u frames=%" PRIu64
        " events=%" PRIu64 " console=%" PRIu64 "\n",
        tick, stats.playing ? 1u : 0u, stats.camera_entity, stats.frames, stats.events,
        stats.console);
}

static BreakRuntimeError stage_ai(CoreLevel *candidate) {
    if (candidate->scene.node_count < 3u || candidate->world->entity_count <= 3u) {
        return BREAK_RUNTIME_FAILED;
    }
    BreakNavHeightfield field;
    memset(&field, 0, sizeof(field));
    field.heights = candidate->nav_heights;
    field.width = 8u;
    field.depth = 8u;
    field.cell = 1.0f;
    field.origin_x = -1.0f;
    field.origin_z = -1.0f;
    field.height_scale = 1.0f;
    candidate->nav_mesh = break_nav_bake_heightfield(&field, 45.0f, 0.0f);
    if (!candidate->nav_mesh) return BREAK_RUNTIME_OOM;
    BreakAiRuntimeDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.max_obstacles = 8u;
    desc.max_agents = 8u;
    desc.max_cached_paths = 8u;
    desc.max_smart_objects = 4u;
    desc.max_formations = 2u;
    candidate->ai = break_ai_runtime_create(candidate->nav_mesh, &desc);
    if (!candidate->ai) return BREAK_RUNTIME_OOM;
    BreakAiAgentDesc agent;
    memset(&agent, 0, sizeof(agent));
    agent.position = app_node_position(&candidate->scene.nodes[2]);
    agent.radius = 0.4f;
    agent.max_speed = 3.0f;
    Entity chaser = candidate->world->entities[3];
    if (break_ai_agent_add(candidate->ai, chaser, &agent) != BREAK_NAV_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    candidate->chaser_position = agent.position;
    candidate->chaser_spawn = agent.position;
    candidate->chaser_character = character_create(agent.position, 0.4f, 1.0f);
    candidate->chase_nav_version = break_ai_nav_version(candidate->ai);
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError stage_animation(CoreLevel *candidate,
                                              const char *asset_root) {
    u8 *bytes = NULL;
    usize size = 0u;
    if (!level_read_asset(candidate, asset_root, "level.banm", ANIM_CODEC_MAX_BYTES,
                          &bytes, &size)) {
        return BREAK_RUNTIME_FAILED;
    }
    AnimCodecResult result = anim_codec_decode(bytes, size, &candidate->animations[0]);
    free(bytes);
    if (result != ANIM_CODEC_OK) return BREAK_RUNTIME_FAILED;
    bytes = NULL;
    size = 0u;
    if (!level_read_asset(candidate, asset_root, "run.banm", ANIM_CODEC_MAX_BYTES,
                          &bytes, &size)) {
        return BREAK_RUNTIME_FAILED;
    }
    result = anim_codec_decode(bytes, size, &candidate->animations[1]);
    free(bytes);
    return result == ANIM_CODEC_OK ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED;
}

static RHIBuffer app_record_handle(u32 id, u64 generation) {
    RHIBuffer handle = {id, (u32)generation};
    return handle;
}

static BreakRuntimeError stage_presentation(CoreLevel *candidate) {
    if (!scene_rebuild_materials_from_manifest(&candidate->scene)) return BREAK_RUNTIME_FAILED;
    const Scene *scene = &candidate->scene;
    if (!scene->nodes || !scene->mesh_geometry || !scene->materials ||
        scene->node_count + 1u > CORE_APP_WORLD_OBJECTS || (u32)candidate->generation == 0u) {
        return BREAK_RUNTIME_FAILED;
    }
    candidate->world_object_count = 0u;
    candidate->visible_count = 0u;
    for (u32 i = 0u; i < scene->node_count; ++i) {
        const SceneNode *node = &scene->nodes[i];
        if (node->mesh_index >= scene->mesh_geometry_count ||
            node->material_idx >= scene->material_count) {
            return BREAK_RUNTIME_FAILED;
        }
        const SceneMeshGeometry *mesh = &scene->mesh_geometry[node->mesh_index];
        const Material *material = &scene->materials[node->material_idx];
        WorldObject *object = &candidate->world_objects[candidate->world_object_count++];
        memset(object, 0, sizeof(*object));
        object->id = i + 1u;
        object->gpu.vertex = app_record_handle(object->id, candidate->generation);
        object->gpu.index = app_record_handle(object->id, candidate->generation);
        object->draw.vertex_count = mesh->vertex_count;
        object->draw.stride = (u32)sizeof(MeshVertex);
        object->draw.index_count = mesh->index_count;
        object->material.base_color = vec3(material->base_color[0], material->base_color[1],
                                           material->base_color[2]);
        object->material.emissive = vec3(material->emissive_factor[0],
                                         material->emissive_factor[1],
                                         material->emissive_factor[2]);
        object->material.opacity = material->base_color[3];
        object->material.has_opacity = true;
        object->center = app_node_position(node);
        f32 roughness = material->roughness_factor;
        object->material.roughness = roughness < 0.0f ? 0.0f : (roughness > 1.0f ? 1.0f : roughness);
        if (node->has_mesh) candidate->visible_ids[candidate->visible_count++] = object->id;
    }
    StreamTileData tile;
    memset(&tile, 0, sizeof(tile));
    tile.vertex_count = 4u;
    static const f32 corners[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    for (u32 v = 0u; v < 4u; ++v) {
        tile.verts[v].px = corners[v][0];
        tile.verts[v].pz = corners[v][1];
        tile.verts[v].ny = 1.0f;
    }
    if (!world_presentation_stream_mesh(&tile, vec3(6.0f, 0.0f, -6.0f),
                                        &candidate->stream_mesh)) {
        return BREAK_RUNTIME_FAILED;
    }
    WorldObject *stream = &candidate->world_objects[candidate->world_object_count++];
    memset(stream, 0, sizeof(*stream));
    stream->id = CORE_APP_STREAM_OBJECT_ID;
    stream->gpu.vertex = app_record_handle(stream->id, candidate->generation);
    stream->gpu.index = app_record_handle(stream->id, candidate->generation);
    stream->draw.vertex_count = candidate->stream_mesh.count;
    stream->draw.stride = (u32)sizeof(MeshVertex);
    stream->draw.index_count = candidate->stream_mesh.index_count;
    stream->material.base_color = vec3(0.4f, 0.4f, 0.4f);
    stream->material.roughness = 1.0f;
    stream->stream = true;
    candidate->visible_ids[candidate->visible_count++] = stream->id;

    static const u8 density[4] = {1u, 1u, 1u, 0u};
    static const f32 heights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    VegetationDesc vegetation;
    memset(&vegetation, 0, sizeof(vegetation));
    vegetation.density = density;
    vegetation.width = 2u;
    vegetation.depth = 2u;
    vegetation.cell = 1.0f;
    vegetation.prototype_count = 1u;
    candidate->vegetation.instances = candidate->vegetation_instances;
    candidate->vegetation.capacity = CORE_APP_VEGETATION_CAPACITY;
    if (!vegetation_build(&vegetation, heights, 1.0f, &candidate->vegetation)) {
        return BREAK_RUNTIME_FAILED;
    }
    WorldVegetationPrototype *prototype = &candidate->vegetation_prototype;
    memset(prototype, 0, sizeof(*prototype));
    prototype->lod_count = 1u;
    prototype->gpu[0].vertex = app_record_handle(200u, candidate->generation);
    prototype->gpu[0].index = app_record_handle(200u, candidate->generation);
    prototype->draws[0].vertex_count = scene->mesh_geometry[0].vertex_count;
    prototype->draws[0].stride = (u32)sizeof(MeshVertex);
    prototype->draws[0].index_count = scene->mesh_geometry[0].index_count;
    prototype->bounding_radius = 0.5f;
    prototype->material.base_color = vec3(0.2f, 0.7f, 0.2f);
    prototype->material.roughness = 1.0f;
    candidate->lod_state.level = candidate->lod_levels;
    candidate->lod_state.tag = candidate->lod_tags;
    candidate->lod_state.capacity = CORE_APP_VEGETATION_CAPACITY;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_publish_world(CoreApp *app, u32 tick) {
    CoreLevel *level = app->level;
    Vec3 user;
    BreakRuntimeError result = core_app_simulation_user_position(level->simulation, &user);
    if (result != BREAK_RUNTIME_OK) return result;
    Vec3 eye = vec3(user.e[0], user.e[1] + 6.0f, user.e[2] - 10.0f);
    Vec3 target = user;
    f32 fov = 1.0f;
    if (app->movie) {
        /* The view system picks the view: the follow camera, or the
         * sequence camera while it is the movie camera, blended as the
         * PlaySequence ports ask. A camera looks along its +y (the reference
         * camera forward). */
        CoreAppMovieCamera camera;
        result = core_app_movie_camera(app->movie, CORE_APP_FIXED_DT, eye, target, &camera);
        if (result != BREAK_RUNTIME_OK) return result;
        eye = camera.eye;
        target = vec3_add(eye, camera.forward);
        if (camera.fov > 0.0f) fov = camera.fov;
        result = app_trace(app,
            "COREAPPTRACE version=1 event=view tick=%u view=%u eye_x=%.9g eye_y=%.9g"
            " eye_z=%.9g just_activated=%u\n",
            tick, camera.view_id, (double)eye.e[0], (double)eye.e[1], (double)eye.e[2],
            camera.just_activated ? 1u : 0u);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    Vec3 forward = vec3_normalize(vec3_sub(target, eye));
    VisQuery visibility;
    memset(&visibility, 0, sizeof(visibility));
    visibility.camera = eye;
    visibility.camera_forward = forward;
    /* The controlled-actor cut-scene flag hides the User's entity (the
     * reference CEntity::Hide stops its render proxy): its object, scene node
     * CORE_APP_USER_NODE_INDEX, leaves the visible set for the frame. */
    u32 shown_ids[CORE_APP_WORLD_OBJECTS];
    u32 shown_count = 0u;
    const bool hide_user = (app_movie_flags(app) & MOVIE_SEQUENCE_NO_CONTROLLED_ACTOR) != 0;
    for (u32 i = 0u; i < level->visible_count; ++i) {
        if (hide_user && level->visible_ids[i] == CORE_APP_USER_NODE_INDEX + 1u) continue;
        shown_ids[shown_count++] = level->visible_ids[i];
    }
    visibility.outdoor_ids = shown_ids;
    visibility.outdoor_count = shown_count;
    WorldPresentationInput input;
    memset(&input, 0, sizeof(input));
    input.frame_id = tick;
    input.view = mat4_lookat(eye, target, vec3(0.0f, 1.0f, 0.0f));
    input.projection = mat4_perspective(fov, 16.0f / 9.0f, 0.1f, 200.0f);
    input.camera = eye;
    input.fov = fov;
    input.screen_height = 720.0f;
    input.pixel_error = 1.0f;
    time_of_day_eval((f32)tick * CORE_APP_FIXED_DT, CORE_APP_DAY_SECONDS, &input.lighting);
    input.objects = level->world_objects;
    input.object_count = level->world_object_count;
    input.visibility = &visibility;
    input.vegetation = &level->vegetation;
    input.prototypes = &level->vegetation_prototype;
    input.prototype_count = 1u;
    input.lod_state = &level->lod_state;
    WorldFrameSnapshot *slot = &level->world_snapshots[tick & 1u];
    if (world_presentation_snapshot(&input, slot) != WORLD_PRESENTATION_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    /* In the GPU lane the snapshot carries real device handles, so the
     * record-only handle validation (generation == level generation) does not
     * apply; the real device trace is the evidence instead. Record mode keeps
     * the validation. */
    if (app->gpu.live) return BREAK_RUNTIME_OK;
    return core_app_render_record_world(&app->render, level->generation, slot);
}

static BreakRuntimeError stage_render(CoreLevel *candidate) {
    if (candidate->scene.resource_count > CORE_APP_RENDER_RESOURCE_CAPACITY ||
        (candidate->scene.resource_count > 0u && !candidate->scene.resources)) {
        return BREAK_RUNTIME_OVERLOAD;
    }
    CoreAppRenderResource resources[CORE_APP_RENDER_RESOURCE_CAPACITY];
    memset(resources, 0, sizeof(resources));
    for (u32 i = 0u; i < candidate->scene.resource_count; ++i) {
        resources[i].id = candidate->scene.resources[i].guid;
        resources[i].generation = candidate->generation;
        resources[i].kind = candidate->scene.resources[i].type;
        resources[i].ref_index = candidate->scene.resources[i].ref_index;
    }
    return core_app_render_stage_level(resources, candidate->scene.resource_count,
                                   candidate->generation, &candidate->render);
}

/* An id for the scene node that no manifest entry uses: the smallest one
 * above every entry guid, or (when a guid is the u64 maximum) the first free
 * id counting up from 1. */
static BreakAssetId app_scene_node_id(const Scene *scene) {
    BreakAssetId top = 0u;
    for (u32 i = 0u; i < scene->resource_count; ++i) {
        if (scene->resources[i].guid > top) top = scene->resources[i].guid;
    }
    if (top != UINT64_MAX) return top + 1u;
    for (BreakAssetId id = 1u;; ++id) {
        bool used = false;
        for (u32 i = 0u; i < scene->resource_count && !used; ++i) {
            used = scene->resources[i].guid == id;
        }
        if (!used) return id;
    }
}

static BreakRuntimeError stage_deps(CoreLevel *candidate, const char *scene_name) {
    BreakAssetGraphConfig graph_config;
    BreakSceneManifestGraphConfig manifest_config;
    u32 count = candidate->scene.resource_count;
    if (count >= BREAK_ASSET_GRAPH_MAX_NODES || count > (BREAK_ASSET_GRAPH_MAX_EDGES - 1u) / 6u) {
        return BREAK_RUNTIME_OVERLOAD;
    }
    memset(&graph_config, 0, sizeof(graph_config));
    /* every entry plus the scene node; the scene needs at most every entry
     * and a material at most its 5 texture slots */
    graph_config.capacity = count + 1u;
    graph_config.max_edges = count * 6u + 1u;
    if (break_asset_graph_create(&graph_config, &candidate->deps) != BREAK_ASSET_GRAPH_OK) {
        return BREAK_RUNTIME_OOM;
    }
    memset(&manifest_config, 0, sizeof(manifest_config));
    manifest_config.scene_id = app_scene_node_id(&candidate->scene);
    manifest_config.scene_path = scene_name;
    if (break_scene_manifest_graph_build(&manifest_config, candidate->scene.resources, count,
                                         candidate->deps, &candidate->deps_stats) !=
        BREAK_ASSET_GRAPH_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    return BREAK_RUNTIME_OK;
}

static const SceneResource *app_find_resource(const CoreLevel *candidate,
                                               BscnResourceType type, u32 ref_index) {
    for (u32 i = 0u; i < candidate->scene.resource_count; ++i) {
        const SceneResource *resource = &candidate->scene.resources[i];
        if (resource->type == (u32)type && resource->ref_index == ref_index) {
            return resource;
        }
    }
    return NULL;
}

static bool app_find_geometry(const CoreLevel *candidate, u32 mesh_index) {
    for (u32 i = 0u; i < candidate->scene.mesh_geometry_count; ++i) {
        if (candidate->scene.mesh_geometry[i].mesh_index == mesh_index) return true;
    }
    return false;
}

static BreakRuntimeError app_validate_crossrefs(const CoreLevel *candidate) {
    if (!candidate->world || !candidate->actor_runtime || !candidate->flow ||
        !candidate->lua || !candidate->adapter || !candidate->actor_level_open ||
        !candidate->physics || !candidate->simulation || !candidate->ai ||
        !candidate->nav_mesh ||
        candidate->generation == 0u || candidate->animations[0].channel_count == 0u ||
        candidate->scene.node_count == 0u ||
        candidate->world->entity_count != candidate->scene.node_count + 1u ||
        candidate->render.resource_count != candidate->scene.resource_count) {
        return BREAK_RUNTIME_FAILED;
    }
    for (u32 i = 0u; i < candidate->scene.node_count; ++i) {
        const SceneNode *node = &candidate->scene.nodes[i];
        if (!app_find_resource(candidate, BSCN_RES_MESH, node->mesh_index) ||
            !app_find_resource(candidate, BSCN_RES_MATERIAL, node->material_idx) ||
            (node->has_mesh && !app_find_geometry(candidate, node->mesh_index))) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    for (u32 i = 0u; i < candidate->scene.resource_count; ++i) {
        if (candidate->scene.resources[i].guid != candidate->render.resources[i].id ||
            candidate->render.resources[i].generation != candidate->generation) {
            return BREAK_RUNTIME_STALE;
        }
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError core_app_level_stage(CoreApp *app,
                                              const CoreAppLevelSource *source,
                                              const char **failed_stage,
                                              bool *out_runtime_fatal,
                                              CoreLevel **out_candidate) {
    *failed_stage = "bscn";
    *out_runtime_fatal = false;
    *out_candidate = NULL;
    if (!app->io_running || app->next_generation == 0u) {
        return BREAK_RUNTIME_REJECTED;
    }
    CoreLevel *candidate = (CoreLevel *)calloc(1u, sizeof(*candidate));
    if (!candidate) return BREAK_RUNTIME_OOM;
    candidate->generation = app->next_generation;
    candidate->access_vfs = app->vfs_access ? app->vfs : NULL;
    candidate->access_root = source->asset_root;
    candidate->input_bindings = app->input_bindings;
    BreakRuntimeError result = stage_bscn(app, candidate, source->scene_root,
                                          source->scene_name, out_runtime_fatal);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "flow";
    result = stage_flow(candidate, source->flow_root, source->flow_name);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "lua";
    result = stage_lua(candidate, source->asset_root);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "actor";
    result = stage_actor(candidate, source);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "physics";
    result = stage_physics(candidate);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "simulation";
    result = stage_simulation(candidate, &app->config);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "ai";
    result = stage_ai(candidate);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "animation";
    result = stage_animation(candidate, source->asset_root);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "render";
    result = stage_render(candidate);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "deps";
    result = stage_deps(candidate, source->scene_name);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "crossref";
    result = app_validate_crossrefs(candidate);
    if (result != BREAK_RUNTIME_OK) goto reject;

    *failed_stage = "presentation";
    result = stage_presentation(candidate);
    if (result != BREAK_RUNTIME_OK) goto reject;
    *out_candidate = candidate;
    return BREAK_RUNTIME_OK;

reject:
    core_app_level_destroy(candidate);
    return result;
}

static BreakRuntimeError core_app_level_commit(CoreApp *app, CoreLevel *candidate,
                                               const char **failed_stage,
                                               bool *out_committed) {
    BreakRuntimeError result;
    /* Upload the candidate's visible meshes before it becomes live, so the
     * first frame of a new level already draws real geometry. Record mode has
     * no device and skips this entirely. */
    if (app_gpu_upload_live(app)) {
        candidate->gpu_meshes_live = true;
        candidate->mesh_device = app_gpu_mesh_device(app);
        for (u32 i = 0u; i < candidate->world_object_count; ++i) {
            WorldObject *object = &candidate->world_objects[i];
            if (object->stream) continue;
            const SceneNode *node = NULL;
            for (u32 n = 0u; n < candidate->scene.node_count; ++n) {
                if (n + 1u == object->id) { node = &candidate->scene.nodes[n]; break; }
            }
            if (!node || node->mesh_index >= candidate->scene.mesh_geometry_count) continue;
            const SceneMeshGeometry *mesh = &candidate->scene.mesh_geometry[node->mesh_index];
            MeshGpu gpu_mesh;
            MeshDrawDesc draw;
            memset(&gpu_mesh, 0, sizeof(gpu_mesh));
            memset(&draw, 0, sizeof(draw));
            result = app_upload_mesh(app, mesh->vertices, mesh->vertex_count,
                                     mesh->indices, mesh->index_count, &gpu_mesh, &draw);
            if (result != BREAK_RUNTIME_OK) {
                *failed_stage = "gpu_upload";
                return result;
            }
            candidate->gpu_meshes[i] = gpu_mesh;
            object->gpu = gpu_mesh;
            object->draw = draw;
        }
        /* The vegetation prototype is also record-mode fake handles in
         * staging; give it a real mesh so instanced draws bind valid buffers. */
        if (candidate->scene.mesh_geometry_count > 0u) {
            const SceneMeshGeometry *proto = &candidate->scene.mesh_geometry[0];
            MeshGpu proto_gpu;
            MeshDrawDesc proto_draw;
            memset(&proto_gpu, 0, sizeof(proto_gpu));
            memset(&proto_draw, 0, sizeof(proto_draw));
            result = app_upload_mesh(app, proto->vertices, proto->vertex_count, proto->indices,
                                     proto->index_count, &proto_gpu, &proto_draw);
            if (result != BREAK_RUNTIME_OK) {
                *failed_stage = "gpu_upload_prototype";
                return result;
            }
            candidate->vegetation_prototype_gpu = proto_gpu;
            candidate->vegetation_prototype_draw = proto_draw;
            candidate->vegetation_prototype.gpu[0] = proto_gpu;
            candidate->vegetation_prototype.draws[0] = proto_draw;
            candidate->vegetation_prototype_gpu_live = true;
        }
    }
    CoreLevel *previous = app->level;
    app->retired_level = previous;
    app->level = candidate;
    app->next_generation++;
    *failed_stage = "commit";
    *out_committed = true;
    if (previous) {
        u64 previous_generation = previous->generation;
        result = app_audio_stop_level(app, previous);
        if (result != BREAK_RUNTIME_OK) return result;
        result = app_trace_flow_discard(app, previous);
        if (result != BREAK_RUNTIME_OK) return result;
        result = app_trace(app,
            "COREAPPTRACE version=1 event=level_unloaded generation=%" PRIu64 "\n",
            previous_generation);
        if (result != BREAK_RUNTIME_OK) return result;
        result = core_app_resource_retire_generation(&app->resources, previous_generation);
        if (result != BREAK_RUNTIME_OK) return result;
        app->retired_level = NULL;
        app_destroy_level(app, previous);
        result = app_trace(app,
            "COREAPPTRACE version=1 event=level_destroyed generation=%" PRIu64 "\n",
            previous_generation);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    {
        BreakAssetGraphStats graph_stats;
        memset(&graph_stats, 0, sizeof(graph_stats));
        break_asset_graph_stats(candidate->deps, &graph_stats);
        result = app_trace(app,
            "COREAPPTRACE version=1 event=deps generation=%" PRIu64
            " nodes=%u edges=%u textures=%u materials=%u meshes=%u dangling=%u\n",
            candidate->generation, graph_stats.nodes, graph_stats.edges,
            candidate->deps_stats.textures, candidate->deps_stats.materials,
            candidate->deps_stats.meshes, candidate->deps_stats.dangling_links);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    result = app_trace(app,
        "COREAPPTRACE version=1 event=level_loaded generation=%" PRIu64 "\n",
        candidate->generation);
    if (result != BREAK_RUNTIME_OK) return result;
    result = app_trace(app,
        "COREAPPTRACE version=1 event=sight generation=%" PRIu64
        " x=%.9g z=%.9g\n",
        candidate->generation,
        (double)candidate->actor_runtime->areas[candidate->sight_area].desc.center.e[0],
        (double)candidate->actor_runtime->areas[candidate->sight_area].desc.center.e[2]);
    if (result != BREAK_RUNTIME_OK) return result;
    result = app_request_skins(app, candidate);
    if (result != BREAK_RUNTIME_OK) return result;
    return core_app_render_level_committed(&app->render, &candidate->render);
}

static BreakRuntimeError core_app_level_load(CoreApp *app, const char *asset_root,
                                             const char **failed_stage,
                                             bool *out_committed,
                                             bool *out_runtime_fatal) {
    *out_committed = false;
    CoreLevel *candidate = NULL;
    CoreAppLevelSource source = {asset_root, asset_root, "level.bscn", asset_root,
                                 "level.fg", asset_root, "actors.sidecar"};
    u64 generation = app->next_generation;
    app_event(app, BREAK_SYSTEM_EVENT_LEVEL_LOAD_START, generation, 0u);
    BreakRuntimeError result = core_app_level_stage(app, &source, failed_stage,
                                                    out_runtime_fatal, &candidate);
    if (result == BREAK_RUNTIME_OK) {
        result = core_app_level_commit(app, candidate, failed_stage, out_committed);
        if (result != BREAK_RUNTIME_OK && !*out_committed) core_app_level_destroy(candidate);
    }
    app_event(app, BREAK_SYSTEM_EVENT_LEVEL_LOAD_END, generation,
              result == BREAK_RUNTIME_OK ? 1u : 0u);
    return result;
}

static void app_skin_pose(const CoreLevel *level, u32 object, const void **bytes,
                          u32 *byte_count) {
    if (object == 0u) {
        *bytes = level->face_morphed;
        *byte_count = (u32)sizeof(level->face_morphed);
    } else {
        *bytes = &level->chaser_position;
        *byte_count = (u32)sizeof(level->chaser_position);
    }
}

static BreakRuntimeError app_io_submit(CoreApp *app, u32 slot, u64 request, u64 generation,
                                       const void *bytes, u32 byte_count) {
    if (byte_count > CORE_APP_RESOURCE_MAX_BYTES) return BREAK_RUNTIME_INVALID;
    for (u32 i = 0u; i < CORE_APP_IO_QUEUE; ++i) {
        CoreAppIoCompletion *io = &app->io[i];
        if (io->used) continue;
        io->used = true;
        io->due_tick = app->tick + CORE_APP_IO_LATENCY_TICKS;
        io->slot = slot;
        io->request = request;
        io->generation = generation;
        io->byte_count = byte_count;
        if (byte_count > 0u) memcpy(io->bytes, bytes, byte_count);
        return BREAK_RUNTIME_OK;
    }
    return BREAK_RUNTIME_OVERLOAD;
}

static BreakRuntimeError app_io_drain(CoreApp *app) {
    for (u32 i = 0u; i < CORE_APP_IO_QUEUE; ++i) {
        CoreAppIoCompletion *io = &app->io[i];
        if (!io->used || io->due_tick > app->tick) continue;
        BreakRuntimeError done = core_app_resource_complete(
            &app->resources, io->slot, io->request, io->generation, io->bytes, io->byte_count);
        io->used = false;
        const char *outcome = done == BREAK_RUNTIME_OK ? "ok"
                            : done == BREAK_RUNTIME_STALE ? "stale" : "invalid";
        BreakRuntimeError result = app_trace(app,
            "COREAPPTRACE version=1 event=resource kind=complete tick=%u slot=%u request=%" PRIu64
            " generation=%" PRIu64 " result=%s\n", app->tick, io->slot, io->request,
            io->generation, outcome);
        if (result != BREAK_RUNTIME_OK) return result;
        if (done != BREAK_RUNTIME_OK && done != BREAK_RUNTIME_STALE) return done;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_request_skins(CoreApp *app, CoreLevel *level) {
    for (u32 object = 0u; object < CORE_APP_SKINNED_OBJECTS; ++object) {
        u64 request = 0u;
        BreakRuntimeError result = core_app_resource_request(
            &app->resources, level->generation, &level->skin_slot[object], &request);
        if (result != BREAK_RUNTIME_OK) return result;
        const void *bytes = NULL;
        u32 byte_count = 0u;
        app_skin_pose(level, object, &bytes, &byte_count);
        result = app_io_submit(app, level->skin_slot[object], request, level->generation,
                               bytes, byte_count);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_publish_skins(CoreApp *app, u32 tick) {
    CoreLevel *level = app->level;
    for (u32 object = 0u; object < CORE_APP_SKINNED_OBJECTS; ++object) {
        u32 slot = level->skin_slot[object];
        const CoreAppResourceSlot *entry = &app->resources.slots[slot];
        if (entry->state != CORE_APP_RESOURCE_LIVE || entry->generation != level->generation) {
            continue;
        }
        BreakRuntimeError result = core_app_render_record_skinned(
            &app->render, tick, level->generation, object, &app->resources, slot);
        if (result != BREAK_RUNTIME_OK) return result;
        if (entry->reloading) continue;
        const void *bytes = NULL;
        u32 byte_count = 0u;
        app_skin_pose(level, object, &bytes, &byte_count);
        if (byte_count == entry->byte_count && memcmp(bytes, entry->bytes, byte_count) == 0) {
            continue;
        }
        u64 request = 0u;
        result = core_app_resource_reload(&app->resources, slot, level->generation, &request);
        if (result != BREAK_RUNTIME_OK) return result;
        result = app_io_submit(app, slot, request, level->generation, bytes, byte_count);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    return BREAK_RUNTIME_OK;
}

typedef struct CoreAppSkinVertex {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
    u32 joints[4];
    f32 weights[4];
} CoreAppSkinVertex;

static bool app_skin_vertices(const CoreLevel *level, u32 object, MeshVertex *out) {
    const SceneMeshGeometry *geometry = &level->scene.mesh_geometry[0];
    if (geometry->vertex_count != 24u) return false;
    CoreAppSkinVertex bind[24];
    MeshVertex base[24];
    if (!core_app_mesh_convert_vertices(geometry->vertices, geometry->vertex_count,
                                        base, geometry->vertex_count)) return false;
    for (u32 i = 0u; i < geometry->vertex_count; ++i) {
        const MeshVertex *source = &base[i];
        memset(&bind[i], 0, sizeof(bind[i]));
        bind[i].pos[0] = source->px;
        bind[i].pos[1] = source->py;
        bind[i].pos[2] = source->pz;
        bind[i].normal[0] = source->nx;
        bind[i].normal[1] = source->ny;
        bind[i].normal[2] = source->nz;
        bind[i].uv[0] = source->u;
        bind[i].uv[1] = source->v;
        bind[i].weights[0] = 1.0f;
    }
    if (object != 2u && object != 3u) return false;
    Vec3 base_position = level->chaser_position;
    Vec3 position = vec3(0.0f, 0.0f, 0.0f);
    Vec3 scale = vec3(1.0f, 1.0f, 1.0f);
    Quat q = {{0.0f, 0.0f, 0.0f, 1.0f}};
    if (level->movie_animation_active) {
        if (object == 2u &&
            core_app_simulation_user_position(level->simulation, &base_position) != BREAK_RUNTIME_OK) {
            return false;
        }
        position = vec3(level->locomotion.local_positions[0].e[0],
                        level->locomotion.local_positions[0].e[1],
                        level->locomotion.local_positions[0].e[2]);
        scale = vec3(level->locomotion.local_scales[0].e[0],
                     level->locomotion.local_scales[0].e[1],
                     level->locomotion.local_scales[0].e[2]);
        q = level->locomotion.local_rotations[0];
    } else {
        base_position = vec3(0.0f, 0.0f, 0.0f);
    }
    const Mat4 skin = mat4_mul(mat4_translation(base_position.e[0], base_position.e[1], base_position.e[2]),
        mat4_mul(mat4_translation(position.e[0], position.e[1], position.e[2]),
        mat4_mul(mat4_from_quat(q), mat4_scaling(scale.e[0], scale.e[1], scale.e[2]))));
    f32 xyz[24 * 3];
    if (!lod_skin_positions((const f32 *)bind, 24u, &skin, 1u, xyz)) return false;
    for (u32 i = 0u; i < geometry->vertex_count; ++i) {
        out[i] = base[i];
        out[i].px = xyz[i * 3u];
        out[i].py = xyz[i * 3u + 1u];
        out[i].pz = xyz[i * 3u + 2u];
        const Vec3 normal = core_app_mesh_transform_normal(q, scale,
            vec3(out[i].nx, out[i].ny, out[i].nz));
        out[i].nx = normal.e[0];
        out[i].ny = normal.e[1];
        out[i].nz = normal.e[2];
    }
    return true;
}

static BreakRuntimeError app_capture_state(const CoreLevel *level, CoreAppRuntimeState *out) {
    memset(out, 0, sizeof(*out));
    BreakRuntimeError result = core_app_simulation_user_position(level->simulation,
                                                                 &out->user_position);
    if (result == BREAK_RUNTIME_OK) {
        result = core_app_simulation_user_velocity(level->simulation, &out->user_velocity);
    }
    if (result != BREAK_RUNTIME_OK) return result;
    out->environment_shake = level->environment_shake;
    out->environment_shake_enabled = level->environment_shake_enabled;
    out->chaser_position = level->chaser_position;
    out->chaser_velocity = level->chaser_character.velocity;
    out->last_seen = level->board.last_seen;
    for (u32 i = 0u; i < 2u; ++i) out->locomotion_time[i] = level->locomotion.layers[i].time;
    if (level->wall_added) out->flags |= CORE_APP_RUNTIME_FLAG_WALL_ADDED;
    if (level->wall_removed) out->flags |= CORE_APP_RUNTIME_FLAG_WALL_REMOVED;
    if (level->target_in_sight) out->flags |= CORE_APP_RUNTIME_FLAG_TARGET_IN_SIGHT;
    if (level->board.seen) out->flags |= CORE_APP_RUNTIME_FLAG_SEEN;
    /* level users are not part of this state, so neither is a remote driver */
    if (app_local_drives(level)) out->flags |= CORE_APP_RUNTIME_FLAG_VEHICLE_OCCUPIED;
    if (level->interact_was_down) out->flags |= CORE_APP_RUNTIME_FLAG_INTERACT_DOWN;
    const RigidBody *chassis = physics_body_resolve(level->physics, level->vehicle.chassis);
    if (!chassis) return BREAK_RUNTIME_STALE;
    if (chassis->sleeping) out->flags |= CORE_APP_RUNTIME_FLAG_VEHICLE_SLEEPING;
    out->chassis_position = chassis->position;
    out->chassis_velocity = chassis->velocity;
    out->chassis_orientation = chassis->orientation;
    out->chassis_angular_velocity = chassis->angular_velocity;
    out->chassis_rest_frames = chassis->rest_frames;
    if (level->ragdoll.active) {
        if (level->ragdoll.bone_count != CORE_APP_CHAIN_JOINTS) return BREAK_RUNTIME_FAILED;
        out->flags |= CORE_APP_RUNTIME_FLAG_RAGDOLL_ACTIVE;
        memcpy(out->ragdoll_pose, level->ragdoll_pose, sizeof(out->ragdoll_pose));
        for (u32 j = 0u; j < CORE_APP_CHAIN_JOINTS; ++j) {
            const RigidBody *bone = physics_body_resolve(level->physics,
                                                         level->ragdoll.bones[j].body_id);
            if (!bone) return BREAK_RUNTIME_STALE;
            CoreAppRagdollBodyState *saved = &out->ragdoll_bodies[j];
            saved->position = bone->position;
            saved->velocity = bone->velocity;
            saved->orientation = bone->orientation;
            saved->angular_velocity = bone->angular_velocity;
            saved->rest_frames = bone->rest_frames;
            saved->body_flags = bone->sleeping ? 1u : 0u;
        }
    }
    if (break_kernel_inventory_count(level->actor_runtime, level->user, CORE_APP_FLOW_ITEM,
                                   &out->items) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    return BREAK_RUNTIME_OK;
}

static u64 app_state_hash(const CoreAppRuntimeState *state) {
    u8 body[CORE_APP_RUNTIME_BODY_BYTES];
    app_runtime_encode_body(state, body);
    return app_fnv1a64(body, sizeof(body));
}

static BreakRuntimeError app_trace_state(CoreApp *app, const char *event, u32 tick,
                                         const CoreAppRuntimeState *state) {
    return app_trace(app,
        "COREAPPTRACE version=1 event=%s tick=%u generation=%" PRIu64
        " save_generation=%" PRIu64 " result=ok state_hash=%016" PRIx64
        " user_x=%.9g user_z=%.9g chaser_x=%.9g chaser_z=%.9g items=%u\n",
        event, tick, app->level->generation, app->save_generation, app_state_hash(state),
        (double)state->user_position.e[0], (double)state->user_position.e[2],
        (double)state->chaser_position.e[0], (double)state->chaser_position.e[2],
        state->items);
}

#define CORE_APP_CHECKPOINT_PAYLOADS 4u

static const struct {
    u32 kind;
    const char *format;
} k_checkpoint_payloads[CORE_APP_CHECKPOINT_PAYLOADS] = {
    {CORE_APP_CHECKPOINT_SCENE, "scene_%" PRIu64 ".bscn"},
    {CORE_APP_CHECKPOINT_FLOW, "flow_%" PRIu64 ".fg"},
    {CORE_APP_CHECKPOINT_ACTORS, "actors_%" PRIu64 ".sidecar"},
    {CORE_APP_CHECKPOINT_RUNTIME, "runtime_%" PRIu64 ".bin"},
};

static bool app_payload_name(u32 index, u64 generation, char out[64]) {
    int written = snprintf(out, 64, k_checkpoint_payloads[index].format, generation);
    return written > 0 && written < 64;
}

static BreakRuntimeError app_write_payload(const char *directory, u32 index, u64 generation,
                                           const u8 *bytes, usize size,
                                           CoreAppCheckpointFile *file) {
    char path[PLATFORM_FS_PATH_CAPACITY];
    memset(file, 0, sizeof(*file));
    if (!bytes || size == 0u || !app_payload_name(index, generation, file->name) ||
        !app_path(path, directory, file->name)) {
        return BREAK_RUNTIME_INVALID;
    }
    PlatformAtomicWriter *writer = platform_atomic_writer_open(path);
    if (!writer) return BREAK_RUNTIME_FAILED;
    if (!platform_atomic_writer_write(writer, bytes, size)) {
        platform_atomic_writer_abort(writer);
        return BREAK_RUNTIME_FAILED;
    }
    if (platform_atomic_writer_commit_status(writer) ==
        PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED) {
        return BREAK_RUNTIME_FAILED;
    }
    file->kind = k_checkpoint_payloads[index].kind;
    file->size = (u64)size;
    file->hash = app_fnv1a64(bytes, size);
    return BREAK_RUNTIME_OK;
}

static void app_remove_payloads(const char *directory, const CoreAppCheckpointFile *files,
                                u32 count) {
    char path[PLATFORM_FS_PATH_CAPACITY];
    for (u32 i = 0u; i < count; ++i) {
        if (app_path(path, directory, files[i].name)) (void)remove(path);
    }
}

static BreakRuntimeError app_save_checkpoint(CoreApp *app, u32 tick) {
    const char *directory = app->config.checkpoint_dir;
    const CoreLevel *level = app->level;
    CoreAppRuntimeState state;
    BreakRuntimeError result = app_capture_state(level, &state);
    if (result != BREAK_RUNTIME_OK) return result;
    CoreAppCheckpointFile previous;
    u64 committed_generation = 0u;
    bool has_previous = core_app_checkpoint_find(directory, CORE_APP_CHECKPOINT_RUNTIME,
                                                 &previous, &committed_generation) ==
                        BREAK_RUNTIME_OK;
    if (!has_previous) committed_generation = app->save_generation;
    u64 next = committed_generation + 1u;

    u8 runtime[CORE_APP_RUNTIME_FILE_BYTES];
    memcpy(runtime, k_runtime_magic, sizeof(k_runtime_magic));
    app_put32(runtime + 8u, CORE_APP_RUNTIME_STATE_VERSION);
    app_put32(runtime + 12u, CORE_APP_RUNTIME_BODY_BYTES);
    app_runtime_encode_body(&state, runtime + CORE_APP_RUNTIME_HEADER_BYTES);
    const u8 *payloads[CORE_APP_CHECKPOINT_PAYLOADS] = {
        level->scene_bytes, level->flow_bytes, level->actor_bytes, runtime};
    const usize sizes[CORE_APP_CHECKPOINT_PAYLOADS] = {
        level->scene_size, level->flow_size, level->actor_size, sizeof(runtime)};

    CoreAppCheckpointFile files[CORE_APP_CHECKPOINT_PAYLOADS];
    u32 written = 0u;
    bool ok = platform_mkdir(directory);
    for (u32 i = 0u; ok && i < CORE_APP_CHECKPOINT_PAYLOADS; ++i) {
        ok = app_write_payload(directory, i, next, payloads[i], sizes[i], &files[i]) ==
             BREAK_RUNTIME_OK;
        if (ok) written++;
    }
    CoreAppCheckpointCommitResult commit = CORE_APP_CHECKPOINT_COMMIT_NOT_COMMITTED;
    if (ok) {
        ok = core_app_checkpoint_write_manifest_ex(directory, files, written, next, &commit) ==
             BREAK_RUNTIME_OK;
    }
    if (!ok) {
        app_remove_payloads(directory, files, written);
        return app_trace(app,
            "COREAPPTRACE version=1 event=save tick=%u generation=%" PRIu64
            " save_generation=%" PRIu64 " result=failed\n", tick, level->generation,
            app->save_generation);
    }
    app->save_generation = next;
    if (has_previous && committed_generation != next) {
        CoreAppCheckpointFile stale[CORE_APP_CHECKPOINT_PAYLOADS];
        u32 stale_count = 0u;
        for (u32 i = 0u; i < CORE_APP_CHECKPOINT_PAYLOADS; ++i) {
            if (app_payload_name(i, committed_generation, stale[stale_count].name)) {
                stale_count++;
            }
        }
        app_remove_payloads(directory, stale, stale_count);
    }
    return app_trace_state(app, "save", tick, &state);
}

static BreakRuntimeError app_apply_state(CoreLevel *level, const CoreAppRuntimeState *state) {
    bool saved_added = (state->flags & CORE_APP_RUNTIME_FLAG_WALL_ADDED) != 0u;
    bool saved_removed = (state->flags & CORE_APP_RUNTIME_FLAG_WALL_REMOVED) != 0u;
    if ((level->wall_added && !saved_added) || (level->wall_removed && !saved_removed)) {
        return BREAK_RUNTIME_REJECTED;
    }
    u32 items = 0u;
    if (break_kernel_inventory_count(level->actor_runtime, level->user, CORE_APP_FLOW_ITEM,
                                   &items) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    if (items > state->items) return BREAK_RUNTIME_REJECTED;
    if (items < state->items &&
        break_kernel_inventory_add(level->actor_runtime, level->user, CORE_APP_FLOW_ITEM,
                                 state->items - items) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_REJECTED;
    }
    level->user_items = state->items;
    BreakRuntimeError result = core_app_simulation_restore_user(
        level->simulation, state->user_position, state->user_velocity);
    if (result != BREAK_RUNTIME_OK) return result;
    if (saved_added && !level->wall_added) {
        BreakAiObstacleDesc wall = {1.0f, 1.0f, 4.0f, 2.0f};
        if (break_ai_obstacle_add(level->ai, &wall, &level->wall) != BREAK_NAV_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        level->wall_body = physics_body_create(level->physics,
            vec3(2.5f, 1.0f, 1.5f), vec3(1.5f, 1.0f, 0.5f), 0.0f, true, 0u);
        if (!physics_body_handle_is_valid(level->wall_body)) return BREAK_RUNTIME_FAILED;
        level->wall_added = true;
    }
    if (saved_removed && !level->wall_removed) {
        if (break_ai_obstacle_remove(level->ai, level->wall) != BREAK_NAV_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        level->wall_removed = true;
    }
    RigidBody *chassis = physics_body_resolve(level->physics, level->vehicle.chassis);
    if (!chassis) return BREAK_RUNTIME_STALE;
    chassis->position = state->chassis_position;
    chassis->step_start_position = state->chassis_position;
    chassis->velocity = state->chassis_velocity;
    chassis->orientation = state->chassis_orientation;
    chassis->angular_velocity = state->chassis_angular_velocity;
    chassis->rest_frames = state->chassis_rest_frames;
    chassis->sleeping = (state->flags & CORE_APP_RUNTIME_FLAG_VEHICLE_SLEEPING) != 0u;
    level->vehicle.occupied = (state->flags & CORE_APP_RUNTIME_FLAG_VEHICLE_OCCUPIED) != 0u;
    level->interact_was_down = (state->flags & CORE_APP_RUNTIME_FLAG_INTERACT_DOWN) != 0u;
    if ((state->flags & CORE_APP_RUNTIME_FLAG_RAGDOLL_ACTIVE) != 0u) {
        if (level->ragdoll.active) return BREAK_RUNTIME_REJECTED;
        memcpy(level->chain.current_pose, state->ragdoll_pose, sizeof(state->ragdoll_pose));
        memcpy(level->ragdoll_pose, state->ragdoll_pose, sizeof(level->ragdoll_pose));
        if (!ragdoll_activate(&level->ragdoll, level->physics, &level->chain, &level->ik) ||
            level->ragdoll.bone_count != CORE_APP_CHAIN_JOINTS) {
            return BREAK_RUNTIME_FAILED;
        }
        for (u32 j = 0u; j < CORE_APP_CHAIN_JOINTS; ++j) {
            RigidBody *bone = physics_body_resolve(level->physics,
                                                   level->ragdoll.bones[j].body_id);
            if (!bone) return BREAK_RUNTIME_STALE;
            const CoreAppRagdollBodyState *saved = &state->ragdoll_bodies[j];
            bone->position = saved->position;
            bone->step_start_position = saved->position;
            bone->velocity = saved->velocity;
            bone->orientation = saved->orientation;
            bone->angular_velocity = saved->angular_velocity;
            bone->rest_frames = saved->rest_frames;
            bone->sleeping = saved->body_flags != 0u;
        }
    }
    level->environment_shake = state->environment_shake;
    level->environment_shake_enabled = state->environment_shake_enabled;
    level->chaser_character = character_create(state->chaser_position, 0.4f, 1.0f);
    level->chaser_character.velocity = state->chaser_velocity;
    level->chaser_position = state->chaser_position;
    BreakAiAgentDesc agent;
    memset(&agent, 0, sizeof(agent));
    agent.position = state->chaser_position;
    agent.velocity = state->chaser_velocity;
    agent.radius = 0.4f;
    agent.max_speed = 3.0f;
    if (break_ai_agent_update(level->ai, level->chaser, &agent) != BREAK_NAV_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    level->target_in_sight = (state->flags & CORE_APP_RUNTIME_FLAG_TARGET_IN_SIGHT) != 0u;
    level->board.seen = (state->flags & CORE_APP_RUNTIME_FLAG_SEEN) != 0u;
    level->board.last_seen = state->last_seen;
    level->board.target = level->board.seen ? level->user : (Entity){0u, 0u};
    memset(&level->chase_path, 0, sizeof(level->chase_path));
    memset(&level->follower, 0, sizeof(level->follower));
    memset(&level->occupancy, 0, sizeof(level->occupancy));
    level->chase_nav_version = break_ai_nav_version(level->ai);
    level->previous_user_position = state->user_position;
    level->previous_user_position_valid = true;
    for (u32 i = 0u; i < 2u; ++i) level->locomotion.layers[i].time = state->locomotion_time[i];
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_trace_load_rejected(CoreApp *app, u32 tick, const char *stage) {
    return app_trace(app,
        "COREAPPTRACE version=1 event=load_rejected tick=%u generation=%" PRIu64
        " stage=%s\n", tick, app->level ? app->level->generation : 0u, stage);
}

/* Stages and commits the checkpoint level; *out_loaded is true once it is
 * app->level. A rejected checkpoint returns the load_rejected trace result. */
static BreakRuntimeError app_load_checkpoint_level(CoreApp *app, u32 tick, const char *asset_root,
                                                   const char *directory,
                                                   const CoreAppCheckpointFile *scene,
                                                   const CoreAppCheckpointFile *flow,
                                                   const CoreAppCheckpointFile *actors,
                                                   const CoreAppRuntimeState *state,
                                                   bool *out_loaded) {
    const char *stage = "bscn";
    bool runtime_fatal = false;
    CoreLevel *candidate = NULL;
    CoreAppLevelSource source = {asset_root, directory, scene->name, directory, flow->name,
                                 directory, actors->name};
    *out_loaded = false;
    BreakRuntimeError result = core_app_level_stage(app, &source, &stage, &runtime_fatal,
                                                    &candidate);
    if (result != BREAK_RUNTIME_OK) {
        if (runtime_fatal) return result;
        return app_trace_load_rejected(app, tick, stage);
    }
    result = app_apply_state(candidate, state);
    if (result != BREAK_RUNTIME_OK) {
        core_app_level_destroy(candidate);
        return app_trace_load_rejected(app, tick, "state");
    }
    bool committed = false;
    result = core_app_level_commit(app, candidate, &stage, &committed);
    if (result != BREAK_RUNTIME_OK) {
        if (!committed) core_app_level_destroy(candidate);
        return result;
    }
    *out_loaded = true;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_load_checkpoint(CoreApp *app, u32 tick) {
    CoreAppCheckpointFile file;
    u64 generation = 0u;
    CoreAppRuntimeState state;
    u8 *bytes = NULL;
    usize size = 0u;
    const char *directory = app->config.checkpoint_dir;
    CoreAppCheckpointFile scene;
    CoreAppCheckpointFile flow;
    CoreAppCheckpointFile actors;
    u64 other = 0u;
    BreakRuntimeError result = core_app_checkpoint_find(
        directory, CORE_APP_CHECKPOINT_RUNTIME, &file, &generation);
    if (result == BREAK_RUNTIME_OK) {
        result = core_app_checkpoint_find(directory, CORE_APP_CHECKPOINT_SCENE, &scene, &other);
    }
    if (result == BREAK_RUNTIME_OK) {
        result = core_app_checkpoint_find(directory, CORE_APP_CHECKPOINT_FLOW, &flow, &other);
    }
    if (result == BREAK_RUNTIME_OK) {
        result = core_app_checkpoint_find(directory, CORE_APP_CHECKPOINT_ACTORS, &actors,
                                          &other);
    }
    if (result == BREAK_RUNTIME_OK &&
        !app_read_asset(app->config.checkpoint_dir, file.name, CORE_APP_RUNTIME_FILE_BYTES,
                        &bytes, &size)) {
        result = BREAK_RUNTIME_INVALID;
    }
    if (result == BREAK_RUNTIME_OK &&
        (size != file.size || app_fnv1a64(bytes, size) != file.hash)) {
        result = BREAK_RUNTIME_INVALID;
    }
    if (result == BREAK_RUNTIME_OK) result = app_runtime_decode(bytes, size, &state);
    free(bytes);
    if (result != BREAK_RUNTIME_OK) return app_trace_load_rejected(app, tick, "checkpoint");

    const char *asset_root = app->level_asset_root ? app->level_asset_root
                                                   : app->config.asset_root;
    u64 level_generation = app->next_generation;
    app_event(app, BREAK_SYSTEM_EVENT_LEVEL_LOAD_START, level_generation, 0u);
    bool loaded = false;
    /* The checkpoint stage mounts the checkpoint directory as the level root,
     * so a VFS open of its scene_N.bscn would be recorded as a level file.
     * Pausing only the vfs_open reports (vfs_note_access keeps reporting)
     * keeps the scene out while the lua/animation files the stage reads
     * straight from the asset root still land in the list. */
    if (app->vfs_access) vfs_set_access_log_paused(app->vfs, true);
    result = app_load_checkpoint_level(app, tick, asset_root, directory, &scene, &flow, &actors,
                                       &state, &loaded);
    /* A fatal stage leaves through finished:, which takes the log down
     * anyway; resuming here would let a late worker record the checkpoint
     * scene in between. A rejected load (OK, not loaded) continues in the
     * same run, so the log must come back. */
    if (app->vfs_access && !(result != BREAK_RUNTIME_OK && result != BREAK_RUNTIME_REJECTED)) {
        vfs_set_access_log_paused(app->vfs, false);
    }
    app_event(app, BREAK_SYSTEM_EVENT_LEVEL_LOAD_END, level_generation, loaded ? 1u : 0u);
    if (result != BREAK_RUNTIME_OK || !loaded) return result;
    app->level_asset_root = asset_root;
    app->save_generation = generation;
    CoreAppRuntimeState restored;
    result = app_capture_state(app->level, &restored);
    if (result != BREAK_RUNTIME_OK) return result;
    return app_trace_state(app, "load", tick, &restored);
}

static BreakRuntimeError core_app_unload_level(CoreApp *app, bool with_audio) {
    CoreLevel *level = app->level;
    if (!level) return BREAK_RUNTIME_OK;
    BreakRuntimeError result = BREAK_RUNTIME_OK;
    if (with_audio) result = app_audio_stop_level(app, level);
    if (result != BREAK_RUNTIME_OK) return result;
    result = app_trace_flow_discard(app, level);
    if (result != BREAK_RUNTIME_OK) return result;
    app->level = NULL;
    u64 generation = level->generation;
    result = core_app_resource_retire_generation(&app->resources, generation);
    if (result != BREAK_RUNTIME_OK) return result;
    app_destroy_level(app, level);
    result = app_trace(app,
        "COREAPPTRACE version=1 event=level_unloaded generation=%" PRIu64 "\n",
        generation);
    BreakRuntimeError destroyed_result = app_trace(app,
        "COREAPPTRACE version=1 event=level_destroyed generation=%" PRIu64 "\n",
        generation);
    return result != BREAK_RUNTIME_OK ? result : destroyed_result;
}

/* The null backend has no trace sink, so draining dispatches on the started
 * mode instead of always assuming a record trace is present. */
/* Stops every source the level may still play before the level goes: the
 * chaser source always (a STOP without a slot is dropped as stale), the item
 * sound only when it was started. */
static BreakRuntimeError app_audio_stop_level(CoreApp *app, const CoreLevel *level) {
    Vec3 origin = vec3(0.0f, 0.0f, 0.0f);
    BreakRuntimeError result = core_app_audio_enqueue_sound(
        &app->audio, CORE_APP_AUDIO_STOP, level->generation, CORE_APP_AUDIO_SOUND_CHASER,
        origin);
    u32 queued = result == BREAK_RUNTIME_OK ? 1u : 0u;
    if (result == BREAK_RUNTIME_OK && level->item_sound_live) {
        result = core_app_audio_enqueue_sound(&app->audio, CORE_APP_AUDIO_STOP,
                                              level->generation, CORE_APP_AUDIO_SOUND_ITEM,
                                              origin);
        if (result == BREAK_RUNTIME_OK) queued++;
    }
    if (result != BREAK_RUNTIME_OK) return result;
    return app_audio_drain(app, queued);
}

static BreakRuntimeError app_audio_drain(CoreApp *app, u32 budget) {
    if (app->audio.mode == CORE_APP_AUDIO_BACKEND_RECORD) {
        return core_app_audio_drain_record(&app->audio, budget);
    }
    if (app->audio.mode == CORE_APP_AUDIO_BACKEND_DEVICE && app->audio.system) {
        return core_app_audio_drain_device(&app->audio, budget);
    }
    return core_app_audio_drain_null(&app->audio, budget);
}

#define CORE_APP_VOICE_TICK_FRAMES 800u
/* A lost microphone is reopened every 100 ms for about 5 s before the
 * device lane fails the run. Fake mode never loses its capture. */
#define CORE_APP_VOICE_REOPEN_INTERVAL_MS 100u
#define CORE_APP_VOICE_MAX_REOPEN_FAILURES 50u

static const char *app_voice_mode_name(CoreAppVoiceMode mode) {
    return mode == CORE_APP_VOICE_DEVICE ? "device" : "fake";
}

static BreakRuntimeError app_voice_unavailable(CoreApp *app, const char *reason) {
    const bool required = app->config.require_device;
    BreakRuntimeError result = app_trace(app,
        "COREAPPTRACE version=1 event=voice mode=device result=unavailable reason=%s"
        " fallback=%s\n", reason, required ? "none" : "off");
    if (result != BREAK_RUNTIME_OK) return result;
    return required ? BREAK_RUNTIME_UNAVAILABLE : BREAK_RUNTIME_OK;
}


/* The lane's device event queue: one subscriber on a bus of its own. The
 * queue has room for every event a tick can produce several times over;
 * a fuller queue only drops events, which the trace at stop still totals. */
static BreakRuntimeError app_voice_open_events(CoreAppVoiceLane *lane) {
    const BreakRuntimeQueueConfig queue_config = {64u, 16u};
    const u16 kind = CORE_APP_VOICE_EVENT_KIND;
    BreakRuntimeError result = break_runtime_bus_create(&lane->bus);
    if (result == BREAK_RUNTIME_OK) result = break_runtime_queue_create(&queue_config, &lane->events);
    if (result == BREAK_RUNTIME_OK) result = core_app_voice_attach_bus(lane->voice, lane->bus);
    if (result == BREAK_RUNTIME_OK) {
        result = break_runtime_bus_subscribe(lane->bus, "core_app.voice", lane->events, &kind, 1u,
                                             &lane->subscriber);
    }
    return result;
}

/* After the voice is destroyed (it publishes until then). */
static void app_voice_close_events(CoreAppVoiceLane *lane) {
    if (lane->bus && lane->subscriber) (void)break_runtime_bus_unsubscribe(lane->bus, lane->subscriber);
    break_runtime_queue_destroy(lane->events);
    break_runtime_bus_destroy(lane->bus);
    lane->events = NULL;
    lane->bus = NULL;
    lane->subscriber = 0u;
}

static BreakRuntimeError app_voice_start(CoreApp *app) {
    CoreAppVoiceLane *lane = &app->voice;
    const CoreAppVoiceMode mode = app->config.voice_mode;
    memset(lane, 0, sizeof(*lane));
    if (mode == CORE_APP_VOICE_OFF) return BREAK_RUNTIME_OK;
    AudioSystem *playback = NULL;
    if (mode == CORE_APP_VOICE_FAKE) {
        lane->fake_playback = audio_system_create_ex(AUDIO_BACKEND_FAKE);
        if (!lane->fake_playback) return BREAK_RUNTIME_FAILED;
        playback = lane->fake_playback;
    } else {
        playback = app->audio.system;
        if (!playback) return app_voice_unavailable(app, "playback");
    }
    AudioBackend capture_backend = AUDIO_BACKEND_DEFAULT;
    if (mode == CORE_APP_VOICE_FAKE) capture_backend = AUDIO_BACKEND_FAKE;
    if (app->config.voice_null_capture) capture_backend = AUDIO_BACKEND_NULL;
    CoreAppVoiceConfig config = core_app_voice_default_config(playback, capture_backend);
    config.aligner_sinc = app->config.voice_aligner_sinc;
    config.aligner_crossfade_frames = app->config.voice_aligner_crossfade_frames;
    config.processor.bypass_stages = app->config.voice_bypass_stages;
    if (mode == CORE_APP_VOICE_DEVICE) {
        config.reopen_interval_ms = CORE_APP_VOICE_REOPEN_INTERVAL_MS;
        config.max_reopen_failures = CORE_APP_VOICE_MAX_REOPEN_FAILURES;
        config.capture_device_name = app->config.voice_capture_device_name;
    }
    BreakRuntimeError result = core_app_voice_create(&config, &lane->voice);
    if (result == BREAK_RUNTIME_OK) result = app_voice_open_events(lane);
    if (result == BREAK_RUNTIME_REJECTED && mode == CORE_APP_VOICE_DEVICE) {
        if (lane->fake_playback) audio_system_destroy(lane->fake_playback);
        lane->fake_playback = NULL;
        (void)app_trace(app, "COREAPPTRACE version=1 event=voice mode=device result=rejected"
                             " reason=device_name\n");
        return BREAK_RUNTIME_REJECTED;
    }
    /* miniaudio falls back to its Null backend when no real capture backend
     * initializes; that device delivers silence forever, so it counts as no
     * microphone rather than as a working one. */
    if (result == BREAK_RUNTIME_OK && mode == CORE_APP_VOICE_DEVICE &&
        strcmp(core_app_voice_capture_backend(lane->voice), "Null") == 0) {
        result = BREAK_RUNTIME_UNAVAILABLE;
    }
    /* The worker may rewrite the device name while it reopens a lost
     * capture, so the name is read before the worker starts. */
    char capture[128] = "none";
    if (result == BREAK_RUNTIME_OK &&
        (!core_app_voice_capture_name(lane->voice, capture, sizeof(capture)) ||
         capture[0] == '\0')) {
        snprintf(capture, sizeof(capture), "none");
    }
    if (result == BREAK_RUNTIME_OK) {
        result = mode == CORE_APP_VOICE_FAKE ? core_app_voice_start(lane->voice)
                                             : core_app_voice_start_threaded(lane->voice);
    }
    if (result != BREAK_RUNTIME_OK) {
        core_app_voice_destroy(lane->voice);
        lane->voice = NULL;
        app_voice_close_events(lane);
        if (lane->fake_playback) audio_system_destroy(lane->fake_playback);
        lane->fake_playback = NULL;
        if (mode == CORE_APP_VOICE_DEVICE && result == BREAK_RUNTIME_UNAVAILABLE) {
            return app_voice_unavailable(app, "capture");
        }
        /* FAKE has no device to be absent, so UNAVAILABLE must not become
         * exit 77 here. */
        return result == BREAK_RUNTIME_UNAVAILABLE ? BREAK_RUNTIME_FAILED : result;
    }
    lane->live = true;
    for (char *c = capture; *c != '\0'; ++c) {
        if (*c == ' ' || *c == '\t' || *c == '\n' || *c == '\r') *c = '_';
    }
    BreakRuntimeError traced = app_trace(app,
        "COREAPPTRACE version=1 event=voice mode=%s result=ready frames=%u capture=%s\n",
        app_voice_mode_name(mode), CORE_APP_VOICE_FRAME_FRAMES, capture);
    if (traced == BREAK_RUNTIME_OK &&
        (app->config.voice_aligner_sinc || app->config.voice_aligner_crossfade_frames > 0u)) {
        traced = app_trace(app, "COREAPPTRACE version=1 event=voice_aligner sinc=%d crossfade=%u\n",
                           core_app_voice_aligner_sinc(lane->voice) ? 1 : 0,
                           core_app_voice_aligner_crossfade_frames(lane->voice));
    }
    if (traced == BREAK_RUNTIME_OK && app->config.voice_bypass_stages != 0u) {
        const u32 bypass = core_app_voice_bypass_stages(lane->voice);
        traced = app_trace(app,
            "COREAPPTRACE version=1 event=voice_bypass echo=%d noise=%d gate=%d agc=%d\n",
            (bypass & AUDIO_VOICE_PROCESSOR_STAGE_ECHO) ? 1 : 0,
            (bypass & AUDIO_VOICE_PROCESSOR_STAGE_NOISE) ? 1 : 0,
            (bypass & AUDIO_VOICE_PROCESSOR_STAGE_GATE) ? 1 : 0,
            (bypass & AUDIO_VOICE_PROCESSOR_STAGE_AGC) ? 1 : 0);
    }
    return traced;
}

static const CoreAppNetworkHooks *app_network(const CoreApp *app);

static BreakRuntimeError app_voice_consume(CoreApp *app) {
    CoreAppVoiceLane *lane = &app->voice;
    for (;;) {
        BreakVoiceFrame frame = {0};
        bool ready = false;
        const BreakRuntimeError result = core_app_voice_pop(lane->voice, &frame, &ready);
        if (result != BREAK_RUNTIME_OK) return result;
        if (!ready) return BREAK_RUNTIME_OK;
        if (frame.sequence != lane->next_sequence) lane->sequence_gaps++;
        lane->next_sequence = frame.sequence + 1u;
        lane->consumed++;
        for (u32 i = 0u; i < frame.sample_count; ++i) {
            const i32 sample = frame.samples[i];
            const u32 magnitude = (u32)(sample < 0 ? -sample : sample);
            if (magnitude > lane->peak) lane->peak = magnitude;
        }
        const CoreAppNetworkHooks *hooks = app_network(app);
        if (hooks && hooks->voice_frame) hooks->voice_frame(hooks->user, &frame);
    }
}

/* Traces the result of the accepted capture switch once the pumping thread
 * handled it: the voice publishes the outcome as a device event. Other device
 * events are drained and ignored here; their totals are traced at stop. */
static BreakRuntimeError app_voice_report_switch(CoreApp *app) {
    CoreAppVoiceLane *lane = &app->voice;
    for (;;) {
        BreakRuntimeOwnedMessage *message = NULL;
        BreakRuntimeMessageView view;
        memset(&view, 0, sizeof(view));
        CoreAppVoiceEvent event = {0u, 0u, 0u};
        BreakRuntimeError result = break_runtime_queue_poll(lane->events, &message);
        if (result != BREAK_RUNTIME_OK || message == NULL) return BREAK_RUNTIME_OK;
        const bool decoded = break_runtime_message_view(message, &view) == BREAK_RUNTIME_OK &&
                             core_app_voice_event_decode(view.data, view.size, &event);
        break_runtime_message_release(message);
        if (!decoded || !lane->switch_requested) continue;
        if (event.type == CORE_APP_VOICE_EVENT_CAPTURE_SWITCHED) {
            char device[128];
            snprintf(device, sizeof(device), "%s",
                     lane->switch_name[0] != '\0' ? lane->switch_name : "default");
            for (char *c = device; *c != '\0'; ++c) {
                if (*c == ' ' || *c == '\t' || *c == '\n' || *c == '\r') *c = '_';
            }
            result = app_trace(app,
                "COREAPPTRACE version=1 event=voice_capture_device result=switched device=%s\n",
                device);
        } else if (event.type == CORE_APP_VOICE_EVENT_CAPTURE_SWITCH_REJECTED) {
            result = app_trace(app,
                "COREAPPTRACE version=1 event=voice_capture_device result=rejected"
                " reason=device_name\n");
        } else if (event.type == CORE_APP_VOICE_EVENT_CAPTURE_SWITCH_FAILED) {
            result = app_trace(app,
                "COREAPPTRACE version=1 event=voice_capture_device result=failed\n");
        } else {
            continue;
        }
        lane->switch_requested = false;
        if (result != BREAK_RUNTIME_OK) return result;
    }
}

/* A scenario voice-capture-device event. Refusals are traced and the run
 * continues; an accepted request is traced when the pump handled it. */
static BreakRuntimeError app_voice_request_capture(CoreApp *app, u32 tick, const char *name) {
    CoreAppVoiceLane *lane = &app->voice;
    const char *reason = NULL;
    if (!lane->live || lane->stopped) {
        reason = "mode";
    } else if (lane->switch_requested) {
        reason = "overload";
    } else {
        const BreakRuntimeError requested =
            core_app_voice_request_capture_device(lane->voice, name);
        if (requested == BREAK_RUNTIME_OK) {
            snprintf(lane->switch_name, sizeof(lane->switch_name), "%s", name ? name : "");
            lane->switch_requested = true;
            return BREAK_RUNTIME_OK;
        }
        reason = requested == BREAK_RUNTIME_OVERLOAD ? "overload"
               : requested == BREAK_RUNTIME_REJECTED ? "name"
                                                     : "invalid";
    }
    return app_trace(app,
        "COREAPPTRACE version=1 event=voice_capture_device result=rejected tick=%u"
        " reason=%s\n", tick, reason);
}

/* FAKE: one fixed tick of a 440 Hz capture tone and of the (silent) FAKE
 * playback mix, then a manual pump. Every mode then consumes the queue. */
static BreakRuntimeError app_voice_tick(CoreApp *app) {
    CoreAppVoiceLane *lane = &app->voice;
    if (!lane->live || lane->stopped) return BREAK_RUNTIME_OK;
    if (app->config.voice_mode == CORE_APP_VOICE_FAKE) {
        f32 capture[CORE_APP_VOICE_TICK_FRAMES];
        f32 rendered[CORE_APP_VOICE_TICK_FRAMES * 2u];
        for (u32 i = 0u; i < CORE_APP_VOICE_TICK_FRAMES; ++i) {
            const double t = (double)(lane->tone_frame + i) / 48000.0;
            capture[i] = (f32)(0.25 * sin(2.0 * 3.14159265358979323846 * 440.0 * t));
        }
        lane->tone_frame += CORE_APP_VOICE_TICK_FRAMES;
        BreakRuntimeError result =
            core_app_voice_inject(lane->voice, capture, CORE_APP_VOICE_TICK_FRAMES);
        if (result != BREAK_RUNTIME_OK) return result;
        if (audio_system_render(lane->fake_playback, rendered, CORE_APP_VOICE_TICK_FRAMES) !=
            AUDIO_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        result = core_app_voice_pump(lane->voice, 4u);
        if (result != BREAK_RUNTIME_OK) return result;
    } else {
        /* A device that was present at start and then failed (a lost capture
         * that stayed unopenable for CORE_APP_VOICE_MAX_REOPEN_FAILURES
         * attempts, a short read) is a defect of this run, not an absent
         * facility, so it fails the run instead of mapping to exit 77. A
         * capture the worker reopened in time keeps the run going. */
        const BreakRuntimeError worker = core_app_voice_worker_error(lane->voice);
        if (worker != BREAK_RUNTIME_OK) {
            (void)app_trace(app,
                "COREAPPTRACE version=1 event=voice mode=device result=failed reason=worker\n");
            return BREAK_RUNTIME_FAILED;
        }
    }
    const BreakRuntimeError reported = app_voice_report_switch(app);
    if (reported != BREAK_RUNTIME_OK) return reported;
    return app_voice_consume(app);
}

static BreakRuntimeError app_voice_stop_producers_cb(void *user) {
    CoreAppVoiceLane *lane = &((CoreApp *)user)->voice;
    if (!lane->live || lane->stopped) return BREAK_RUNTIME_OK;
    lane->stopped = true;
    const BreakRuntimeError result = core_app_voice_stop(lane->voice);
    return result == BREAK_RUNTIME_UNAVAILABLE ? BREAK_RUNTIME_FAILED : result;
}

static BreakRuntimeError app_voice_drain_cb(void *user) {
    CoreApp *app = (CoreApp *)user;
    if (!app->voice.live) return BREAK_RUNTIME_OK;
    return app_voice_consume(app);
}

/* Runs in the join phase: audio closes the device it lends us in its own join
 * callback, which comes after this one, so the stats read here and the
 * component teardown never touch a destroyed playback system. */
static BreakRuntimeError app_voice_join_cb(void *user) {
    CoreApp *app = (CoreApp *)user;
    CoreAppVoiceLane *lane = &app->voice;
    if (!lane->live) return BREAK_RUNTIME_OK;
    CoreAppVoiceStats stats = {0};
    BreakRuntimeError result = app_voice_report_switch(app);
    if (result == BREAK_RUNTIME_OK && lane->switch_requested) {
        /* stopped before the pump reached the request: it never ran */
        lane->switch_requested = false;
        result = app_trace(app,
            "COREAPPTRACE version=1 event=voice_capture_device result=failed reason=stopped\n");
    }
    if (result == BREAK_RUNTIME_OK) result = core_app_voice_stats(lane->voice, &stats);
    if (result == BREAK_RUNTIME_OK) {
        result = app_trace(app,
            "COREAPPTRACE version=1 event=voice mode=%s result=stopped produced=%" PRIu64
            " consumed=%" PRIu64 " dropped=%" PRIu64 " sequence_gaps=%" PRIu64 " peak=%u"
            " capture_overruns=%" PRIu64 " reference_overruns=%" PRIu64
            " capture_recoveries=%" PRIu64 " capture_reopen_failures=%" PRIu64
            " playback_recoveries=%" PRIu64 " capture_switches=%" PRIu64
            " capture_switch_rejected=%" PRIu64 " capture_switch_failures=%" PRIu64
            " drift_corrections=%" PRIu64 " drift_ppb=%" PRId64 "\n",
            app_voice_mode_name(app->config.voice_mode), stats.produced, lane->consumed,
            stats.dropped, lane->sequence_gaps, lane->peak, stats.capture_overruns,
            stats.reference_overruns, stats.capture_recoveries,
            stats.capture_reopen_failures, stats.playback_recoveries,
            stats.capture_switches, stats.capture_switch_rejected,
            stats.capture_switch_failures, stats.drift_corrections,
            stats.drift_correction_ppb);
    }
    core_app_voice_destroy(lane->voice);
    lane->voice = NULL;
    app_voice_close_events(lane);
    if (lane->fake_playback) audio_system_destroy(lane->fake_playback);
    lane->fake_playback = NULL;
    lane->live = false;
    return result;
}

static BreakRuntimeError core_app_audio_stop_admission_cb(void *user) {
    return core_app_audio_stop_admission(&((CoreApp *)user)->audio);
}

static BreakRuntimeError core_app_audio_stop_producers_cb(void *user) {
    return core_app_audio_stop_producers(&((CoreApp *)user)->audio);
}

static BreakRuntimeError core_app_audio_close_queues_cb(void *user) {
    return core_app_audio_close_queues(&((CoreApp *)user)->audio);
}

static BreakRuntimeError core_app_audio_drain_cb(void *user) {
    return app_audio_drain((CoreApp *)user, CORE_APP_AUDIO_QUEUE_CAPACITY);
}

static BreakRuntimeError core_app_audio_join_cb(void *user) {
    return core_app_audio_join(&((CoreApp *)user)->audio);
}

static BreakRuntimeError core_app_audio_destroy_cb(void *user) {
    CoreApp *app = (CoreApp *)user;
    BreakRuntimeError result = core_app_audio_destroy(&app->audio);
    if (result == BREAK_RUNTIME_OK) app->audio_live = false;
    return result;
}

static BreakRuntimeError core_app_render_stop_admission_cb(void *user) {
    return core_app_render_stop_admission(&((CoreApp *)user)->render);
}

static BreakRuntimeError core_app_render_stop_producers_cb(void *user) {
    return core_app_render_stop_producers(&((CoreApp *)user)->render);
}

static BreakRuntimeError core_app_render_idle_cb(void *user) {
    return core_app_render_idle(&((CoreApp *)user)->render);
}

static BreakRuntimeError core_app_render_destroy_cb(void *user) {
    CoreApp *app = (CoreApp *)user;
    BreakRuntimeError result = core_app_render_destroy(&app->render);
    if (result == BREAK_RUNTIME_OK) app->render_live = false;
    return result;
}

static BreakRuntimeError app_level_stop_producers_cb(void *user) {
    (void)user;
    return BREAK_RUNTIME_OK;
}

static const CoreAppNetworkHooks *app_network(const CoreApp *app) {
    return app->network_live ? app->config.network_hooks : NULL;
}

static BreakRuntimeError app_network_stop_admission_cb(void *user) {
    const CoreAppNetworkHooks *hooks = app_network((CoreApp *)user);
    return hooks ? hooks->stop_admission(hooks->user) : BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_network_stop_producers_cb(void *user) {
    const CoreAppNetworkHooks *hooks = app_network((CoreApp *)user);
    return hooks ? hooks->stop_producers(hooks->user) : BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_network_drain_cb(void *user) {
    const CoreAppNetworkHooks *hooks = app_network((CoreApp *)user);
    return hooks ? hooks->drain(hooks->user) : BREAK_RUNTIME_OK;
}

static void app_network_drain_events(CoreApp *app);
static void app_network_close_events(CoreApp *app);

static BreakRuntimeError app_network_destroy_cb(void *user) {
    CoreApp *app = (CoreApp *)user;
    const CoreAppNetworkHooks *hooks = app_network(app);
    if (!hooks) return BREAK_RUNTIME_OK;
    BreakRuntimeError result = hooks->destroy(hooks->user);
    if (result == BREAK_RUNTIME_OK) {
        app->network_live = false;
        app->network_world = false;
        if (app->net_events) {
            app_network_drain_events(app);
            result = app_trace(app,
                "COREAPPTRACE version=1 event=network_events seen=%" PRIu64
                " reactor_dropped=%" PRIu64 "\n",
                app->net_events_seen, app->net_events_reactor_dropped);
        }
        app_network_close_events(app);
    }
    return result;
}

/* The notice layout is the transport's; the runtime only needs the
 * "queued" byte (34) to count events the reactor itself had to drop. */
#define APP_NET_EVENT_SIZE 40u

static BreakRuntimeError app_network_open_events(CoreApp *app) {
    const CoreAppNetworkHooks *hooks = app->config.network_hooks;
    const BreakRuntimeQueueConfig queue_config = {256u, 64u};
    const u16 kind = CORE_APP_NET_EVENT_KIND;
    if (!hooks || !hooks->attach_bus) return BREAK_RUNTIME_OK;
    BreakRuntimeError result = break_runtime_bus_create(&app->net_bus);
    if (result == BREAK_RUNTIME_OK)
        result = break_runtime_queue_create(&queue_config, &app->net_events);
    if (result == BREAK_RUNTIME_OK) result = hooks->attach_bus(hooks->user, app->net_bus);
    if (result == BREAK_RUNTIME_OK) {
        result = break_runtime_bus_subscribe(app->net_bus, "core_app.net", app->net_events, &kind,
                                             1u, &app->net_subscriber);
    }
    return result;
}

static void app_network_drain_events(CoreApp *app) {
    if (!app->net_events) return;
    for (;;) {
        BreakRuntimeOwnedMessage *message = NULL;
        BreakRuntimeMessageView view;
        if (break_runtime_queue_poll(app->net_events, &message) != BREAK_RUNTIME_OK || !message)
            return;
        if (break_runtime_message_view(message, &view) == BREAK_RUNTIME_OK &&
            view.kind == CORE_APP_NET_EVENT_KIND && view.size == APP_NET_EVENT_SIZE) {
            app->net_events_seen++;
            if (((const u8 *)view.data)[34] == 0u) app->net_events_reactor_dropped++;
        }
        break_runtime_message_release(message);
    }
}

/* After the transport is destroyed (it publishes until then). */
static void app_network_close_events(CoreApp *app) {
    if (app->net_bus && app->net_subscriber)
        (void)break_runtime_bus_unsubscribe(app->net_bus, app->net_subscriber);
    break_runtime_queue_destroy(app->net_events);
    break_runtime_bus_destroy(app->net_bus);
    app->net_events = NULL;
    app->net_bus = NULL;
    app->net_subscriber = 0u;
}

/* Publishes read-only copies of the two simulated units and, with the level
 * user pair, this tick's level user states. None of these hooks returns a
 * value the tick applies. The network feeds back only through
 * level_user_intents (app_tick_level_users), which is bounded, validated
 * again here and recorded so an offline replay reproduces the run. */
static void app_network_publish(CoreApp *app, u32 tick, Vec3 user_position,
                                const CoreAppInputFrame *input_frame) {
    const CoreAppNetworkHooks *hooks = app_network(app);
    if (!hooks || !app->level) return;
    const CoreLevel *level = app->level;
    if (app->level_users_from_network) {
        hooks->level_user_states(hooks->user, tick, level->generation,
                                 level->level_user_events.states,
                                 level->level_user_events.state_count);
    }
    if (app->level_users_from_network && hooks->character_prediction) {
        hooks->character_prediction(hooks->user, level->generation,
                                    &level->level_users, level->physics);
    }
    if (app->config.combat) {
        f32 user_in_air = 0.0f;
        (void)core_app_simulation_user_in_air(level->simulation, &user_in_air);
        CoreAppMoveIntent intent;
        (void)core_app_simulation_intent(level->simulation, input_frame, &intent);
        CoreAppCombatBinding binding = {level->actor_runtime, level->physics, level->user,
                                        level->chaser, level->generation,
                                        user_position, level->chaser_position, user_in_air,
                                        app_local_drives(level), level->vehicle.chassis, intent.stance};
        (void)hooks->combat_bind(hooks->user, &binding);
    }
    CoreAppSnapshotEntity entities[2];
    entities[0].index = level->user.index;
    entities[0].generation = level->user.generation;
    entities[0].x = user_position.e[0];
    entities[0].y = user_position.e[1];
    entities[0].z = user_position.e[2];
    entities[0].flags = 1u;
    entities[1].index = level->chaser.index;
    entities[1].generation = level->chaser.generation;
    entities[1].x = level->chaser_position.e[0];
    entities[1].y = level->chaser_position.e[1];
    entities[1].z = level->chaser_position.e[2];
    entities[1].flags = 2u;
    hooks->tick(hooks->user, tick, level->generation, entities, 2u,
                physics_state_hash(level->physics));
    if (app->level_users_from_network && hooks->prediction_context) {
        hooks->prediction_context(hooks->user, tick, level->generation, level->physics);
    }
    app_network_drain_events(app);
    if (!hooks->physics_correction_wanted || !hooks->physics_correction ||
        !hooks->physics_correction_wanted(hooks->user)) {
        return;
    }
    usize size = physics_sync_correction_size(level->physics);
    if (size > CORE_APP_PHYSICS_CORRECTION_MAX_BYTES) return;
    u8 *bytes = (u8 *)malloc(size);
    if (!bytes) return;
    if (physics_sync_encode_correction(level->physics, tick, bytes, size, NULL)) {
        hooks->physics_correction(hooks->user, tick, bytes, size);
    }
    free(bytes);
}

static BreakRuntimeError app_level_drain_cb(void *user) {
    CoreApp *app = (CoreApp *)user;
    if (app->level && app->level->request) {
        break_runtime_io_request_release(app->level->request);
        app->level->request = NULL;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError core_app_stop_io(CoreApp *app) {
    if (!app->io_running) return BREAK_RUNTIME_OK;
    BreakRuntimeError result = break_runtime_io_shutdown(CORE_APP_IO_TIMEOUT_MS);
    if (result != BREAK_RUNTIME_OK) return result;
    app->io_running = false;
    BreakRuntimeIoStats stats;
    memset(&stats, 0, sizeof(stats));
    result = break_runtime_io_stats(&stats);
    if (result != BREAK_RUNTIME_OK || stats.active != 0u) return BREAK_RUNTIME_FAILED;
    result = app_trace(app, "COREAPPTRACE version=1 event=io_stopped active=0\n");
    if (result == BREAK_RUNTIME_OK && app->io_notices) {
        app_io_drain_notices(app);
        result = app_trace(app,
            "COREAPPTRACE version=1 event=io_notices seen=%" PRIu64 " finished=%" PRIu64
            " unknown=%" PRIu64 " dropped=%" PRIu64 "\n",
            app->io_notices_seen, app->io_finished_total, app->io_notices_unknown,
            app->io_finished_total > app->io_notices_seen
                ? app->io_finished_total - app->io_notices_seen : 0u);
    }
    app_io_close_notices(app);
    return result;
}

static BreakRuntimeError app_level_join_cb(void *user) {
    return core_app_stop_io((CoreApp *)user);
}

static BreakRuntimeError app_level_destroy_cb(void *user) {
    CoreApp *app = (CoreApp *)user;
    BreakRuntimeError result = core_app_unload_level(app, false);
    if (app->vfs && !app->io_running) {
        vfs_destroy(app->vfs);
        app->vfs = NULL;
        app->level_root_mount = 0u;
    }
    return result;
}

static BreakRuntimeError app_register_subsystems(CoreApp *app) {
    BreakRuntimeCoordinatorConfig config = {5u};
    const CoreAppNetworkHooks *network_hooks = app->config.network_hooks;
    bool world_adapter_paired = false;
    if (app->network_live) {
        bool has_register = network_hooks->world_adapter_register != NULL;
        bool has_query = network_hooks->world_adapter != NULL;
        if (has_register != has_query) return BREAK_RUNTIME_INVALID;
        world_adapter_paired = has_register && has_query;
        bool has_intents = network_hooks->level_user_intents != NULL;
        bool has_states = network_hooks->level_user_states != NULL;
        if (has_intents != has_states) return BREAK_RUNTIME_INVALID;
        app->level_users_from_network = has_intents && has_states;
    }
#if defined(CORE_APP_NET_TRANSPORT) && CORE_APP_NET_TRANSPORT
    if (world_adapter_paired) config.max_subsystems = 6u;
#else
    if (world_adapter_paired) return BREAK_RUNTIME_INVALID;
#endif
    BreakRuntimeError result = break_runtime_coordinator_create(&config,
                                                                &app->coordinator);
    if (result != BREAK_RUNTIME_OK) return result;
#if defined(CORE_APP_NET_TRANSPORT) && CORE_APP_NET_TRANSPORT
    if (world_adapter_paired) {
        result = network_hooks->world_adapter_register(network_hooks->user, app->net_bus,
                                                       app->coordinator);
        if (result != BREAK_RUNTIME_OK) return result;
        app->network_world = network_hooks->world_adapter(network_hooks->user) != NULL;
        if (!app->network_world) {
            break_runtime_coordinator_destroy(app->coordinator);
            app->coordinator = NULL;
            config.max_subsystems = 5u;
            result = break_runtime_coordinator_create(&config, &app->coordinator);
            if (result != BREAK_RUNTIME_OK) return result;
        }
    }
#endif
    BreakRuntimeSubsystem subsystems[5];
    memset(subsystems, 0, sizeof(subsystems));
    subsystems[0].name = "network";
    subsystems[0].user_data = app;
    subsystems[0].stop_admission = app_network_stop_admission_cb;
    subsystems[0].stop_producers = app_network_stop_producers_cb;
    subsystems[0].drain = app_network_drain_cb;
    subsystems[0].destroy = app_network_destroy_cb;
    /* Each phase runs in index order, so the voice lane stops, drains and
     * is torn down (join) before audio's join closes the borrowed device. */
    subsystems[1].name = "voice";
    subsystems[1].user_data = app;
    subsystems[1].stop_producers = app_voice_stop_producers_cb;
    subsystems[1].drain = app_voice_drain_cb;
    subsystems[1].join = app_voice_join_cb;
    subsystems[2].name = "audio";
    subsystems[2].user_data = app;
    subsystems[2].stop_admission = core_app_audio_stop_admission_cb;
    subsystems[2].stop_producers = core_app_audio_stop_producers_cb;
    subsystems[2].close_queues = core_app_audio_close_queues_cb;
    subsystems[2].drain = core_app_audio_drain_cb;
    subsystems[2].join = core_app_audio_join_cb;
    subsystems[2].destroy = core_app_audio_destroy_cb;
    subsystems[3].name = "render";
    subsystems[3].user_data = app;
    subsystems[3].stop_admission = core_app_render_stop_admission_cb;
    subsystems[3].stop_producers = core_app_render_stop_producers_cb;
    subsystems[3].join = core_app_render_idle_cb;
    subsystems[3].destroy = core_app_render_destroy_cb;
    subsystems[4].name = "level";
    subsystems[4].user_data = app;
    subsystems[4].stop_producers = app_level_stop_producers_cb;
    subsystems[4].drain = app_level_drain_cb;
    subsystems[4].join = app_level_join_cb;
    subsystems[4].destroy = app_level_destroy_cb;
    for (u32 i = 0u; i < 5u; ++i) {
        result = break_runtime_coordinator_register_subsystem(app->coordinator,
                                                              &subsystems[i]);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    return BREAK_RUNTIME_OK;
}

static bool app_scenario_supported(const CoreAppScenario *scenario, bool has_checkpoint) {
    if (scenario->fixed_dt_ns != CORE_APP_FIXED_DT_NS) return false;
    for (u32 i = 0u; i < scenario->event_count; ++i) {
        switch (scenario->events[i].kind) {
        case CORE_APP_SCENARIO_SAVE:
        case CORE_APP_SCENARIO_LOAD:
            if (!has_checkpoint) return false;
            break;
        case CORE_APP_SCENARIO_KEY:
        case CORE_APP_SCENARIO_TOUCH:
        case CORE_APP_SCENARIO_PAD:
        case CORE_APP_SCENARIO_PAD_BUTTON:
        case CORE_APP_SCENARIO_MOUSE_MOVE:
        case CORE_APP_SCENARIO_LEVEL:
        case CORE_APP_SCENARIO_UNLOAD:
        case CORE_APP_SCENARIO_SCREENSHOT:
        case CORE_APP_SCENARIO_AUDIO_DEVICE:
        case CORE_APP_SCENARIO_VOICE_CAPTURE_DEVICE:
        case CORE_APP_SCENARIO_QUIT:
        case CORE_APP_SCENARIO_MOVIE_PLAY:
        case CORE_APP_SCENARIO_MOVIE_STOP:
            break;
        default:
            return false;
        }
    }
    return true;
}

static const char *app_input_status_name(InputExtResult result) {
    switch (result) {
    case INPUT_EXT_OK: return "ok";
    case INPUT_EXT_INVALID: return "invalid";
    case INPUT_EXT_OVERLOAD: return "overload";
    case INPUT_EXT_STALE: return "stale";
    case INPUT_EXT_DISCONNECTED: return "disconnected";
    case INPUT_EXT_UNSUPPORTED: return "unsupported";
    case INPUT_EXT_PENDING: return "pending";
    case INPUT_EXT_REJECTED: return "rejected";
    default: return "failed";
    }
}

static BreakRuntimeError app_sync_level_user_actors(CoreApp *app, u32 tick) {
    CoreLevel *level = app->level;
    Entity previous[CORE_APP_LEVEL_USERS_MAX];
    u64 previous_sessions[CORE_APP_LEVEL_USERS_MAX];
    memcpy(previous, level->level_user_actors.entities, sizeof(previous));
    memcpy(previous_sessions, level->level_user_actors.sessions, sizeof(previous_sessions));
    BreakRuntimeError result = core_app_level_user_actors_sync(
        &level->level_user_actors, level->world, level->actor_runtime,
        level->level_user_class_id, &level->level_users);
    if (result != BREAK_RUNTIME_OK) return result;
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        const Entity current = level->level_user_actors.entities[i];
        const bool replaced = entity_valid(previous[i]) &&
            (previous[i].index != current.index ||
             previous[i].generation != current.generation);
        if (replaced) {
            u32 discarded = 0u;
            BreakFlowError flow = break_flow_runtime_discard_entity(level->flow, previous[i],
                                                                    &discarded);
            if (flow != BREAK_FLOW_OK) return BREAK_RUNTIME_FAILED;
            level->level_user_items[i] = 0u;
            level->level_user_item_valid[i] = false;
            if (discarded > 0u) {
                result = app_trace(app,
                    "COREAPPTRACE version=1 event=level_user_flow kind=discarded tick=%u"
                    " generation=%" PRIu64 " slot=%u old_session=%" PRIu64
                    " entity=%u entity_generation=%u pending=%u\n", tick, level->generation,
                    i, previous_sessions[i], previous[i].index, previous[i].generation, discarded);
                if (result != BREAK_RUNTIME_OK) return result;
            }
        }
        const bool created = entity_valid(current) &&
            (!entity_valid(previous[i]) || previous[i].index != current.index ||
             previous[i].generation != current.generation);
        if (created) {
            level->level_user_items[i] = 0u;
            level->level_user_item_valid[i] = true;
        }
        if (!entity_valid(current)) level->level_user_item_valid[i] = false;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_trace_level_user_items(CoreApp *app, u32 tick) {
    CoreLevel *level = app->level;
    if (!app->level_users_from_network && !app->level_users_replaying) return BREAK_RUNTIME_OK;
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        if (!level->level_user_item_valid[i]) continue;
        const Entity current = level->level_user_actors.entities[i];
        if (!entity_valid(current)) return BREAK_RUNTIME_STALE;
        u32 items = 0u;
        if (break_kernel_inventory_count(level->actor_runtime, current, CORE_APP_FLOW_ITEM,
                                         &items) != BREAK_KERNEL_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        if (items == level->level_user_items[i]) continue;
        BreakRuntimeError result = app_trace(app,
            "COREAPPTRACE version=1 event=level_user_item tick=%u generation=%" PRIu64
            " slot=%u entity=%u entity_generation=%u item=%u count=%u\n",
            tick, level->generation, i, current.index, current.generation,
            CORE_APP_FLOW_ITEM, items);
        if (result != BREAK_RUNTIME_OK) return result;
        level->level_user_items[i] = items;
    }
    return BREAK_RUNTIME_OK;
}

static u32 app_level_user_view_bits(f32 value) {
    u32 bits = 0u;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/* Gathers this tick's intents from the network hook or the replay log,
 * applies them and records exactly the ones the table kept. */
static BreakRuntimeError app_tick_level_users(CoreApp *app, u32 tick) {
    CoreLevel *level = app->level;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    u32 count = 0u;
    if (app->level_users_from_network) {
        const CoreAppNetworkHooks *hooks = app->config.network_hooks;
        count = hooks->level_user_intents(hooks->user, tick, intents, CORE_APP_LEVEL_USERS_MAX);
        if (count > CORE_APP_LEVEL_USERS_MAX) count = CORE_APP_LEVEL_USERS_MAX;
    } else if (app->level_users_replaying) {
        /* Entries are consumed in log order. An entry behind the current
         * (generation, tick) means the run does not match the log: fail
         * instead of silently dropping inputs the record contains. */
        for (;;) {
            const CoreAppLevelUserLogEntry *entry;
            bool has_entry = false;
            if (!app->level_users_replay_pending_valid) {
                if (core_app_level_user_log_stream_next(&app->level_users_replay,
                                                        &app->level_users_replay_pending,
                                                        &has_entry) != CORE_APP_SCENARIO_OK) {
                    return BREAK_RUNTIME_FAILED;
                }
                if (!has_entry) break;
                app->level_users_replay_pending_valid = true;
            }
            entry = &app->level_users_replay_pending;
            if (entry->generation > level->generation ||
                (entry->generation == level->generation && entry->tick > tick)) {
                break;
            }
            if (entry->generation < level->generation ||
                (entry->generation == level->generation && entry->tick < tick)) {
                return BREAK_RUNTIME_FAILED;
            }
            if (count < CORE_APP_LEVEL_USERS_MAX) intents[count++] = entry->intent;
            app->level_users_replay_pending_valid = false;
        }
    } else {
        return BREAK_RUNTIME_OK;
    }
    CoreAppLevelUserEvents *events = &level->level_user_events;
    BreakRuntimeError result = core_app_level_users_apply(&level->level_users, level->physics,
                                                          intents, count, events);
    if (result != BREAK_RUNTIME_OK) return result;
    result = app_level_users_vehicle(app, tick, events);
    if (result != BREAK_RUNTIME_OK) return result;
    result = app_sync_level_user_actors(app, tick);
    if (result != BREAK_RUNTIME_OK) return result;
    if (app->level_users_record) {
        bool written = true;
        for (u32 i = 0u; i < events->applied_count; ++i) {
            const CoreAppLevelUserIntent *intent = &events->applied[i];
            if (fprintf(app->level_users_record,
                        "%" PRIu64 " %u %u %" PRIu64 " %u %d %d %u %u %u %u %u\n",
                        level->generation, tick, intent->slot, intent->session,
                        (intent->flags & CORE_APP_LEVEL_USER_HAS_INPUT) != 0u ? 1u : 0u,
                        (int)intent->ax, (int)intent->ay, (unsigned)intent->buttons,
                        (unsigned)intent->view_flags,
                        (unsigned)app_level_user_view_bits(intent->view_direction[0]),
                        (unsigned)app_level_user_view_bits(intent->view_direction[1]),
                        (unsigned)app_level_user_view_bits(intent->view_direction[2])) < 0) {
                written = false;
            }
        }
        if (!written || fflush(app->level_users_record) != 0) return BREAK_RUNTIME_FAILED;
    }
    for (u32 i = 0u; i < events->leave_count; ++i) {
        result = app_trace(app,
            "COREAPPTRACE version=1 event=level_user_leave tick=%u generation=%" PRIu64
            " slot=%u\n", tick, level->generation, events->leaves[i].slot);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    for (u32 i = 0u; i < events->join_count; ++i) {
        const CoreAppLevelUserState *join = &events->joins[i];
            result = app_trace(app,
            "COREAPPTRACE version=1 event=level_user_join tick=%u generation=%" PRIu64
            " slot=%u x=%.9g y=%.9g z=%.9g\n", tick, level->generation, join->slot,
            (double)join->x, (double)join->y, (double)join->z);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_trace_level_users(CoreApp *app, u32 tick) {
    const CoreLevel *level = app->level;
    const CoreAppLevelUserEvents *events = &level->level_user_events;
    if (!app->level_users_from_network && !app->level_users_replaying) return BREAK_RUNTIME_OK;
    for (u32 i = 0u; i < events->state_count; ++i) {
        const CoreAppLevelUserState *state = &events->states[i];
        BreakRuntimeError result = app_trace(app,
            "COREAPPTRACE version=1 event=level_user tick=%u generation=%" PRIu64
            " slot=%u ax=%d ay=%d x=%.9g y=%.9g z=%.9g grounded=%u\n", tick,
            level->generation, state->slot, (int)events->stepped_ax[i],
            (int)events->stepped_ay[i], (double)state->x, (double)state->y, (double)state->z,
            (state->flags & CORE_APP_LEVEL_USER_GROUNDED) != 0u ? 1u : 0u);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_ensure_flow_movie(CoreApp *app) {
    if (app->movie) return BREAK_RUNTIME_OK;
    static const char empty_movie[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    char error[160];
    BreakRuntimeError result = core_app_movie_create(empty_movie, sizeof(empty_movie) - 1u,
                                                     &app->movie, error, sizeof(error));
    if (result != BREAK_RUNTIME_OK) {
        fprintf(stderr, "core_app: camera flow: %s\n", error[0] ? error : "creation failed");
        return result;
    }
    MovieCharacterHooks animation_hooks;
    memset(&animation_hooks, 0, sizeof(animation_hooks));
    animation_hooks.user = app;
    animation_hooks.driven_motion = app_movie_animation_driven_motion;
    animation_hooks.start = app_movie_animation_start;
    animation_hooks.duration = app_movie_animation_duration;
    animation_hooks.seek = app_movie_animation_seek;
    animation_hooks.stop = app_movie_animation_stop;
    core_app_movie_set_character_hooks(app->movie, &animation_hooks);
    core_app_movie_set_script_hooks(app->movie, app, app_movie_set_global, app_movie_set_in_table);
    app_movie_material_hooks(app);
    if (app->config.cvars) {
        app->movie_cvars = app->config.cvars;
        core_app_movie_set_cvar_hooks(app->movie, app, app_movie_get_cvar, app_movie_set_cvar);
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError app_sync_camera_flow(CoreApp *app) {
    if (!break_flow_runtime_has_camera(app->level->flow)) {
        app->level->camera_flow_active = false;
        if (app->movie) core_app_movie_clear_system_camera(app->movie);
        return BREAK_RUNTIME_OK;
    }
    BreakRuntimeError result = app_ensure_flow_movie(app);
    if (result != BREAK_RUNTIME_OK) return result;
    MovieCameraFlowCamera camera;
    result = core_app_movie_get_system_camera(app->movie, &camera);
    if (result != BREAK_RUNTIME_OK) return result;
    return break_flow_runtime_set_camera_host(app->level->flow, app->level->user, &camera) ==
            BREAK_FLOW_OK ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED;
}

static BreakRuntimeError app_apply_camera_flow(CoreApp *app, u32 tick) {
    if (!break_flow_runtime_has_camera(app->level->flow) || !app->movie) {
        return BREAK_RUNTIME_OK;
    }
    const MovieCameraFlowHost *host = break_flow_runtime_camera_host(app->level->flow);
    if (!host) return BREAK_RUNTIME_FAILED;
    if (host->apply_count > 0u) app->level->camera_flow_active = true;
    BreakRuntimeError result = BREAK_RUNTIME_OK;
    if (app->level->camera_flow_active) {
        result = core_app_movie_set_system_camera(app->movie, &host->camera);
    }
    if (result != BREAK_RUNTIME_OK) return result;
    return app_trace(app,
        "COREAPPTRACE version=1 event=camera_flow tick=%u pos=%.9g,%.9g,%.9g"
        " dir=%.9g,%.9g,%.9g ypr=%.9g,%.9g,%.9g applied=%u\n", tick,
        (double)host->camera.position.x, (double)host->camera.position.y,
        (double)host->camera.position.z, (double)host->camera.direction.x,
        (double)host->camera.direction.y, (double)host->camera.direction.z,
        (double)host->camera.ypr.x, (double)host->camera.ypr.y,
        (double)host->camera.ypr.z, app->level->camera_flow_active ? 1u : 0u);
}

static BreakRuntimeError app_sync_view_shake(CoreApp *app) {
    MovieViewShakeNodeHost host;
    MovieViewSystem *views;
    if (!app->movie) return BREAK_RUNTIME_OK;
    views = core_app_movie_view_system(app->movie);
    memset(&host, 0, sizeof(host));
    host.has_client_actor = true;
    host.in_vehicle = app_local_drives(app->level);
    host.active_view = movie_view_system_active_view_id(views);
    return break_flow_runtime_set_view_shake_host(app->level->flow, views, app->level->user,
                                                  &host,
                                                  core_app_movie_user_view_id(app->movie)) ==
            BREAK_FLOW_OK
        ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED;
}

static BreakRuntimeError app_tick_level(CoreApp *app, u32 tick,
                                        const CoreAppInputFrame *frame) {
    CoreLevel *level = app->level;
    if (level->environment_shake_enabled != 0u && !level->environment_shake_from_level &&
        !app->movie) {
        BreakRuntimeError result = app_ensure_flow_movie(app);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    BreakRuntimeError result = app_start_movie(app);
    if (result == BREAK_RUNTIME_OK) result = app_sync_world_volume(app);
    if (result != BREAK_RUNTIME_OK) return result;
    level->triggers_disabled = (app_movie_flags(app) & MOVIE_SEQUENCE_NO_TRIGGERS) != 0;
    level->ai_ignores_user = (app_movie_flags(app) & MOVIE_SEQUENCE_NO_CONTROLLED_ACTOR) != 0;
    break_kernel_tick(level->actor_runtime, CORE_APP_FIXED_DT);
    result = app_sync_camera_flow(app);
    if (result == BREAK_RUNTIME_OK) result = app_sync_view_shake(app);
    if (result != BREAK_RUNTIME_OK) return result;
    BreakFlowError flow = break_flow_runtime_tick(level->flow);
    if (flow != BREAK_FLOW_OK) {
        result = app_trace(app,
            "COREAPPTRACE version=1 event=flow kind=tick_failed generation=%" PRIu64
            " tick=%u status=%u\n", level->generation, tick, (unsigned)flow);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    result = app_apply_camera_flow(app, tick);
    if (result != BREAK_RUNTIME_OK) return result;
    u32 items = 0u;
    if (break_kernel_inventory_count(level->actor_runtime, level->user,
                                   CORE_APP_FLOW_ITEM, &items) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    if (items != level->user_items) {
        bool gained = items > level->user_items;
        level->user_items = items;
        if (gained) {
            /* A pick-up plays the item sound once where the user stands. */
            Vec3 at = vec3(0.0f, 0.0f, 0.0f);
            result = core_app_simulation_user_position(level->simulation, &at);
            if (result != BREAK_RUNTIME_OK) return result;
            result = core_app_audio_enqueue_sound(&app->audio, CORE_APP_AUDIO_PLAY_3D,
                                                  level->generation,
                                                  CORE_APP_AUDIO_SOUND_ITEM, at);
            if (result != BREAK_RUNTIME_OK) return result;
            level->item_sound_live = true;
        }
        result = app_trace(app,
            "COREAPPTRACE version=1 event=item generation=%" PRIu64
            " tick=%u entity=%u item=%u count=%u\n", level->generation, tick,
            level->user.index, CORE_APP_FLOW_ITEM, items);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    result = app_trace_level_user_items(app, tick);
    if (result != BREAK_RUNTIME_OK) return result;
    result = app_tick_vehicle(app, tick, frame);
    if (result != BREAK_RUNTIME_OK) return result;
    if (!app_local_drives(level)) {
        result = core_app_simulation_tick(level->simulation, frame);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    result = app_tick_level_users(app, tick);
    if (result != BREAK_RUNTIME_OK) return result;
    /* A cut scene with NO_AI holds the AI update (the reference
     * BeginCutScene sets ai_systemupdate 0); the Chaser keeps its place. */
    if (app_movie_flags(app) & MOVIE_SEQUENCE_NO_AI) {
        result = app_trace_chaser(app, tick);
    } else {
        result = app_tick_chaser(app, tick);
    }
    if (result == BREAK_RUNTIME_OK) result = app_tick_movie(app, tick);
    if (result == BREAK_RUNTIME_OK) result = app_sync_world_volume(app);
    if (result != BREAK_RUNTIME_OK) return result;
    physics_step(level->physics, CORE_APP_FIXED_DT);
    {
        RigidBody *chassis = physics_body_resolve(level->physics, level->vehicle.chassis);
        if (!chassis) return BREAK_RUNTIME_STALE;
        if (app_local_drives(level)) {
            result = core_app_simulation_place_user(level->simulation, chassis->position);
            if (result != BREAK_RUNTIME_OK) return result;
        } else if (level->vehicle_remote_driver != 0u) {
            CoreAppLevelUserSlot *driver =
                &level->level_users.slots[level->vehicle_remote_driver - 1u];
            driver->character.position = chassis->position;
            driver->character.velocity = vec3(0.0f, 0.0f, 0.0f);
        }
        u32 grounded = 0u;
        for (u32 wheel = 0u; wheel < 4u; ++wheel) {
            if (level->vehicle.wheels[wheel].grounded) grounded++;
        }
        result = app_trace(app,
            "COREAPPTRACE version=1 event=vehicle tick=%u generation=%" PRIu64
            " occupied=%u throttle=%.9g grounded=%u x=%.9g z=%.9g\n", tick,
            level->generation, level->vehicle.occupied ? 1u : 0u,
            (double)level->vehicle.control.throttle, grounded,
            (double)chassis->position.e[0], (double)chassis->position.e[2]);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (app->level_users_from_network || app->level_users_replaying) {
        result = app_sync_level_user_actors(app, tick);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    result = app_tick_ragdoll(app, tick, frame);
    if (result != BREAK_RUNTIME_OK) return result;
    BreakKernelError area = break_kernel_area_tick(level->actor_runtime);
    if (area != BREAK_KERNEL_OK && area != BREAK_KERNEL_OVERLOAD) return BREAK_RUNTIME_FAILED;
    result = app_trace_level_user_areas(app, tick);
    if (result != BREAK_RUNTIME_OK) return result;
    Vec3 position;
    result = core_app_simulation_user_position(level->simulation, &position);
    if (result != BREAK_RUNTIME_OK) return result;
    if (!app->movie && level->environment_shake_enabled != 0u &&
        level->environment_shake_from_level &&
        movie_environment_shake_in_range(&level->environment_shake,
            (MovieVec3){position.e[0], position.e[1], position.e[2]})) {
        result = app_ensure_flow_movie(app);
        if (result == BREAK_RUNTIME_OK) result = app_start_movie(app);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (app->movie && level->environment_shake_enabled != 0u) {
        MovieEnvironmentShake shake = level->environment_shake;
        MovieViewSystem *views = core_app_movie_view_system(app->movie);
        MovieView *view = movie_view_system_view(views, core_app_movie_user_view_id(app->movie));
        if (view) {
            (void)movie_environment_shake_update(&shake, views, view->entity_id,
                (MovieVec3){position.e[0], position.e[1], position.e[2]});
        }
    }
    result = app_trace(app,
        "COREAPPTRACE version=1 event=user tick=%u generation=%" PRIu64
        " x=%.9g y=%.9g z=%.9g\n", tick, level->generation,
        (double)position.e[0], (double)position.e[1], (double)position.e[2]);
    if (result != BREAK_RUNTIME_OK) return result;
    result = app_trace_level_users(app, tick);
    if (result != BREAK_RUNTIME_OK) return result;
    f32 speed = 0.0f;
    if (level->previous_user_position_valid) {
        f32 dx = position.e[0] - level->previous_user_position.e[0];
        f32 dz = position.e[2] - level->previous_user_position.e[2];
        speed = sqrtf(dx * dx + dz * dz) / CORE_APP_FIXED_DT;
    }
    level->previous_user_position = position;
    level->previous_user_position_valid = true;
    if (!level->movie_animation_active) anim_loco1d_apply(&level->loco, &level->locomotion, speed);
    f32 walk_weight = 0.0f;
    f32 run_weight = 0.0f;
    for (u32 layer = 0u; layer < 2u; layer++) {
        if (level->locomotion.layers[layer].clip_index == 0u) {
            walk_weight = level->locomotion.layers[layer].weight;
        } else if (level->locomotion.layers[layer].clip_index == 1u) {
            run_weight = level->locomotion.layers[layer].weight;
        }
    }
    /* Legacy locomotion used to share one clip, so its walk/run indices need
     * a stable remapping. Movie tracks instead keep the clip selected by name. */
    if (!level->movie_animation_active) {
        for (u32 layer = 0u; layer < 2u; ++layer) {
            level->locomotion.layers[layer].clip_index = 0u;
        }
    }
    anim_blend_evaluate(&level->locomotion, CORE_APP_FIXED_DT, level->animations, 2u);
    result = app_trace(app,
        "COREAPPTRACE version=1 event=loco tick=%u generation=%" PRIu64
        " speed=%.9g walk_weight=%.9g run_weight=%.9g px=%.9g py=%.9g pz=%.9g qy=%.9g sx=%.9g fade=%u\n",
        tick, level->generation, (double)speed, (double)walk_weight, (double)run_weight,
        (double)level->locomotion.local_positions[0].e[0],
        (double)level->locomotion.local_positions[0].e[1],
        (double)level->locomotion.local_positions[0].e[2],
        (double)level->locomotion.local_rotations[1].e[1],
        (double)level->locomotion.local_scales[2].e[0],
        level->locomotion.crossfade.active ? 1u : 0u);
    if (result != BREAK_RUNTIME_OK) return result;
    {
        f32 weights[1] = {0.0f};
        f32 time = (f32)tick * CORE_APP_FIXED_DT;
        if (time > 1.0f) time = 1.0f;
        if (!anim_facial_evaluate(&level->facial, &level->face_morphs, "lift", time,
                                  weights, 1u)) {
            return BREAK_RUNTIME_FAILED;
        }
        if (!anim_morph_evaluate_skinned(&level->face_morphs, level->face_bind, weights, 1u,
                                         level->face_morphed, sizeof(level->face_morphed))) {
            return BREAK_RUNTIME_FAILED;
        }
        Mat4 skin = mat4_identity();
        skin.e[3][0] = 3.0f;
        if (!lod_skin_positions((const f32 *)level->face_morphed, 1u, &skin, 1u,
                                level->face_skinned)) {
            return BREAK_RUNTIME_FAILED;
        }
        result = app_trace(app,
            "COREAPPTRACE version=1 event=facial tick=%u generation=%" PRIu64
            " x=%.9g y=%.9g\n", tick, level->generation,
            (double)level->face_skinned[0], (double)level->face_skinned[1]);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (level->sound_live) {
        result = core_app_audio_enqueue_at(&app->audio, CORE_APP_AUDIO_POSITION,
                                           level->generation, level->chaser_position);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    while (level->pending_area_enters > 0u) {
        level->pending_area_enters--;
        if (!level->sound_live) {
            /* The first Area enter starts one source on the chaser; later
             * ticks move it and the level's unload STOP ends it. */
            result = core_app_audio_enqueue_at(&app->audio, CORE_APP_AUDIO_PLAY_3D,
                                               level->generation, level->chaser_position);
            if (result != BREAK_RUNTIME_OK) return result;
            level->sound_live = true;
        }
        flow = break_flow_runtime_post(level->flow, CORE_APP_AREA_FLOW_EVENT,
                                       level->user, 1.0f);
        if (flow == BREAK_FLOW_OK) {
            result = app_trace(app,
                "COREAPPTRACE version=1 event=flow kind=post key=%u generation=%" PRIu64
                " tick=%u\n", CORE_APP_AREA_FLOW_EVENT, level->generation, tick);
        } else {
            result = app_trace(app,
                "COREAPPTRACE version=1 event=flow kind=post_failed key=%u generation=%" PRIu64
                " tick=%u status=%u\n", CORE_APP_AREA_FLOW_EVENT, level->generation,
                tick, (unsigned)flow);
        }
        if (result != BREAK_RUNTIME_OK) return result;
        BreakRuntimeError request = core_app_input_request_area_haptic(
            app->input, CORE_APP_HAPTIC_PAD, CORE_APP_HAPTIC_STRENGTH,
            CORE_APP_HAPTIC_STRENGTH, CORE_APP_HAPTIC_DURATION_MS);
        if (request == BREAK_RUNTIME_INVALID) return request;
        CoreAppInputFrame after;
        result = core_app_input_frame(app->input, &after);
        if (result != BREAK_RUNTIME_OK) return result;
        result = app_trace(app,
            "COREAPPTRACE version=1 event=haptic area=%u generation=%" PRIu64
            " tick=%u status=%s request=%" PRIu64 "\n", level->trigger_area,
            level->generation, tick, app_input_status_name(after.haptic_status),
            after.haptic_request_id);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    BreakKernelLuaActorStats user_stats;
    BreakKernelLuaActorStats chaser_stats;
    if (break_kernel_lua_actor_stats(level->adapter, level->user, &user_stats) !=
            BREAK_LUA_OK ||
        break_kernel_lua_actor_stats(level->adapter, level->chaser, &chaser_stats) !=
            BREAK_LUA_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    return app_trace(app,
        "COREAPPTRACE version=1 event=actors tick=%u generation=%" PRIu64
        " user_ticks=%" PRIu64 " user_failures=%" PRIu64
        " chaser_ticks=%" PRIu64 " chaser_failures=%" PRIu64
        " items=%u flow_pending=%u\n", tick, level->generation,
        user_stats.ticks, user_stats.failures, chaser_stats.ticks,
        chaser_stats.failures, level->user_items,
        break_flow_runtime_pending_count(level->flow));
}

static void app_rollback(CoreApp *app) {
    if (app->coordinator &&
        break_runtime_coordinator_state(app->coordinator) != BREAK_RUNTIME_STOPPED) {
        (void)break_runtime_coordinator_fail(app->coordinator, BREAK_RUNTIME_FAILED);
    }
    if (app->network_live) {
        const CoreAppNetworkHooks *hooks = app->config.network_hooks;
#if defined(CORE_APP_NET_TRANSPORT) && CORE_APP_NET_TRANSPORT
        if (app->network_world) {
            if (hooks->destroy(hooks->user) == BREAK_RUNTIME_OK) {
                app->network_live = false;
                app->network_world = false;
            }
        } else
#endif
        {
            (void)hooks->stop_admission(hooks->user);
            (void)hooks->stop_producers(hooks->user);
            (void)hooks->drain(hooks->user);
            (void)hooks->destroy(hooks->user);
            app->network_live = false;
        }
    }
    if (!app->network_live) app_network_close_events(app);
    if (app->voice.live) {
        (void)app_voice_stop_producers_cb(app);
        (void)app_voice_drain_cb(app);
        (void)app_voice_join_cb(app);
    }
    if (app->audio_live) {
        (void)core_app_audio_stop_admission(&app->audio);
        (void)core_app_audio_stop_producers(&app->audio);
        (void)core_app_audio_close_queues(&app->audio);
        (void)app_audio_drain(app, CORE_APP_AUDIO_QUEUE_CAPACITY);
        (void)core_app_audio_join(&app->audio);
        (void)core_app_audio_destroy(&app->audio);
        app->audio_live = false;
    }
    if (app->render_live) {
        (void)core_app_render_stop_admission(&app->render);
        (void)core_app_render_stop_producers(&app->render);
        (void)core_app_render_idle(&app->render);
        (void)core_app_render_destroy(&app->render);
        app->render_live = false;
    }
    if (app->level) {
        CoreLevel *level = app->level;
        app->level = NULL;
        u64 generation = level->generation;
        app_destroy_level(app, level);
        (void)app_trace(app,
            "COREAPPTRACE version=1 event=level_destroyed generation=%" PRIu64 "\n",
            generation);
    }
    if (app->retired_level) {
        CoreLevel *level = app->retired_level;
        app->retired_level = NULL;
        u64 generation = level->generation;
        app_destroy_level(app, level);
        (void)app_trace(app,
            "COREAPPTRACE version=1 event=level_destroyed generation=%" PRIu64 "\n",
            generation);
    }
    /* Levels release their device meshes, so the device must outlive them. */
    if (app->gpu.live) {
        (void)core_app_gpu_destroy(&app->gpu);
    }
    (void)core_app_stop_io(app);
    if (app->vfs && !app->io_running) {
        vfs_destroy(app->vfs);
        app->vfs = NULL;
        app->level_root_mount = 0u;
    }
    (void)app_trace(app, "COREAPPTRACE version=1 event=runtime_failed\n");
}

BreakRuntimeError core_app_run(const CoreAppConfig *config, int *out_exit_code) {
    if (!out_exit_code) return BREAK_RUNTIME_INVALID;
    *out_exit_code = 2;
    if (!config) return BREAK_RUNTIME_INVALID;
    bool gpu_lane = config->render_mode == CORE_APP_RENDER_VULKAN ||
                    config->render_mode == CORE_APP_RENDER_OPENGL ||
                    config->render_mode == CORE_APP_RENDER_AUTO;
    if ((config->render_mode != CORE_APP_RENDER_RECORD && !gpu_lane) || !config->fixed_step ||
        (config->audio_mode != CORE_APP_AUDIO_RECORD &&
         config->audio_mode != CORE_APP_AUDIO_NULL &&
         config->audio_mode != CORE_APP_AUDIO_DEVICE) ||
        (config->diagnostics && !config->diagnostics->publish) ||
        (config->network &&
         (!config->network_hooks || !config->network_hooks->start ||
          !config->network_hooks->tick || !config->network_hooks->stop_admission ||
          !config->network_hooks->stop_producers || !config->network_hooks->drain ||
          !config->network_hooks->destroy)) ||
        (config->combat &&
         (!config->network || !config->network_hooks ||
          !config->network_hooks->combat_bind || !config->network_hooks->combat_unbind)) ||
        (config->network_hooks &&
         ((config->network_hooks->prediction_context == NULL) !=
          (config->network_hooks->prediction_context_unbind == NULL))) ||
        !config->asset_root ||
        !config->scenario_path || !config->trace_path ||
        (config->screenshot_path && !gpu_lane) ||
        (config->checkpoint_dir && config->checkpoint_dir[0] == '\0') ||
        (config->level_users_record_path &&
         (!config->network || !config->network_hooks ||
          !config->network_hooks->level_user_intents ||
          !config->network_hooks->level_user_states)) ||
        (config->level_users_replay_path && config->network)) {
        fprintf(stderr, "core_app: stage=config unsupported lifecycle configuration\n");
        return BREAK_RUNTIME_FAILED;
    }
    CoreApp *app = (CoreApp *)calloc(1u, sizeof(*app));
    if (!app) return BREAK_RUNTIME_OOM;
    app->config = *config;
    app->next_generation = 1u;
    const char *stage = "scenario";
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;

    app->trace = fopen(config->trace_path, "wb");
    if (!app->trace) goto finished;
    app->events = break_system_event_dispatcher_create();
    if (!app->events ||
        break_system_event_add_listener(app->events, app_log_system_event, NULL) == 0u) {
        stage = "events";
        result = BREAK_RUNTIME_OOM;
        goto finished;
    }
    if (core_app_scenario_load(config->scenario_path, &app->scenario) !=
            CORE_APP_SCENARIO_OK ||
        !app_scenario_supported(&app->scenario, config->checkpoint_dir != NULL)) {
        result = BREAK_RUNTIME_FAILED;
        goto finished;
    }
    app->input = core_app_input_create();
    if (!app->input) {
        result = BREAK_RUNTIME_OOM;
        goto finished;
    }
    /* Before the level-user record is opened: a bad bindings file must not
     * truncate an existing record. */
    stage = "input_bindings";
    if (config->input_bindings_path) {
        app->input_bindings = (InputBindings *)calloc(1u, sizeof(*app->input_bindings));
        if (!app->input_bindings) {
            result = BREAK_RUNTIME_OOM;
            goto finished;
        }
        InputBindings *loaded_bindings = app->input_bindings;
        const char *bindings_err = NULL;
        u32 bindings_line = 0u;
        if (!input_bindings_load_file(config->input_bindings_path, loaded_bindings, &bindings_err,
                                      &bindings_line)) {
            fprintf(stderr, "core_app: --input-bindings %s: %s",
                    config->input_bindings_path, bindings_err ? bindings_err : "invalid");
            if (bindings_line) fprintf(stderr, " (line %u)", bindings_line);
            fputc('\n', stderr);
            result = BREAK_RUNTIME_FAILED;
            goto finished;
        }
        const char *unknown_action = core_app_simulation_unknown_action(loaded_bindings);
        if (unknown_action) {
            fprintf(stderr, "core_app: --input-bindings %s: unknown action '%s'\n",
                    config->input_bindings_path, unknown_action);
            result = BREAK_RUNTIME_FAILED;
            goto finished;
        }
    }

    if (config->movie_path || config->environment_shake) {
        static const char empty_movie[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
        u8 *movie_bytes = NULL;
        usize movie_size = 0u;
        char movie_error[160];
        stage = "movie";
        if (config->movie_path &&
            !app_read_file(config->movie_path, CORE_APP_TEXT_FILE_MAX_BYTES, &movie_bytes,
                           &movie_size)) {
            fprintf(stderr, "core_app: --movie %s: cannot read\n", config->movie_path);
            result = BREAK_RUNTIME_FAILED;
            goto finished;
        }
        result = core_app_movie_create(config->movie_path ? (const void *)movie_bytes
                                                         : (const void *)empty_movie,
                                       config->movie_path ? movie_size : sizeof(empty_movie) - 1u,
                                       &app->movie, movie_error,
                                       sizeof(movie_error));
        if (result == BREAK_RUNTIME_OK) {
            MovieCharacterHooks animation_hooks;
            memset(&animation_hooks, 0, sizeof(animation_hooks));
            animation_hooks.user = app;
            animation_hooks.driven_motion = app_movie_animation_driven_motion;
            animation_hooks.start = app_movie_animation_start;
            animation_hooks.duration = app_movie_animation_duration;
            animation_hooks.seek = app_movie_animation_seek;
            animation_hooks.stop = app_movie_animation_stop;
            core_app_movie_set_character_hooks(app->movie, &animation_hooks);
            core_app_movie_set_script_hooks(app->movie, app, app_movie_set_global,
                                            app_movie_set_in_table);
            app_movie_material_hooks(app);
        }
        if (result == BREAK_RUNTIME_OK && config->cvars) {
            app->movie_cvars = config->cvars;
            core_app_movie_set_cvar_hooks(app->movie, app, app_movie_get_cvar,
                                          app_movie_set_cvar);
        }
        free(movie_bytes);
        for (u32 e = 0u; e < app->scenario.event_count; ++e) {
            if (app->scenario.events[e].kind == CORE_APP_SCENARIO_MOVIE_PLAY) {
                app->movie_waits_for_play = true;
            }
        }
        if (result != BREAK_RUNTIME_OK) {
            fprintf(stderr, "core_app: %s: %s\n",
                    config->movie_path ? config->movie_path : "--environment-shake",
                    movie_error[0] ? movie_error : "creation failed");
            goto finished;
        }
    }

    if (config->level_users_replay_path) {
        stage = "level_users_replay";
        if (core_app_level_user_log_stream_open(config->level_users_replay_path,
                                                &app->level_users_replay) != CORE_APP_SCENARIO_OK) {
            (void)app_trace(app,
                "COREAPPTRACE version=1 event=level_users result=rejected stage=replay\n");
            result = BREAK_RUNTIME_FAILED;
            goto finished;
        }
        app->level_users_replaying = true;
    }
    if (config->level_users_record_path) {
        stage = "level_users_record";
        app->level_users_record = fopen(config->level_users_record_path, "wb");
        if (!app->level_users_record ||
            fputs("core-app-level-users 1\n", app->level_users_record) < 0 ||
            fflush(app->level_users_record) != 0) {
            (void)app_trace(app,
                "COREAPPTRACE version=1 event=level_users result=rejected stage=record\n");
            result = BREAK_RUNTIME_FAILED;
            goto finished;
        }
    }

    stage = "io";
    app->vfs = vfs_create();
    if (!app->vfs) goto finished;
    if (config->vfs_access_log_path) {
        app->vfs_access = vfs_access_list_create();
        if (!app->vfs_access) {
            result = BREAK_RUNTIME_OOM;
            goto finished;
        }
        vfs_set_access_log(app->vfs, vfs_access_list_record, app->vfs_access);
    }
    BreakRuntimeIoConfig io_config;
    memset(&io_config, 0, sizeof(io_config));
    io_config.vfs = app->vfs;
    io_config.worker_count = 1u;
    io_config.request_capacity = 4u;
    result = app_io_open_notices(app);
    if (result != BREAK_RUNTIME_OK) goto finished;
    result = break_runtime_io_init(&io_config);
    if (result != BREAK_RUNTIME_OK) goto finished;
    app->io_running = true;

    stage = "render_start";
    result = core_app_render_start(&app->render, app->trace);
    if (result != BREAK_RUNTIME_OK) goto finished;
    app->render_live = true;
    app->screenshot_path = config->screenshot_path;
    if (gpu_lane) {
        CoreAppGpuConfig gpu_config;
        memset(&gpu_config, 0, sizeof(gpu_config));
        gpu_config.backend = config->render_mode == CORE_APP_RENDER_VULKAN ? CORE_APP_GPU_VULKAN
                             : config->render_mode == CORE_APP_RENDER_OPENGL ? CORE_APP_GPU_OPENGL
                                                                             : CORE_APP_GPU_AUTO;
        gpu_config.width = 640u;
        gpu_config.height = 480u;
        gpu_config.require_device = config->require_device;
        stage = "gpu_start";
        result = core_app_gpu_create(&app->gpu, &gpu_config, app->trace);
        if (result == BREAK_RUNTIME_UNAVAILABLE) {
            (void)app_trace(app,
                "COREAPPTRACE version=1 event=gpu result=unavailable backend=%s\n",
                gpu_config.backend == CORE_APP_GPU_VULKAN   ? "vulkan"
                : gpu_config.backend == CORE_APP_GPU_OPENGL ? "opengl"
                                                            : "auto");
            goto finished;
        }
        if (result != BREAK_RUNTIME_OK) goto finished;
        (void)app_trace(app,
            "COREAPPTRACE version=1 event=gpu result=ready backend=%s device=%s"
            " width=%u height=%u\n",
            app->gpu.backend_name, app->gpu.device_name, app->gpu.width, app->gpu.height);
    }
    stage = "audio_start";
    if (config->audio_mode == CORE_APP_AUDIO_NULL) {
        result = core_app_audio_start_null(&app->audio);
    } else if (config->audio_mode == CORE_APP_AUDIO_DEVICE) {
        result = core_app_audio_start_device_named(&app->audio, app->trace,
                                                   config->require_device, config->asset_root,
                                                   AUDIO_BACKEND_DEFAULT,
                                                   config->audio_device_name);
        if (result == BREAK_RUNTIME_UNAVAILABLE && !config->require_device) {
            result = BREAK_RUNTIME_OK;
        }
    } else {
        result = core_app_audio_start(&app->audio, app->trace);
    }
    if (result != BREAK_RUNTIME_OK) goto finished;
    app->audio_live = true;
    stage = "voice_start";
    result = app_voice_start(app);
    if (result != BREAK_RUNTIME_OK) goto finished;
    if (config->network) {
        stage = "network_start";
        result = app_network_open_events(app);
        if (result == BREAK_RUNTIME_OK)
            result = config->network_hooks->start(config->network_hooks->user, app->trace);
        if (result != BREAK_RUNTIME_OK) goto finished;
        app->network_live = true;
    }
    stage = "coordinator";
    result = app_register_subsystems(app);
    if (result != BREAK_RUNTIME_OK) goto finished;
    result = break_runtime_coordinator_start(app->coordinator);
    if (result != BREAK_RUNTIME_OK) goto finished;
    result = app_trace(app, "COREAPPTRACE version=1 event=runtime_running\n");
    if (result != BREAK_RUNTIME_OK) goto finished;
    result = app_trace_memory(app, "start");
    if (result != BREAK_RUNTIME_OK) goto finished;
    app_diagnostics_publish(app);

    bool ended = false;
    u32 event_index = 0u;
    for (u32 tick = 1u; !ended; ++tick) {
        if (config->max_frames != 0u && tick > config->max_frames) {
            ended = true;
            break;
        }
        app_io_drain_notices(app);
        stage = "input";
        result = core_app_input_begin_tick(app->input, tick,
                                           (u64)tick * CORE_APP_FIXED_DT_NS / 1000000u);
        if (result != BREAK_RUNTIME_OK) goto finished;
        bool quit = false;
        while (event_index < app->scenario.event_count &&
               app->scenario.events[event_index].tick == tick) {
            const CoreAppScenarioEvent *event = &app->scenario.events[event_index++];
            if (event->kind == CORE_APP_SCENARIO_KEY ||
                event->kind == CORE_APP_SCENARIO_TOUCH ||
                event->kind == CORE_APP_SCENARIO_PAD ||
                event->kind == CORE_APP_SCENARIO_PAD_BUTTON ||
                event->kind == CORE_APP_SCENARIO_MOUSE_MOVE) {
                stage = "input";
                result = core_app_input_apply(app->input, event);
                if (result != BREAK_RUNTIME_OK) goto finished;
            } else if (event->kind == CORE_APP_SCENARIO_LEVEL) {
                const char *asset_root = event->path[0] != '\0'
                    ? event->path : config->asset_root;
                bool had_level = app->level != NULL;
                const char *load_stage = "bscn";
                bool committed = false;
                bool runtime_fatal = false;
                result = core_app_level_load(app, asset_root, &load_stage, &committed,
                                             &runtime_fatal);
                if (result == BREAK_RUNTIME_OK) app->level_asset_root = asset_root;
                if (result != BREAK_RUNTIME_OK) {
                    u64 generation = app->level ? app->level->generation : 0u;
                    if (committed || runtime_fatal) {
                        (void)app_trace(app,
                            "COREAPPTRACE version=1 event=runtime_fault stage=%s generation=%" PRIu64
                            "\n", load_stage, generation);
                        stage = load_stage;
                        goto finished;
                    }
                    (void)app_trace(app,
                        "COREAPPTRACE version=1 event=load_rejected generation=%" PRIu64
                        " stage=%s\n", generation, load_stage);
                    fprintf(stderr, "core_app: stage=%s level load rejected\n", load_stage);
                    if (!had_level) {
                        stage = load_stage;
                        goto finished;
                    }
                }
            } else if (event->kind == CORE_APP_SCENARIO_UNLOAD) {
                result = core_app_unload_level(app, true);
                if (result != BREAK_RUNTIME_OK) {
                    stage = "unload";
                    goto finished;
                }
            } else if (event->kind == CORE_APP_SCENARIO_SAVE ||
                       event->kind == CORE_APP_SCENARIO_LOAD) {
                bool save = event->kind == CORE_APP_SCENARIO_SAVE;
                stage = save ? "save" : "load";
                if (save && !app->level) {
                    result = app_trace(app,
                        "COREAPPTRACE version=1 event=%s_rejected tick=%u generation=0"
                        " stage=level\n", save ? "save" : "load", tick);
                } else {
                    result = save ? app_save_checkpoint(app, tick)
                                  : app_load_checkpoint(app, tick);
                }
                if (result != BREAK_RUNTIME_OK) goto finished;
            } else if (event->kind == CORE_APP_SCENARIO_SCREENSHOT) {
                if (app->gpu.live) {
                    app->screenshot_next = true;
                } else {
                    result = app_trace(app,
                        "COREAPPTRACE version=1 event=screenshot_rejected tick=%u"
                        " stage=device\n", tick);
                    if (result != BREAK_RUNTIME_OK) goto finished;
                }
            } else if (event->kind == CORE_APP_SCENARIO_AUDIO_DEVICE) {
                BreakRuntimeError requested =
                    core_app_audio_request_device(&app->audio, event->path);
                if (requested != BREAK_RUNTIME_OK) {
                    const char *reason = requested == BREAK_RUNTIME_OVERLOAD ? "overload"
                                       : requested == BREAK_RUNTIME_REJECTED ? "mode"
                                       : requested == BREAK_RUNTIME_CLOSED   ? "closed"
                                                                             : "invalid";
                    result = app_trace(app,
                        "COREAPPTRACE version=1 event=audio_device result=rejected tick=%u"
                        " reason=%s\n", tick, reason);
                    if (result != BREAK_RUNTIME_OK) goto finished;
                }
            } else if (event->kind == CORE_APP_SCENARIO_VOICE_CAPTURE_DEVICE) {
                result = app_voice_request_capture(app, tick, event->path);
                if (result != BREAK_RUNTIME_OK) goto finished;
            } else if (event->kind == CORE_APP_SCENARIO_MOVIE_PLAY ||
                       event->kind == CORE_APP_SCENARIO_MOVIE_STOP) {
                /* Without --movie there is nothing to play; the trace says so. */
                if (!app->movie || !app->config.movie_path) {
                    result = app_trace(app,
                        "COREAPPTRACE version=1 event=movie_rejected tick=%u reason=no_movie\n",
                        tick);
                } else if (event->kind == CORE_APP_SCENARIO_MOVIE_PLAY) {
                    app->movie_started = true;
                    result = core_app_movie_play(app->movie);
                    /* The PlaySequence node sets the blend parameters only
                     * when the sequence starts (its ports, 0 0 0 unless
                     * given). */
                    if (result == BREAK_RUNTIME_OK) {
                        core_app_movie_set_blend_params(app->movie,
                            event->movie_blend ? event->x : 0.0f,
                            event->movie_blend ? event->y : 0.0f,
                            event->movie_blend && event->key_down != 0);
                    }
                    if (result == BREAK_RUNTIME_FAILED) result = BREAK_RUNTIME_OK;
                } else {
                    app->movie_started = true;
                    result = core_app_movie_stop(app->movie);
                }
                if (result != BREAK_RUNTIME_OK) goto finished;
            } else if (event->kind == CORE_APP_SCENARIO_QUIT) {
                quit = true;
            } else {
                stage = "scenario";
                result = BREAK_RUNTIME_FAILED;
                goto finished;
            }
        }
        if (quit) {
            ended = true;
            break;
        }
        app->tick = tick;
        stage = "resource";
        result = app_io_drain(app);
        if (result != BREAK_RUNTIME_OK) goto finished;
        if (app->level) {
            CoreAppInputFrame input_frame;
            stage = "simulation";
            result = core_app_input_frame(app->input, &input_frame);
            if (result == BREAK_RUNTIME_OK) result = app_tick_level(app, tick, &input_frame);
            if (result != BREAK_RUNTIME_OK) goto finished;
            CoreAppRenderFrame frame = {tick, app->level->generation,
                                        app->level->render.resource_count};
            result = core_app_render_record_frame(&app->render, &frame);
            if (result == BREAK_RUNTIME_OK) result = app_publish_world(app, tick);
            if (result == BREAK_RUNTIME_OK) result = app_publish_skins(app, tick);
            if (result == BREAK_RUNTIME_OK && app->gpu.live) {
                const char *path = app->screenshot_next ? app->screenshot_path : NULL;
                MeshVertex skin_vertices[2][24];
                CoreAppSkinUpload skin_updates[2];
                for (u32 object = 2u; object <= 3u; ++object) {
                    if (!app_skin_vertices(app->level, object, skin_vertices[object - 2u])) {
                        result = BREAK_RUNTIME_FAILED;
                        goto finished;
                    }
                    skin_updates[object - 2u].object_id = object;
                    skin_updates[object - 2u].vertices = skin_vertices[object - 2u];
                    skin_updates[object - 2u].vertex_count = 24u;
                }
                CoreAppGpuFrame gpu_frame = {tick, app->level->generation,
                    skin_updates, 2u};
                /* The record snapshot carries record-only fake handles in the
                 * vegetation batches, so the GPU lane submits an object-only
                 * copy: every draw there has a real device mesh. */
                app->gpu_snapshot = app->level->world_snapshots[tick & 1u];
                app->gpu_snapshot.instance_count = 0u;
                app->gpu_snapshot.batch_count = 0u;
                /* The stream object has no device mesh: its geometry is built
                 * host-side and only its record handle is staged. Binding that
                 * fake handle on a real backend would draw garbage, so the GPU
                 * lane drops stream draws instead. */
                u32 kept = 0u;
                for (u32 i = 0u; i < app->gpu_snapshot.draw_count; ++i) {
                    if (app->gpu_snapshot.draws[i].stream) continue;
                    if (kept != i) app->gpu_snapshot.draws[kept] = app->gpu_snapshot.draws[i];
                    kept++;
                }
                app->gpu_snapshot.draw_count = kept;
                stage = "gpu";
                result = core_app_gpu_render(&app->gpu, &app->gpu_snapshot, path, &gpu_frame);
                app->screenshot_next = false;
                if (result != BREAK_RUNTIME_OK) goto finished;
            }
            if (result == BREAK_RUNTIME_OK) {
                /* The listener follows the user; the position does not enter
                 * the trace, so record runs stay byte-identical. */
                Vec3 listener = vec3(0.0f, 0.0f, 0.0f);
                result = core_app_simulation_user_position(app->level->simulation, &listener);
                if (result == BREAK_RUNTIME_OK) {
                    result = core_app_audio_enqueue_at(&app->audio, CORE_APP_AUDIO_LISTENER,
                                                       app->level->generation, listener);
                }
                if (result == BREAK_RUNTIME_OK) app_network_publish(app, tick, listener, &input_frame);
            }
            if (result == BREAK_RUNTIME_OK) {
                result = app_audio_drain(app, CORE_APP_AUDIO_QUEUE_CAPACITY);
            }
            if (result != BREAK_RUNTIME_OK) {
                stage = "frame";
                goto finished;
            }
        }
        result = app_voice_tick(app);
        if (result != BREAK_RUNTIME_OK) {
            stage = "voice";
            goto finished;
        }
        app_diagnostics_publish(app);
    }
    if (!ended) {
        stage = "scenario";
        goto finished;
    }
    app_event(app, BREAK_SYSTEM_EVENT_SHUTDOWN, 0u, 0u);
    result = break_runtime_coordinator_stop(app->coordinator);
    if (result != BREAK_RUNTIME_OK) {
        stage = "shutdown";
        goto finished;
    }
    if (app->gpu.live) {
        /* Levels own device meshes; release them before the device goes. */
        if (app->level) {
            CoreLevel *level = app->level;
            app->level = NULL;
            app_destroy_level(app, level);
        }
        stage = "gpu_stop";
        result = core_app_gpu_destroy(&app->gpu);
        if (result != BREAK_RUNTIME_OK) goto finished;
        (void)app_trace(app,
            "COREAPPTRACE version=1 event=gpu result=stopped frames=%" PRIu64
            " screenshots=%" PRIu64 "\n",
            app->gpu.frames_presented, app->gpu.screenshots_written);
    }
    result = app_trace_memory(app, "stop");
    if (result == BREAK_RUNTIME_OK && app->vfs_access)
        result = app_trace(app,
            "COREAPPTRACE version=1 event=vfs_access files=%u opens=%" PRIu64 " dropped=%u\n",
            vfs_access_list_count(app->vfs_access), vfs_access_list_total_opens(app->vfs_access),
            vfs_access_list_dropped(app->vfs_access));
    if (result == BREAK_RUNTIME_OK)
        result = app_trace(app, "COREAPPTRACE version=1 event=runtime_stopped\n");
    if (result != BREAK_RUNTIME_OK) {
        stage = "trace";
        goto finished;
    }
    *out_exit_code = 0;
    stage = NULL;

finished:
    if (*out_exit_code != 0) {
        if (stage) fprintf(stderr, "core_app: stage=%s runtime rollback\n", stage);
        app_rollback(app);
        if (result == BREAK_RUNTIME_UNAVAILABLE) {
            /* Exit 77 mirrors the autotools "skipped" convention: a facility
             * the run required (audio device or GPU device) is absent. That is
             * an environment fact, not a defect in this run, and it must never
             * be reported as a pass either. */
            *out_exit_code = 77;
            result = BREAK_RUNTIME_UNAVAILABLE;
        } else {
            result = BREAK_RUNTIME_FAILED;
        }
    } else {
        result = BREAK_RUNTIME_OK;
    }
    break_runtime_coordinator_destroy(app->coordinator);
    /* A live IO facade (a shutdown that timed out) may still publish: its
     * bus is then kept, like the facade itself. */
    if (!app->io_running) app_io_close_notices(app);
    /* A replay that never reached part of the log is not a successful
     * replay, even when every tick it ran matched. */
    if (result == BREAK_RUNTIME_OK && app->level_users_replaying) {
        CoreAppLevelUserLogEntry extra;
        bool has_entry = false;
        bool exhausted = !app->level_users_replay_pending_valid;
        if (exhausted &&
            (core_app_level_user_log_stream_next(&app->level_users_replay, &extra,
                                                 &has_entry) != CORE_APP_SCENARIO_OK ||
             has_entry)) {
            exhausted = false;
        }
        if (!exhausted) {
            (void)app_trace(app,
                "COREAPPTRACE version=1 event=level_users result=rejected stage=replay_incomplete\n");
            *out_exit_code = 2;
            result = BREAK_RUNTIME_FAILED;
        }
    }
    if (app->trace) fclose(app->trace);
    if (app->level_users_record && fclose(app->level_users_record) != 0 &&
        result == BREAK_RUNTIME_OK) {
        fprintf(stderr, "core_app: stage=level_users_record could not close the record\n");
        *out_exit_code = 2;
        result = BREAK_RUNTIME_FAILED;
    }
    core_app_level_user_log_stream_close(&app->level_users_replay);
    if (app->vfs_access) {
        /* An IO shutdown timeout leaves app->vfs alive with workers that can
         * still report opens, so detach the callback before the list goes
         * away; the VFS may outlive it. */
        if (app->vfs) vfs_set_access_log(app->vfs, NULL, NULL);
        /* written after the VFS is gone: the list owns its own copy */
        if (!vfs_access_list_write(app->vfs_access, config->vfs_access_log_path))
            fprintf(stderr, "core_app: could not write --vfs-access-log %s\n",
                    config->vfs_access_log_path);
        vfs_access_list_destroy(app->vfs_access);
    }
    free(app->input_bindings);
    core_app_movie_destroy(app->movie);
    core_app_input_destroy(app->input);
    free(app->scenario.events);
    break_system_event_dispatcher_destroy(app->events);
    free(app);
    return result;
}
