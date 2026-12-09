#pragma once

#include <physics/physics.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PHYSICS_REPLAY_CONTEXT_VERSION 1u
#define PHYSICS_REPLAY_CONTEXT_HEADER_BYTES 48u
#define PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES 181u
#define PHYSICS_REPLAY_CONTEXT_MAX_BODIES 32u
#define PHYSICS_REPLAY_CONTEXT_MAX_BYTES 5840u

typedef struct PhysicsReplayContextHeader {
    u64 level_generation;
    u64 effective_input_tick;
    u64 revision;
    u64 content_fingerprint;
    u32 body_count;
} PhysicsReplayContextHeader;

typedef struct PhysicsReplayContextFrame {
    PhysicsReplayContextHeader header;
    RigidBody bodies[PHYSICS_REPLAY_CONTEXT_MAX_BODIES];
} PhysicsReplayContextFrame;

bool physics_replay_context_fingerprint(const PhysicsWorld *world, u64 *out);
usize physics_replay_context_encode(const PhysicsWorld *world, u64 level_generation,
                                    u64 effective_input_tick, u64 revision,
                                    u8 *out, usize capacity);
bool physics_replay_context_decode(const u8 *data, usize size,
                                   PhysicsReplayContextFrame *out);

typedef enum PhysicsReplayContextResult {
    PHYSICS_REPLAY_CONTEXT_OK = 0,
    PHYSICS_REPLAY_CONTEXT_INVALID,
    PHYSICS_REPLAY_CONTEXT_STALE,
    PHYSICS_REPLAY_CONTEXT_FULL,
    PHYSICS_REPLAY_CONTEXT_OOM
} PhysicsReplayContextResult;

typedef struct PhysicsReplayContextView {
    PhysicsReplayContextHeader header;
    const u8 *encoded;
    usize encoded_size;
} PhysicsReplayContextView;

typedef struct PhysicsReplayContextHistory PhysicsReplayContextHistory;
typedef struct PhysicsReplayContextWorld PhysicsReplayContextWorld;

PhysicsReplayContextHistory *physics_replay_context_history_create(u32 capacity);
void physics_replay_context_history_destroy(PhysicsReplayContextHistory *history);
PhysicsReplayContextResult physics_replay_context_history_append(
    PhysicsReplayContextHistory *history, const u8 *data, usize size);
PhysicsReplayContextResult physics_replay_context_history_select(
    const PhysicsReplayContextHistory *history, u64 level_generation, u64 input_tick,
    PhysicsReplayContextView *out);
PhysicsReplayContextResult physics_replay_context_history_discard_before(
    PhysicsReplayContextHistory *history, u64 level_generation, u64 confirmed_tick);
void physics_replay_context_history_reset(PhysicsReplayContextHistory *history,
                                          u64 level_generation);
u32 physics_replay_context_history_count(const PhysicsReplayContextHistory *history);

PhysicsReplayContextWorld *physics_replay_context_world_create(u32 max_bodies);
void physics_replay_context_world_destroy(PhysicsReplayContextWorld *context);
PhysicsReplayContextResult physics_replay_context_world_reset(
    PhysicsReplayContextWorld *context, u64 level_generation);
PhysicsReplayContextResult physics_replay_context_world_apply(
    PhysicsReplayContextWorld *context, const PhysicsReplayContextView *view);
PhysicsWorld *physics_replay_context_world_active(PhysicsReplayContextWorld *context);
u64 physics_replay_context_world_revision(const PhysicsReplayContextWorld *context);

#ifdef __cplusplus
}
#endif
