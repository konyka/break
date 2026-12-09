#include <physics/physics_replay_context.h>

#include <math.h>
#include <stdlib.h>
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

#define PHYSICS_REPLAY_CONTEXT_HISTORY_MAX 64u

typedef struct {
    PhysicsReplayContextHeader header;
    usize encoded_size;
} PhysicsReplayContextEntry;

struct PhysicsReplayContextHistory {
    u32 capacity;
    u32 count;
    u64 level_generation;
    PhysicsReplayContextEntry *entries;
    u8 *bytes;
};

static u8 *replay_history_bytes(PhysicsReplayContextHistory *history, u32 index) {
    return history->bytes + (usize)index * PHYSICS_REPLAY_CONTEXT_MAX_BYTES;
}

PhysicsReplayContextHistory *physics_replay_context_history_create(u32 capacity) {
    if (capacity == 0u || capacity > PHYSICS_REPLAY_CONTEXT_HISTORY_MAX) return NULL;
    PhysicsReplayContextHistory *history =
        (PhysicsReplayContextHistory *)calloc(1u, sizeof(*history));
    if (!history) return NULL;
    history->entries =
        (PhysicsReplayContextEntry *)calloc(capacity, sizeof(*history->entries));
    history->bytes = (u8 *)malloc((usize)capacity * PHYSICS_REPLAY_CONTEXT_MAX_BYTES);
    if (!history->entries || !history->bytes) {
        free(history->entries);
        free(history->bytes);
        free(history);
        return NULL;
    }
    history->capacity = capacity;
    return history;
}

void physics_replay_context_history_destroy(PhysicsReplayContextHistory *history) {
    if (!history) return;
    free(history->entries);
    free(history->bytes);
    free(history);
}

PhysicsReplayContextResult physics_replay_context_history_append(
    PhysicsReplayContextHistory *history, const u8 *data, usize size) {
    if (!history || !data) return PHYSICS_REPLAY_CONTEXT_INVALID;
    PhysicsReplayContextFrame frame;
    if (!physics_replay_context_decode(data, size, &frame)) return PHYSICS_REPLAY_CONTEXT_INVALID;
    if (history->level_generation == 0u) {
        history->level_generation = frame.header.level_generation;
    } else if (history->level_generation != frame.header.level_generation) {
        return PHYSICS_REPLAY_CONTEXT_STALE;
    }
    u32 index = history->count;
    if (history->count != 0u) {
        const PhysicsReplayContextEntry *latest = &history->entries[history->count - 1u];
        if (frame.header.revision < latest->header.revision ||
            frame.header.effective_input_tick < latest->header.effective_input_tick) {
            if (frame.header.revision == latest->header.revision) {
                return PHYSICS_REPLAY_CONTEXT_INVALID;
            }
            return PHYSICS_REPLAY_CONTEXT_STALE;
        }
        if (frame.header.revision == latest->header.revision) {
            if (frame.header.effective_input_tick != latest->header.effective_input_tick ||
                size != latest->encoded_size ||
                memcmp(replay_history_bytes(history, history->count - 1u), data, size) != 0) {
                return PHYSICS_REPLAY_CONTEXT_INVALID;
            }
            return PHYSICS_REPLAY_CONTEXT_OK;
        }
        if (frame.header.content_fingerprint == latest->header.content_fingerprint) {
            return PHYSICS_REPLAY_CONTEXT_INVALID;
        }
        if (frame.header.effective_input_tick == latest->header.effective_input_tick) {
            index = history->count - 1u;
        } else if (history->count == history->capacity) {
            return PHYSICS_REPLAY_CONTEXT_FULL;
        }
    } else if (history->count == history->capacity) {
        return PHYSICS_REPLAY_CONTEXT_FULL;
    }
    memcpy(replay_history_bytes(history, index), data, size);
    history->entries[index].header = frame.header;
    history->entries[index].encoded_size = size;
    if (index == history->count) history->count++;
    return PHYSICS_REPLAY_CONTEXT_OK;
}

PhysicsReplayContextResult physics_replay_context_history_select(
    const PhysicsReplayContextHistory *history, u64 level_generation, u64 input_tick,
    PhysicsReplayContextView *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!history || !out) return PHYSICS_REPLAY_CONTEXT_INVALID;
    if (level_generation == 0u || history->level_generation != level_generation) {
        return PHYSICS_REPLAY_CONTEXT_STALE;
    }
    for (u32 i = history->count; i != 0u; --i) {
        const PhysicsReplayContextEntry *entry = &history->entries[i - 1u];
        if (entry->header.effective_input_tick <= input_tick) {
            out->header = entry->header;
            out->encoded = history->bytes +
                           (usize)(i - 1u) * PHYSICS_REPLAY_CONTEXT_MAX_BYTES;
            out->encoded_size = entry->encoded_size;
            return PHYSICS_REPLAY_CONTEXT_OK;
        }
    }
    return PHYSICS_REPLAY_CONTEXT_STALE;
}

