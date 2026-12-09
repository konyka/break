#include <physics/physics_replay_context.h>

#include <math.h>
#include <string.h>

static u32 replay_get_u32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8u) | ((u32)p[2] << 16u) | ((u32)p[3] << 24u);
}

static u64 replay_get_u64(const u8 *p) {
    u64 value = 0u;
    for (u32 i = 0u; i < 8u; ++i) value |= (u64)p[i] << (8u * i);
    return value;
}

static void replay_put_u32(u8 *p, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) p[i] = (u8)(value >> (8u * i));
}

static void replay_put_u64(u8 *p, u64 value) {
    for (u32 i = 0u; i < 8u; ++i) p[i] = (u8)(value >> (8u * i));
}

static f32 replay_get_f32(const u8 *p) {
    u32 bits = replay_get_u32(p);
    f32 value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void replay_put_f32(u8 *p, f32 value) {
    u32 bits;
    memcpy(&bits, &value, sizeof(bits));
    replay_put_u32(p, bits);
}

static void replay_put_vec3(u8 *p, Vec3 value) {
    for (u32 i = 0u; i < 3u; ++i) replay_put_f32(p + i * 4u, value.e[i]);
}

static void replay_get_vec3(const u8 *p, Vec3 *out) {
    for (u32 i = 0u; i < 3u; ++i) out->e[i] = replay_get_f32(p + i * 4u);
}

static bool replay_vec3_finite(Vec3 value) {
    for (u32 i = 0u; i < 3u; ++i) {
        if (!isfinite(value.e[i])) return false;
    }
    return true;
}

static bool replay_quat_finite(Quat value) {
    for (u32 i = 0u; i < 4u; ++i) {
        if (!isfinite(value.e[i])) return false;
    }
    return true;
}

static bool replay_body_valid(const RigidBody *body) {
    if (!body || !replay_vec3_finite(body->position) ||
        !replay_vec3_finite(body->velocity) || !replay_vec3_finite(body->acceleration) ||
        !replay_vec3_finite(body->spawn_pos) ||
        !replay_vec3_finite(body->half_extent) || !isfinite(body->mass) ||
        !isfinite(body->inv_mass) || !isfinite(body->restitution) ||
        !replay_vec3_finite(body->contact_normal) || !isfinite(body->contact_speed2) ||
        !isfinite(body->radius) || !isfinite(body->half_height) ||
        !replay_quat_finite(body->orientation) ||
        !replay_vec3_finite(body->angular_velocity) || !replay_vec3_finite(body->inertia_diag) ||
        !replay_vec3_finite(body->step_start_position)) {
        return false;
    }
    for (u32 i = 0u; i < 3u; ++i) {
        if (body->half_extent.e[i] < 0.0f) return false;
    }
    if (body->radius < 0.0f || body->half_height < 0.0f) return false;
    return body->shape == SHAPE_BOX || body->shape == SHAPE_SPHERE || body->shape == SHAPE_CAPSULE;
}

static void replay_body_write(u8 *out, const RigidBody *body) {
    replay_put_vec3(out, body->position);
    replay_put_vec3(out + 12u, body->velocity);
    replay_put_vec3(out + 24u, body->acceleration);
    replay_put_vec3(out + 36u, body->half_extent);
    replay_put_f32(out + 48u, body->mass);
    replay_put_f32(out + 52u, body->inv_mass);
    replay_put_f32(out + 56u, body->restitution);
    out[60] = body->is_static ? 1u : 0u;
    replay_put_u32(out + 61u, body->spawn_frame);
    replay_put_u32(out + 65u, body->generation);
    out[69] = body->retired ? 1u : 0u;
    replay_put_u32(out + 70u, body->rest_frames);
    out[74] = body->sleeping ? 1u : 0u;
    out[75] = body->contact_active ? 1u : 0u;
    replay_put_vec3(out + 76u, body->contact_normal);
    replay_put_f32(out + 88u, body->contact_speed2);
    replay_put_u32(out + 92u, body->collision_count);
    replay_put_u32(out + 96u, (u32)body->shape);
    replay_put_f32(out + 100u, body->radius);
    replay_put_f32(out + 104u, body->half_height);
    out[108] = body->ccd ? 1u : 0u;
    for (u32 i = 0u; i < 4u; ++i) replay_put_f32(out + 109u + i * 4u, body->orientation.e[i]);
    replay_put_vec3(out + 125u, body->angular_velocity);
    replay_put_vec3(out + 137u, body->inertia_diag);
    replay_put_vec3(out + 149u, body->step_start_position);
    replay_put_u32(out + 161u, body->collision_layer);
    replay_put_u32(out + 165u, body->collision_mask);
    replay_put_vec3(out + 169u, body->spawn_pos);
}

static bool replay_body_read(const u8 *data, RigidBody *out) {
    static const u8 bool_offsets[] = {60u, 69u, 74u, 75u, 108u};
    RigidBody body;
    memset(&body, 0, sizeof(body));
    for (usize i = 0u; i < sizeof(bool_offsets); ++i) {
        if (data[bool_offsets[i]] > 1u) return false;
    }
    replay_get_vec3(data, &body.position);
    replay_get_vec3(data + 12u, &body.velocity);
    replay_get_vec3(data + 24u, &body.acceleration);
    replay_get_vec3(data + 36u, &body.half_extent);
    body.mass = replay_get_f32(data + 48u);
    body.inv_mass = replay_get_f32(data + 52u);
    body.restitution = replay_get_f32(data + 56u);
    body.is_static = data[60] != 0u;
    body.spawn_frame = replay_get_u32(data + 61u);
    body.generation = replay_get_u32(data + 65u);
    body.retired = data[69] != 0u;
    body.rest_frames = replay_get_u32(data + 70u);
    body.sleeping = data[74] != 0u;
    body.contact_active = data[75] != 0u;
    replay_get_vec3(data + 76u, &body.contact_normal);
    body.contact_speed2 = replay_get_f32(data + 88u);
    body.collision_count = replay_get_u32(data + 92u);
    u32 shape = replay_get_u32(data + 96u);
    if (shape > SHAPE_CAPSULE) return false;
    body.shape = (ShapeType)shape;
    body.radius = replay_get_f32(data + 100u);
    body.half_height = replay_get_f32(data + 104u);
    body.ccd = data[108] != 0u;
    for (u32 i = 0u; i < 4u; ++i) body.orientation.e[i] = replay_get_f32(data + 109u + i * 4u);
    replay_get_vec3(data + 125u, &body.angular_velocity);
    replay_get_vec3(data + 137u, &body.inertia_diag);
    replay_get_vec3(data + 149u, &body.step_start_position);
    body.collision_layer = replay_get_u32(data + 161u);
    body.collision_mask = replay_get_u32(data + 165u);
    replay_get_vec3(data + 169u, &body.spawn_pos);
    if (!replay_body_valid(&body)) return false;
    *out = body;
    return true;
}

static u64 replay_hash_update(u64 hash, const u8 *data, usize size) {
    for (usize i = 0u; i < size; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

bool physics_replay_context_fingerprint(const PhysicsWorld *world, u64 *out) {
    if (!world || !out || world->count > PHYSICS_REPLAY_CONTEXT_MAX_BODIES) return false;
    u64 hash = 14695981039346656037ull;
    u8 record[PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES];
    for (u32 i = 0u; i < world->count; ++i) {
        if (!replay_body_valid(&world->bodies[i])) return false;
        replay_body_write(record, &world->bodies[i]);
        hash = replay_hash_update(hash, record, sizeof(record));
    }
    *out = hash;
    return true;
}

usize physics_replay_context_encode(const PhysicsWorld *world, u64 level_generation,
                                    u64 effective_input_tick, u64 revision,
                                    u8 *out, usize capacity) {
    if (!world || !out || level_generation == 0u || effective_input_tick == 0u || revision == 0u ||
        world->count > PHYSICS_REPLAY_CONTEXT_MAX_BODIES) {
        return 0u;
    }
    usize body_bytes = (usize)world->count * PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES;
    usize size = PHYSICS_REPLAY_CONTEXT_HEADER_BYTES + body_bytes;
    if (capacity < size) return 0u;
    u64 fingerprint;
    if (!physics_replay_context_fingerprint(world, &fingerprint)) return 0u;

    u8 scratch[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memset(scratch, 0, size);
    memcpy(scratch, "BRCC", 4u);
    scratch[4] = PHYSICS_REPLAY_CONTEXT_VERSION;
    replay_put_u64(scratch + 8u, level_generation);
    replay_put_u64(scratch + 16u, effective_input_tick);
    replay_put_u64(scratch + 24u, revision);
    replay_put_u32(scratch + 32u, world->count);
    replay_put_u32(scratch + 36u, PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES);
    replay_put_u64(scratch + 40u, fingerprint);
    for (u32 i = 0u; i < world->count; ++i) {
        replay_body_write(scratch + PHYSICS_REPLAY_CONTEXT_HEADER_BYTES +
                              (usize)i * PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES,
                          &world->bodies[i]);
    }
    memcpy(out, scratch, size);
    return size;
}

bool physics_replay_context_decode(const u8 *data, usize size,
                                   PhysicsReplayContextFrame *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!out || !data || size < PHYSICS_REPLAY_CONTEXT_HEADER_BYTES) return false;
    if (memcmp(data, "BRCC", 4u) != 0 || data[4] != PHYSICS_REPLAY_CONTEXT_VERSION ||
        data[5] != 0u || data[6] != 0u || data[7] != 0u) {
        return false;
    }

    PhysicsReplayContextFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.header.level_generation = replay_get_u64(data + 8u);
    frame.header.effective_input_tick = replay_get_u64(data + 16u);
    frame.header.revision = replay_get_u64(data + 24u);
    frame.header.body_count = replay_get_u32(data + 32u);
    frame.header.content_fingerprint = replay_get_u64(data + 40u);
    if (frame.header.level_generation == 0u || frame.header.effective_input_tick == 0u ||
        frame.header.revision == 0u ||
        replay_get_u32(data + 36u) != PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES ||
        frame.header.body_count > PHYSICS_REPLAY_CONTEXT_MAX_BODIES) {
        return false;
    }
    usize body_bytes = (usize)frame.header.body_count * PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES;
    if (size != PHYSICS_REPLAY_CONTEXT_HEADER_BYTES + body_bytes) return false;
    for (u32 i = 0u; i < frame.header.body_count; ++i) {
        if (!replay_body_read(data + PHYSICS_REPLAY_CONTEXT_HEADER_BYTES +
                                  (usize)i * PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES,
                              &frame.bodies[i])) {
            return false;
        }
    }
    u64 fingerprint = replay_hash_update(14695981039346656037ull,
                                         data + PHYSICS_REPLAY_CONTEXT_HEADER_BYTES, body_bytes);
    if (fingerprint != frame.header.content_fingerprint) return false;
    *out = frame;
    return true;
}
