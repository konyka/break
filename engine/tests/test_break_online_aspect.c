#include "test_framework.h"
#include <core/platform_thread.h>
#include <network/break_online_aspect.h>

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

static void put_aspect_u64(u8 *out, u64 value)
{
    u32 i;
    for (i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (i * 8u));
}

static BreakAspectStore *make_store_mode(u32 max_objects, bool persistent_identity)
{
    BreakAspectStoreConfig config;
    BreakAspectStore *store = NULL;
    memset(&config, 0, sizeof(config));
    config.max_objects = max_objects;
    config.max_value_bytes = 16u;
    config.max_packet_bytes = 256u;
    config.persistent_identity = persistent_identity;
    if (break_aspect_store_create(&config, &store) != BREAK_RUNTIME_OK) return NULL;
    return store;
}

static BreakAspectStore *make_store(u32 max_objects)
{
    return make_store_mode(max_objects, false);
}

static bool register_defaults(BreakAspectStore *store)
{
    const BreakAspectSchema schemas[] = {
        {1u, 1u, BREAK_ASPECT_F32, 4u},
        {2u, 1u, BREAK_ASPECT_U32, 4u},
        {3u, 1u, BREAK_ASPECT_BYTES, 16u},
        {4u, 1u, BREAK_ASPECT_I32, 4u}
    };
    usize i;
    for (i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        if (break_aspect_schema_register(store, &schemas[i]) != BREAK_RUNTIME_OK) return false;
    }
    return true;
}

typedef struct AspectPair {
    BreakAspectStore *authoritative;
    BreakAspectStore *remote;
    BreakOnlineHandle object;
} AspectPair;

static bool make_pair_mode(AspectPair *pair, bool persistent_identity)
{
    memset(pair, 0, sizeof(*pair));
    pair->authoritative = make_store_mode(2u, persistent_identity);
    pair->remote = make_store_mode(2u, persistent_identity);
    if (!pair->authoritative || !pair->remote ||
        !register_defaults(pair->authoritative) || !register_defaults(pair->remote) ||
        break_aspect_object_create(pair->authoritative, &pair->object) != BREAK_RUNTIME_OK ||
        break_aspect_object_adopt(pair->remote, pair->object) != BREAK_RUNTIME_OK) return false;
    return true;
}

static bool make_pair(AspectPair *pair) { return make_pair_mode(pair, false); }
static bool make_identity_pair(AspectPair *pair) { return make_pair_mode(pair, true); }

static void destroy_pair(AspectPair *pair)
{
    break_aspect_store_destroy(pair->authoritative);
    break_aspect_store_destroy(pair->remote);
}

