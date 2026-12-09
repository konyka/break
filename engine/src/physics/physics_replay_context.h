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

#ifdef __cplusplus
}
#endif
