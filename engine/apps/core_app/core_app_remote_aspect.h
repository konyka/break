#pragma once

#include "core_app_remote.h"

#include <network/break_net_envelope.h>
#include <network/break_session.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CoreAppRemoteAspectReceiver CoreAppRemoteAspectReceiver;

BreakRuntimeError core_app_remote_aspect_open(
    CoreAppRemoteAspectReceiver **out, BreakConnectionKey connection,
    BreakNetEntityId source, BreakNetEntityId target,
    const BreakNetEnvelope *first, bool persistent_identity);
BreakRuntimeError core_app_remote_aspect_accept(
    CoreAppRemoteAspectReceiver *receiver, const BreakNetEnvelope *envelope);
void core_app_remote_aspect_invalidate(CoreAppRemoteAspectReceiver *receiver);
bool core_app_remote_aspect_receiver_state(const CoreAppRemoteAspectReceiver *receiver,
                                           CoreAppRemoteAspectState *out);
void core_app_remote_aspect_write_stats(
    const CoreAppRemoteAspectReceiver *receiver, CoreAppRemoteStats *stats);
void core_app_remote_aspect_destroy(CoreAppRemoteAspectReceiver *receiver);

#ifdef __cplusplus
}
#endif