TEST(aspect_health_delta_has_hand_derived_mask_and_varint)
{
    AspectPair pair;
    u8 health[64];
    u8 baseline[256];
    usize health_size = 0u;
    usize baseline_size = 0u;
    u32 health_value = 0u;
    f32 position = 0.0f;
    u8 name[8];
    u32 name_size = 0u;
    ASSERT_TRUE(make_pair(&pair));
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(pair.authoritative, pair.object), 1u);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object, UINT64_C(1) << 1u,
                                  BREAK_ASPECT_DIRTY, health, sizeof(health), &health_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health_size, 25u);
    ASSERT_TRUE(memcmp(health, "BRA1", 4u) == 0);
    ASSERT_EQ(health[20], 1u);
    ASSERT_EQ(health[21], BREAK_ASPECT_DIRTY);
    ASSERT_EQ(health[22], 2u);
    ASSERT_EQ(health[23], 0xacu);
    ASSERT_EQ(health[24], 0x02u);
    ASSERT_EQ(break_aspect_set_f32(pair.authoritative, pair.object, 1u, 1.5f),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_bytes(pair.authoritative, pair.object, 3u, "abc", 3u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(baseline_size > health_size);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health_value, 300u);
    ASSERT_EQ(break_aspect_get_f32(pair.remote, pair.object, 1u, &position),
              BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(position, 1.5f, 0.0001f);
    ASSERT_EQ(break_aspect_get_bytes(pair.remote, pair.object, 3u,
                                     name, sizeof(name), &name_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(name_size, 3u);
    ASSERT_TRUE(memcmp(name, "abc", 3u) == 0);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 7u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object, UINT64_C(1) << 1u,
                                  BREAK_ASPECT_DIRTY, health, sizeof(health), &health_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, health, health_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health_value, 7u);
    ASSERT_EQ(break_aspect_get_bytes(pair.remote, pair.object, 3u,
                                     name, sizeof(name), &name_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(name_size, 3u);
    ASSERT_TRUE(memcmp(name, "abc", 3u) == 0);
    destroy_pair(&pair);
}

TEST(aspect_malformed_delta_never_partially_mutates_remote)
{
    AspectPair pair;
    u8 baseline[256];
    u8 delta[64];
    usize baseline_size = 0u;
    usize delta_size = 0u;
    u32 health = 0u;
    ASSERT_TRUE(make_pair(&pair));
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_bytes(pair.authoritative, pair.object, 3u, "abc", 3u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 7u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object, UINT64_C(1) << 1u,
                                  BREAK_ASPECT_DIRTY, delta, sizeof(delta), &delta_size),
              BREAK_RUNTIME_OK);
    delta[4] ^= 1u;
    ASSERT_EQ(break_aspect_apply(pair.remote, delta, delta_size), BREAK_RUNTIME_INVALID);
    delta[4] ^= 1u;
    ASSERT_EQ(break_aspect_apply(pair.remote, delta, delta_size + 1u), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_apply(pair.remote, delta, delta_size - 1u), BREAK_RUNTIME_INVALID);
    delta[22] = 16u;
    ASSERT_EQ(break_aspect_apply(pair.remote, delta, delta_size), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    ASSERT_EQ(break_aspect_object_revision(pair.remote, pair.object), 0u);
    destroy_pair(&pair);
}

TEST(aspect_stale_object_handle_cannot_access_reused_slot)
{
    BreakAspectStore *store = make_store(1u);
    BreakOnlineHandle first;
    BreakOnlineHandle second;
    BreakOnlineHandle extra;
    BreakAspectSchema late = {5u, 1u, BREAK_ASPECT_U32, 4u};
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(register_defaults(store));
    ASSERT_EQ(break_aspect_object_create(store, &first), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_create(store, &extra), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(break_aspect_schema_register(store, &late), BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_set_u32(store, first, 2u, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_destroy(store, first), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_adopt(store, first), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_set_u32(store, first, 2u, 2u), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_create(store, &second), BREAK_RUNTIME_OK);
    ASSERT_EQ(first.index, second.index);
    ASSERT_NEQ(first.generation, second.generation);
    ASSERT_EQ(break_aspect_set_u32(store, first, 2u, 2u), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_set_u32(store, second, 2u, 2u), BREAK_RUNTIME_OK);
    break_aspect_store_destroy(store);
}

TEST(aspect_signed_float_bytes_and_same_value_rules)
{
    AspectPair pair;
    u8 packet[256];
    usize packet_size = 0u;
    i32 signed_value = 0;
    u32 health = 0u;
    u8 output[2];
    u32 output_size = 99u;
    ASSERT_TRUE(make_pair(&pair));
    ASSERT_EQ(break_aspect_set_i32(pair.authoritative, pair.object, 4u, -1234567),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 9u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_bytes(pair.authoritative, pair.object, 3u, "xy", 2u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE,
                                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_i32(pair.remote, pair.object, 4u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(signed_value, -1234567);
    ASSERT_EQ(break_aspect_set_f32(pair.authoritative, pair.object, 1u, NAN),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_set_bytes(pair.authoritative, pair.object, 3u,
                                     packet, 17u), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_get_bytes(pair.remote, pair.object, 3u,
                                     output, sizeof(output), &output_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(output_size, 2u);
    ASSERT_TRUE(memcmp(output, "xy", 2u) == 0);
    output_size = 99u;
    ASSERT_EQ(break_aspect_get_bytes(pair.remote, pair.object, 3u,
                                     output, 1u, &output_size), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(output_size, 99u);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 9u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(pair.authoritative, pair.object), 3u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 9u);
    destroy_pair(&pair);
}

TEST(aspect_schema_validation_and_output_capacity_are_atomic)
{
    BreakAspectStore *store = make_store(1u);
    BreakAspectSchema duplicate = {1u, 1u, BREAK_ASPECT_F32, 4u};
    BreakAspectSchema bad = {2u, 1u, BREAK_ASPECT_U32, 8u};
    BreakOnlineHandle object;
    u8 packet[4] = {1u, 2u, 3u, 4u};
    usize packet_size = 88u;
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(register_defaults(store));
    ASSERT_EQ(break_aspect_schema_register(store, &duplicate), BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_schema_register(store, &bad), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_create(store, &object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(store, object, 2u, 300u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(store, object, UINT64_C(1) << 1u,
                                  BREAK_ASPECT_DIRTY, packet, sizeof(packet), &packet_size),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(packet_size, 88u);
    ASSERT_EQ(packet[0], 1u);
    break_aspect_store_destroy(store);
}

TEST(aspect_remote_destroy_then_gen2_create_and_adopt_works)
{
    AspectPair pair;
    BreakOnlineHandle gen2;
    u8 baseline[256];
    usize baseline_size = 0u;
    u32 health = 0u;
    ASSERT_TRUE(make_pair(&pair));
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_destroy(pair.authoritative, pair.object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_destroy(pair.remote, pair.object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_create(pair.authoritative, &gen2), BREAK_RUNTIME_OK);
    ASSERT_EQ(gen2.index, pair.object.index);
    ASSERT_EQ(gen2.generation, 2u);
    ASSERT_EQ(break_aspect_object_adopt(pair.remote, gen2), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, gen2, 2u, 2u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, gen2,
                                  break_aspect_active_mask(pair.authoritative, gen2),
                                  BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, gen2, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 2u);
    ASSERT_EQ(break_aspect_object_adopt(pair.remote, pair.object), BREAK_RUNTIME_REJECTED);
    destroy_pair(&pair);
}

TEST(aspect_dormant_and_destroy_apply_changes_ghost_state)
{
    AspectPair pair;
    u8 baseline[256];
    u8 control[64];
    usize baseline_size = 0u;
    usize control_size = 0u;
    u32 health = 0u;
    ASSERT_TRUE(make_pair(&pair));
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 9u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(baseline[20], 1u);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object, 0u,
                                  BREAK_ASPECT_DORMANT,
                                  control, sizeof(control), &control_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(control[20], 2u);
    ASSERT_EQ(break_aspect_apply(pair.remote, control, control_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object, 0u,
                                  BREAK_ASPECT_DESTROY,
                                  control, sizeof(control), &control_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(control[20], 3u);
    ASSERT_EQ(break_aspect_apply(pair.remote, control, control_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health),
              BREAK_RUNTIME_FAILED);
    destroy_pair(&pair);
}

TEST(aspect_automatic_epochs_survive_budget_retry_and_same_value_wakeup)
{
    AspectPair pair;
    u8 packet[256];
    u8 short_output[4] = {9u, 8u, 7u, 6u};
    usize packet_size = 0u;
    usize short_size = 88u;
    u32 health = 0u;
    ASSERT_TRUE(make_pair(&pair));
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 9u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE, short_output,
                                  sizeof(short_output), &short_size), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(short_size, 88u);
    ASSERT_EQ(short_output[0], 9u);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE,
                                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(packet[20], 1u);
    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object, 0u,
                                  BREAK_ASPECT_DORMANT, short_output,
                                  sizeof(short_output), &short_size), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(short_size, 88u);
    ASSERT_EQ(short_output[0], 9u);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object, 0u,
                                  BREAK_ASPECT_DORMANT,
                                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(packet[20], 2u);
    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE, short_output,
                                  sizeof(short_output), &short_size), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(short_size, 88u);
    ASSERT_EQ(short_output[0], 9u);
    ASSERT_EQ(break_aspect_object_revision(pair.authoritative, pair.object), 1u);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE,
                                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(packet[20], 3u);
    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 9u);
    destroy_pair(&pair);
}

TEST(aspect_automatic_epoch_replay_and_conflict_are_atomic)
{
    AspectPair pair;
    u8 baseline[256];
    u8 packet[256];
    u8 small[64] = {9u, 8u, 7u, 6u};
    usize baseline_size = 0u;
    usize packet_size = 0u;
    usize small_size = 88u;
    ASSERT_TRUE(make_pair(&pair));
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 9u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE, 1u,
                                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(packet_size, baseline_size);
    ASSERT_TRUE(memcmp(packet, baseline, baseline_size) == 0);
    ASSERT_EQ(break_aspect_encode_with_epoch(pair.authoritative, pair.object, 0u,
                                  BREAK_ASPECT_DORMANT, 1u,
                                  small, sizeof(small), &small_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(small_size, 88u);
    ASSERT_EQ(small[0], 9u);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(pair.authoritative, pair.object, 0u,
                                  BREAK_ASPECT_DORMANT,
                                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(packet[20], 2u);
    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(pair.authoritative, pair.object,
                                  break_aspect_active_mask(pair.authoritative, pair.object),
                                  BREAK_ASPECT_BASELINE, 1u,
                                  small, sizeof(small), &small_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(small_size, 88u);
    ASSERT_EQ(small[0], 9u);
    ASSERT_EQ(break_aspect_encode_with_epoch(pair.authoritative, pair.object, 0u,
                                  BREAK_ASPECT_DESTROY, 2u,
                                  small, sizeof(small), &small_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(small_size, 88u);
    ASSERT_EQ(small[0], 9u);
    ASSERT_EQ(break_aspect_object_revision(pair.authoritative, pair.object), 1u);
    ASSERT_EQ(break_aspect_active_mask(pair.authoritative, pair.object), UINT64_C(1) << 1u);
    destroy_pair(&pair);
}

TEST(aspect_revision_overflow_preserves_previous_value)
{
    BreakAspectStore *store = make_store(1u);
    BreakOnlineHandle object;
    u8 packet[34] = {0};
    u8 small[4] = {9u, 8u, 7u, 6u};
    usize small_size = 88u;
    u32 health = 0u;
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(register_defaults(store));
    ASSERT_EQ(break_aspect_object_create(store, &object), BREAK_RUNTIME_OK);
    memcpy(packet, "BRA1", 4u);
    put_aspect_u64(packet + 4u, break_aspect_schema_hash(store));
    put_aspect_u64(packet + 12u, break_aspect_aoi_id(object));
    memset(packet + 20u, 0xff, 9u);
    packet[29] = 0x01u;
    packet[30] = BREAK_ASPECT_BASELINE;
    packet[31] = 2u;
    packet[32] = 0xacu;
    packet[33] = 0x02u;
    ASSERT_EQ(break_aspect_apply(store, packet, sizeof(packet)), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(store, packet, sizeof(packet)), BREAK_RUNTIME_OK);
    packet[32] = 0xadu;
    ASSERT_EQ(break_aspect_apply(store, packet, sizeof(packet)), BREAK_RUNTIME_STALE);
    packet[32] = 0xacu;
    ASSERT_EQ(break_aspect_object_revision(store, object), 0u);
    ASSERT_EQ(break_aspect_set_u32(store, object, 2u, 2u), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(break_aspect_encode(store, object,
                                  break_aspect_active_mask(store, object),
                                  BREAK_ASPECT_BASELINE,
                                  small, sizeof(small), &small_size), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(small_size, 88u);
    ASSERT_EQ(small[0], 9u);
    ASSERT_EQ(break_aspect_get_u32(store, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    ASSERT_EQ(break_aspect_object_revision(store, object), 0u);
    break_aspect_store_destroy(store);
}

TEST(aspect_automatic_epoch_exhaustion_is_atomic)
{
    BreakAspectStore *store = make_store(1u);
    BreakOnlineHandle object;
    u8 packet[64] = {9u, 8u, 7u, 6u};
    usize packet_size = 88u;
    u32 health = 0u;
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(register_defaults(store));
    ASSERT_EQ(break_aspect_object_create(store, &object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(store, object, 2u, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_test_exhaust_encoder(store, object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(store, object, UINT64_C(1) << 1u,
                                  BREAK_ASPECT_DIRTY,
                                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(packet_size, 88u);
    ASSERT_EQ(packet[0], 9u);
    ASSERT_EQ(break_aspect_object_revision(store, object), 1u);
    ASSERT_EQ(break_aspect_get_u32(store, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 1u);
    break_aspect_store_destroy(store);
}

TEST(aspect_smaller_epoch_is_rejected_without_revision_writeback)
{
    BreakAspectStore *store = make_store(1u);
    BreakOnlineHandle object;
    u8 packet[64];
    u8 small[4] = {9u, 8u, 7u, 6u};
    usize packet_size = 0u;
    usize small_size = 88u;
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(register_defaults(store));
    ASSERT_EQ(break_aspect_object_create(store, &object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(store, object, 2u, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(store, object, UINT64_C(1) << 1u,
        BREAK_ASPECT_DIRTY, 4u, packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(store, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(store, object), 1u);
    ASSERT_EQ(break_aspect_encode_with_epoch(store, object, UINT64_C(1) << 1u,
        BREAK_ASPECT_DIRTY, 3u, small, sizeof(small), &small_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(small_size, 88u);
    ASSERT_EQ(small[0], 9u);
    ASSERT_EQ(break_aspect_object_revision(store, object), 1u);
    ASSERT_EQ(break_aspect_encode_with_epoch(store, object, UINT64_C(1) << 1u,
        BREAK_ASPECT_DIRTY, 5u, packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    break_aspect_store_destroy(store);
}

typedef struct AspectEpochThreadProbe {
    const BreakAspectStore *store;
    BreakOnlineHandle object;
    u64 observed;
} AspectEpochThreadProbe;

static PLATFORM_THREAD_RET aspect_record_epoch_off_owner(PLATFORM_THREAD_ARG user)
{
    AspectEpochThreadProbe *probe = (AspectEpochThreadProbe *)user;
    probe->observed = break_aspect_object_record_epoch(probe->store, probe->object);
    return PLATFORM_THREAD_RETURN;
}

TEST(aspect_record_epoch_tracks_remote_records_not_local_revision)
{
    AspectPair pair;
    AspectEpochThreadProbe probe;
    PlatformThread thread;
    BreakOnlineHandle unknown = {0u, 99u};
    u32 health = 0u;
    u8 baseline[256];
    u8 dirty[256];
    u8 conflict[256];
    u8 dormant[64];
    usize baseline_size = 0u;
    usize dirty_size = 0u;
    usize conflict_size = 0u;
    usize dormant_size = 0u;
    ASSERT_TRUE(make_pair(&pair));
    ASSERT_EQ(break_aspect_object_record_epoch(NULL, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, unknown), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 93u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(pair.authoritative, pair.object), 1u);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object,
                  break_aspect_active_mask(pair.authoritative, pair.object),
                  BREAK_ASPECT_BASELINE, 1u, baseline, sizeof(baseline), &baseline_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);
    ASSERT_EQ(break_aspect_object_revision(pair.remote, pair.object), 0u);
    probe.store = pair.remote;
    probe.object = pair.object;
    probe.observed = UINT64_MAX;
    ASSERT_TRUE(platform_thread_create(&thread, aspect_record_epoch_off_owner, &probe));
    platform_thread_join(thread);
    ASSERT_EQ(probe.observed, 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);
    ASSERT_EQ(break_aspect_object_revision(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 93u);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);

    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 92u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(pair.authoritative, pair.object), 2u);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object, UINT64_C(1) << 1u,
                  BREAK_ASPECT_DIRTY, 2u, dirty, sizeof(dirty), &dirty_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, dirty, dirty_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 2u);
    ASSERT_EQ(break_aspect_object_revision(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 2u);

    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 91u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object, UINT64_C(1) << 1u,
                  BREAK_ASPECT_DIRTY, 2u, conflict, sizeof(conflict), &conflict_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, conflict, conflict_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 2u);
    ASSERT_EQ(break_aspect_object_revision(pair.remote, pair.object), 0u);

    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object, 0u, BREAK_ASPECT_DORMANT, 3u,
                  dormant, sizeof(dormant), &dormant_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, dormant, dormant_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 3u);
    ASSERT_EQ(break_aspect_object_revision(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_destroy(pair.remote, pair.object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);
    destroy_pair(&pair);
}

TEST(aspect_identity_binding_and_bra2_golden_packet)
{
    AspectPair pair;
    BreakOnlineHandle found = {0, 0};
    u8 packet[64];
    usize packet_size = 88u;
    const u64 id = UINT64_C(0x0102030405060708);
    ASSERT_TRUE(make_identity_pair(&pair));
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, 0u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, 9u),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(pair.authoritative, pair.object), id);
    ASSERT_EQ(break_aspect_object_find_identity(pair.authoritative, id, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == pair.object.index &&
                found.generation == pair.object.generation);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(pair.authoritative, pair.object,
                  UINT64_C(1) << 1u, BREAK_ASPECT_DIRTY, 1u,
                  packet, sizeof(packet), &packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(packet_size, 33u);
    ASSERT_TRUE(memcmp(packet, "BRA2", 4u) == 0);
    ASSERT_EQ(packet[20], 0x08u);
    ASSERT_EQ(packet[27], 0x01u);
    ASSERT_EQ(packet[28], 1u);
    ASSERT_EQ(packet[29], BREAK_ASPECT_DIRTY);
    ASSERT_EQ(packet[30], 2u);
    ASSERT_EQ(packet[31], 0xacu);
    ASSERT_EQ(packet[32], 0x02u);
    destroy_pair(&pair);
}

TEST(aspect_identity_rejects_disabled_conflicting_and_stale_handles)
{
    BreakAspectStore *disabled = make_store(1u);
    AspectPair pair;
    BreakOnlineHandle disabled_object;
    BreakOnlineHandle other;
    BreakOnlineHandle replacement;
    BreakOnlineHandle found = {0, 0};
    const u64 id = UINT64_C(7);
    ASSERT_NOT_NULL(disabled);
    ASSERT_EQ(break_aspect_object_create(disabled, &disabled_object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(disabled, disabled_object, id),
              BREAK_RUNTIME_REJECTED);
    break_aspect_store_destroy(disabled);

    ASSERT_TRUE(make_identity_pair(&pair));
    ASSERT_EQ(break_aspect_object_create(pair.authoritative, &other), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, other, id),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(pair.authoritative, other), 0u);
    ASSERT_EQ(break_aspect_object_find_identity(pair.authoritative, 0u, &found),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_find_identity(pair.authoritative, 8u, &found),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_destroy(pair.authoritative, pair.object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(pair.authoritative, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_find_identity(pair.authoritative, id, &found),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_create(pair.authoritative, &replacement), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, replacement, id),
              BREAK_RUNTIME_OK);
    destroy_pair(&pair);
}

static usize aspect_bra1_from_bra2(const u8 *bra2, usize bra2_size, u8 *bra1)
{
    memcpy(bra1, bra2, 20u);
    memmove(bra1 + 20u, bra2 + 28u, bra2_size - 28u);
    memcpy(bra1, "BRA1", 4u);
    return bra2_size - 8u;
}

TEST(aspect_bra2_apply_binds_identity_and_rejects_mismatch_atomically)
{
    AspectPair pair;
    BreakOnlineHandle found = {0, 0};
    u8 baseline[256];
    u8 dirty[256];
    u8 conflict[256];
    usize baseline_size = 0u;
    usize dirty_size = 0u;
    const u64 id = UINT64_C(0x0102030405060708);
    u32 health = 0u;
    ASSERT_TRUE(make_identity_pair(&pair));
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object,
                  break_aspect_active_mask(pair.authoritative, pair.object),
                  BREAK_ASPECT_BASELINE, 1u, baseline, sizeof(baseline), &baseline_size),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(baseline, "BRA2", 4u) == 0);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
    ASSERT_EQ(break_aspect_object_find_identity(pair.remote, id, &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == pair.object.index && found.generation == pair.object.generation);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);

    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 7u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object, UINT64_C(1) << 1u,
                  BREAK_ASPECT_DIRTY, 2u, dirty, sizeof(dirty), &dirty_size),
              BREAK_RUNTIME_OK);
    memcpy(conflict, dirty, dirty_size);
    conflict[20] ^= 0x80u;
    ASSERT_EQ(break_aspect_apply(pair.remote, conflict, dirty_size), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    destroy_pair(&pair);
}

TEST(aspect_bra2_apply_rejects_disabled_store_without_record)
{
    AspectPair source;
    AspectPair disabled;
    u8 baseline[256];
    usize baseline_size = 0u;
    const u64 id = UINT64_C(41);
    ASSERT_TRUE(make_identity_pair(&source));
    ASSERT_TRUE(make_pair(&disabled));
    ASSERT_EQ(break_aspect_object_bind_identity(source.authoritative, source.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(source.authoritative, source.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  source.authoritative, source.object,
                  break_aspect_active_mask(source.authoritative, source.object),
                  BREAK_ASPECT_BASELINE, 1u, baseline, sizeof(baseline), &baseline_size),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(baseline, "BRA2", 4u) == 0);
    ASSERT_EQ(break_aspect_apply(disabled.remote, baseline, baseline_size),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_identity(disabled.remote, disabled.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(disabled.remote, disabled.object), 0u);
    ASSERT_EQ(break_aspect_active_mask(disabled.remote, disabled.object), 0u);
    ASSERT_EQ(break_aspect_apply(source.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(source.remote, source.object), id);
    ASSERT_EQ(break_aspect_object_record_epoch(source.remote, source.object), 1u);
    destroy_pair(&disabled);
    destroy_pair(&source);
}

TEST(aspect_bra2_malformed_first_records_allow_valid_retry)
{
    AspectPair pair;
    u8 packet[256];
    u8 malformed[256];
    usize packet_size = 0u;
    const u64 id = UINT64_C(42);
    u32 health = 0u;
    ASSERT_TRUE(make_identity_pair(&pair));
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object,
                  break_aspect_active_mask(pair.authoritative, pair.object),
                  BREAK_ASPECT_BASELINE, 1u, packet, sizeof(packet), &packet_size),
              BREAK_RUNTIME_OK);

    memcpy(malformed, packet, packet_size);
    memset(malformed + 20u, 0, 8u);
    ASSERT_EQ(break_aspect_apply(pair.remote, malformed, packet_size), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);

    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size - 1u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);

    memcpy(malformed, packet, packet_size);
    malformed[packet_size] = 0u;
    ASSERT_EQ(break_aspect_apply(pair.remote, malformed, packet_size + 1u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);

    memcpy(malformed, packet, packet_size);
    malformed[30] = 16u;
    ASSERT_EQ(break_aspect_apply(pair.remote, malformed, packet_size), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);

    memcpy(malformed, packet, packet_size);
    malformed[31] = 0x80u;
    malformed[32] = 0x80u;
    malformed[33] = 0x80u;
    malformed[34] = 0x80u;
    malformed[35] = 0x10u;
    ASSERT_EQ(break_aspect_apply(pair.remote, malformed, packet_size + 3u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);

    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    destroy_pair(&pair);
}

TEST(aspect_bra2_apply_rejects_identity_owned_by_another_live_handle)
{
    AspectPair pair;
    BreakOnlineHandle other;
    BreakOnlineHandle found = {0, 0};
    u8 packet[256];
    usize packet_size = 0u;
    const u64 id = UINT64_C(43);
    u32 health = 0u;
    ASSERT_TRUE(make_identity_pair(&pair));
    ASSERT_EQ(break_aspect_object_create(pair.remote, &other), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.remote, other, id), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object,
                  break_aspect_active_mask(pair.authoritative, pair.object),
                  BREAK_ASPECT_BASELINE, 1u, packet, sizeof(packet), &packet_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, other), id);
    ASSERT_EQ(break_aspect_object_find_identity(pair.remote, id, &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == other.index && found.generation == other.generation);
    ASSERT_EQ(break_aspect_object_destroy(pair.remote, other), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    ASSERT_EQ(break_aspect_object_find_identity(pair.remote, id, &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == pair.object.index && found.generation == pair.object.generation);
    destroy_pair(&pair);
}

TEST(aspect_bra2_stale_conflict_and_replay_preserve_committed_record)
{
    AspectPair pair;
    u8 baseline[256];
    u8 stale[256];
    u8 conflict[256];
    usize baseline_size = 0u;
    usize stale_size = 0u;
    usize conflict_size = 0u;
    const u64 id = UINT64_C(44);
    u32 health = 0u;
    ASSERT_TRUE(make_identity_pair(&pair));
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object,
                  break_aspect_active_mask(pair.authoritative, pair.object),
                  BREAK_ASPECT_BASELINE, 2u, baseline, sizeof(baseline), &baseline_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object,
                  break_aspect_active_mask(pair.authoritative, pair.object),
                  BREAK_ASPECT_BASELINE, 1u, stale, sizeof(stale), &stale_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, stale, stale_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 2u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);

    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 301u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object,
                  break_aspect_active_mask(pair.authoritative, pair.object),
                  BREAK_ASPECT_BASELINE, 2u, conflict, sizeof(conflict), &conflict_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, conflict, conflict_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 2u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);

    ASSERT_EQ(break_aspect_apply(pair.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 2u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    destroy_pair(&pair);
}

TEST(aspect_bra2_control_first_record_commits_identity_and_bra1_preserves_it)
{
    u32 control_index;
    for (control_index = 0u; control_index < 2u; ++control_index) {
        AspectPair pair;
        u8 control[64];
        u8 malformed[64];
        u8 baseline[256];
        u8 bra1[256];
        usize control_size = 0u;
        usize baseline_size = 0u;
        usize bra1_size;
        const u64 id = UINT64_C(45);
        u8 kind = control_index == 0u ? BREAK_ASPECT_DORMANT : BREAK_ASPECT_DESTROY;
        u32 health = 0u;
        ASSERT_TRUE(make_identity_pair(&pair));
        ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 300u),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_encode_with_epoch(
                      pair.authoritative, pair.object, 0u, kind, 1u,
                      control, sizeof(control), &control_size),
                  BREAK_RUNTIME_OK);
        memcpy(malformed, control, control_size);
        malformed[control_size - 1u] = 1u;
        ASSERT_EQ(break_aspect_apply(pair.remote, malformed, control_size),
                  BREAK_RUNTIME_INVALID);
        ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), 0u);
        ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 0u);

        ASSERT_EQ(break_aspect_apply(pair.remote, control, control_size), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
        ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 1u);
        ASSERT_EQ(break_aspect_active_mask(pair.remote, pair.object), 0u);

        ASSERT_EQ(break_aspect_encode_with_epoch(
                      pair.authoritative, pair.object,
                      break_aspect_active_mask(pair.authoritative, pair.object),
                      BREAK_ASPECT_BASELINE, 2u,
                      baseline, sizeof(baseline), &baseline_size),
                  BREAK_RUNTIME_OK);
        ASSERT_TRUE(baseline_size > 28u);
        bra1_size = aspect_bra1_from_bra2(baseline, baseline_size, bra1);
        ASSERT_EQ(break_aspect_apply(pair.remote, bra1, bra1_size), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
        ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, pair.object), 2u);
        ASSERT_EQ(break_aspect_get_u32(pair.remote, pair.object, 2u, &health),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(health, 300u);
        destroy_pair(&pair);
    }
}

TEST(aspect_bra2_gen2_rebinds_identity_and_rejects_gen1_packet)
{
    AspectPair pair;
    BreakOnlineHandle gen2;
    BreakOnlineHandle found = {0, 0};
    u8 gen1_packet[256];
    u8 gen2_packet[256];
    usize gen1_size = 0u;
    usize gen2_size = 0u;
    const u64 id = UINT64_C(46);
    u32 health = 0u;
    ASSERT_TRUE(make_identity_pair(&pair));
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, pair.object, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, pair.object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, pair.object,
                  break_aspect_active_mask(pair.authoritative, pair.object),
                  BREAK_ASPECT_BASELINE, 1u,
                  gen1_packet, sizeof(gen1_packet), &gen1_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, gen1_packet, gen1_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, pair.object), id);
    ASSERT_EQ(break_aspect_object_destroy(pair.authoritative, pair.object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_destroy(pair.remote, pair.object), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_create(pair.authoritative, &gen2), BREAK_RUNTIME_OK);
    ASSERT_EQ(gen2.index, pair.object.index);
    ASSERT_EQ(gen2.generation, 2u);
    ASSERT_EQ(break_aspect_object_adopt(pair.remote, gen2), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, gen2), 0u);
    ASSERT_EQ(break_aspect_object_bind_identity(pair.authoritative, gen2, id),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(pair.authoritative, gen2, 2u, 2u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  pair.authoritative, gen2,
                  break_aspect_active_mask(pair.authoritative, gen2),
                  BREAK_ASPECT_BASELINE, 1u,
                  gen2_packet, sizeof(gen2_packet), &gen2_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(pair.remote, gen2_packet, gen2_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, gen2), id);
    ASSERT_EQ(break_aspect_object_find_identity(pair.remote, id, &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == gen2.index && found.generation == gen2.generation);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, gen2), 1u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, gen2, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 2u);

    ASSERT_EQ(break_aspect_apply(pair.remote, gen1_packet, gen1_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(pair.remote, gen2), id);
    ASSERT_EQ(break_aspect_object_record_epoch(pair.remote, gen2), 1u);
    ASSERT_EQ(break_aspect_get_u32(pair.remote, gen2, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 2u);
    destroy_pair(&pair);
}

typedef struct AspectMigrationRecord {
    BreakOnlineHandle handle;
    u64 identity;
    u8 replay[256];
    u8 conflict[256];
    usize replay_size;
    usize conflict_size;
} AspectMigrationRecord;

typedef struct AspectMigrationFixture {
    BreakAspectStore *authoritative;
    BreakAspectStore *remote;
    AspectMigrationRecord source;
    u64 schema_hash;
} AspectMigrationFixture;

static bool prepare_migration_record(BreakAspectStore *authoritative,
                                     BreakAspectStore *remote,
                                     BreakOnlineHandle handle, u64 identity,
                                     AspectMigrationRecord *record)
{
    memset(record, 0, sizeof(*record));
    record->handle = handle;
    record->identity = identity;
    if (break_aspect_object_adopt(authoritative, handle) != BREAK_RUNTIME_OK ||
        break_aspect_object_adopt(remote, handle) != BREAK_RUNTIME_OK ||
        break_aspect_object_bind_identity(authoritative, handle, identity) != BREAK_RUNTIME_OK ||
        break_aspect_set_u32(authoritative, handle, 2u, 300u) != BREAK_RUNTIME_OK ||
        break_aspect_encode_with_epoch(authoritative, handle, UINT64_C(1) << 1u,
                                       BREAK_ASPECT_BASELINE, 1u,
                                       record->replay, sizeof(record->replay),
                                       &record->replay_size) != BREAK_RUNTIME_OK ||
        break_aspect_apply(remote, record->replay, record->replay_size) != BREAK_RUNTIME_OK ||
        break_aspect_set_u32(remote, handle, 2u, 301u) != BREAK_RUNTIME_OK ||
        break_aspect_set_u32(authoritative, handle, 2u, 302u) != BREAK_RUNTIME_OK ||
        break_aspect_encode_with_epoch(authoritative, handle, UINT64_C(1) << 1u,
                                       BREAK_ASPECT_BASELINE, 1u,
                                       record->conflict, sizeof(record->conflict),
                                       &record->conflict_size) != BREAK_RUNTIME_OK) {
        return false;
    }
    return true;
}

static bool make_migration_fixture(AspectMigrationFixture *fixture,
                                   u32 source_index, u32 source_generation)
{
    BreakOnlineHandle source;
    memset(fixture, 0, sizeof(*fixture));
    fixture->authoritative = make_store_mode(3u, true);
    fixture->remote = make_store_mode(3u, true);
    source.index = source_index;
    source.generation = source_generation;
    if (!fixture->authoritative || !fixture->remote ||
        !register_defaults(fixture->authoritative) || !register_defaults(fixture->remote) ||
        !prepare_migration_record(fixture->authoritative, fixture->remote,
                                  source, UINT64_C(47), &fixture->source)) {
        return false;
    }
    fixture->schema_hash = break_aspect_schema_hash(fixture->remote);
    return true;
}

static void destroy_migration_fixture(AspectMigrationFixture *fixture)
{
    break_aspect_store_destroy(fixture->authoritative);
    break_aspect_store_destroy(fixture->remote);
}

static void assert_migration_record_unmodified(const AspectMigrationFixture *fixture,
                                               const AspectMigrationRecord *record)
{
    u32 health = 0u;
    ASSERT_EQ(break_aspect_object_identity(fixture->remote, record->handle),
              record->identity);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, record->handle, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 301u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, record->handle),
              UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, record->handle), 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, record->handle), 1u);
    ASSERT_EQ(break_aspect_apply(fixture->remote, record->replay, record->replay_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(fixture->remote, record->conflict, record->conflict_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, record->handle, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 301u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, record->handle), 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, record->handle), 1u);
}

static void assert_migration_source_unmodified(const AspectMigrationFixture *fixture)
{
    BreakOnlineHandle found = {0u, 0u};
    assert_migration_record_unmodified(fixture, &fixture->source);
    ASSERT_EQ(break_aspect_object_find_identity(fixture->remote, fixture->source.identity,
                                                &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == fixture->source.handle.index &&
                found.generation == fixture->source.handle.generation);
    ASSERT_EQ(break_aspect_schema_hash(fixture->remote), fixture->schema_hash);
}

static void assert_migration_fresh_target(const AspectMigrationFixture *fixture,
                                          BreakOnlineHandle target)
{
    BreakOnlineHandle found = {0u, 0u};
    u32 health = 0u;
    ASSERT_EQ(break_aspect_object_identity(fixture->remote, target),
              fixture->source.identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture->remote, fixture->source.identity,
                                                &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == target.index && found.generation == target.generation);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, target, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, target), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, target), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, target), 0u);
    ASSERT_EQ(break_aspect_schema_hash(fixture->remote), fixture->schema_hash);
}

static void assert_migration_new_baseline(AspectMigrationFixture *fixture,
                                          BreakOnlineHandle target)
{
    BreakOnlineHandle found = {0u, 0u};
    u8 packet[256];
    usize packet_size = 0u;
    u32 health = 0u;
    ASSERT_EQ(break_aspect_set_u32(fixture->remote, target, 2u, 7u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, target), 1u);
    ASSERT_EQ(break_aspect_encode_with_epoch(fixture->remote, target, UINT64_C(1) << 1u,
                                             BREAK_ASPECT_BASELINE, 1u,
                                             packet, sizeof(packet), &packet_size),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(packet, "BRA2", 4u) == 0);
    ASSERT_EQ(break_aspect_apply(fixture->remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, target, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 7u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, target), 1u);
    ASSERT_EQ(break_aspect_apply(fixture->remote, packet, packet_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_find_identity(fixture->remote, fixture->source.identity,
                                                &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == target.index && found.generation == target.generation);
}

static void seed_migration_automatic_history(
    AspectMigrationFixture *fixture, const AspectMigrationRecord *record,
    u8 *epoch_two, usize *epoch_two_size)
{
    u8 baseline[256];
    usize baseline_size = 0u;
    *epoch_two_size = 0u;
    ASSERT_EQ(break_aspect_set_u32(fixture->remote, record->handle, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(fixture->remote, record->handle,
                                  UINT64_C(1) << 1u, BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(baseline_size, record->replay_size);
    ASSERT_TRUE(memcmp(baseline, record->replay, baseline_size) == 0);
    ASSERT_TRUE(memcmp(baseline, "BRA2", 4u) == 0);
    ASSERT_EQ(baseline[28], 1u);
    ASSERT_EQ(break_aspect_encode(fixture->remote, record->handle, 0u,
                                  BREAK_ASPECT_DORMANT, epoch_two, 256u,
                                  epoch_two_size), BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(epoch_two, "BRA2", 4u) == 0);
    ASSERT_EQ(epoch_two[28], 2u);
}

static void assert_migration_automatic_fresh(
    AspectMigrationFixture *fixture, BreakOnlineHandle target)
{
    u8 automatic[256], control[256];
    usize automatic_size = 0u, control_size = 0u;
    u32 health = 0u;
    ASSERT_EQ(break_aspect_set_u32(fixture->remote, target, 2u, 7u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(fixture->remote, target, UINT64_C(1) << 1u,
                                  BREAK_ASPECT_BASELINE, automatic,
                                  sizeof(automatic), &automatic_size), BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(automatic, "BRA2", 4u) == 0);
    ASSERT_EQ(automatic[28], 1u);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  fixture->remote, target, UINT64_C(1) << 1u,
                  BREAK_ASPECT_BASELINE, 1u, control, sizeof(control), &control_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(automatic_size, control_size);
    ASSERT_TRUE(memcmp(automatic, control, control_size) == 0);
    ASSERT_EQ(break_aspect_apply(fixture->remote, automatic, automatic_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, target), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, target, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 7u);
}

static void assert_migration_automatic_preserved(
    AspectMigrationFixture *fixture, const AspectMigrationRecord *record,
    const u8 *previous, usize previous_size, u64 previous_epoch,
    u8 *next, usize *next_size)
{
    u8 replay[256], control[256];
    usize replay_size = 0u, control_size = 0u;
    u32 health = 0u;
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  fixture->remote, record->handle, 0u, BREAK_ASPECT_DORMANT,
                  previous_epoch, replay, sizeof(replay), &replay_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(replay_size, previous_size);
    ASSERT_TRUE(memcmp(replay, previous, previous_size) == 0);
    ASSERT_EQ(break_aspect_encode(fixture->remote, record->handle, 0u,
                                  BREAK_ASPECT_DORMANT, next, 256u, next_size),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(next, "BRA2", 4u) == 0);
    ASSERT_EQ(next[28], (u8)(previous_epoch + 1u));
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  fixture->remote, record->handle, 0u, BREAK_ASPECT_DORMANT,
                  previous_epoch + 1u, control, sizeof(control), &control_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(*next_size, control_size);
    ASSERT_TRUE(memcmp(next, control, control_size) == 0);
    ASSERT_EQ(break_aspect_object_identity(fixture->remote, record->handle), record->identity);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, record->handle, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, record->handle), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, record->handle), 2u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, record->handle), 1u);
    ASSERT_EQ(break_aspect_schema_hash(fixture->remote), fixture->schema_hash);
    ASSERT_EQ(break_aspect_apply(fixture->remote, record->replay, record->replay_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(fixture->remote, record->conflict, record->conflict_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, record->handle, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, record->handle), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, record->handle), 2u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, record->handle), 1u);
}

TEST(aspect_identity_migration_resets_nonzero_automatic_encoder_history)
{
    u32 same_slot;
    for (same_slot = 0u; same_slot < 2u; ++same_slot) {
        AspectMigrationFixture fixture;
        AspectMigrationRecord old_target;
        BreakOnlineHandle source, target;
        u8 history[256];
        usize history_size = 0u;
        ASSERT_TRUE(make_migration_fixture(&fixture, 0u, 1u));
        source = fixture.source.handle;
        seed_migration_automatic_history(&fixture, &fixture.source,
                                         history, &history_size);
        target = source;
        target.generation = 2u;
        if (!same_slot) {
            target.index = 1u;
            target.generation = 1u;
            ASSERT_TRUE(prepare_migration_record(fixture.authoritative, fixture.remote,
                                                 target, UINT64_C(48), &old_target));
            seed_migration_automatic_history(&fixture, &old_target,
                                             history, &history_size);
            ASSERT_EQ(break_aspect_object_destroy(fixture.remote, target), BREAK_RUNTIME_OK);
            target.generation = 3u;
        }
        ASSERT_EQ(break_aspect_object_migrate_identity(
                      fixture.remote, source, target, fixture.source.identity),
                  BREAK_RUNTIME_OK);
        assert_migration_fresh_target(&fixture, target);
        assert_migration_automatic_fresh(&fixture, target);
        ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.replay,
                                     fixture.source.replay_size), BREAK_RUNTIME_STALE);
        destroy_migration_fixture(&fixture);
    }
}

TEST(aspect_identity_migration_rejection_preserves_automatic_encoder_history)
{
    AspectMigrationFixture fixture;
    AspectMigrationRecord used_target;
    BreakOnlineHandle source, target;
    u8 epoch_two[256], epoch_three[256], epoch_four[256], target_next[256];
    usize epoch_two_size = 0u, epoch_three_size = 0u;
    usize epoch_four_size = 0u, target_next_size = 0u;
    ASSERT_TRUE(make_migration_fixture(&fixture, 0u, 1u));
    source = fixture.source.handle;
    target = source;
    target.generation = 3u;
    seed_migration_automatic_history(&fixture, &fixture.source,
                                     epoch_two, &epoch_two_size);
    ASSERT_EQ(break_aspect_object_migrate_identity(
                  fixture.remote, source, target, fixture.source.identity),
              BREAK_RUNTIME_STALE);
    assert_migration_automatic_preserved(&fixture, &fixture.source,
                                         epoch_two, epoch_two_size, 2u,
                                         epoch_three, &epoch_three_size);

    target.index = 1u;
    target.generation = 1u;
    ASSERT_TRUE(prepare_migration_record(fixture.authoritative, fixture.remote,
                                         target, UINT64_C(48), &used_target));
    seed_migration_automatic_history(&fixture, &used_target,
                                     epoch_two, &epoch_two_size);
    ASSERT_EQ(break_aspect_object_migrate_identity(
                  fixture.remote, source, target, fixture.source.identity),
              BREAK_RUNTIME_REJECTED);
    assert_migration_automatic_preserved(&fixture, &fixture.source,
                                         epoch_three, epoch_three_size, 3u,
                                         epoch_four, &epoch_four_size);
    assert_migration_automatic_preserved(&fixture, &used_target,
                                         epoch_two, epoch_two_size, 2u,
                                         target_next, &target_next_size);
    destroy_migration_fixture(&fixture);
}

TEST(aspect_identity_migration_same_slot_is_atomic_and_fresh)
{
    AspectMigrationFixture fixture;
    BreakOnlineHandle source;
    BreakOnlineHandle target;
    u32 health = 0u;
    ASSERT_TRUE(make_migration_fixture(&fixture, 0u, 1u));
    source = fixture.source.handle;
    target.index = source.index;
    target.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, source), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, source, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_set_u32(fixture.remote, source, 2u, 9u), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, source), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, source), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, source), 0u);
    assert_migration_fresh_target(&fixture, target);
    ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.replay,
                                 fixture.source.replay_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.conflict,
                                 fixture.source.conflict_size), BREAK_RUNTIME_STALE);
    assert_migration_new_baseline(&fixture, target);
    ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.replay,
                                 fixture.source.replay_size), BREAK_RUNTIME_STALE);
    destroy_migration_fixture(&fixture);
}

TEST(aspect_identity_migration_different_slot_retires_source_and_clears_target_history)
{
    AspectMigrationFixture fixture;
    AspectMigrationRecord old_target;
    BreakOnlineHandle source;
    BreakOnlineHandle target;
    BreakOnlineHandle retired_source;
    BreakOnlineHandle found = {0u, 0u};
    u32 health = 0u;
    ASSERT_TRUE(make_migration_fixture(&fixture, 0u, 1u));
    source = fixture.source.handle;
    target.index = 1u;
    target.generation = 1u;
    ASSERT_TRUE(prepare_migration_record(fixture.authoritative, fixture.remote,
                                         target, UINT64_C(48), &old_target));
    ASSERT_EQ(break_aspect_object_destroy(fixture.remote, target), BREAK_RUNTIME_OK);
    target.generation = 3u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, source), 0u);
    ASSERT_EQ(break_aspect_set_u32(fixture.remote, source, 2u, 9u), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.replay,
                                 fixture.source.replay_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(fixture.remote, old_target.replay, old_target.replay_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, old_target.identity, &found),
              BREAK_RUNTIME_STALE);
    assert_migration_fresh_target(&fixture, target);
    assert_migration_new_baseline(&fixture, target);

    retired_source.index = source.index;
    retired_source.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, target, retired_source,
                                                   fixture.source.identity),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, target), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, target, 2u, &health),
              BREAK_RUNTIME_STALE);
    assert_migration_fresh_target(&fixture, retired_source);
    assert_migration_new_baseline(&fixture, retired_source);
    ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.replay,
                                 fixture.source.replay_size), BREAK_RUNTIME_STALE);
    destroy_migration_fixture(&fixture);
}

typedef struct AspectMigrationThreadProbe {
    BreakAspectStore *store;
    BreakOnlineHandle source;
    BreakOnlineHandle target;
    u64 identity;
    BreakRuntimeError result;
} AspectMigrationThreadProbe;

static PLATFORM_THREAD_RET aspect_migration_off_owner(PLATFORM_THREAD_ARG user)
{
    AspectMigrationThreadProbe *probe = (AspectMigrationThreadProbe *)user;
    probe->result = break_aspect_object_migrate_identity(
        probe->store, probe->source, probe->target, probe->identity);
    return PLATFORM_THREAD_RETURN;
}

TEST(aspect_identity_migration_source_errors_are_atomic)
{
    AspectMigrationFixture fixture;
    AspectMigrationThreadProbe probe;
    PlatformThread thread;
    BreakOnlineHandle source;
    BreakOnlineHandle target;
    BreakOnlineHandle bad;
    ASSERT_TRUE(make_migration_fixture(&fixture, 0u, 1u));
    source = fixture.source.handle;
    target.index = source.index;
    target.generation = 2u;

    ASSERT_EQ(break_aspect_object_migrate_identity(NULL, source, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_REJECTED);
    assert_migration_source_unmodified(&fixture);
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, target, 0u),
              BREAK_RUNTIME_INVALID);
    assert_migration_source_unmodified(&fixture);
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, source,
                                                   fixture.source.identity),
              BREAK_RUNTIME_INVALID);
    assert_migration_source_unmodified(&fixture);

    bad.index = source.index;
    bad.generation = 0u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, bad, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_INVALID);
    assert_migration_source_unmodified(&fixture);
    bad = target;
    bad.generation = 0u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, bad,
                                                   fixture.source.identity),
              BREAK_RUNTIME_INVALID);
    assert_migration_source_unmodified(&fixture);
    bad = source;
    bad.index = 3u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, bad, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_INVALID);
    assert_migration_source_unmodified(&fixture);
    bad = target;
    bad.index = 3u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, bad,
                                                   fixture.source.identity),
              BREAK_RUNTIME_INVALID);
    assert_migration_source_unmodified(&fixture);

    bad.index = 1u;
    bad.generation = 1u;
    target.index = 1u;
    target.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, bad, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_STALE);
    assert_migration_source_unmodified(&fixture);
    bad = source;
    bad.generation = 2u;
    target.index = source.index;
    target.generation = 3u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, bad, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_STALE);
    assert_migration_source_unmodified(&fixture);
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_STALE);
    assert_migration_source_unmodified(&fixture);
    target.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, target,
                                                   fixture.source.identity + 1u),
              BREAK_RUNTIME_REJECTED);
    assert_migration_source_unmodified(&fixture);

    probe.store = fixture.remote;
    probe.source = source;
    probe.target = target;
    probe.identity = fixture.source.identity;
    probe.result = BREAK_RUNTIME_OK;
    ASSERT_TRUE(platform_thread_create(&thread, aspect_migration_off_owner, &probe));
    platform_thread_join(thread);
    ASSERT_EQ(probe.result, BREAK_RUNTIME_REJECTED);
    assert_migration_source_unmodified(&fixture);
    destroy_migration_fixture(&fixture);

    ASSERT_TRUE(make_migration_fixture(&fixture, 0u, UINT32_MAX));
    source = fixture.source.handle;
    target.index = source.index;
    target.generation = 1u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_OVERLOAD);
    assert_migration_source_unmodified(&fixture);
    destroy_migration_fixture(&fixture);
}

