#include <network/break_projectile_replica.h>

#include <string.h>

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

static bool zero_vec3(Vec3 value) {
    const Vec3 zero = vec3(0.0f, 0.0f, 0.0f);
    return memcmp(&value, &zero, sizeof(value)) == 0;
}

static bool nonzero_vec3(Vec3 value) {
    return value.e[0] != 0.0f || value.e[1] != 0.0f || value.e[2] != 0.0f;
}

static bool valid_event(const BreakProjectileReplicaEvent *event) {
    if (!event || event->event_id == 0u || event->projectile_id == 0u ||
        event->level_generation == 0u || event->flags != 0u) {
        return false;
    }
    if (event->kind == BREAK_PROJECTILE_REPLICA_SPAWN) {
        return event->retirement == BREAK_PROJECTILE_RETIRE_NONE &&
               event->owner_id != 0u && event->weapon_id != 0u &&
               finite_vec3(event->initial_position) &&
               finite_vec3(event->initial_direction) && nonzero_vec3(event->initial_direction) &&
               finite_vec3(event->inherited_velocity);
    }
    if (event->kind == BREAK_PROJECTILE_REPLICA_RETIRE) {
        return event->retirement >= BREAK_PROJECTILE_RETIRE_IMPACT &&
               event->retirement <= BREAK_PROJECTILE_RETIRE_EXPIRED &&
               event->owner_id == 0u && event->host_id == 0u && event->weapon_id == 0u &&
               zero_vec3(event->initial_position) && zero_vec3(event->initial_direction) &&
               zero_vec3(event->inherited_velocity);
    }
    return false;
}

BreakProjectileWireResult break_projectile_replica_encode(
    const BreakProjectileReplicaEvent *event, u8 *out, usize capacity) {
    if (!out || !valid_event(event)) return BREAK_PROJECTILE_WIRE_INVALID;
    if (capacity < BREAK_PROJECTILE_WIRE_BYTES) return BREAK_PROJECTILE_WIRE_FULL;
    u8 encoded[BREAK_PROJECTILE_WIRE_BYTES];
    memset(encoded, 0, sizeof(encoded));
    put32(encoded, BREAK_PROJECTILE_WIRE_MAGIC);
    encoded[4] = BREAK_PROJECTILE_WIRE_VERSION;
    encoded[5] = (u8)event->kind;
    encoded[6] = (u8)event->retirement;
    encoded[7] = (u8)event->flags;
    put32(encoded + 8u, event->weapon_id);
    put64(encoded + 12u, event->event_id);
    put64(encoded + 20u, event->projectile_id);
    put64(encoded + 28u, event->level_generation);
    put64(encoded + 36u, event->owner_id);
    put64(encoded + 44u, event->host_id);
    for (u32 i = 0u; i < 3u; ++i) {
        put_f32(encoded + 52u + i * 4u, event->initial_position.e[i]);
        put_f32(encoded + 64u + i * 4u, event->initial_direction.e[i]);
        put_f32(encoded + 76u + i * 4u, event->inherited_velocity.e[i]);
    }
    memcpy(out, encoded, sizeof(encoded));
    return BREAK_PROJECTILE_WIRE_OK;
}

BreakProjectileWireResult break_projectile_replica_decode(
    const u8 *data, usize size, BreakProjectileReplicaEvent *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!data || !out || size != BREAK_PROJECTILE_WIRE_BYTES) {
        return BREAK_PROJECTILE_WIRE_INVALID;
    }
    if (get32(data) != BREAK_PROJECTILE_WIRE_MAGIC ||
        data[4] != BREAK_PROJECTILE_WIRE_VERSION || data[7] != 0u) {
        return BREAK_PROJECTILE_WIRE_INVALID;
    }
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = data[5];
    event.retirement = data[6];
    event.flags = data[7];
    event.weapon_id = get32(data + 8u);
    event.event_id = get64(data + 12u);
    event.projectile_id = get64(data + 20u);
    event.level_generation = get64(data + 28u);
    event.owner_id = get64(data + 36u);
    event.host_id = get64(data + 44u);
    for (u32 i = 0u; i < 3u; ++i) {
        event.initial_position.e[i] = get_f32(data + 52u + i * 4u);
        event.initial_direction.e[i] = get_f32(data + 64u + i * 4u);
        event.inherited_velocity.e[i] = get_f32(data + 76u + i * 4u);
    }
    if (!valid_event(&event)) return BREAK_PROJECTILE_WIRE_INVALID;
    *out = event;
    return BREAK_PROJECTILE_WIRE_OK;
}
