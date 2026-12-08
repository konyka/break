#include <network/break_combat_wire.h>

#include <string.h>

static void put16(u8 *p, u16 value) {
    p[0] = (u8)value;
    p[1] = (u8)(value >> 8u);
}

static void put32(u8 *p, u32 value) {
    p[0] = (u8)value;
    p[1] = (u8)(value >> 8u);
    p[2] = (u8)(value >> 16u);
    p[3] = (u8)(value >> 24u);
}

static void put64(u8 *p, u64 value) {
    put32(p, (u32)value);
    put32(p + 4u, (u32)(value >> 32u));
}

static u16 get16(const u8 *p) {
    return (u16)p[0] | ((u16)p[1] << 8u);
}

static u32 get32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8u) |
           ((u32)p[2] << 16u) | ((u32)p[3] << 24u);
}

static u64 get64(const u8 *p) {
    return (u64)get32(p) | ((u64)get32(p + 4u) << 32u);
}

static void put_f32(u8 *p, f32 value) {
    u32 bits;
    memcpy(&bits, &value, sizeof(bits));
    put32(p, bits);
}

static f32 get_f32(const u8 *p) {
    u32 bits = get32(p);
    f32 value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static bool finite_vec3(Vec3 value) {
    return isfinite(value.e[0]) && isfinite(value.e[1]) && isfinite(value.e[2]);
}

static bool nonzero_vec3(Vec3 value) {
    return value.e[0] != 0.0f || value.e[1] != 0.0f || value.e[2] != 0.0f;
}

static bool valid_fire(const BreakCombatFireRequest *request) {
    return request && request->sequence != 0u && request->level_generation != 0u &&
           finite_vec3(request->origin) && finite_vec3(request->direction) &&
           nonzero_vec3(request->direction) && isfinite(request->max_distance) &&
           request->max_distance >= 0.0f;
}

static bool valid_event(const BreakCombatEvent *event) {
    if (!event || event->kind < BREAK_COMBAT_EVENT_SHOT ||
        event->kind > BREAK_COMBAT_EVENT_REVIVE || event->level_generation == 0u ||
        event->event_id == 0u || (event->flags & (u16)~BREAK_COMBAT_EVENT_FLAG_HIT) != 0u ||
        event->source == 0u || !isfinite(event->hit_distance) || event->hit_distance < 0.0f ||
        !finite_vec3(event->hit_point)) {
        return false;
    }
    if (event->kind != BREAK_COMBAT_EVENT_SHOT && event->target == 0u) return false;
    return true;
}

BreakCombatWireResult break_combat_fire_encode(const BreakCombatFireRequest *request,
                                                u8 *out, usize capacity) {
    if (!out || !valid_fire(request)) return BREAK_COMBAT_WIRE_INVALID;
    if (capacity < BREAK_COMBAT_FIRE_BYTES) return BREAK_COMBAT_WIRE_FULL;
    u8 encoded[BREAK_COMBAT_FIRE_BYTES];
    memset(encoded, 0, sizeof(encoded));
    put32(encoded, BREAK_COMBAT_FIRE_MAGIC);
    encoded[4] = BREAK_COMBAT_WIRE_VERSION;
    put64(encoded + 8u, request->sequence);
    put64(encoded + 16u, request->level_generation);
    put64(encoded + 24u, request->view_tick);
    for (u32 i = 0u; i < 3u; ++i) {
        put_f32(encoded + 32u + i * 4u, request->origin.e[i]);
        put_f32(encoded + 44u + i * 4u, request->direction.e[i]);
    }
    put_f32(encoded + 56u, request->max_distance);
    put32(encoded + 60u, request->prediction_handle);
    memcpy(out, encoded, sizeof(encoded));
    return BREAK_COMBAT_WIRE_OK;
}

BreakCombatWireResult break_combat_fire_decode(const u8 *data, usize size,
                                                BreakCombatFireRequest *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!data || !out || size != BREAK_COMBAT_FIRE_BYTES) return BREAK_COMBAT_WIRE_INVALID;
    if (get32(data) != BREAK_COMBAT_FIRE_MAGIC ||
        data[4] != BREAK_COMBAT_WIRE_VERSION || data[5] != 0u || data[6] != 0u || data[7] != 0u) {
        return BREAK_COMBAT_WIRE_INVALID;
    }
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = get64(data + 8u);
    request.level_generation = get64(data + 16u);
    request.view_tick = get64(data + 24u);
    for (u32 i = 0u; i < 3u; ++i) {
        request.origin.e[i] = get_f32(data + 32u + i * 4u);
        request.direction.e[i] = get_f32(data + 44u + i * 4u);
    }
    request.max_distance = get_f32(data + 56u);
    request.prediction_handle = get32(data + 60u);
    if (!valid_fire(&request)) return BREAK_COMBAT_WIRE_INVALID;
    *out = request;
    return BREAK_COMBAT_WIRE_OK;
}