TEST(aspect_identity_migration_unbound_and_disabled_stores_are_atomic)
{
    BreakAspectStore *store = make_store_mode(1u, true);
    BreakOnlineHandle source;
    BreakOnlineHandle target;
    u32 health = 0u;
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(register_defaults(store));
    ASSERT_EQ(break_aspect_object_create(store, &source), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(store, source, 2u, 17u), BREAK_RUNTIME_OK);
    target.index = source.index;
    target.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity(store, source, target, UINT64_C(49)),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(store, source), 0u);
    ASSERT_EQ(break_aspect_get_u32(store, source, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 17u);
    ASSERT_EQ(break_aspect_active_mask(store, source), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(store, source), 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(store, source), 0u);
    break_aspect_store_destroy(store);

    store = make_store(1u);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(register_defaults(store));
    ASSERT_EQ(break_aspect_object_create(store, &source), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(store, source, 2u, 19u), BREAK_RUNTIME_OK);
    target.index = source.index;
    target.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity(store, source, target, UINT64_C(49)),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(store, source), 0u);
    ASSERT_EQ(break_aspect_get_u32(store, source, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 19u);
    ASSERT_EQ(break_aspect_active_mask(store, source), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(store, source), 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(store, source), 0u);
    break_aspect_store_destroy(store);
}

