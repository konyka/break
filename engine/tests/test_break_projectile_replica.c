#include "test_framework.h"

#include <network/break_projectile_replica.h>

#include <core/platform_thread.h>
#include <string.h>

static const u8 k_spawn_golden[BREAK_PROJECTILE_WIRE_BYTES] = {
    0x42,0x52,0x50,0x4a, 1,1,0,0, 1,0,0,0,
    1,0,0,0,0,0,0,0, 2,0,0,0,0,0,0,0,
    3,0,0,0,0,0,0,0, 4,0,0,0,0,0,0,0,
    5,0,0,0,0,0,0,0, 0,0,0x80,0x3f, 0,0,0,0x40,
    0,0,0x40,0x40, 0,0,0,0, 0,0,0,0,
    0,0,0x80,0x3f, 0,0,0x80,0x40, 0,0,0xa0,0x40,
    0,0,0xc0,0x40
};

static BreakProjectileReplicaEvent spawn_event(void) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_SPAWN;
    event.weapon_id = 1u;
    event.event_id = 1u;
    event.projectile_id = 2u;
    event.level_generation = 3u;
    event.owner_id = 4u;
    event.host_id = 5u;
    event.initial_position = vec3(1.0f, 2.0f, 3.0f);
    event.initial_direction = vec3(0.0f, 0.0f, 1.0f);
    event.inherited_velocity = vec3(4.0f, 5.0f, 6.0f);
    return event;
}

static BreakProjectileReplicaEvent retire_event(void) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_RETIRE;
    event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    event.event_id = 2u;
    event.projectile_id = 2u;
    event.level_generation = 3u;
    return event;
}

