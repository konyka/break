// test_public_api_cpp20.cpp — dual-language gate (docs/Build_Guide.md):
// every public C API header must be consumable from a C++20 translation
// unit. This file includes the full public set and builds as C++20; a
// header that drops its extern "C" guard, uses a C-only construct, or stops
// being self-contained fails this target's compile, which is the point.
//
// The list mirrors the public break_*.h surface (internal/test-hook headers
// are excluded by policy). Keep it in sync when a public header is added.
// Deliberate boundary: engine.h and below (platform/math/ecs/renderer
// headers) are the C-only runtime surface — they use C11 constructs
// (_Atomic, compound literals) with no C++ spelling and are not part of the
// C++20-consumable contract.

#include <core/types.h>
#include <core/break_version.h>

#include <ai/break_ai.h>
#include <authority/break_authority.h>
#include <crash/break_crash.h>
#include <crash/break_crash_cluster.h>
#include <crash/break_crash_symbolize.h>
#include <crypto/break_crypto.h>
#include <kernel/break_kernel.h>
#include <kernel/break_kernel_projectile.h>
#include <integrity/break_integrity.h>
#include <network/break_aoi.h>
#include <network/break_combat_session.h>
#include <network/break_combat_wire.h>
#include <network/break_msg_rate.h>
#include <network/break_net_adapter.h>
#include <network/break_net_envelope.h>
#include <network/break_net_events.h>
#include <network/break_net_message.h>
#include <network/break_net_message_registry.h>
#include <network/break_net_protocol.h>
// Header is self-contained and present regardless of the BREAK_ENABLE_QUIC
// build gate (only the library target is gated).
#include <network/break_net_quic.h>
#include <network/break_replay_window.h>
#include <network/break_replication.h>
#include <network/break_replication_fragment.h>
#include <network/break_replication_session.h>
#include <network/break_session.h>
#include <network/break_online_aspect.h>
#include <network/break_online_aspect_replication.h>
#include <network/break_online_inbox.h>
#include <network/break_online_lobby.h>
#include <network/break_prediction.h>
#include <network/break_prediction_session.h>
#include <network/break_projectile_replica.h>
#include <network/break_projectile_session.h>
#include <physics/physics_replay_context.h>
#include <update/break_update.h>
#include <update/break_update_client.h>

#include <type_traits>

// C++20 really is in effect (concepts + __cplusplus), not just the flag.
static_assert(__cplusplus >= 202002L, "this TU must compile as C++20");

namespace {

template <typename T>
concept BreakSized = requires(T t) { sizeof(t) >= 1u; };

static_assert(BreakSized<BreakNetEnvelope>);
static_assert(BreakSized<PhysicsReplayContextHeader>);
static_assert(BreakSized<PhysicsReplayContextView>);
using BreakAspectReplicationForceBaselineFn = BreakRuntimeError (*)(
    BreakAspectReplication *, u64);
static_assert(std::is_same_v<
    decltype(&break_aspect_replication_force_baseline),
    BreakAspectReplicationForceBaselineFn>);
using BreakAspectMigrateIdentityFn = BreakRuntimeError (*)(
    BreakAspectStore *, BreakOnlineHandle, BreakOnlineHandle, u64);
static_assert(std::is_same_v<decltype(&break_aspect_object_migrate_identity),
                             BreakAspectMigrateIdentityFn>);
using BreakAspectMigrateIdentityAcrossStoresFn = BreakRuntimeError (*)(
    BreakAspectStore *, BreakOnlineHandle, BreakAspectStore *, BreakOnlineHandle, u64);
static_assert(std::is_same_v<decltype(&break_aspect_object_migrate_identity_across_stores),
                             BreakAspectMigrateIdentityAcrossStoresFn>);
using BreakAspectMigrateStateAcrossStoresFn = BreakRuntimeError (*)(
    BreakAspectStore *, BreakOnlineHandle, BreakAspectStore *, BreakOnlineHandle, u64);
static_assert(std::is_same_v<decltype(&break_aspect_object_migrate_state_across_stores),
                             BreakAspectMigrateStateAcrossStoresFn>);
using BreakKernelWeaponMaxDistanceFn = BreakKernelError (*)(
    const BreakKernel *, Entity, f32 *);
static_assert(std::is_same_v<decltype(&break_kernel_weapon_max_distance),
                             BreakKernelWeaponMaxDistanceFn>);

} // namespace

int main() {
    // One live call across the language boundary proves the guards carry
    // through to link time, not just parse time.
    return break_version_string() != nullptr ? 0 : 1;
}