static void assert_duplicate_identity_migration_rejected(u32 source_index, bool same_slot)
{
    AspectMigrationFixture fixture;
    AspectMigrationRecord conflict;
    BreakOnlineHandle source;
    BreakOnlineHandle target;
    BreakOnlineHandle first;
    BreakOnlineHandle found = {0u, 0u};
    u32 conflict_index = 1u - source_index;
    u32 health = 0u;
    ASSERT_TRUE(make_migration_fixture(&fixture, source_index, 1u));
    source = fixture.source.handle;
    target.index = conflict_index;
    target.generation = 1u;
    ASSERT_TRUE(prepare_migration_record(fixture.authoritative, fixture.remote,
                                         target, UINT64_C(52), &conflict));
    ASSERT_EQ(break_aspect_test_force_identity(fixture.remote, conflict.handle,
                                               fixture.source.identity), BREAK_RUNTIME_OK);
    if (same_slot) {
        target = source;
        target.generation = 2u;
    } else {
        target.index = 2u;
        target.generation = 1u;
    }
    first = source_index < conflict_index ? source : conflict.handle;

    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, target,
                                                   fixture.source.identity),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, source), fixture.source.identity);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, source, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 301u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, source), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, source), 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, source), 1u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, conflict.handle),
              fixture.source.identity);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, conflict.handle, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 301u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, conflict.handle),
              UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, conflict.handle), 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, conflict.handle), 1u);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, fixture.source.identity,
                                                &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == first.index && found.generation == first.generation);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, target), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, target, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, target), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, target), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, target), 0u);
    ASSERT_EQ(break_aspect_schema_hash(fixture.remote), fixture.schema_hash);
    if (source_index < conflict_index) {
        ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.replay,
                                     fixture.source.replay_size), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.conflict,
                                     fixture.source.conflict_size), BREAK_RUNTIME_STALE);
        ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, source), 1u);
        ASSERT_EQ(break_aspect_object_revision(fixture.remote, source), 1u);
    }
    destroy_migration_fixture(&fixture);
}