static void assert_spawn_fields(const BreakProjectileReplicaEvent *event) {
    ASSERT_EQ(event->kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(event->retirement, BREAK_PROJECTILE_RETIRE_NONE);
    ASSERT_EQ(event->flags, 0u);
    ASSERT_EQ(event->weapon_id, 1u);
    ASSERT_EQ(event->event_id, 1u);
    ASSERT_EQ(event->projectile_id, 2u);
    ASSERT_EQ(event->level_generation, 3u);
    ASSERT_EQ(event->owner_id, 4u);
    ASSERT_EQ(event->host_id, 5u);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_FLOAT_EQ(event->initial_position.e[i], (f32)(i + 1u), 0.0f);
        ASSERT_FLOAT_EQ(event->inherited_velocity.e[i], (f32)(i + 4u), 0.0f);
    }
    ASSERT_FLOAT_EQ(event->initial_direction.e[0], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(event->initial_direction.e[1], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(event->initial_direction.e[2], 1.0f, 0.0f);
}

TEST(spawn_matches_fixed_golden_and_roundtrips) {
    BreakProjectileReplicaEvent event = spawn_event();
    u8 encoded[BREAK_PROJECTILE_WIRE_BYTES];
    memset(encoded, 0xa5, sizeof(encoded));
    ASSERT_EQ(break_projectile_replica_encode(&event, encoded, sizeof(encoded)),
              BREAK_PROJECTILE_WIRE_OK);
    ASSERT_TRUE(memcmp(encoded, k_spawn_golden, sizeof(encoded)) == 0);
    BreakProjectileReplicaEvent decoded;
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_EQ(break_projectile_replica_decode(k_spawn_golden, sizeof(k_spawn_golden), &decoded),
              BREAK_PROJECTILE_WIRE_OK);
    assert_spawn_fields(&decoded);
    memset(encoded, 0, sizeof(encoded));
    ASSERT_EQ(break_projectile_replica_encode(&decoded, encoded, sizeof(encoded)),
              BREAK_PROJECTILE_WIRE_OK);
    ASSERT_TRUE(memcmp(encoded, k_spawn_golden, sizeof(encoded)) == 0);
}

TEST(retire_roundtrips_with_canonical_empty_payload) {
    BreakProjectileReplicaEvent event = retire_event();
    u8 encoded[BREAK_PROJECTILE_WIRE_BYTES];
    ASSERT_EQ(break_projectile_replica_encode(&event, encoded, sizeof(encoded)),
              BREAK_PROJECTILE_WIRE_OK);
    ASSERT_EQ(encoded[5], BREAK_PROJECTILE_REPLICA_RETIRE);
    ASSERT_EQ(encoded[6], BREAK_PROJECTILE_RETIRE_IMPACT);
    for (u32 i = 8u; i < BREAK_PROJECTILE_WIRE_BYTES; ++i) {
        if (i >= 12u && i < 20u) continue;
        if (i >= 20u && i < 28u) continue;
        if (i >= 28u && i < 36u) continue;
        ASSERT_EQ(encoded[i], 0u);
    }
    BreakProjectileReplicaEvent decoded;
    ASSERT_EQ(break_projectile_replica_decode(encoded, sizeof(encoded), &decoded),
              BREAK_PROJECTILE_WIRE_OK);
    ASSERT_TRUE(memcmp(&decoded, &event, sizeof(event)) == 0);
}

static void expect_decode_rejected(const u8 *data, usize size) {
    BreakProjectileReplicaEvent decoded;
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_EQ(break_projectile_replica_decode(data, size, &decoded),
              BREAK_PROJECTILE_WIRE_INVALID);
    BreakProjectileReplicaEvent zero;
    memset(&zero, 0, sizeof(zero));
    ASSERT_TRUE(memcmp(&decoded, &zero, sizeof(zero)) == 0);
}

static void set_nonfinite(u8 *data, usize offset, u32 bits) {
    for (u32 i = 0u; i < 4u; ++i) data[offset + i] = (u8)(bits >> (8u * i));
}

TEST(rejects_every_truncation_trailing_and_invalid_header) {
    for (usize size = 0u; size < BREAK_PROJECTILE_WIRE_BYTES; ++size) {
        expect_decode_rejected(k_spawn_golden, size);
    }
    u8 trailing[BREAK_PROJECTILE_WIRE_BYTES + 1u];
    memcpy(trailing, k_spawn_golden, BREAK_PROJECTILE_WIRE_BYTES);
    trailing[BREAK_PROJECTILE_WIRE_BYTES] = 0u;
    expect_decode_rejected(trailing, sizeof(trailing));
    u8 invalid[BREAK_PROJECTILE_WIRE_BYTES];
    memcpy(invalid, k_spawn_golden, sizeof(invalid));
    invalid[0] ^= 1u;
    expect_decode_rejected(invalid, sizeof(invalid));
    memcpy(invalid, k_spawn_golden, sizeof(invalid));
    invalid[4] = 2u;
    expect_decode_rejected(invalid, sizeof(invalid));
    memcpy(invalid, k_spawn_golden, sizeof(invalid));
    invalid[5] = 0xffu;
    expect_decode_rejected(invalid, sizeof(invalid));
    memcpy(invalid, k_spawn_golden, sizeof(invalid));
    invalid[6] = 1u;
    expect_decode_rejected(invalid, sizeof(invalid));
    memcpy(invalid, k_spawn_golden, sizeof(invalid));
    invalid[7] = 1u;
    expect_decode_rejected(invalid, sizeof(invalid));
    expect_decode_rejected(NULL, BREAK_PROJECTILE_WIRE_BYTES);
}

TEST(rejects_invalid_spawn_identity_and_nonfinite_vectors) {
    static const usize identities[] = {8u, 12u, 20u, 28u, 36u};
    static const usize identity_sizes[] = {4u, 8u, 8u, 8u, 8u};
    u8 invalid[BREAK_PROJECTILE_WIRE_BYTES];
    for (u32 i = 0u; i < sizeof(identities) / sizeof(identities[0]); ++i) {
        memcpy(invalid, k_spawn_golden, sizeof(invalid));
        memset(invalid + identities[i], 0, identity_sizes[i]);
        expect_decode_rejected(invalid, sizeof(invalid));
    }
    memcpy(invalid, k_spawn_golden, sizeof(invalid));
    memset(invalid + 64u, 0, 12u);
    expect_decode_rejected(invalid, sizeof(invalid));
    static const u32 nonfinite[] = {0x7f800000u, 0xff800000u, 0x7fc00000u};
    for (usize offset = 52u; offset < BREAK_PROJECTILE_WIRE_BYTES; offset += 4u) {
        for (u32 i = 0u; i < 3u; ++i) {
            memcpy(invalid, k_spawn_golden, sizeof(invalid));
            set_nonfinite(invalid, offset, nonfinite[i]);
            expect_decode_rejected(invalid, sizeof(invalid));
        }
    }
}

TEST(rejects_every_noncanonical_retire_field) {
    BreakProjectileReplicaEvent event = retire_event();
    u8 valid[BREAK_PROJECTILE_WIRE_BYTES];
    ASSERT_EQ(break_projectile_replica_encode(&event, valid, sizeof(valid)),
              BREAK_PROJECTILE_WIRE_OK);
    u8 invalid[BREAK_PROJECTILE_WIRE_BYTES];
    static const usize offsets[] = {7u, 8u, 36u, 44u, 52u, 64u, 76u};
    for (u32 i = 0u; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        memcpy(invalid, valid, sizeof(invalid));
        invalid[offsets[i]] = 1u;
        expect_decode_rejected(invalid, sizeof(invalid));
    }
    memcpy(invalid, valid, sizeof(invalid));
    invalid[6] = BREAK_PROJECTILE_RETIRE_NONE;
    expect_decode_rejected(invalid, sizeof(invalid));
    memcpy(invalid, valid, sizeof(invalid));
    invalid[6] = 0xffu;
    expect_decode_rejected(invalid, sizeof(invalid));
    static const usize identities[] = {12u, 20u, 28u};
    for (u32 i = 0u; i < 3u; ++i) {
        memcpy(invalid, valid, sizeof(invalid));
        memset(invalid + identities[i], 0, 8u);
        expect_decode_rejected(invalid, sizeof(invalid));
    }
}

TEST(encoder_failures_preserve_output_and_null_is_safe) {
    u8 output[BREAK_PROJECTILE_WIRE_BYTES + 1u];
    memset(output, 0xa5, sizeof(output));
    u8 before[BREAK_PROJECTILE_WIRE_BYTES + 1u];
    memcpy(before, output, sizeof(output));
    BreakProjectileReplicaEvent event = spawn_event();
    ASSERT_EQ(break_projectile_replica_encode(&event, output, 0u), BREAK_PROJECTILE_WIRE_FULL);
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    ASSERT_EQ(break_projectile_replica_encode(&event, output, BREAK_PROJECTILE_WIRE_BYTES - 1u),
              BREAK_PROJECTILE_WIRE_FULL);
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    event.event_id = 0u;
    ASSERT_EQ(break_projectile_replica_encode(&event, output, sizeof(output)),
              BREAK_PROJECTILE_WIRE_INVALID);
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    ASSERT_EQ(break_projectile_replica_encode(NULL, output, sizeof(output)),
              BREAK_PROJECTILE_WIRE_INVALID);
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    ASSERT_EQ(break_projectile_replica_encode(&event, NULL, sizeof(output)),
              BREAK_PROJECTILE_WIRE_INVALID);
    BreakProjectileReplicaEvent decoded;
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_EQ(break_projectile_replica_decode(k_spawn_golden, sizeof(k_spawn_golden), NULL),
              BREAK_PROJECTILE_WIRE_INVALID);
    ASSERT_EQ(break_projectile_replica_decode(NULL, sizeof(k_spawn_golden), &decoded),
              BREAK_PROJECTILE_WIRE_INVALID);
    BreakProjectileReplicaEvent zero;
    memset(&zero, 0, sizeof(zero));
    ASSERT_TRUE(memcmp(&decoded, &zero, sizeof(zero)) == 0);
}

static BreakProjectileReplicaEvent spawn_with_ids(u64 projectile_id, u64 event_id,
                                                   u64 level_generation) {
    BreakProjectileReplicaEvent event = spawn_event();
    event.projectile_id = projectile_id;
    event.event_id = event_id;
    event.level_generation = level_generation;
    return event;
}

static BreakProjectileReplicaEvent retire_with_ids(u64 projectile_id, u64 event_id,
                                                    u64 level_generation) {
    BreakProjectileReplicaEvent event = retire_event();
    event.projectile_id = projectile_id;
    event.event_id = event_id;
    event.level_generation = level_generation;
    return event;
}

TEST(store_preserves_spawn_fields_and_bounds_capacity_atomically) {
    BreakProjectileReplicaStore *store = NULL;
    ASSERT_EQ(break_projectile_replica_create(2u, 7u, &store), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_NOT_NULL(store);
    BreakProjectileReplicaEvent first = spawn_with_ids(1u, 1u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &first), BREAK_PROJECTILE_REPLICA_OK);
    u32 count = 99u;
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 1u);
    BreakProjectileReplicaEvent fetched;
    memset(&fetched, 0xa5, sizeof(fetched));
    ASSERT_EQ(break_projectile_replica_get(store, 1u, &fetched), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_TRUE(memcmp(&fetched, &first, sizeof(first)) == 0);
    ASSERT_EQ(break_projectile_replica_apply(store, &first), BREAK_PROJECTILE_REPLICA_STALE);
    BreakProjectileReplicaEvent reused_event = spawn_with_ids(2u, 1u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &reused_event), BREAK_PROJECTILE_REPLICA_STALE);
    BreakProjectileReplicaEvent duplicate_id = spawn_with_ids(1u, 2u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &duplicate_id), BREAK_PROJECTILE_REPLICA_STALE);

    BreakProjectileReplicaEvent second = spawn_with_ids(2u, 2u, 7u);
    second.owner_id = 8u;
    second.host_id = 9u;
    second.weapon_id = 2u;
    second.initial_position = vec3(9.0f, 8.0f, 7.0f);
    ASSERT_EQ(break_projectile_replica_apply(store, &second), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 2u);
    ASSERT_EQ(break_projectile_replica_get(store, 2u, &fetched), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_TRUE(memcmp(&fetched, &second, sizeof(second)) == 0);
    ASSERT_EQ(break_projectile_replica_get(store, 1u, &fetched), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_TRUE(memcmp(&fetched, &first, sizeof(first)) == 0);

    BreakProjectileReplicaEvent third = spawn_with_ids(3u, 3u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &third), BREAK_PROJECTILE_REPLICA_OVERLOAD);
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 2u);
    BreakProjectileReplicaEvent retire_second = retire_with_ids(2u, 3u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &retire_second), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_replica_apply(store, &retire_second), BREAK_PROJECTILE_REPLICA_STALE);
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 1u);
    third = spawn_with_ids(3u, 4u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &third), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_replica_get(store, 3u, &fetched), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_TRUE(memcmp(&fetched, &third, sizeof(third)) == 0);

    BreakProjectileReplicaEvent retire_first = retire_with_ids(1u, 5u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &retire_first), BREAK_PROJECTILE_REPLICA_OK);
    BreakProjectileReplicaEvent replay_first = spawn_with_ids(1u, 6u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &replay_first), BREAK_PROJECTILE_REPLICA_STALE);
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 1u);

    ASSERT_EQ(break_projectile_replica_rebaseline(store, 7u), BREAK_PROJECTILE_REPLICA_REJECTED);
    ASSERT_EQ(break_projectile_replica_rebaseline(store, 0u), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 1u);
    ASSERT_EQ(break_projectile_replica_rebaseline(store, 8u), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 0u);
    BreakProjectileReplicaEvent new_generation = spawn_with_ids(1u, 6u, 8u);
    ASSERT_EQ(break_projectile_replica_apply(store, &new_generation), BREAK_PROJECTILE_REPLICA_OK);
    BreakProjectileReplicaEvent old_generation = spawn_with_ids(2u, 7u, 7u);
    ASSERT_EQ(break_projectile_replica_apply(store, &old_generation), BREAK_PROJECTILE_REPLICA_STALE);
    BreakProjectileReplicaEvent next_generation = spawn_with_ids(2u, 7u, 8u);
    ASSERT_EQ(break_projectile_replica_apply(store, &next_generation), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 2u);
    memset(&fetched, 0xa5, sizeof(fetched));
    BreakProjectileReplicaEvent before = fetched;
    ASSERT_EQ(break_projectile_replica_get(store, 99u, &fetched), BREAK_PROJECTILE_REPLICA_STALE);
    ASSERT_TRUE(memcmp(&fetched, &before, sizeof(fetched)) == 0);
    ASSERT_EQ(break_projectile_replica_destroy(store), BREAK_PROJECTILE_REPLICA_OK);
}

