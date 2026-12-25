#include "test_framework.h"
#include <core/platform_thread.h>
#include <network/break_online_aspect.h>

#include <math.h>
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
TEST_MAIN_END()
