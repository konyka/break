#include "test_framework.h"
#include <network/break_combat_wire.h>

static const u8 fire_golden[BREAK_COMBAT_FIRE_BYTES] = {
    0x42,0x52,0x43,0x46, 0x01,0x00,0x00,0x00,
    0x08,0x07,0x06,0x05,0x04,0x03,0x02,0x01,
    0x18,0x17,0x16,0x15,0x14,0x13,0x12,0x11,
    0x28,0x27,0x26,0x25,0x24,0x23,0x22,0x21,
    0x00,0x00,0x80,0x3f, 0x00,0x00,0x00,0xc0, 0x00,0x00,0x60,0x40,
    0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0x00,0x00,0x80,0x3f,
    0x00,0x00,0xc8,0x42, 0x44,0x33,0x22,0x11
};

static const u8 event_golden[BREAK_COMBAT_EVENT_BYTES] = {
    0x42,0x52,0x43,0x45, 0x01,0x02, 0x01,0x00,
    0x08,0x07,0x06,0x05,0x04,0x03,0x02,0x01,
    0x18,0x17,0x16,0x15,0x14,0x13,0x12,0x11,
    0x28,0x27,0x26,0x25,0x24,0x23,0x22,0x21,
    0x64,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0xc8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x01,0x00,0x00,0x00, 0xf9,0xff,0xff,0xff,
    0x44,0x33,0x22,0x11, 0x00,0x00,0x90,0x40,
    0x00,0x00,0x80,0x3f, 0x00,0x00,0x00,0xc0, 0x00,0x00,0x60,0x40,
    0x00,0x00,0x00,0x00
};

static BreakCombatFireRequest example_fire(void) {
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = UINT64_C(0x0102030405060708);
    request.level_generation = UINT64_C(0x1112131415161718);
    request.view_tick = UINT64_C(0x2122232425262728);
    request.origin = vec3(1.0f, -2.0f, 3.5f);
    request.direction = vec3(0.0f, 0.0f, 1.0f);
    request.max_distance = 100.0f;
    request.prediction_handle = 0x11223344u;
    return request;
}

static BreakCombatEvent example_event(void) {
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_COMBAT_EVENT_DAMAGE;
    event.flags = BREAK_COMBAT_EVENT_FLAG_HIT;
    event.level_generation = UINT64_C(0x0102030405060708);
    event.event_id = UINT64_C(0x1112131415161718);
    event.transaction = UINT64_C(0x2122232425262728);
    event.source = 100u;
    event.target = 200u;
    event.weapon_id = 1u;
    event.health = -7;
    event.prediction_handle = 0x11223344u;
    event.hit_distance = 4.5f;
    event.hit_point = vec3(1.0f, -2.0f, 3.5f);
    return event;
}

static void put32(u8 *p, u32 value) {
    p[0] = (u8)value;
    p[1] = (u8)(value >> 8u);
    p[2] = (u8)(value >> 16u);
    p[3] = (u8)(value >> 24u);
}