TEST(aspect_identity_migration_target_errors_and_id_conflict_are_atomic)
{
    AspectMigrationFixture fixture;
    AspectMigrationRecord used_target;
    AspectMigrationRecord conflict;
    BreakOnlineHandle source;
    BreakOnlineHandle placeholder;
    BreakOnlineHandle found = {0u, 0u};
    u32 health = 0u;
    ASSERT_TRUE(make_migration_fixture(&fixture, 0u, 1u));
    source = fixture.source.handle;
    placeholder.index = 1u;
    placeholder.generation = 1u;
    ASSERT_TRUE(prepare_migration_record(fixture.authoritative, fixture.remote,
                                         placeholder, UINT64_C(50), &used_target));
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, placeholder,
                                                   fixture.source.identity),
              BREAK_RUNTIME_REJECTED);
    assert_migration_source_unmodified(&fixture);
    assert_migration_record_unmodified(&fixture, &used_target);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, used_target.identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == used_target.handle.index &&
                found.generation == used_target.handle.generation);

    placeholder.index = 2u;
    placeholder.generation = 1u;
    ASSERT_EQ(break_aspect_object_adopt(fixture.remote, placeholder), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, placeholder,
                                                   fixture.source.identity),
              BREAK_RUNTIME_REJECTED);
    assert_migration_source_unmodified(&fixture);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, placeholder), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, placeholder, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, placeholder), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, placeholder), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, placeholder), 0u);

    ASSERT_EQ(break_aspect_object_destroy(fixture.remote, placeholder), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, placeholder,
                                                   fixture.source.identity),
              BREAK_RUNTIME_STALE);
    assert_migration_source_unmodified(&fixture);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, placeholder), 0u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, placeholder), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, placeholder), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, placeholder), 0u);
    destroy_migration_fixture(&fixture);

    ASSERT_TRUE(make_migration_fixture(&fixture, 1u, 1u));
    source = fixture.source.handle;
    placeholder.index = 0u;
    placeholder.generation = 1u;
    ASSERT_TRUE(prepare_migration_record(fixture.authoritative, fixture.remote,
                                         placeholder, UINT64_C(51), &conflict));
    ASSERT_EQ(break_aspect_test_force_identity(fixture.remote, placeholder,
                                               fixture.source.identity), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, fixture.source.identity,
                                                &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == placeholder.index && found.generation == placeholder.generation);
    placeholder = source;
    placeholder.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, source, placeholder,
                                                   fixture.source.identity),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, source), fixture.source.identity);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, source, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 301u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, source), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, source), 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, source), 1u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, conflict.handle),
              fixture.source.identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, fixture.source.identity,
                                                &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == conflict.handle.index &&
                found.generation == conflict.handle.generation);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, placeholder), 0u);
    ASSERT_EQ(break_aspect_schema_hash(fixture.remote), fixture.schema_hash);
    destroy_migration_fixture(&fixture);
}

TEST(aspect_identity_migration_rejects_duplicates_in_both_slot_orders)
{
    u32 source_index;
    u32 same_slot;
    for (source_index = 0u; source_index < 2u; ++source_index) {
        for (same_slot = 0u; same_slot < 2u; ++same_slot) {
            assert_duplicate_identity_migration_rejected(source_index, same_slot != 0u);
        }
    }
}

typedef struct AspectAutomaticHistoryTracker {
    const AspectMigrationRecord *record;
    u8 previous[256];
    usize previous_size;
    u64 epoch;
} AspectAutomaticHistoryTracker;

typedef struct AspectCrossStoreProbe {
    AspectMigrationFixture source;
    AspectMigrationFixture target;
    AspectAutomaticHistoryTracker source_history;
    AspectAutomaticHistoryTracker retired_target_history;
    BreakAspectTestSlotState retired_target_state;
    BreakOnlineHandle source_handle;
    BreakOnlineHandle retired_target;
} AspectCrossStoreProbe;

typedef struct AspectCrossStoreThreadProbe {
    BreakAspectStore *source_store;
    BreakOnlineHandle source;
    BreakAspectStore *target_store;
    BreakOnlineHandle target;
    u64 identity;
    BreakRuntimeError result;
} AspectCrossStoreThreadProbe;

typedef struct AspectStoreCreateThreadProbe {
    BreakAspectStore *store;
    atomic_int state;
    bool ok;
} AspectStoreCreateThreadProbe;

static void init_cross_store_history(AspectMigrationFixture *fixture,
                                     const AspectMigrationRecord *record,
                                     AspectAutomaticHistoryTracker *tracker)
{
    memset(tracker, 0, sizeof(*tracker));
    tracker->record = record;
    seed_migration_automatic_history(fixture, record, tracker->previous,
                                     &tracker->previous_size);
    tracker->epoch = 2u;
}

static void assert_cross_store_history(AspectMigrationFixture *fixture,
                                       AspectAutomaticHistoryTracker *tracker)
{
    BreakOnlineHandle found = {0u, 0u};
    u8 next[256];
    usize next_size = 0u;
    assert_migration_automatic_preserved(fixture, tracker->record,
                                         tracker->previous, tracker->previous_size,
                                         tracker->epoch, next, &next_size);
    memcpy(tracker->previous, next, next_size);
    tracker->previous_size = next_size;
    tracker->epoch++;
    ASSERT_EQ(break_aspect_object_find_identity(fixture->remote, tracker->record->identity,
                                                &found), BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == tracker->record->handle.index &&
                found.generation == tracker->record->handle.generation);
}

