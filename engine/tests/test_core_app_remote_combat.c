#include "test_framework.h"
#include "core_app_remote_combat.h"

#include <stddef.h>

static BreakCombatEvent canonical_event(BreakCombatEventKind kind, u64 id,
                                        u64 transaction, i32 health) {
    BreakCombatEvent input;
    BreakCombatEvent decoded;
    u8 bytes[BREAK_COMBAT_EVENT_BYTES];
    memset(&input, 0, sizeof(input));
    input.kind = kind;
    input.level_generation = 1u;
    input.event_id = id;
    input.transaction = transaction;
    input.source = 100u;
    input.target = kind == BREAK_COMBAT_EVENT_SHOT ? 0u : 200u;
    input.weapon_id = kind == BREAK_COMBAT_EVENT_REVIVE ? 0u : 1u;
    input.health = health;
    input.hit_distance = 1.0f;
    if (break_combat_event_encode(&input, bytes, sizeof(bytes)) != BREAK_COMBAT_WIRE_OK ||
        break_combat_event_decode(bytes, sizeof(bytes), &decoded) != BREAK_COMBAT_WIRE_OK) {
        abort();
    }
    return decoded;
}

static BreakCombatEvent canonical_form(BreakCombatEvent input) {
    BreakCombatEvent decoded;
    u8 bytes[BREAK_COMBAT_EVENT_BYTES];
    if (break_combat_event_encode(&input, bytes, sizeof(bytes)) != BREAK_COMBAT_WIRE_OK ||
        break_combat_event_decode(bytes, sizeof(bytes), &decoded) != BREAK_COMBAT_WIRE_OK) {
        abort();
    }
    return decoded;
}

static void expect_apply_unchanged(CoreAppRemoteCombatMirror *mirror,
                                   const BreakCombatEvent *event,
                                   BreakRuntimeError expected) {
    CoreAppRemoteCombatMirror before = *mirror;
    ASSERT_EQ(core_app_remote_combat_mirror_apply(mirror, event), expected);
    ASSERT_TRUE(memcmp(&before, mirror, sizeof(before)) == 0);
}

static void assert_new_stats_zero(const CoreAppRemoteStats *stats) {
    ASSERT_EQ(stats->combat_shots, 0u);
    ASSERT_EQ(stats->combat_damage_events, 0u);
    ASSERT_EQ(stats->combat_death_events, 0u);
    ASSERT_EQ(stats->combat_revive_events, 0u);
    ASSERT_EQ(stats->combat_duplicates, 0u);
    ASSERT_EQ(stats->combat_event_highwater, 0u);
    ASSERT_EQ(stats->combat_target, 0u);
    ASSERT_EQ(stats->combat_health_level, 0u);
    ASSERT_EQ(stats->combat_health, 0);
    ASSERT_EQ(stats->combat_dead, 0u);
    ASSERT_EQ(stats->combat_health_valid, 0u);
}

TEST(damage_applies_authoritative_health) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 7u, 4u, 93);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    CoreAppRemoteCombatState state;
    ASSERT_TRUE(core_app_remote_combat_mirror_state(&mirror, 200u, &state));
    ASSERT_EQ(state.valid, 1u);
    ASSERT_EQ(state.health, 93);
    ASSERT_EQ(state.transaction, 4u);
    ASSERT_EQ(mirror.event_highwater, 7u);
    ASSERT_EQ(mirror.damage_events, 1u);
}