TEST(fire_request_has_an_exact_golden_and_round_trips) {
    BreakCombatFireRequest request = example_fire();
    u8 encoded[BREAK_COMBAT_FIRE_BYTES];
    ASSERT_EQ(break_combat_fire_encode(&request, encoded, sizeof(encoded)), BREAK_COMBAT_WIRE_OK);
    ASSERT_EQ(memcmp(encoded, fire_golden, sizeof(encoded)), 0);
    BreakCombatFireRequest decoded;
    ASSERT_EQ(break_combat_fire_decode(encoded, sizeof(encoded), &decoded), BREAK_COMBAT_WIRE_OK);
    ASSERT_EQ(decoded.sequence, request.sequence);
    ASSERT_EQ(decoded.level_generation, request.level_generation);
    ASSERT_EQ(decoded.view_tick, request.view_tick);
    ASSERT_EQ(decoded.prediction_handle, request.prediction_handle);
    ASSERT_FLOAT_EQ(decoded.origin.e[0], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(decoded.origin.e[1], -2.0f, 0.0f);
    ASSERT_FLOAT_EQ(decoded.origin.e[2], 3.5f, 0.0f);
    ASSERT_FLOAT_EQ(decoded.direction.e[2], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(decoded.max_distance, 100.0f, 0.0f);
}

TEST(combat_event_has_an_exact_golden_and_round_trips) {
    BreakCombatEvent event = example_event();
    u8 encoded[BREAK_COMBAT_EVENT_BYTES];
    ASSERT_EQ(break_combat_event_encode(&event, encoded, sizeof(encoded)), BREAK_COMBAT_WIRE_OK);
    ASSERT_EQ(memcmp(encoded, event_golden, sizeof(encoded)), 0);
    BreakCombatEvent decoded;
    ASSERT_EQ(break_combat_event_decode(encoded, sizeof(encoded), &decoded), BREAK_COMBAT_WIRE_OK);
    ASSERT_EQ(decoded.kind, event.kind);
    ASSERT_EQ(decoded.flags, event.flags);
    ASSERT_EQ(decoded.level_generation, event.level_generation);
    ASSERT_EQ(decoded.event_id, event.event_id);
    ASSERT_EQ(decoded.transaction, event.transaction);
    ASSERT_EQ(decoded.source, 100u);
    ASSERT_EQ(decoded.target, 200u);
    ASSERT_EQ(decoded.weapon_id, 1u);
    ASSERT_EQ(decoded.health, -7);
    ASSERT_EQ(decoded.prediction_handle, event.prediction_handle);
    ASSERT_FLOAT_EQ(decoded.hit_distance, 4.5f, 0.0f);
    ASSERT_FLOAT_EQ(decoded.hit_point.e[2], 3.5f, 0.0f);
}

TEST(every_truncation_and_trailing_byte_is_rejected_atomically) {
    for (u32 size = 0u; size < BREAK_COMBAT_FIRE_BYTES; ++size) {
        BreakCombatFireRequest out;
        memset(&out, 0x5a, sizeof(out));
        ASSERT_EQ(break_combat_fire_decode(fire_golden, size, &out), BREAK_COMBAT_WIRE_INVALID);
        BreakCombatFireRequest zero;
        memset(&zero, 0, sizeof(zero));
        ASSERT_TRUE(memcmp(&out, &zero, sizeof(out)) == 0);
    }
    for (u32 size = 0u; size < BREAK_COMBAT_EVENT_BYTES; ++size) {
        BreakCombatEvent out;
        memset(&out, 0x5a, sizeof(out));
        ASSERT_EQ(break_combat_event_decode(event_golden, size, &out), BREAK_COMBAT_WIRE_INVALID);
        BreakCombatEvent zero;
        memset(&zero, 0, sizeof(zero));
        ASSERT_TRUE(memcmp(&out, &zero, sizeof(out)) == 0);
    }
    u8 fire[BREAK_COMBAT_FIRE_BYTES + 1u];
    memcpy(fire, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    fire[BREAK_COMBAT_FIRE_BYTES] = 0u;
    BreakCombatFireRequest fire_out;
    ASSERT_EQ(break_combat_fire_decode(fire, sizeof(fire), &fire_out), BREAK_COMBAT_WIRE_INVALID);
    u8 event[BREAK_COMBAT_EVENT_BYTES + 1u];
    memcpy(event, event_golden, BREAK_COMBAT_EVENT_BYTES);
    event[BREAK_COMBAT_EVENT_BYTES] = 0u;
    BreakCombatEvent event_out;
    ASSERT_EQ(break_combat_event_decode(event, sizeof(event), &event_out), BREAK_COMBAT_WIRE_INVALID);
}

TEST(noncanonical_and_nonfinite_fields_are_rejected) {
    u8 data[BREAK_COMBAT_EVENT_BYTES];
    BreakCombatEvent event;
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    data[0] ^= 1u;
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    data[4] = 2u;
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    data[5] = 0u;
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    data[6] = 2u;
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    data[76] = 1u;
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    memset(data + 8, 0, 8u);
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    memset(data + 16, 0, 8u);
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    memset(data + 32, 0, 8u);
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    memset(data + 40, 0, 8u);
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    put32(data + 60, UINT32_C(0x7fc00000));
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, event_golden, BREAK_COMBAT_EVENT_BYTES);
    put32(data + 64, UINT32_C(0x7f800000));
    ASSERT_EQ(break_combat_event_decode(data, BREAK_COMBAT_EVENT_BYTES, &event), BREAK_COMBAT_WIRE_INVALID);

    BreakCombatFireRequest fire;
    memcpy(data, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    data[0] ^= 1u;
    ASSERT_EQ(break_combat_fire_decode(data, BREAK_COMBAT_FIRE_BYTES, &fire), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    data[4] = 2u;
    ASSERT_EQ(break_combat_fire_decode(data, BREAK_COMBAT_FIRE_BYTES, &fire), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    data[5] = 1u;
    ASSERT_EQ(break_combat_fire_decode(data, BREAK_COMBAT_FIRE_BYTES, &fire), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    memset(data + 8, 0, 8u);
    ASSERT_EQ(break_combat_fire_decode(data, BREAK_COMBAT_FIRE_BYTES, &fire), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    memset(data + 16, 0, 8u);
    ASSERT_EQ(break_combat_fire_decode(data, BREAK_COMBAT_FIRE_BYTES, &fire), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    memset(data + 44, 0, 12u);
    ASSERT_EQ(break_combat_fire_decode(data, BREAK_COMBAT_FIRE_BYTES, &fire), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    put32(data + 32, UINT32_C(0x7fc00000));
    ASSERT_EQ(break_combat_fire_decode(data, BREAK_COMBAT_FIRE_BYTES, &fire), BREAK_COMBAT_WIRE_INVALID);
    memcpy(data, fire_golden, BREAK_COMBAT_FIRE_BYTES);
    put32(data + 56, UINT32_C(0xbf800000));
    ASSERT_EQ(break_combat_fire_decode(data, BREAK_COMBAT_FIRE_BYTES, &fire), BREAK_COMBAT_WIRE_INVALID);
}

TEST(encoding_validates_all_fields_and_never_writes_partial_output) {
    BreakCombatFireRequest fire = example_fire();
    u8 out[BREAK_COMBAT_EVENT_BYTES];
    memset(out, 0x5a, sizeof(out));
    u8 before[BREAK_COMBAT_EVENT_BYTES];
    memcpy(before, out, sizeof(out));
    fire.sequence = 0u;
    ASSERT_EQ(break_combat_fire_encode(&fire, out, sizeof(out)), BREAK_COMBAT_WIRE_INVALID);
    ASSERT_TRUE(memcmp(out, before, sizeof(out)) == 0);
    fire = example_fire();
    ASSERT_EQ(break_combat_fire_encode(&fire, out, BREAK_COMBAT_FIRE_BYTES - 1u), BREAK_COMBAT_WIRE_FULL);
    ASSERT_TRUE(memcmp(out, before, sizeof(out)) == 0);
    ASSERT_EQ(break_combat_fire_encode(NULL, out, sizeof(out)), BREAK_COMBAT_WIRE_INVALID);
    ASSERT_EQ(break_combat_fire_encode(&fire, NULL, sizeof(out)), BREAK_COMBAT_WIRE_INVALID);

    BreakCombatEvent event = example_event();
    event.kind = 0;
    ASSERT_EQ(break_combat_event_encode(&event, out, sizeof(out)), BREAK_COMBAT_WIRE_INVALID);
    ASSERT_TRUE(memcmp(out, before, sizeof(out)) == 0);
    event = example_event();
    event.flags = 2u;
    ASSERT_EQ(break_combat_event_encode(&event, out, sizeof(out)), BREAK_COMBAT_WIRE_INVALID);
    event = example_event();
    ASSERT_EQ(break_combat_event_encode(&event, out, BREAK_COMBAT_EVENT_BYTES - 1u), BREAK_COMBAT_WIRE_FULL);
    ASSERT_TRUE(memcmp(out, before, sizeof(out)) == 0);
    ASSERT_EQ(break_combat_event_decode(NULL, 0u, &event), BREAK_COMBAT_WIRE_INVALID);
    ASSERT_EQ(event.kind, 0);
}

TEST_MAIN_BEGIN()
    RUN_TEST(fire_request_has_an_exact_golden_and_round_trips);
    RUN_TEST(combat_event_has_an_exact_golden_and_round_trips);
    RUN_TEST(every_truncation_and_trailing_byte_is_rejected_atomically);
    RUN_TEST(noncanonical_and_nonfinite_fields_are_rejected);
    RUN_TEST(encoding_validates_all_fields_and_never_writes_partial_output);
TEST_MAIN_END()
