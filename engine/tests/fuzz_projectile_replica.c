#include <network/break_projectile_replica.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REPLICA_FUZZ_CAPACITY (BREAK_PROJECTILE_WIRE_BYTES + 8u)
#define REPLICA_MODEL_CAPACITY 8u

typedef struct {
    bool active;
    BreakProjectileReplicaEvent spawn;
} ModelSlot;

typedef struct {
    ModelSlot slots[REPLICA_MODEL_CAPACITY];
    u64 level;
    u64 last_event;
    u64 largest_id;
} ReplicaModel;

static u64 rng_state = UINT64_C(0x9e3779b97f4a7c15);
static u64 initial_seed = UINT64_C(0x9e3779b97f4a7c15);
static u64 accepted_spawn;
static u64 accepted_retire;
static u64 applied_ok;

static u32 next_random(void) {
    rng_state = rng_state * UINT64_C(6364136223846793005) +
                UINT64_C(1442695040888963407);
    return (u32)(rng_state >> 32u);
}

static void put64(u8 *out, u64 value) {
    for (u32 i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (8u * i));
}

static void put32(u8 *out, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(value >> (8u * i));
}

static BreakProjectileReplicaEvent spawn_event(u64 id, u64 event_id, u64 level) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_SPAWN;
    event.weapon_id = 1u;
    event.event_id = event_id;
    event.projectile_id = id;
    event.level_generation = level;
    event.owner_id = 4u;
    event.host_id = 5u;
    event.initial_position = vec3(1.0f, 2.0f, 3.0f);
    event.initial_direction = vec3(0.0f, 0.0f, 1.0f);
    event.inherited_velocity = vec3(4.0f, 5.0f, 6.0f);
    return event;
}

static BreakProjectileReplicaEvent retire_event(u64 id, u64 event_id, u64 level) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_RETIRE;
    event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    event.event_id = event_id;
    event.projectile_id = id;
    event.level_generation = level;
    return event;
}

static ModelSlot *model_find(ReplicaModel *model, u64 id, bool active) {
    for (u32 i = 0u; i < REPLICA_MODEL_CAPACITY; ++i) {
        if (model->slots[i].active == active &&
            (!active || model->slots[i].spawn.projectile_id == id)) {
            return &model->slots[i];
        }
    }
    return NULL;
}

static ModelSlot *model_first_active(ReplicaModel *model) {
    for (u32 i = 0u; i < REPLICA_MODEL_CAPACITY; ++i) {
        if (model->slots[i].active) return &model->slots[i];
    }
    return NULL;
}

static u32 model_count(const ReplicaModel *model) {
    u32 count = 0u;
    for (u32 i = 0u; i < REPLICA_MODEL_CAPACITY; ++i) {
        if (model->slots[i].active) count++;
    }
    return count;
}

static u32 reference_get32(const u8 *data) {
    return (u32)data[0] | ((u32)data[1] << 8u) |
           ((u32)data[2] << 16u) | ((u32)data[3] << 24u);
}

static u64 reference_get64(const u8 *data) {
    return (u64)reference_get32(data) | ((u64)reference_get32(data + 4u) << 32u);
}