TEST(initialization_validates_identities_and_known_invalid_state) {
    CoreAppRemoteCombatMirror mirror;
    CoreAppRemoteCombatMirror zero;
    memset(&zero, 0, sizeof(zero));
    ASSERT_FALSE(core_app_remote_combat_mirror_init(NULL, 100u, 200u));
    memset(&mirror, 0xa5, sizeof(mirror));
    ASSERT_FALSE(core_app_remote_combat_mirror_init(&mirror, 0u, 200u));
    ASSERT_TRUE(memcmp(&mirror, &zero, sizeof(mirror)) == 0);
    memset(&mirror, 0xa5, sizeof(mirror));
    ASSERT_FALSE(core_app_remote_combat_mirror_init(&mirror, 100u, 0u));
    ASSERT_TRUE(memcmp(&mirror, &zero, sizeof(mirror)) == 0);
    memset(&mirror, 0xa5, sizeof(mirror));
    ASSERT_FALSE(core_app_remote_combat_mirror_init(&mirror, 100u, 100u));
    ASSERT_TRUE(memcmp(&mirror, &zero, sizeof(mirror)) == 0);

    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(mirror.source_id, 100u);
    ASSERT_EQ(mirror.target.target, 200u);
    ASSERT_EQ(mirror.target.valid, 0u);
    CoreAppRemoteCombatState state;
    memset(&state, 0xa5, sizeof(state));
    ASSERT_FALSE(core_app_remote_combat_mirror_state(NULL, 200u, &state));
    ASSERT_TRUE(memcmp(&state, &zero.target, sizeof(state)) == 0);
    memset(&state, 0xa5, sizeof(state));
    ASSERT_FALSE(core_app_remote_combat_mirror_state(&mirror, 201u, &state));
    ASSERT_TRUE(memcmp(&state, &zero.target, sizeof(state)) == 0);
    ASSERT_FALSE(core_app_remote_combat_mirror_state(&mirror, 200u, NULL));
    ASSERT_TRUE(core_app_remote_combat_mirror_state(&mirror, 200u, &state));
    ASSERT_EQ(state.target, 200u);
    ASSERT_EQ(state.level, 0u);
    ASSERT_EQ(state.transaction, 0u);
    ASSERT_EQ(state.health, 0);
    ASSERT_EQ(state.dead, 0u);
    ASSERT_EQ(state.valid, 0u);
}

TEST(shot_counts_without_writing_health_or_health_transaction) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_SHOT, 2u, 9u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    CoreAppRemoteCombatState state;
    ASSERT_TRUE(core_app_remote_combat_mirror_state(&mirror, 200u, &state));
    ASSERT_EQ(state.valid, 0u);
    ASSERT_EQ(state.health, 0);
    ASSERT_EQ(state.transaction, 0u);
    ASSERT_EQ(mirror.shots, 1u);
    ASSERT_EQ(mirror.event_highwater, 2u);

    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 7u, 4u, 93);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    event = canonical_event(BREAK_COMBAT_EVENT_SHOT, 9u, 10u, 0);
    event.target = 200u;
    event = canonical_form(event);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_remote_combat_mirror_state(&mirror, 200u, &state));
    ASSERT_EQ(state.valid, 1u);
    ASSERT_EQ(state.health, 93);
    ASSERT_EQ(state.transaction, 4u);
    ASSERT_EQ(state.dead, 0u);
    ASSERT_EQ(mirror.shots, 2u);
    ASSERT_EQ(mirror.damage_events, 1u);
    ASSERT_EQ(mirror.event_highwater, 9u);
}

TEST(damage_requires_strict_health_and_transaction_progress) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 10u, 1u, 100);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 10u, 1u, 101);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 10u, 1u, 93);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);

    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 11u, 1u, 92);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 11u, 2u, 93);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 11u, 2u, 94);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 20u, 2u, 80);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.event_highwater, 20u);
    ASSERT_EQ(mirror.damage_events, 2u);
    ASSERT_EQ(mirror.target.health, 80);
    ASSERT_EQ(mirror.target.transaction, 2u);
}

TEST(latest_identical_damage_replay_is_idempotent_and_conflicts_are_atomic) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 7u, 4u, 93);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    CoreAppRemoteCombatMirror expected = mirror;
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    expected.duplicates++;
    ASSERT_TRUE(memcmp(&expected, &mirror, sizeof(expected)) == 0);
    ASSERT_EQ(mirror.damage_events, 1u);
    ASSERT_EQ(mirror.duplicates, 1u);

    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 7u, 4u, 92);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 5u, 80);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
}