BreakCombatWireResult break_combat_event_encode(const BreakCombatEvent *event,
                                                 u8 *out, usize capacity) {
    if (!out || !valid_event(event)) return BREAK_COMBAT_WIRE_INVALID;
    if (capacity < BREAK_COMBAT_EVENT_BYTES) return BREAK_COMBAT_WIRE_FULL;
    u8 encoded[BREAK_COMBAT_EVENT_BYTES];
    memset(encoded, 0, sizeof(encoded));
    put32(encoded, BREAK_COMBAT_EVENT_MAGIC);
    encoded[4] = BREAK_COMBAT_WIRE_VERSION;
    encoded[5] = (u8)event->kind;
    put16(encoded + 6u, event->flags);
    put64(encoded + 8u, event->level_generation);
    put64(encoded + 16u, event->event_id);
    put64(encoded + 24u, event->transaction);
    put64(encoded + 32u, event->source);
    put64(encoded + 40u, event->target);
    put32(encoded + 48u, event->weapon_id);
    put32(encoded + 52u, (u32)event->health);
    put32(encoded + 56u, event->prediction_handle);
    put_f32(encoded + 60u, event->hit_distance);
    for (u32 i = 0u; i < 3u; ++i) put_f32(encoded + 64u + i * 4u, event->hit_point.e[i]);
    memcpy(out, encoded, sizeof(encoded));
    return BREAK_COMBAT_WIRE_OK;
}

BreakCombatWireResult break_combat_event_decode(const u8 *data, usize size,
                                                 BreakCombatEvent *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!data || !out || size != BREAK_COMBAT_EVENT_BYTES) return BREAK_COMBAT_WIRE_INVALID;
    if (get32(data) != BREAK_COMBAT_EVENT_MAGIC || data[4] != BREAK_COMBAT_WIRE_VERSION ||
        data[5] < BREAK_COMBAT_EVENT_SHOT || data[5] > BREAK_COMBAT_EVENT_REVIVE ||
        get32(data + 76u) != 0u) {
        return BREAK_COMBAT_WIRE_INVALID;
    }
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = (BreakCombatEventKind)data[5];
    event.flags = get16(data + 6u);
    event.level_generation = get64(data + 8u);
    event.event_id = get64(data + 16u);
    event.transaction = get64(data + 24u);
    event.source = get64(data + 32u);
    event.target = get64(data + 40u);
    event.weapon_id = get32(data + 48u);
    event.health = (i32)get32(data + 52u);
    event.prediction_handle = get32(data + 56u);
    event.hit_distance = get_f32(data + 60u);
    for (u32 i = 0u; i < 3u; ++i) event.hit_point.e[i] = get_f32(data + 64u + i * 4u);
    if (!valid_event(&event)) return BREAK_COMBAT_WIRE_INVALID;
    *out = event;
    return BREAK_COMBAT_WIRE_OK;
}
