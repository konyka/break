#pragma once

#include "core_app_network.h"

#include <network/break_combat_wire.h>

typedef struct CoreAppRemoteInput CoreAppRemoteInput;
typedef struct CoreAppRemoteInputStats {
    u64 fire_edges;
    u64 fire_requests_sent;
    u64 fire_shot_acks;
    u64 fire_view_waits;
    u64 fire_pending;
    u32 quit_requested;
} CoreAppRemoteInputStats;

BreakRuntimeError core_app_remote_input_open(
    CoreAppRemoteInput **out, const char *scenario_path, const char *bindings_path);
CoreAppRemoteInput *core_app_remote_input_create(
    const char *scenario_path, const char *bindings_path);
void core_app_remote_input_destroy(CoreAppRemoteInput *input);
BreakRuntimeError core_app_remote_input_accept_snapshot(
    CoreAppRemoteInput *input, const CoreAppSnapshot *snapshot);
BreakRuntimeError core_app_remote_input_prepare(
    CoreAppRemoteInput *input, u64 accepted_level,
    u64 presented_level, u64 presented_tick,
    BreakCombatFireRequest *out_request, bool *out_ready);
BreakRuntimeError core_app_remote_input_mark_sent(
    CoreAppRemoteInput *input, const BreakCombatFireRequest *request);
void core_app_remote_input_acknowledge(
    CoreAppRemoteInput *input, const BreakCombatEvent *event);
bool core_app_remote_input_done(const CoreAppRemoteInput *input);
void core_app_remote_input_stats(
    const CoreAppRemoteInput *input, CoreAppRemoteInputStats *out);