TEST(lethal_damage_and_death_have_distinct_authoritative_transitions) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 1u, 1u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.target.health, 0);
    ASSERT_EQ(mirror.target.dead, 0u);
    ASSERT_EQ(mirror.health_origin, CORE_APP_REMOTE_COMBAT_HEALTH_DAMAGE);
    ASSERT_EQ(mirror.damage_events, 1u);
    ASSERT_EQ(mirror.death_events, 0u);

    event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 2u, 1u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.target.valid, 1u);
    ASSERT_EQ(mirror.target.dead, 1u);
    ASSERT_EQ(mirror.health_origin, CORE_APP_REMOTE_COMBAT_HEALTH_DEATH);
    ASSERT_EQ(mirror.death_events, 1u);
    ASSERT_EQ(mirror.damage_events, 1u);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.duplicates, 1u);
    ASSERT_EQ(mirror.death_events, 1u);

    event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 3u, 2u, 0);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 3u, 2u, -1);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);

    CoreAppRemoteCombatMirror other;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&other, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&other, 1u), BREAK_RUNTIME_OK);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 1u, 4u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&other, &event), BREAK_RUNTIME_OK);
    event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 2u, 4u, -1);
    expect_apply_unchanged(&other, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 2u, 3u, 0);
    expect_apply_unchanged(&other, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 2u, 4u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&other, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(other.target.dead, 1u);
    ASSERT_EQ(other.death_events, 1u);
}

TEST(independent_death_and_revive_follow_authoritative_preconditions) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 8u, 4u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.target.valid, 1u);
    ASSERT_EQ(mirror.target.dead, 1u);
    ASSERT_EQ(mirror.damage_events, 0u);
    ASSERT_EQ(mirror.death_events, 1u);

    event = canonical_event(BREAK_COMBAT_EVENT_REVIVE, 9u, 3u, 100);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_REVIVE, 9u, 4u, 100);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_REVIVE, 9u, 5u, 0);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_REVIVE, 9u, 5u, 100);
    event.weapon_id = 1u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_REVIVE, 9u, 5u, 100);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.target.valid, 1u);
    ASSERT_EQ(mirror.target.health, 100);
    ASSERT_EQ(mirror.target.transaction, 5u);
    ASSERT_EQ(mirror.target.dead, 0u);
    ASSERT_EQ(mirror.health_origin, CORE_APP_REMOTE_COMBAT_HEALTH_REVIVE);
    ASSERT_EQ(mirror.revive_events, 1u);
    ASSERT_EQ(mirror.damage_events, 0u);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.duplicates, 1u);
    ASSERT_EQ(mirror.revive_events, 1u);
    event = canonical_event(BREAK_COMBAT_EVENT_REVIVE, 10u, 6u, 100);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);

    CoreAppRemoteCombatMirror living;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&living, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&living, 1u), BREAK_RUNTIME_OK);
    event = canonical_event(BREAK_COMBAT_EVENT_REVIVE, 1u, 1u, 100);
    expect_apply_unchanged(&living, &event, BREAK_RUNTIME_REJECTED);
}

TEST(level_acceptance_preserves_same_generation_and_resets_only_health) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(NULL, 1u), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 7u, 4u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 8u, 4u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    CoreAppRemoteCombatMirror before = mirror;
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 0u), BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(memcmp(&before, &mirror, sizeof(before)) == 0);
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(&before, &mirror, sizeof(before)) == 0);

    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 2u), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.accepted_level, 2u);
    ASSERT_EQ(mirror.target.target, 200u);
    ASSERT_EQ(mirror.target.level, 0u);
    ASSERT_EQ(mirror.target.transaction, 0u);
    ASSERT_EQ(mirror.target.health, 0);
    ASSERT_EQ(mirror.target.dead, 0u);
    ASSERT_EQ(mirror.target.valid, 0u);
    ASSERT_EQ(mirror.health_origin, CORE_APP_REMOTE_COMBAT_HEALTH_NONE);
    ASSERT_EQ(mirror.event_highwater, 8u);
    ASSERT_EQ(mirror.damage_events, 1u);
    ASSERT_EQ(mirror.death_events, 1u);
    ASSERT_TRUE(memcmp(&mirror.last_event, &before.last_event, sizeof(mirror.last_event)) == 0);
    before = mirror;
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_STALE);
    ASSERT_TRUE(memcmp(&before, &mirror, sizeof(before)) == 0);
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 2u), BREAK_RUNTIME_OK);
    ASSERT_TRUE(memcmp(&before, &mirror, sizeof(before)) == 0);

    event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 8u, 4u, 0);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_STALE);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 9u, 1u, 93);
    event.level_generation = 3u;
    event = canonical_form(event);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event.level_generation = 2u;
    event = canonical_form(event);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(mirror.target.level, 2u);
    ASSERT_EQ(mirror.target.transaction, 1u);
    ASSERT_EQ(mirror.target.health, 93);
    ASSERT_EQ(mirror.target.dead, 0u);
    ASSERT_EQ(mirror.target.valid, 1u);
    ASSERT_EQ(mirror.event_highwater, 9u);
}