static bool make_cross_store_probe(AspectCrossStoreProbe *probe,
                                   u32 source_index, u32 source_generation)
{
    memset(probe, 0, sizeof(*probe));
    if (!make_migration_fixture(&probe->source, source_index, source_generation) ||
        !make_migration_fixture(&probe->target, 0u, 1u)) return false;
    probe->source_handle = probe->source.source.handle;
    probe->retired_target = probe->target.source.handle;
    probe->retired_target.generation = 2u;
    init_cross_store_history(&probe->source, &probe->source.source,
                             &probe->source_history);
    init_cross_store_history(&probe->target, &probe->target.source,
                             &probe->retired_target_history);
    if (break_aspect_object_destroy(probe->target.remote,
                                    probe->target.source.handle) != BREAK_RUNTIME_OK) return false;
    return break_aspect_test_slot_state(probe->target.remote, probe->retired_target.index,
                                        &probe->retired_target_state) == BREAK_RUNTIME_OK;
}

static void destroy_cross_store_probe(AspectCrossStoreProbe *probe)
{
    destroy_migration_fixture(&probe->source);
    destroy_migration_fixture(&probe->target);
}

static void assert_cross_store_unused_target(const AspectCrossStoreProbe *probe)
{
    BreakAspectTestSlotState state;
    u32 health = 0u;
    memset(&state, 0, sizeof(state));
    ASSERT_EQ(break_aspect_test_slot_state(probe->target.remote, probe->retired_target.index,
                                           &state), BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(&state, &probe->retired_target_state, sizeof(state)) == 0);
    ASSERT_EQ(break_aspect_object_identity(probe->target.remote, probe->retired_target), 0u);
    ASSERT_EQ(break_aspect_get_u32(probe->target.remote, probe->retired_target, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_active_mask(probe->target.remote, probe->retired_target), 0u);
    ASSERT_EQ(break_aspect_object_revision(probe->target.remote, probe->retired_target), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe->target.remote, probe->retired_target), 0u);
    ASSERT_EQ(break_aspect_apply(probe->target.remote, probe->target.source.replay,
                                 probe->target.source.replay_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe->target.remote, probe->target.source.conflict,
                                 probe->target.source.conflict_size), BREAK_RUNTIME_STALE);
}

static void assert_cross_store_source_and_unused_target(AspectCrossStoreProbe *probe)
{
    assert_cross_store_history(&probe->source, &probe->source_history);
    assert_cross_store_unused_target(probe);
}

static void assert_forced_conflict_unmodified(AspectMigrationFixture *fixture,
                                               const AspectMigrationRecord *record)
{
    u32 health = 0u;
    ASSERT_EQ(break_aspect_object_identity(fixture->remote, record->handle),
              fixture->source.identity);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, record->handle, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 301u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, record->handle), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, record->handle), 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, record->handle), 1u);
}

static void assert_cross_store_handoff_fresh(AspectCrossStoreProbe *probe,
                                              BreakOnlineHandle target,
                                              const AspectMigrationRecord *old_target,
                                              const AspectMigrationRecord *bystander)
{
    BreakOnlineHandle found = {0u, 0u};
    u8 automatic[256], control[256];
    usize automatic_size = 0u, control_size = 0u;
    u32 health = 0u;
    ASSERT_EQ(break_aspect_object_identity(probe->source.remote, probe->source_handle), 0u);
    ASSERT_EQ(break_aspect_object_find_identity(probe->source.remote,
                                                probe->source.source.identity, &found),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(probe->source.remote, probe->source_handle, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(probe->target.remote, target),
              probe->source.source.identity);
    ASSERT_EQ(break_aspect_object_find_identity(probe->target.remote,
                                                probe->source.source.identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == target.index && found.generation == target.generation);
    ASSERT_EQ(break_aspect_get_u32(probe->target.remote, target, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_active_mask(probe->target.remote, target), 0u);
    ASSERT_EQ(break_aspect_object_revision(probe->target.remote, target), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe->target.remote, target), 0u);
    ASSERT_EQ(break_aspect_apply(probe->source.remote, probe->source.source.replay,
                                 probe->source.source.replay_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe->target.remote, probe->source.source.replay,
                                 probe->source.source.replay_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe->target.remote, old_target->replay,
                                 old_target->replay_size), BREAK_RUNTIME_STALE);

    ASSERT_EQ(break_aspect_set_u32(probe->target.remote, target, 2u, 7u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(probe->target.remote, target, UINT64_C(1) << 1u,
                                  BREAK_ASPECT_BASELINE, automatic, sizeof(automatic),
                                  &automatic_size), BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(automatic, "BRA2", 4u) == 0);
    ASSERT_EQ(automatic[28], 1u);
    ASSERT_EQ(break_aspect_encode_with_epoch(probe->target.remote, target,
                                              UINT64_C(1) << 1u, BREAK_ASPECT_BASELINE, 1u,
                                              control, sizeof(control), &control_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(automatic_size, control_size);
    ASSERT_TRUE(memcmp(automatic, control, control_size) == 0);
    ASSERT_EQ(break_aspect_apply(probe->target.remote, automatic, automatic_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(probe->target.remote, target), 1u);
    ASSERT_EQ(break_aspect_get_u32(probe->target.remote, target, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 7u);
    ASSERT_EQ(break_aspect_apply(probe->target.remote, probe->source.source.replay,
                                 probe->source.source.replay_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe->target.remote, old_target->replay,
                                 old_target->replay_size), BREAK_RUNTIME_STALE);
    assert_migration_record_unmodified(&probe->target, bystander);
}

static PLATFORM_THREAD_RET aspect_cross_store_off_owner(PLATFORM_THREAD_ARG user)
{
    AspectCrossStoreThreadProbe *probe = (AspectCrossStoreThreadProbe *)user;
    probe->result = break_aspect_object_migrate_identity_across_stores(
        probe->source_store, probe->source, probe->target_store, probe->target,
        probe->identity);
    return PLATFORM_THREAD_RETURN;
}

static PLATFORM_THREAD_RET aspect_store_create_off_owner(PLATFORM_THREAD_ARG user)
{
    AspectStoreCreateThreadProbe *probe = (AspectStoreCreateThreadProbe *)user;
    probe->store = make_store_mode(3u, true);
    probe->ok = probe->store && register_defaults(probe->store);
    atomic_store_explicit(&probe->state, 1, memory_order_release);
    while (atomic_load_explicit(&probe->state, memory_order_acquire) != 2) {
        platform_thread_yield();
    }
    break_aspect_store_destroy(probe->store);
    return PLATFORM_THREAD_RETURN;
}

TEST(aspect_cross_store_handoff_same_index_is_atomic_and_fresh)
{
    AspectCrossStoreProbe probe;
    AspectMigrationRecord bystander;
    BreakOnlineHandle target;
    BreakOnlineHandle bystander_handle = {2u, 1u};
    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    target = probe.retired_target;
    ASSERT_TRUE(prepare_migration_record(probe.target.authoritative, probe.target.remote,
                                         bystander_handle, UINT64_C(60), &bystander));
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle,
                  probe.target.remote, target, probe.source.source.identity),
              BREAK_RUNTIME_OK);
    assert_cross_store_handoff_fresh(&probe, target, &probe.target.source, &bystander);
    destroy_cross_store_probe(&probe);
}

TEST(aspect_cross_store_handoff_different_slot_clears_target_history)
{
    AspectCrossStoreProbe probe;
    AspectMigrationRecord old_target;
    AspectMigrationRecord bystander;
    AspectAutomaticHistoryTracker old_target_history;
    BreakOnlineHandle old_target_handle = {1u, 1u};
    BreakOnlineHandle bystander_handle = {2u, 1u};
    BreakOnlineHandle target;
    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    ASSERT_TRUE(prepare_migration_record(probe.target.authoritative, probe.target.remote,
                                         old_target_handle, UINT64_C(48), &old_target));
    init_cross_store_history(&probe.target, &old_target, &old_target_history);
    ASSERT_EQ(break_aspect_object_destroy(probe.target.remote, old_target_handle),
              BREAK_RUNTIME_OK);
    target = old_target_handle;
    target.generation = 3u;
    ASSERT_TRUE(prepare_migration_record(probe.target.authoritative, probe.target.remote,
                                         bystander_handle, UINT64_C(60), &bystander));
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle,
                  probe.target.remote, target, probe.source.source.identity),
              BREAK_RUNTIME_OK);
    assert_cross_store_handoff_fresh(&probe, target, &old_target, &bystander);
    destroy_cross_store_probe(&probe);
}

TEST(aspect_cross_store_handoff_source_errors_are_atomic)
{
    AspectCrossStoreProbe probe;
    AspectCrossStoreThreadProbe thread_probe;
    PlatformThread thread;
    BreakOnlineHandle bad;
    BreakOnlineHandle target;
    BreakAspectStore *unbound;
    BreakOnlineHandle unbound_handle;
    u32 health = 0u;
    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    target = probe.retired_target;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  NULL, probe.source_handle, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    assert_cross_store_source_and_unused_target(&probe);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, NULL, target,
                  probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    assert_cross_store_source_and_unused_target(&probe);
    bad = probe.source_handle;
    bad.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.source.remote, bad,
                  probe.source.source.identity), BREAK_RUNTIME_INVALID);
    assert_cross_store_source_and_unused_target(&probe);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote, target, 0u),
              BREAK_RUNTIME_INVALID);
    assert_cross_store_source_and_unused_target(&probe);

    bad = probe.source_handle;
    bad.generation = 0u;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, bad, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_INVALID);
    assert_cross_store_source_and_unused_target(&probe);
    bad.index = 3u;
    bad.generation = 1u;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, bad, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_INVALID);
    assert_cross_store_source_and_unused_target(&probe);
    bad.index = 2u;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, bad, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_STALE);
    assert_cross_store_source_and_unused_target(&probe);
    bad = probe.source_handle;
    bad.generation = 3u;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, bad, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_STALE);
    assert_cross_store_source_and_unused_target(&probe);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote,
                  probe.source_handle, probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    assert_cross_store_source_and_unused_target(&probe);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote, target,
                  probe.source.source.identity + 1u), BREAK_RUNTIME_REJECTED);
    assert_cross_store_source_and_unused_target(&probe);

    unbound = make_store_mode(1u, true);
    ASSERT_NOT_NULL(unbound);
    ASSERT_TRUE(register_defaults(unbound));
    ASSERT_EQ(break_aspect_object_create(unbound, &unbound_handle), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(unbound, unbound_handle, 2u, 17u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  unbound, unbound_handle, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(unbound, unbound_handle), 0u);
    ASSERT_EQ(break_aspect_get_u32(unbound, unbound_handle, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 17u);
    ASSERT_EQ(break_aspect_object_revision(unbound, unbound_handle), 1u);
    break_aspect_store_destroy(unbound);
    assert_cross_store_source_and_unused_target(&probe);

    thread_probe.source_store = probe.source.remote;
    thread_probe.source = probe.source_handle;
    thread_probe.target_store = probe.target.remote;
    thread_probe.target = target;
    thread_probe.identity = probe.source.source.identity;
    thread_probe.result = BREAK_RUNTIME_OK;
    ASSERT_TRUE(platform_thread_create(&thread, aspect_cross_store_off_owner, &thread_probe));
    platform_thread_join(thread);
    ASSERT_EQ(thread_probe.result, BREAK_RUNTIME_REJECTED);
    assert_cross_store_source_and_unused_target(&probe);
    destroy_cross_store_probe(&probe);

    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, UINT32_MAX));
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote,
                  probe.retired_target, probe.source.source.identity), BREAK_RUNTIME_OVERLOAD);
    assert_cross_store_source_and_unused_target(&probe);
    destroy_cross_store_probe(&probe);
}