PhysicsReplayContextResult physics_replay_context_history_discard_before(
    PhysicsReplayContextHistory *history, u64 level_generation, u64 confirmed_tick) {
    if (!history) return PHYSICS_REPLAY_CONTEXT_INVALID;
    if (level_generation == 0u || history->level_generation != level_generation) {
        return PHYSICS_REPLAY_CONTEXT_STALE;
    }
    u32 first = 0u;
    bool found = false;
    for (u32 i = 0u; i < history->count; ++i) {
        if (history->entries[i].header.effective_input_tick <= confirmed_tick) {
            first = i;
            found = true;
        }
    }
    if (!found || first == 0u) return PHYSICS_REPLAY_CONTEXT_OK;
    u32 remaining = history->count - first;
    memmove(history->entries, history->entries + first,
            (usize)remaining * sizeof(*history->entries));
    memmove(history->bytes, history->bytes + (usize)first * PHYSICS_REPLAY_CONTEXT_MAX_BYTES,
            (usize)remaining * PHYSICS_REPLAY_CONTEXT_MAX_BYTES);
    history->count = remaining;
    return PHYSICS_REPLAY_CONTEXT_OK;
}

void physics_replay_context_history_reset(PhysicsReplayContextHistory *history,
                                          u64 level_generation) {
    if (!history || level_generation == 0u) return;
    history->count = 0u;
    history->level_generation = level_generation;
}

u32 physics_replay_context_history_count(const PhysicsReplayContextHistory *history) {
    return history ? history->count : 0u;
}

struct PhysicsReplayContextWorld {
    PhysicsWorld *active;
    PhysicsWorld *spare;
    u32 capacity;
    u64 level_generation;
    u64 revision;
};

static void replay_world_clear(PhysicsWorld *world) {
    world->count = 0u;
    world->collision_count = 0u;
    world->respawn_count = 0u;
    world->total_impulse_applied = 0.0f;
    world->last_collision_pos = vec3(0,0,0);
    world->hot_pair_a = 0u;
    world->hot_pair_b = 0u;
    world->hot_pair_count = 0u;
    world->total_collision_speed = 0.0f;
    world->collision_center = vec3(0,0,0);
    world->collision_center_count = 0u;
    world->total_impulse_axis = vec3(0,0,0);
    world->bvh_dirty = true;
    world->on_contact = NULL;
    world->contact_user = NULL;
    memset(world->constraints, 0, sizeof(world->constraints));
    world->constraint_count = 0u;
    memset(world->post_step_fn, 0, sizeof(world->post_step_fn));
    memset(world->post_step_user, 0, sizeof(world->post_step_user));
    world->post_step_count = 0u;
    world->transaction_depth = 0u;
    world->parallel_for = NULL;
    world->parallel_user = NULL;
    world->parallel_max_jobs = 0u;
    world->parallel_min_pairs = 0u;
    world->parallel_min_bodies = 0u;
    world->_last_pair_count = 0u;
    world->_pair_cap = 0u;
    memset(world->_job_pair_cap, 0, sizeof(world->_job_pair_cap));
}

static bool replay_world_refresh(PhysicsWorld *world) {
    (void)physics_raycast(world, vec3(0,0,0), vec3(1,0,0), 0.0f, NULL, NULL);
    const BVH *bvh = &world->bvh;
    if (world->count == 0u) {
        return bvh->root == BVH_NULL && bvh->object_count == 0u && bvh->node_count == 0u;
    }
    return bvh->root != BVH_NULL && bvh->nodes != NULL && bvh->leaf_map != NULL &&
           bvh->_build_indices != NULL && bvh->object_count == world->count &&
           bvh->node_count == world->count * 2u - 1u;
}

PhysicsReplayContextWorld *physics_replay_context_world_create(u32 max_bodies) {
    if (max_bodies == 0u || max_bodies > PHYSICS_REPLAY_CONTEXT_MAX_BODIES) return NULL;
    PhysicsReplayContextWorld *context =
        (PhysicsReplayContextWorld *)calloc(1u, sizeof(*context));
    if (!context) return NULL;
    context->active = physics_world_create(max_bodies);
    context->spare = physics_world_create(max_bodies);
    if (!context->active || !context->spare) {
        physics_world_destroy(context->active);
        physics_world_destroy(context->spare);
        free(context);
        return NULL;
    }
    context->capacity = max_bodies;
    return context;
}

void physics_replay_context_world_destroy(PhysicsReplayContextWorld *context) {
    if (!context) return;
    physics_world_destroy(context->active);
    physics_world_destroy(context->spare);
    free(context);
}