TEST(malformed_and_semantically_invalid_direct_inputs_are_atomic) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 1u, 1u, 93);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 5u, 2u, 93);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(NULL, &event), BREAK_RUNTIME_INVALID);
    expect_apply_unchanged(&mirror, NULL, BREAK_RUNTIME_INVALID);

    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.source = 101u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.target = 201u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.transaction = 0u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.weapon_id = 0u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_SHOT, 6u, 3u, 0);
    event.target = 201u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_SHOT, 6u, 3u, 0);
    event.weapon_id = 0u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);
    event = canonical_event(BREAK_COMBAT_EVENT_DEATH, 6u, 3u, 1);
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_REJECTED);

    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.kind = (BreakCombatEventKind)0;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_INVALID);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.flags = 2u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_INVALID);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.event_id = 0u;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_INVALID);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.hit_distance = NAN;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_INVALID);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.hit_distance = -1.0f;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_INVALID);
    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 6u, 3u, 80);
    event.hit_point.e[1] = INFINITY;
    expect_apply_unchanged(&mirror, &event, BREAK_RUNTIME_INVALID);
}

TEST(stats_preserve_existing_fields_and_project_only_valid_health) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    CoreAppRemoteStats stats;
    memset(&stats, 0xa5, sizeof(stats));
    CoreAppRemoteStats before = stats;
    core_app_remote_combat_mirror_write_stats(&mirror, &stats);
    ASSERT_TRUE(memcmp(&stats, &before, offsetof(CoreAppRemoteStats, combat_shots)) == 0);
    assert_new_stats_zero(&stats);

    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_SHOT, 1u, 8u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    core_app_remote_combat_mirror_write_stats(&mirror, &stats);
    ASSERT_EQ(stats.combat_shots, 1u);
    ASSERT_EQ(stats.combat_event_highwater, 1u);
    ASSERT_EQ(stats.combat_target, 0u);
    ASSERT_EQ(stats.combat_health_level, 0u);
    ASSERT_EQ(stats.combat_health, 0);
    ASSERT_EQ(stats.combat_dead, 0u);
    ASSERT_EQ(stats.combat_health_valid, 0u);

    event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 3u, 4u, 93);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    before = stats;
    core_app_remote_combat_mirror_write_stats(&mirror, &stats);
    ASSERT_TRUE(memcmp(&stats, &before, offsetof(CoreAppRemoteStats, combat_shots)) == 0);
    ASSERT_EQ(stats.combat_shots, 1u);
    ASSERT_EQ(stats.combat_damage_events, 1u);
    ASSERT_EQ(stats.combat_death_events, 0u);
    ASSERT_EQ(stats.combat_revive_events, 0u);
    ASSERT_EQ(stats.combat_duplicates, 0u);
    ASSERT_EQ(stats.combat_event_highwater, 3u);
    ASSERT_EQ(stats.combat_target, 200u);
    ASSERT_EQ(stats.combat_health_level, 1u);
    ASSERT_EQ(stats.combat_health, 93);
    ASSERT_EQ(stats.combat_dead, 0u);
    ASSERT_EQ(stats.combat_health_valid, 1u);
    core_app_remote_combat_mirror_write_stats(&mirror, NULL);
}

TEST_MAIN_BEGIN()
    RUN_TEST(damage_applies_authoritative_health);
    RUN_TEST(initialization_validates_identities_and_known_invalid_state);
    RUN_TEST(shot_counts_without_writing_health_or_health_transaction);
    RUN_TEST(damage_requires_strict_health_and_transaction_progress);
    RUN_TEST(latest_identical_damage_replay_is_idempotent_and_conflicts_are_atomic);
    RUN_TEST(lethal_damage_and_death_have_distinct_authoritative_transitions);
    RUN_TEST(independent_death_and_revive_follow_authoritative_preconditions);
    RUN_TEST(level_acceptance_preserves_same_generation_and_resets_only_health);
    RUN_TEST(malformed_and_semantically_invalid_direct_inputs_are_atomic);
    RUN_TEST(stats_preserve_existing_fields_and_project_only_valid_health);
TEST_MAIN_END()