TEST(aspect_cross_store_handoff_target_errors_are_atomic)
{
    AspectCrossStoreProbe probe;
    AspectMigrationRecord used_target;
    AspectAutomaticHistoryTracker used_history;
    AspectStoreCreateThreadProbe create_probe;
    PlatformThread thread;
    BreakOnlineHandle target;
    BreakOnlineHandle used_handle = {1u, 1u};
    BreakAspectStore *other;
    BreakAspectSchema changed_schema = {2u, 2u, BREAK_ASPECT_U32, 4u};
    BreakRuntimeError off_owner_result;
    u32 health = 0u;
    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    target = probe.retired_target;
    target.generation = 0u;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_INVALID);
    assert_cross_store_source_and_unused_target(&probe);
    target = probe.retired_target;
    target.index = 3u;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_INVALID);
    assert_cross_store_source_and_unused_target(&probe);

    ASSERT_TRUE(prepare_migration_record(probe.target.authoritative, probe.target.remote,
                                         used_handle, UINT64_C(48), &used_target));
    init_cross_store_history(&probe.target, &used_target, &used_history);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote, used_handle,
                  probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    assert_cross_store_history(&probe.source, &probe.source_history);
    assert_cross_store_history(&probe.target, &used_history);

    target = probe.retired_target;
    ASSERT_EQ(break_aspect_object_adopt(probe.target.remote, target), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_object_identity(probe.target.remote, target), 0u);
    ASSERT_EQ(break_aspect_get_u32(probe.target.remote, target, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_active_mask(probe.target.remote, target), 0u);
    ASSERT_EQ(break_aspect_object_revision(probe.target.remote, target), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.target.remote, target), 0u);
    assert_cross_store_history(&probe.source, &probe.source_history);
    assert_cross_store_history(&probe.target, &used_history);
    destroy_cross_store_probe(&probe);

    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    other = make_store_mode(3u, true);
    ASSERT_NOT_NULL(other);
    ASSERT_EQ(break_aspect_schema_register(other, &changed_schema), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, other, probe.retired_target,
                  probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    break_aspect_store_destroy(other);
    assert_cross_store_source_and_unused_target(&probe);

    other = make_store_mode(3u, false);
    ASSERT_NOT_NULL(other);
    ASSERT_TRUE(register_defaults(other));
    ASSERT_EQ(break_aspect_object_adopt(other, probe.source_handle), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(other, probe.source_handle, 2u, 18u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  other, probe.source_handle, probe.target.remote, probe.retired_target,
                  probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_get_u32(other, probe.source_handle, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 18u);
    ASSERT_EQ(break_aspect_object_revision(other, probe.source_handle), 1u);
    break_aspect_store_destroy(other);
    assert_cross_store_source_and_unused_target(&probe);

    other = make_store_mode(3u, false);
    ASSERT_NOT_NULL(other);
    ASSERT_TRUE(register_defaults(other));
    ASSERT_EQ(break_aspect_object_adopt(other, probe.retired_target), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(other, probe.retired_target, 2u, 19u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, other, probe.retired_target,
                  probe.source.source.identity), BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_get_u32(other, probe.retired_target, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 19u);
    ASSERT_EQ(break_aspect_object_revision(other, probe.retired_target), 1u);
    break_aspect_store_destroy(other);
    assert_cross_store_source_and_unused_target(&probe);

    memset(&create_probe, 0, sizeof(create_probe));
    atomic_init(&create_probe.state, 0);
    ASSERT_TRUE(platform_thread_create(&thread, aspect_store_create_off_owner, &create_probe));
    while (atomic_load_explicit(&create_probe.state, memory_order_acquire) == 0) {
        platform_thread_yield();
    }
    off_owner_result = break_aspect_object_migrate_identity_across_stores(
        probe.source.remote, probe.source_handle, create_probe.store,
        probe.retired_target, probe.source.source.identity);
    atomic_store_explicit(&create_probe.state, 2, memory_order_release);
    platform_thread_join(thread);
    ASSERT_TRUE(create_probe.ok);
    ASSERT_EQ(off_owner_result, BREAK_RUNTIME_REJECTED);
    assert_cross_store_source_and_unused_target(&probe);
    destroy_cross_store_probe(&probe);

    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 2u));
    target = probe.retired_target;
    target.generation = 1u;
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.source.remote, probe.source_handle, probe.target.remote, target,
                  probe.source.source.identity), BREAK_RUNTIME_STALE);
    assert_cross_store_source_and_unused_target(&probe);
    destroy_cross_store_probe(&probe);
}

TEST(aspect_cross_store_handoff_rejects_duplicate_ids_in_both_stores)
{
    u32 source_index;
    u32 conflict_index;
    for (source_index = 0u; source_index < 2u; ++source_index) {
        AspectCrossStoreProbe probe;
        AspectMigrationRecord conflict;
        BreakOnlineHandle conflict_handle = {1u - source_index, 1u};
        BreakOnlineHandle first;
        BreakOnlineHandle found = {0u, 0u};
        ASSERT_TRUE(make_cross_store_probe(&probe, source_index, 1u));
        ASSERT_TRUE(prepare_migration_record(probe.source.authoritative, probe.source.remote,
                                             conflict_handle, UINT64_C(52), &conflict));
        ASSERT_EQ(break_aspect_test_force_identity(probe.source.remote, conflict_handle,
                                                   probe.source.source.identity),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                      probe.source.remote, probe.source_handle, probe.target.remote,
                      probe.retired_target, probe.source.source.identity),
                  BREAK_RUNTIME_REJECTED);
        first = source_index < conflict_handle.index ? probe.source_handle : conflict_handle;
        ASSERT_EQ(break_aspect_object_find_identity(probe.source.remote,
                                                    probe.source.source.identity, &found),
                  BREAK_RUNTIME_OK);
        ASSERT_TRUE(found.index == first.index && found.generation == first.generation);
        ASSERT_EQ(break_aspect_test_force_identity(probe.source.remote, conflict_handle,
                                                   UINT64_C(52)), BREAK_RUNTIME_OK);
        assert_cross_store_history(&probe.source, &probe.source_history);
        assert_migration_record_unmodified(&probe.source, &conflict);
        assert_cross_store_unused_target(&probe);
        destroy_cross_store_probe(&probe);
    }
    for (conflict_index = 1u; conflict_index < 3u; ++conflict_index) {
        AspectCrossStoreProbe probe;
        AspectMigrationRecord conflict;
        BreakOnlineHandle conflict_handle = {conflict_index, 1u};
        ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
        ASSERT_TRUE(prepare_migration_record(probe.target.authoritative, probe.target.remote,
                                             conflict_handle, UINT64_C(52), &conflict));
        ASSERT_EQ(break_aspect_test_force_identity(probe.target.remote, conflict_handle,
                                                   probe.source.source.identity),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                      probe.source.remote, probe.source_handle, probe.target.remote,
                      probe.retired_target, probe.source.source.identity),
                  BREAK_RUNTIME_REJECTED);
        assert_cross_store_history(&probe.source, &probe.source_history);
        assert_forced_conflict_unmodified(&probe.target, &conflict);
        assert_cross_store_unused_target(&probe);
        destroy_cross_store_probe(&probe);
    }
}