static f32 reference_get_f32(const u8 *data) {
    u32 bits = reference_get32(data);
    f32 value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static bool reference_finite(const u8 *data) {
    return (reference_get32(data) & UINT32_C(0x7f800000)) != UINT32_C(0x7f800000);
}

static bool reference_decode(const u8 *data, usize size, BreakProjectileReplicaEvent *out) {
    memset(out, 0, sizeof(*out));
    if (!data || size != BREAK_PROJECTILE_WIRE_BYTES) return false;
    if (reference_get32(data) != BREAK_PROJECTILE_WIRE_MAGIC || data[4] != 1u || data[7] != 0u)
        return false;
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = data[5];
    event.retirement = data[6];
    event.flags = data[7];
    event.weapon_id = reference_get32(data + 8u);
    event.event_id = reference_get64(data + 12u);
    event.projectile_id = reference_get64(data + 20u);
    event.level_generation = reference_get64(data + 28u);
    event.owner_id = reference_get64(data + 36u);
    event.host_id = reference_get64(data + 44u);
    for (u32 i = 0u; i < 3u; ++i) {
        event.initial_position.e[i] = reference_get_f32(data + 52u + i * 4u);
        event.initial_direction.e[i] = reference_get_f32(data + 64u + i * 4u);
        event.inherited_velocity.e[i] = reference_get_f32(data + 76u + i * 4u);
    }
    if (event.event_id == 0u || event.projectile_id == 0u || event.level_generation == 0u)
        return false;
    if (event.kind == BREAK_PROJECTILE_REPLICA_SPAWN) {
        if (event.retirement != BREAK_PROJECTILE_RETIRE_NONE || event.owner_id == 0u ||
            event.weapon_id == 0u) return false;
        for (usize offset = 52u; offset < BREAK_PROJECTILE_WIRE_BYTES; offset += 4u) {
            if (!reference_finite(data + offset)) return false;
        }
        if (event.initial_direction.e[0] == 0.0f && event.initial_direction.e[1] == 0.0f &&
            event.initial_direction.e[2] == 0.0f) return false;
    } else if (event.kind == BREAK_PROJECTILE_REPLICA_RETIRE) {
        if (event.retirement < BREAK_PROJECTILE_RETIRE_IMPACT ||
            event.retirement > BREAK_PROJECTILE_RETIRE_EXPIRED || event.owner_id != 0u ||
            event.host_id != 0u || event.weapon_id != 0u) return false;
        for (usize offset = 52u; offset < BREAK_PROJECTILE_WIRE_BYTES; offset += 4u) {
            if (reference_get32(data + offset) != 0u) return false;
        }
    } else {
        return false;
    }
    *out = event;
    return true;
}

static int fail_at(u64 iteration, const char *message) {
    fprintf(stderr, "fuzz_projectile_replica: seed=%llu iteration=%llu: %s\n",
            (unsigned long long)initial_seed,
            (unsigned long long)iteration, message);
    return 1;
}

static int compare_store(BreakProjectileReplicaStore *store, const ReplicaModel *model,
                         u64 iteration) {
    u32 count = UINT32_MAX;
    if (break_projectile_replica_active_count(store, &count) != BREAK_PROJECTILE_REPLICA_OK)
        return fail_at(iteration, "active_count failed");
    if (count != model_count(model) || count > REPLICA_MODEL_CAPACITY)
        return fail_at(iteration, "active count differs from model");
    for (u32 i = 0u; i < REPLICA_MODEL_CAPACITY; ++i) {
        if (!model->slots[i].active) continue;
        BreakProjectileReplicaEvent actual;
        memset(&actual, 0xa5, sizeof(actual));
        u64 id = model->slots[i].spawn.projectile_id;
        if (break_projectile_replica_get(store, id, &actual) != BREAK_PROJECTILE_REPLICA_OK)
            return fail_at(iteration, "active id is missing");
        if (memcmp(&actual, &model->slots[i].spawn, sizeof(actual)) != 0)
            return fail_at(iteration, "spawn fields differ from model");
    }
    return 0;
}

static int apply_decoded(BreakProjectileReplicaStore *store, ReplicaModel *model,
                         const BreakProjectileReplicaEvent *event, u64 iteration) {
    BreakProjectileReplicaResult expected = BREAK_PROJECTILE_REPLICA_OK;
    ModelSlot *free_slot = NULL;
    ModelSlot *target = NULL;
    if (event->level_generation != model->level || event->event_id <= model->last_event) {
        expected = BREAK_PROJECTILE_REPLICA_STALE;
    } else if (event->kind == BREAK_PROJECTILE_REPLICA_SPAWN) {
        free_slot = model_find(model, 0u, false);
        if (event->projectile_id <= model->largest_id || model_find(model, event->projectile_id, true)) {
            expected = BREAK_PROJECTILE_REPLICA_STALE;
        } else if (!free_slot) {
            expected = BREAK_PROJECTILE_REPLICA_OVERLOAD;
        }
    } else {
        target = model_find(model, event->projectile_id, true);
        if (!target) expected = BREAK_PROJECTILE_REPLICA_STALE;
    }
    BreakProjectileReplicaResult actual = break_projectile_replica_apply(store, event);
    if (actual != expected) return fail_at(iteration, "apply result differs from model");
    if (actual == BREAK_PROJECTILE_REPLICA_OK) {
        applied_ok++;
        model->last_event = event->event_id;
        if (event->kind == BREAK_PROJECTILE_REPLICA_SPAWN) {
            free_slot->active = true;
            free_slot->spawn = *event;
            model->largest_id = event->projectile_id;
        } else {
            memset(target, 0, sizeof(*target));
        }
    }
    return compare_store(store, model, iteration);
}

static int check_input(const u8 *data, usize size, BreakProjectileReplicaStore *store,
                       ReplicaModel *model, u64 iteration) {
    BreakProjectileReplicaEvent decoded;
    memset(&decoded, 0xa5, sizeof(decoded));
    BreakProjectileWireResult result = break_projectile_replica_decode(data, size, &decoded);
    BreakProjectileReplicaEvent reference;
    bool reference_valid = reference_decode(data, size, &reference);
    if (reference_valid != (result == BREAK_PROJECTILE_WIRE_OK))
        return fail_at(iteration, "reference and production codec disagree");
    if (result == BREAK_PROJECTILE_WIRE_OK && memcmp(&decoded, &reference, sizeof(decoded)) != 0)
        return fail_at(iteration, "reference and production decoded fields differ");
    if (result == BREAK_PROJECTILE_WIRE_OK) {
        u8 encoded[BREAK_PROJECTILE_WIRE_BYTES];
        if (size != BREAK_PROJECTILE_WIRE_BYTES ||
            break_projectile_replica_encode(&decoded, encoded, sizeof(encoded)) !=
                BREAK_PROJECTILE_WIRE_OK || memcmp(encoded, data, sizeof(encoded)) != 0) {
            return fail_at(iteration, "accepted input is not canonical");
        }
        if (decoded.kind == BREAK_PROJECTILE_REPLICA_SPAWN) accepted_spawn++;
        if (decoded.kind == BREAK_PROJECTILE_REPLICA_RETIRE) accepted_retire++;
        return apply_decoded(store, model, &decoded, iteration);
    }
    BreakProjectileReplicaEvent zero;
    memset(&zero, 0, sizeof(zero));
    if (result != BREAK_PROJECTILE_WIRE_INVALID ||
        memcmp(&decoded, &zero, sizeof(zero)) != 0) {
        return fail_at(iteration, "rejected input left output or returned an unexpected result");
    }
    return 0;
}

static usize mutate(u8 *data, usize size) {
    u32 operations = next_random() % 4u + 1u;
    for (u32 i = 0u; i < operations; ++i) {
        u32 choice = next_random() % 9u;
        if (choice == 0u && size != 0u) {
            data[next_random() % size] ^= (u8)(1u << (next_random() % 8u));
        } else if (choice == 1u && size < REPLICA_FUZZ_CAPACITY) {
            usize at = next_random() % (size + 1u);
            memmove(data + at + 1u, data + at, size - at);
            data[at] = (u8)next_random();
            size++;
        } else if (choice == 2u && size != 0u) {
            usize at = next_random() % size;
            memmove(data + at, data + at + 1u, size - at - 1u);
            size--;
        } else if (choice == 3u && size != 0u) {
            size = next_random() % size;
        } else if (choice == 4u && size >= 8u) {
            data[5u] = (u8)next_random();
            data[6u] = (u8)next_random();
            data[7u] = (u8)next_random();
        } else if (choice == 5u && size >= BREAK_PROJECTILE_WIRE_BYTES) {
            static const u32 nonfinite[] = {
                UINT32_C(0x7f800000), UINT32_C(0xff800000), UINT32_C(0x7fc00000)
            };
            usize offset = 52u + next_random() % 9u * 4u;
            u32 bits = nonfinite[next_random() % 3u];
            for (u32 b = 0u; b < 4u; ++b) data[offset + b] = (u8)(bits >> (8u * b));
        } else if (choice == 6u && size >= 28u) {
            memset(data + 12u, 0, 8u);
        } else if (choice == 7u && size >= 28u) {
            put64(data + 20u, next_random());
        } else if (size >= 36u) {
            put64(data + 28u, next_random());
        }
    }
    return size;
}

static int run_iteration(BreakProjectileReplicaStore *store, ReplicaModel *model,
                         u64 iteration, u64 event_id) {
    u64 id;
    BreakProjectileReplicaEvent event;
    ModelSlot *active = model_first_active(model);
    if (active && iteration % 3u == 0u) {
        id = active->spawn.projectile_id;
        event = retire_event(id, event_id, model->level);
    } else {
        id = model->largest_id == UINT64_MAX ? 1u : model->largest_id + 1u;
        event = spawn_event(id, event_id, model->level);
    }
    u8 data[REPLICA_FUZZ_CAPACITY];
    if (break_projectile_replica_encode(&event, data, BREAK_PROJECTILE_WIRE_BYTES) !=
        BREAK_PROJECTILE_WIRE_OK) {
        return fail_at(iteration, "seed encoding failed");
    }
    if (iteration % 5u == 0u) put64(data + 28u, model->level);
    usize size = mutate(data, BREAK_PROJECTILE_WIRE_BYTES);
    return check_input(data, size, store, model, iteration);
}

static int check_malformed_corpus(BreakProjectileReplicaStore *store, ReplicaModel *model) {
    BreakProjectileReplicaEvent spawn = spawn_event(1u, 1u, 1u);
    u8 valid[BREAK_PROJECTILE_WIRE_BYTES];
    if (break_projectile_replica_encode(&spawn, valid, sizeof(valid)) != BREAK_PROJECTILE_WIRE_OK)
        return fail_at(0u, "malformed corpus spawn seed failed");
    for (usize size = 0u; size < BREAK_PROJECTILE_WIRE_BYTES; ++size) {
        if (check_input(valid, size, store, model, size) != 0) return 1;
    }
    u8 trailing[BREAK_PROJECTILE_WIRE_BYTES + 1u];
    memcpy(trailing, valid, sizeof(valid));
    trailing[BREAK_PROJECTILE_WIRE_BYTES] = 0u;
    if (check_input(trailing, sizeof(trailing), store, model, 0u) != 0) return 1;
    u8 invalid[BREAK_PROJECTILE_WIRE_BYTES];
    memcpy(invalid, valid, sizeof(invalid));
    invalid[0] ^= 1u;
    if (check_input(invalid, sizeof(invalid), store, model, 0u) != 0) return 1;
    memcpy(invalid, valid, sizeof(invalid));
    invalid[4] = 2u;
    if (check_input(invalid, sizeof(invalid), store, model, 0u) != 0) return 1;
    memcpy(invalid, valid, sizeof(invalid));
    invalid[5] = 0xffu;
    if (check_input(invalid, sizeof(invalid), store, model, 0u) != 0) return 1;
    static const u32 nonfinite[] = {
        UINT32_C(0x7f800000), UINT32_C(0xff800000), UINT32_C(0x7fc00000)
    };
    for (usize offset = 52u; offset < BREAK_PROJECTILE_WIRE_BYTES; offset += 4u) {
        for (u32 i = 0u; i < 3u; ++i) {
            memcpy(invalid, valid, sizeof(invalid));
            put32(invalid + offset, nonfinite[i]);
            if (check_input(invalid, sizeof(invalid), store, model, offset) != 0) return 1;
        }
    }
    BreakProjectileReplicaEvent retire = retire_event(1u, 2u, 1u);
    if (break_projectile_replica_encode(&retire, valid, sizeof(valid)) != BREAK_PROJECTILE_WIRE_OK)
        return fail_at(0u, "malformed corpus retire seed failed");
    static const usize retire_offsets[] = {7u, 8u, 36u, 44u, 52u, 64u, 76u};
    for (u32 i = 0u; i < sizeof(retire_offsets) / sizeof(retire_offsets[0]); ++i) {
        memcpy(invalid, valid, sizeof(invalid));
        invalid[retire_offsets[i]] = 1u;
        if (check_input(invalid, sizeof(invalid), store, model, retire_offsets[i]) != 0) return 1;
    }
    memcpy(invalid, valid, sizeof(invalid));
    invalid[6] = BREAK_PROJECTILE_RETIRE_NONE;
    if (check_input(invalid, sizeof(invalid), store, model, 0u) != 0) return 1;
    return compare_store(store, model, 0u);
}

static int check_capacity_fence(void) {
    BreakProjectileReplicaStore *store = NULL;
    if (break_projectile_replica_create(1u, 1u, &store) != BREAK_PROJECTILE_REPLICA_OK)
        return fail_at(0u, "capacity fixture create failed");
    BreakProjectileReplicaEvent first = spawn_event(1u, 1u, 1u);
    BreakProjectileReplicaEvent second = spawn_event(2u, 2u, 1u);
    if (break_projectile_replica_apply(store, &first) != BREAK_PROJECTILE_REPLICA_OK) {
        break_projectile_replica_destroy(store);
        return fail_at(0u, "capacity fixture first spawn failed");
    }
    BreakProjectileReplicaResult full = break_projectile_replica_apply(store, &second);
    u32 count = 0u;
    BreakProjectileReplicaResult counted = break_projectile_replica_active_count(store, &count);
    BreakProjectileReplicaEvent fetched;
    memset(&fetched, 0xa5, sizeof(fetched));
    BreakProjectileReplicaResult fetched_result = break_projectile_replica_get(store, 1u, &fetched);
    if (full != BREAK_PROJECTILE_REPLICA_OVERLOAD || counted != BREAK_PROJECTILE_REPLICA_OK ||
        count != 1u || fetched_result != BREAK_PROJECTILE_REPLICA_OK ||
        memcmp(&fetched, &first, sizeof(first)) != 0) {
        break_projectile_replica_destroy(store);
        return fail_at(0u, "full store changed its original spawn or count");
    }
    BreakProjectileReplicaEvent retire = retire_event(1u, 2u, 1u);
    if (break_projectile_replica_apply(store, &retire) != BREAK_PROJECTILE_REPLICA_OK) {
        break_projectile_replica_destroy(store);
        return fail_at(0u, "capacity failure advanced the event highwater");
    }
    if (break_projectile_replica_destroy(store) != BREAK_PROJECTILE_REPLICA_OK)
        return fail_at(0u, "capacity fixture destroy failed");
    return 0;
}

int main(int argc, char **argv) {
    u64 iterations = 2000u;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            rng_state = strtoull(argv[++i], NULL, 10) + 1u;
        } else if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            iterations = strtoull(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "usage: fuzz_projectile_replica [--seed N] [--iterations N]\n");
            return 2;
        }
    }
    initial_seed = rng_state;
    if (iterations == 0u) iterations = 2000u;
    BreakProjectileReplicaStore *store = NULL;
    if (break_projectile_replica_create(REPLICA_MODEL_CAPACITY, 1u, &store) !=
        BREAK_PROJECTILE_REPLICA_OK) return 2;
    ReplicaModel model;
    memset(&model, 0, sizeof(model));
    model.level = 1u;
    u64 next_event = 1u;
    BreakProjectileReplicaEvent spawn = spawn_event(1u, next_event++, 1u);
    BreakProjectileReplicaEvent retire = retire_event(1u, next_event++, 1u);
    if (check_input((const u8[]){0}, 0u, store, &model, 0u) != 0) return 1;
    u8 encoded[BREAK_PROJECTILE_WIRE_BYTES];
    if (break_projectile_replica_encode(&spawn, encoded, sizeof(encoded)) != BREAK_PROJECTILE_WIRE_OK ||
        check_input(encoded, sizeof(encoded), store, &model, 0u) != 0) return 1;
    if (break_projectile_replica_encode(&retire, encoded, sizeof(encoded)) != BREAK_PROJECTILE_WIRE_OK ||
        check_input(encoded, sizeof(encoded), store, &model, 0u) != 0) return 1;
    if (check_capacity_fence() != 0) return 1;
    if (check_malformed_corpus(store, &model) != 0) return 1;
    for (u64 i = 0u; i < iterations; ++i) {
        if (i != 0u && i % 32u == 0u) {
            u64 next_level = model.level + 1u;
            if (break_projectile_replica_rebaseline(store, next_level) != BREAK_PROJECTILE_REPLICA_OK)
                return fail_at(i, "rebaseline failed");
            memset(model.slots, 0, sizeof(model.slots));
            model.level = next_level;
            model.largest_id = 0u;
            if (compare_store(store, &model, i) != 0) return 1;
        }
        if (run_iteration(store, &model, i + 1u, next_event++) != 0) return 1;
    }
    if (accepted_spawn == 0u || accepted_retire == 0u || applied_ok < 2u) {
        return fail_at(iterations, "no valid spawn/retire coverage");
    }
    if (break_projectile_replica_destroy(store) != BREAK_PROJECTILE_REPLICA_OK) return 1;
    printf("fuzz_projectile_replica: iterations=%llu accepted_spawn=%llu accepted_retire=%llu applied=%llu\n",
           (unsigned long long)iterations, (unsigned long long)accepted_spawn,
           (unsigned long long)accepted_retire, (unsigned long long)applied_ok);
    return 0;
}
