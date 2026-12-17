#pragma once

#include <core/types.h>
#include <ecs/net_entity_map.h>
#include <math/math.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BREAK_COMBAT_FIRE_MAGIC 0x46435242u
#define BREAK_COMBAT_EVENT_MAGIC 0x45435242u
#define BREAK_COMBAT_WIRE_VERSION 1u
#define BREAK_COMBAT_FIRE_QUEUE_CAPACITY 8u
#define BREAK_COMBAT_FIRE_BYTES 64u
#define BREAK_COMBAT_EVENT_BYTES 80u
#define BREAK_COMBAT_EVENT_FLAG_HIT 1u

typedef enum BreakCombatWireResult {
    BREAK_COMBAT_WIRE_OK = 0,
    BREAK_COMBAT_WIRE_INVALID,
    BREAK_COMBAT_WIRE_FULL
} BreakCombatWireResult;

typedef struct BreakCombatFireRequest {
    u64 sequence;
    u64 level_generation;
    u64 view_tick;
    Vec3 origin;
    Vec3 direction;
    f32 max_distance;
    u32 prediction_handle;
} BreakCombatFireRequest;

typedef enum BreakCombatEventKind {
    BREAK_COMBAT_EVENT_SHOT = 1,
    BREAK_COMBAT_EVENT_DAMAGE = 2,
    BREAK_COMBAT_EVENT_DEATH = 3,
    BREAK_COMBAT_EVENT_REVIVE = 4
} BreakCombatEventKind;

typedef struct BreakCombatEvent {
    BreakCombatEventKind kind;
    u16 flags;
    u64 level_generation;
    u64 event_id;
    u64 transaction;
    BreakNetEntityId source;
    BreakNetEntityId target;
    u32 weapon_id;
    i32 health;
    u32 prediction_handle;
    f32 hit_distance;
    Vec3 hit_point;
} BreakCombatEvent;

BreakCombatWireResult break_combat_fire_encode(const BreakCombatFireRequest *request,
                                                u8 *out, usize capacity);
BreakCombatWireResult break_combat_fire_decode(const u8 *data, usize size,
                                                BreakCombatFireRequest *out);
BreakCombatWireResult break_combat_event_encode(const BreakCombatEvent *event,
                                                 u8 *out, usize capacity);
BreakCombatWireResult break_combat_event_decode(const u8 *data, usize size,
                                                 BreakCombatEvent *out);

#ifdef __cplusplus
}
#endif