TEST(aspect_cross_store_state_handoff_copies_active_values_with_fresh_epochs)
{
    AspectCrossStoreProbe probe;
    AspectMigrationRecord bystander;
    BreakOnlineHandle bystander_handle = {2u, 1u};
    BreakOnlineHandle found = {0u, 0u};
    BreakOnlineHandle target;
    BreakAspectTestSlotState state;
    u8 bytes[16];
    u8 automatic[256], control[256];
    usize automatic_size = 0u, control_size = 0u;
    u32 bytes_size = 0u;
    u32 health = 0u;
    f32 position = 0.0f;
    i32 signed_value = 0;
    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    target = probe.retired_target;
    ASSERT_EQ(break_aspect_set_u32(probe.source.remote, probe.source_handle, 2u, 7u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_f32(probe.source.remote, probe.source_handle, 1u, 1.5f),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_bytes(probe.source.remote, probe.source_handle, 3u, "abc", 3u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_i32(probe.source.remote, probe.source_handle, 4u, -9),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(probe.source.remote, probe.source_handle), 6u);
    ASSERT_TRUE(prepare_migration_record(probe.target.authoritative, probe.target.remote,
                                         bystander_handle, UINT64_C(60), &bystander));
    ASSERT_EQ(break_aspect_object_migrate_state_across_stores(
                  probe.source.remote, probe.source_handle,
                  probe.target.remote, target, probe.source.source.identity),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(probe.source.remote, probe.source_handle), 0u);
    ASSERT_EQ(break_aspect_object_find_identity(probe.source.remote,
                                                probe.source.source.identity, &found),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(probe.target.remote, target),
              probe.source.source.identity);
    ASSERT_EQ(break_aspect_object_find_identity(probe.target.remote,
                                                probe.source.source.identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == target.index && found.generation == target.generation);
    ASSERT_EQ(break_aspect_get_u32(probe.target.remote, target, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 7u);
    ASSERT_EQ(break_aspect_get_f32(probe.target.remote, target, 1u, &position), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(position, 1.5f, 0.0001f);
    ASSERT_EQ(break_aspect_get_bytes(probe.target.remote, target, 3u, bytes, sizeof(bytes),
                                     &bytes_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(bytes_size, 3u);
    ASSERT_TRUE(memcmp(bytes, "abc", 3u) == 0);
    ASSERT_EQ(break_aspect_get_i32(probe.target.remote, target, 4u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(signed_value, -9);
    ASSERT_EQ(break_aspect_active_mask(probe.target.remote, target),
              (UINT64_C(1) << 0u) | (UINT64_C(1) << 1u) |
              (UINT64_C(1) << 2u) | (UINT64_C(1) << 3u));
    ASSERT_EQ(break_aspect_object_revision(probe.target.remote, target), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.target.remote, target), 0u);
    memset(&state, 0, sizeof(state));
    ASSERT_EQ(break_aspect_test_slot_state(probe.target.remote, target.index, &state),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(state.used && state.schema_locked);
    ASSERT_EQ(state.record_epoch, 0u);
    ASSERT_EQ(state.record_hash, 0u);
    ASSERT_EQ(state.encoder_epoch, 0u);
    ASSERT_EQ(state.encoder_hash, 0u);
    ASSERT_EQ(break_aspect_apply(probe.target.remote, probe.source.source.replay,
                                 probe.source.source.replay_size), BREAK_RUNTIME_STALE);

    ASSERT_EQ(break_aspect_encode(probe.target.remote, target,
                                  break_aspect_active_mask(probe.target.remote, target),
                                  BREAK_ASPECT_BASELINE, automatic, sizeof(automatic),
                                  &automatic_size), BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(automatic, "BRA2", 4u) == 0);
    ASSERT_EQ(automatic[28], 1u);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  probe.target.remote, target,
                  break_aspect_active_mask(probe.target.remote, target),
                  BREAK_ASPECT_BASELINE, 1u, control, sizeof(control), &control_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(automatic_size, control_size);
    ASSERT_TRUE(memcmp(automatic, control, control_size) == 0);
    ASSERT_EQ(break_aspect_apply(probe.target.remote, automatic, automatic_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.target.remote, target), 1u);
    ASSERT_EQ(break_aspect_object_revision(probe.target.remote, target), 0u);
    ASSERT_EQ(break_aspect_set_u32(probe.target.remote, target, 2u, 8u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(probe.target.remote, target), 1u);
    ASSERT_EQ(break_aspect_apply(probe.target.remote, probe.source.source.replay,
                                 probe.source.source.replay_size), BREAK_RUNTIME_STALE);
    assert_migration_record_unmodified(&probe.target, &bystander);
    destroy_cross_store_probe(&probe);
}

TEST(aspect_cross_store_state_handoff_zero_length_and_dormant)
{
    AspectCrossStoreProbe probe;
    BreakOnlineHandle target;
    BreakAspectTestSlotState state;
    BreakAspectTestValueState value;
    u8 zero[BREAK_ASPECT_HARD_MAX_VALUE_BYTES] = {0};
    u32 aspect_id;
    u8 bytes[4];
    u8 dormant[256], baseline[256];
    usize dormant_size = 0u, baseline_size = 0u;
    u32 bytes_size = 99u;
    u32 health = 0u;
    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    target = probe.retired_target;
    ASSERT_EQ(break_aspect_set_bytes(probe.source.remote, probe.source_handle, 3u, NULL, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_state_across_stores(
                  probe.source.remote, probe.source_handle,
                  probe.target.remote, target, probe.source.source.identity),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_bytes(probe.target.remote, target, 3u, bytes, sizeof(bytes),
                                     &bytes_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(bytes_size, 0u);
    ASSERT_EQ(break_aspect_get_u32(probe.target.remote, target, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    ASSERT_EQ(break_aspect_active_mask(probe.target.remote, target),
              (UINT64_C(1) << 1u) | (UINT64_C(1) << 2u));
    ASSERT_EQ(break_aspect_object_revision(probe.target.remote, target), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.target.remote, target), 0u);
    destroy_cross_store_probe(&probe);

    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    target = probe.retired_target;
    ASSERT_EQ(break_aspect_encode_with_epoch(probe.source.remote, probe.source_handle, 0u,
                                              BREAK_ASPECT_DORMANT, 3u, dormant,
                                              sizeof(dormant), &dormant_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(probe.source.remote, dormant, dormant_size), BREAK_RUNTIME_OK);
    memset(&value, 0, sizeof(value));
    ASSERT_EQ(break_aspect_test_slot_value_state(probe.source.remote, probe.source_handle.index,
                                                 2u, &value), BREAK_RUNTIME_OK);
    ASSERT_EQ(value.size, 4u);
    ASSERT_TRUE(memcmp(value.bytes, zero, sizeof(value.bytes)) != 0);
    ASSERT_EQ(break_aspect_active_mask(probe.source.remote, probe.source_handle), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.source.remote, probe.source_handle), 3u);
    ASSERT_EQ(break_aspect_object_migrate_state_across_stores(
                  probe.source.remote, probe.source_handle,
                  probe.target.remote, target, probe.source.source.identity),
              BREAK_RUNTIME_OK);
    for (aspect_id = 1u; aspect_id <= BREAK_ASPECT_MAX_SCHEMAS; ++aspect_id) {
        memset(&value, 0, sizeof(value));
        ASSERT_EQ(break_aspect_test_slot_value_state(probe.target.remote, target.index,
                                                     aspect_id, &value), BREAK_RUNTIME_OK);
        ASSERT_EQ(value.size, 0u);
        ASSERT_TRUE(memcmp(value.bytes, zero, sizeof(value.bytes)) == 0);
    }
    memset(&state, 0, sizeof(state));
    ASSERT_EQ(break_aspect_test_slot_state(probe.target.remote, target.index, &state),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(state.used && state.dormant);
    ASSERT_EQ(state.active_mask, 0u);
    ASSERT_EQ(state.revision, 0u);
    ASSERT_EQ(state.record_epoch, 0u);
    ASSERT_EQ(state.encoder_epoch, 0u);
    ASSERT_EQ(break_aspect_get_u32(probe.target.remote, target, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_apply(probe.target.remote, dormant, dormant_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_encode(probe.target.remote, target, 0u, BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(baseline[28], 1u);
    ASSERT_EQ(break_aspect_apply(probe.target.remote, baseline, baseline_size), BREAK_RUNTIME_OK);
    memset(&state, 0, sizeof(state));
    ASSERT_EQ(break_aspect_test_slot_state(probe.target.remote, target.index, &state),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(state.dormant);
    ASSERT_EQ(state.record_epoch, 1u);
    ASSERT_EQ(state.revision, 0u);
    destroy_cross_store_probe(&probe);
}

TEST(aspect_cross_store_state_handoff_supports_different_value_strides)
{
    BreakAspectStoreConfig source_config = {3u, 16u, 256u, true};
    BreakAspectStoreConfig target_config = {3u, 32u, 256u, true};
    BreakAspectStore *source_store = NULL;
    BreakAspectStore *target_store = NULL;
    BreakOnlineHandle source;
    BreakOnlineHandle target;
    BreakOnlineHandle found = {0u, 0u};
    u8 bytes[8];
    u32 bytes_size = 0u;
    u32 health = 0u;
    ASSERT_EQ(break_aspect_store_create(&source_config, &source_store), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_store_create(&target_config, &target_store), BREAK_RUNTIME_OK);
    ASSERT_TRUE(register_defaults(source_store));
    ASSERT_TRUE(register_defaults(target_store));
    ASSERT_EQ(break_aspect_object_create(source_store, &source), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_bind_identity(source_store, source, UINT64_C(47)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(source_store, source, 2u, 7u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_bytes(source_store, source, 3u, "abc", 3u), BREAK_RUNTIME_OK);
    target = source;
    ASSERT_EQ(break_aspect_object_adopt(target_store, target), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_destroy(target_store, target), BREAK_RUNTIME_OK);
    target.generation = 2u;
    ASSERT_EQ(break_aspect_object_migrate_state_across_stores(
                  source_store, source, target_store, target, UINT64_C(47)), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_find_identity(source_store, UINT64_C(47), &found),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(target_store, target, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 7u);
    ASSERT_EQ(break_aspect_get_bytes(target_store, target, 3u, bytes, sizeof(bytes), &bytes_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(bytes_size, 3u);
    ASSERT_TRUE(memcmp(bytes, "abc", 3u) == 0);
    ASSERT_EQ(break_aspect_active_mask(target_store, target),
              (UINT64_C(1) << 1u) | (UINT64_C(1) << 2u));
    ASSERT_EQ(break_aspect_object_revision(target_store, target), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(target_store, target), 0u);
    break_aspect_store_destroy(source_store);
    break_aspect_store_destroy(target_store);
}

TEST(aspect_cross_store_state_handoff_rejection_is_atomic)
{
    AspectCrossStoreProbe probe;
    ASSERT_TRUE(make_cross_store_probe(&probe, 0u, 1u));
    ASSERT_EQ(break_aspect_object_migrate_state_across_stores(
                  probe.source.remote, probe.source_handle,
                  probe.target.remote, probe.source_handle, probe.source.source.identity),
              BREAK_RUNTIME_REJECTED);
    assert_cross_store_source_and_unused_target(&probe);
    destroy_cross_store_probe(&probe);
}

static void assert_exhausted_target_migration_rejected(bool across_stores)
{
    AspectMigrationFixture source;
    AspectMigrationFixture target;
    AspectMigrationRecord same_store_target;
    AspectAutomaticHistoryTracker source_history;
    BreakAspectStore *target_store;
    BreakAspectStore *target_authority;
    BreakOnlineHandle target_handle = {1u, UINT32_MAX};
    BreakAspectTestSlotState before;
    BreakAspectTestSlotState after;
    BreakRuntimeError migration_result;
    u8 old_packet[256];
    u8 fresh_packet[256];
    usize old_size = 0u;
    usize fresh_size = 0u;

    ASSERT_TRUE(make_migration_fixture(&source, 0u, 1u));
    init_cross_store_history(&source, &source.source, &source_history);
    if (across_stores) {
        ASSERT_TRUE(make_migration_fixture(&target, target_handle.index,
                                           target_handle.generation));
        target_store = target.remote;
        target_authority = target.authoritative;
    } else {
        ASSERT_TRUE(prepare_migration_record(source.authoritative, source.remote,
                                             target_handle, UINT64_C(48),
                                             &same_store_target));
        target_store = source.remote;
        target_authority = source.authoritative;
    }
    ASSERT_EQ(break_aspect_test_force_identity(target_store, target_handle,
                                               source.source.identity), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_test_force_identity(target_authority, target_handle,
                                               source.source.identity), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(target_authority, target_handle,
                                              UINT64_C(1) << 1u,
                                              BREAK_ASPECT_BASELINE, 7u,
                                              old_packet, sizeof(old_packet), &old_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_destroy(target_store, target_handle), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_test_slot_state(target_store, target_handle.index, &before),
              BREAK_RUNTIME_OK);

    if (across_stores) {
        migration_result = break_aspect_object_migrate_identity_across_stores(
            source.remote, source.source.handle, target_store, target_handle,
            source.source.identity);
    } else {
        migration_result = break_aspect_object_migrate_identity(
            source.remote, source.source.handle, target_handle, source.source.identity);
    }
    if (migration_result == BREAK_RUNTIME_OK) {
        ASSERT_EQ(break_aspect_set_u32(target_store, target_handle, 2u, 7u),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_encode_with_epoch(target_store, target_handle,
                                                  UINT64_C(1) << 1u,
                                                  BREAK_ASPECT_BASELINE, 1u,
                                                  fresh_packet, sizeof(fresh_packet),
                                                  &fresh_size), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_apply(target_store, fresh_packet, fresh_size),
                  BREAK_RUNTIME_OK);
    }
    ASSERT_EQ(break_aspect_apply(target_store, old_packet, old_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(migration_result, BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(break_aspect_test_slot_state(target_store, target_handle.index, &after),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(&before, &after, sizeof(before)) == 0);
    ASSERT_EQ(break_aspect_object_identity(target_store, target_handle), 0u);
    assert_cross_store_history(&source, &source_history);
    destroy_migration_fixture(&source);
    if (across_stores) destroy_migration_fixture(&target);
}

TEST(aspect_identity_migration_rejects_exhausted_target_generation)
{
    assert_exhausted_target_migration_rejected(false);
}

TEST(aspect_cross_store_handoff_rejects_exhausted_target_generation)
{
    assert_exhausted_target_migration_rejected(true);
}

TEST_MAIN_BEGIN()
    RUN_TEST(aspect_health_delta_has_hand_derived_mask_and_varint);
    RUN_TEST(aspect_malformed_delta_never_partially_mutates_remote);
    RUN_TEST(aspect_stale_object_handle_cannot_access_reused_slot);
    RUN_TEST(aspect_signed_float_bytes_and_same_value_rules);
    RUN_TEST(aspect_schema_validation_and_output_capacity_are_atomic);
    RUN_TEST(aspect_remote_destroy_then_gen2_create_and_adopt_works);
    RUN_TEST(aspect_dormant_and_destroy_apply_changes_ghost_state);
    RUN_TEST(aspect_automatic_epochs_survive_budget_retry_and_same_value_wakeup);
    RUN_TEST(aspect_automatic_epoch_replay_and_conflict_are_atomic);
    RUN_TEST(aspect_revision_overflow_preserves_previous_value);
    RUN_TEST(aspect_automatic_epoch_exhaustion_is_atomic);
    RUN_TEST(aspect_smaller_epoch_is_rejected_without_revision_writeback);
    RUN_TEST(aspect_record_epoch_tracks_remote_records_not_local_revision);
    RUN_TEST(aspect_identity_binding_and_bra2_golden_packet);
    RUN_TEST(aspect_identity_rejects_disabled_conflicting_and_stale_handles);
    RUN_TEST(aspect_bra2_apply_binds_identity_and_rejects_mismatch_atomically);
    RUN_TEST(aspect_bra2_apply_rejects_disabled_store_without_record);
    RUN_TEST(aspect_bra2_malformed_first_records_allow_valid_retry);
    RUN_TEST(aspect_bra2_apply_rejects_identity_owned_by_another_live_handle);
    RUN_TEST(aspect_bra2_stale_conflict_and_replay_preserve_committed_record);
    RUN_TEST(aspect_bra2_control_first_record_commits_identity_and_bra1_preserves_it);
    RUN_TEST(aspect_bra2_gen2_rebinds_identity_and_rejects_gen1_packet);
    RUN_TEST(aspect_identity_migration_same_slot_is_atomic_and_fresh);
    RUN_TEST(aspect_identity_migration_different_slot_retires_source_and_clears_target_history);
    RUN_TEST(aspect_identity_migration_resets_nonzero_automatic_encoder_history);
    RUN_TEST(aspect_identity_migration_rejection_preserves_automatic_encoder_history);
    RUN_TEST(aspect_identity_migration_source_errors_are_atomic);
    RUN_TEST(aspect_identity_migration_unbound_and_disabled_stores_are_atomic);
    RUN_TEST(aspect_identity_migration_target_errors_and_id_conflict_are_atomic);
    RUN_TEST(aspect_identity_migration_rejects_duplicates_in_both_slot_orders);
    RUN_TEST(aspect_cross_store_handoff_same_index_is_atomic_and_fresh);
    RUN_TEST(aspect_cross_store_handoff_different_slot_clears_target_history);
    RUN_TEST(aspect_cross_store_handoff_source_errors_are_atomic);
    RUN_TEST(aspect_cross_store_handoff_target_errors_are_atomic);
    RUN_TEST(aspect_cross_store_handoff_rejects_duplicate_ids_in_both_stores);
    RUN_TEST(aspect_cross_store_state_handoff_copies_active_values_with_fresh_epochs);
    RUN_TEST(aspect_cross_store_state_handoff_zero_length_and_dormant);
    RUN_TEST(aspect_cross_store_state_handoff_supports_different_value_strides);
    RUN_TEST(aspect_cross_store_state_handoff_rejection_is_atomic);
    RUN_TEST(aspect_identity_migration_rejects_exhausted_target_generation);
    RUN_TEST(aspect_cross_store_handoff_rejects_exhausted_target_generation);
TEST_MAIN_END()