PhysicsReplayContextResult physics_replay_context_world_reset(
    PhysicsReplayContextWorld *context, u64 level_generation) {
    if (!context || level_generation == 0u) return PHYSICS_REPLAY_CONTEXT_INVALID;
    replay_world_clear(context->active);
    replay_world_clear(context->spare);
    bool active_ready = replay_world_refresh(context->active);
    bool spare_ready = replay_world_refresh(context->spare);
    context->level_generation = level_generation;
    context->revision = 0u;
    return active_ready && spare_ready ? PHYSICS_REPLAY_CONTEXT_OK : PHYSICS_REPLAY_CONTEXT_OOM;
}

static bool replay_header_equal(const PhysicsReplayContextHeader *a,
                                const PhysicsReplayContextHeader *b) {
    return a->level_generation == b->level_generation &&
           a->effective_input_tick == b->effective_input_tick && a->revision == b->revision &&
           a->content_fingerprint == b->content_fingerprint && a->body_count == b->body_count;
}

static PhysicsReplayContextResult replay_world_replace_spare(
    PhysicsReplayContextWorld *context, const PhysicsReplayContextFrame *frame) {
    PhysicsWorld *world = context->spare;
    replay_world_clear(world);
    for (u32 i = 0u; i < frame->header.body_count; ++i) {
        const RigidBody *source = &frame->bodies[i];
        u32 create_frame = source->spawn_frame == UINT32_MAX ? 0u : source->spawn_frame;
        PhysicsBodyHandle handle;
        if (source->shape == SHAPE_SPHERE) {
            handle = physics_body_create_sphere(world, source->position, source->radius,
                                                source->mass, source->is_static, create_frame);
        } else if (source->shape == SHAPE_CAPSULE) {
            handle = physics_body_create_capsule(world, source->position, source->radius,
                                                 source->half_height, source->mass,
                                                 source->is_static, create_frame);
        } else {
            handle = physics_body_create(world, source->position, source->half_extent,
                                         source->mass, source->is_static, create_frame);
        }
        if (!physics_body_handle_is_valid(handle) || handle.index != i) {
            return PHYSICS_REPLAY_CONTEXT_INVALID;
        }
    }
    for (u32 i = 0u; i < frame->header.body_count; ++i) {
        world->bodies[i] = frame->bodies[i];
    }
    world->bvh_dirty = true;
    return replay_world_refresh(world) ? PHYSICS_REPLAY_CONTEXT_OK : PHYSICS_REPLAY_CONTEXT_OOM;
}

PhysicsReplayContextResult physics_replay_context_world_apply(
    PhysicsReplayContextWorld *context, const PhysicsReplayContextView *view) {
    if (!context || !view || !view->encoded) return PHYSICS_REPLAY_CONTEXT_INVALID;
    if (context->level_generation != 0u &&
        view->header.level_generation != context->level_generation) {
        return PHYSICS_REPLAY_CONTEXT_STALE;
    }
    if (context->revision != 0u && view->header.revision < context->revision) {
        return PHYSICS_REPLAY_CONTEXT_STALE;
    }
    PhysicsReplayContextFrame frame;
    if (!physics_replay_context_decode(view->encoded, view->encoded_size, &frame) ||
        !replay_header_equal(&frame.header, &view->header)) {
        return PHYSICS_REPLAY_CONTEXT_INVALID;
    }
    if (frame.header.body_count > context->capacity) return PHYSICS_REPLAY_CONTEXT_FULL;
    if (context->revision != 0u && frame.header.revision < context->revision) {
        return PHYSICS_REPLAY_CONTEXT_STALE;
    }
    if (context->revision == frame.header.revision) {
        u8 current[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
        usize current_size = physics_replay_context_encode(
            context->active, frame.header.level_generation, frame.header.effective_input_tick,
            frame.header.revision, current, sizeof(current));
        if (current_size != view->encoded_size ||
            memcmp(current, view->encoded, view->encoded_size) != 0) {
            return PHYSICS_REPLAY_CONTEXT_INVALID;
        }
        return PHYSICS_REPLAY_CONTEXT_OK;
    }
    PhysicsReplayContextResult replaced = replay_world_replace_spare(context, &frame);
    if (replaced != PHYSICS_REPLAY_CONTEXT_OK) return replaced;
    PhysicsWorld *previous = context->active;
    context->active = context->spare;
    context->spare = previous;
    context->level_generation = frame.header.level_generation;
    context->revision = frame.header.revision;
    return PHYSICS_REPLAY_CONTEXT_OK;
}

PhysicsWorld *physics_replay_context_world_active(PhysicsReplayContextWorld *context) {
    return context ? context->active : NULL;
}

u64 physics_replay_context_world_revision(const PhysicsReplayContextWorld *context) {
    return context ? context->revision : 0u;
}