TEST(store_create_and_access_validate_arguments_and_maximum_capacity) {
    BreakProjectileReplicaStore *store = (BreakProjectileReplicaStore *)(uintptr_t)1u;
    ASSERT_EQ(break_projectile_replica_create(0u, 1u, &store), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_TRUE(store == (BreakProjectileReplicaStore *)(uintptr_t)1u);
    ASSERT_EQ(break_projectile_replica_create(65u, 1u, &store), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_projectile_replica_create(1u, 0u, &store), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_projectile_replica_create(1u, 1u, NULL), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_projectile_replica_create(BREAK_PROJECTILE_REPLICA_MAX_CAPACITY, 9u, &store),
              BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_NOT_NULL(store);
    for (u64 id = 1u; id <= BREAK_PROJECTILE_REPLICA_MAX_CAPACITY; ++id) {
        BreakProjectileReplicaEvent event = spawn_with_ids(id, id, 9u);
        ASSERT_EQ(break_projectile_replica_apply(store, &event), BREAK_PROJECTILE_REPLICA_OK);
    }
    u32 count = 0u;
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, BREAK_PROJECTILE_REPLICA_MAX_CAPACITY);
    BreakProjectileReplicaEvent extra = spawn_with_ids(65u, 65u, 9u);
    ASSERT_EQ(break_projectile_replica_apply(store, &extra), BREAK_PROJECTILE_REPLICA_OVERLOAD);
    ASSERT_EQ(break_projectile_replica_active_count(store, NULL), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_projectile_replica_active_count(NULL, &count), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_projectile_replica_apply(store, NULL), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_projectile_replica_get(store, 0u, &extra), BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_projectile_replica_destroy(store), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_replica_destroy(NULL), BREAK_PROJECTILE_REPLICA_OK);
}

TEST(store_rejects_noncanonical_direct_events_and_lower_event_ids) {
    BreakProjectileReplicaStore *store = NULL;
    ASSERT_EQ(break_projectile_replica_create(2u, 12u, &store), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_NOT_NULL(store);
    for (u32 kind = 0u; kind < 10u; ++kind) {
        BreakProjectileReplicaEvent invalid = spawn_with_ids(1u, 1u, 12u);
        switch (kind) {
            case 0u: invalid.event_id = 0u; break;
            case 1u: invalid.owner_id = 0u; break;
            case 2u: invalid.weapon_id = 0u; break;
            case 3u: invalid.initial_position.e[0] = (f32)NAN; break;
            case 4u: invalid.initial_direction = vec3(0.0f, 0.0f, 0.0f); break;
            case 5u: invalid.flags = 1u; break;
            case 6u: invalid.projectile_id = 0u; break;
            case 7u: invalid.level_generation = 0u; break;
            case 8u:
                invalid = retire_with_ids(1u, 1u, 12u);
                invalid.owner_id = 1u;
                break;
            default: invalid.kind = 0xffu; break;
        }
        ASSERT_EQ(break_projectile_replica_apply(store, &invalid), BREAK_PROJECTILE_REPLICA_INVALID);
        u32 count = 99u;
        ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
        ASSERT_EQ(count, 0u);
    }
    BreakProjectileReplicaEvent first = spawn_with_ids(1u, 1u, 12u);
    ASSERT_EQ(break_projectile_replica_apply(store, &first), BREAK_PROJECTILE_REPLICA_OK);
    BreakProjectileReplicaEvent without_host = spawn_with_ids(2u, 2u, 12u);
    without_host.host_id = 0u;
    ASSERT_EQ(break_projectile_replica_apply(store, &without_host), BREAK_PROJECTILE_REPLICA_OK);
    BreakProjectileReplicaEvent fetched;
    ASSERT_EQ(break_projectile_replica_get(store, 2u, &fetched), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(fetched.host_id, 0u);
    BreakProjectileReplicaEvent lower = spawn_with_ids(3u, 1u, 12u);
    ASSERT_EQ(break_projectile_replica_apply(store, &lower), BREAK_PROJECTILE_REPLICA_STALE);
    u32 count = 0u;
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 2u);
    ASSERT_EQ(break_projectile_replica_destroy(store), BREAK_PROJECTILE_REPLICA_OK);
}

typedef struct {
    BreakProjectileReplicaStore *store;
    BreakProjectileReplicaEvent event;
    BreakProjectileReplicaResult results[5];
    BreakProjectileReplicaEvent fetched;
    u32 count;
} StoreThreadProbe;

static PLATFORM_THREAD_RET store_calls_off_thread(PLATFORM_THREAD_ARG arg) {
    StoreThreadProbe *probe = (StoreThreadProbe *)arg;
    memset(&probe->fetched, 0xa5, sizeof(probe->fetched));
    probe->results[0] = break_projectile_replica_apply(probe->store, &probe->event);
    probe->results[1] = break_projectile_replica_get(probe->store, 1u, &probe->fetched);
    probe->results[2] = break_projectile_replica_active_count(probe->store, &probe->count);
    probe->results[3] = break_projectile_replica_rebaseline(probe->store, 11u);
    probe->results[4] = break_projectile_replica_destroy(probe->store);
    return PLATFORM_THREAD_RETURN;
}

TEST(store_rejects_every_nonowner_call_without_freeing) {
    BreakProjectileReplicaStore *store = NULL;
    ASSERT_EQ(break_projectile_replica_create(1u, 10u, &store), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_NOT_NULL(store);
    StoreThreadProbe probe;
    memset(&probe, 0, sizeof(probe));
    probe.store = store;
    probe.event = spawn_with_ids(1u, 1u, 10u);
    PlatformThread thread;
    ASSERT_TRUE(platform_thread_create(&thread, store_calls_off_thread, &probe));
    platform_thread_join(thread);
    for (u32 i = 0u; i < 5u; ++i) ASSERT_EQ(probe.results[i], BREAK_PROJECTILE_REPLICA_REJECTED);
    u32 count = 99u;
    ASSERT_EQ(break_projectile_replica_active_count(store, &count), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 0u);
    ASSERT_EQ(break_projectile_replica_destroy(store), BREAK_PROJECTILE_REPLICA_OK);
}

TEST_MAIN_BEGIN()
    RUN_TEST(spawn_matches_fixed_golden_and_roundtrips);
    RUN_TEST(retire_roundtrips_with_canonical_empty_payload);
    RUN_TEST(rejects_every_truncation_trailing_and_invalid_header);
    RUN_TEST(rejects_invalid_spawn_identity_and_nonfinite_vectors);
    RUN_TEST(rejects_every_noncanonical_retire_field);
    RUN_TEST(encoder_failures_preserve_output_and_null_is_safe);
    RUN_TEST(store_preserves_spawn_fields_and_bounds_capacity_atomically);
    RUN_TEST(store_create_and_access_validate_arguments_and_maximum_capacity);
    RUN_TEST(store_rejects_every_nonowner_call_without_freeing);
    RUN_TEST(store_rejects_noncanonical_direct_events_and_lower_event_ids);
TEST_MAIN_END()
