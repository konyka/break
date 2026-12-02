#ifndef BREAK_SESSION_H
#define BREAK_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/types.h"
#include "network/break_net_events.h"
#include "network/break_net_message_registry.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakSessionManager BreakSessionManager;
typedef struct BreakNetReactor BreakNetReactor;
typedef uint64_t BreakConnectionKey;
typedef uint64_t BreakSessionId;

#ifdef BREAK_ENABLE_CRYPTO
typedef BreakSessionManager BreakSession;
/* CHALLENGE payload (message_id=3, v1): server_nonce[16]. AUTH v2 payload
 * (message_id=1, version 2, 56 bytes): key_id[8] || client_nonce[16] || tag[32],
 * where tag = HMAC-SHA256(psk, "BRKAUTH2" || server_nonce || client_nonce). */
typedef bool (*BreakNetAuthKeyFn)(void *user, const u8 key_id[8], u8 out_psk[32]);
/* Process-wide because the pinned interface has no manager parameter. Changes
 * are accepted only while every session is NEW and no authentication message
 * operation is active; NULL clears the configuration. An operation pins its
 * snapshot and callback through its first state transition and final dispatch.
 * The callback resolves key_id, so provisioning and rollover stay app-side.
 * The built-in CHALLENGE client helper sends the manager's client key_id
 * (break_session_manager_set_client_key_id), all zeros by default. */
bool break_session_set_auth(BreakNetAuthKeyFn fn, void *user);
#ifdef BREAK_NET_TESTING
/* Test-only hook at the pinned snapshot point, before the first transition
 * (break_net_test library only). */
typedef void (*BreakSessionAuthTestHook)(void *user);
void break_session_auth_set_test_hook_for_test(BreakSessionAuthTestHook hook,
                                               void *user);
/* Test-only monotonic clock (microseconds) for max_age; false = read failed.
 * NULL restores the system clock. Process-wide. */
typedef bool (*BreakSessionClockUsFn)(void *user, u64 *now_us);
void break_session_set_clock_for_test(BreakSessionClockUsFn clock, void *user);
#endif
/* Optional session expiry (0 = no expiry, default); authenticated sessions
 * older than max_age_seconds enter CLOSING at the next logic thread poll. */
void break_session_set_max_age(BreakSession *s, u32 max_age_seconds);
#endif

typedef enum BreakSessionState {
    BREAK_SESSION_NEW = 0,
    BREAK_SESSION_AUTHENTICATING,
    BREAK_SESSION_AUTHENTICATED,
    BREAK_SESSION_CLOSING,
    BREAK_SESSION_CLOSED,
    BREAK_SESSION_UNKNOWN
} BreakSessionState;

typedef enum BreakSessionAuthMethod {
    BREAK_SESSION_AUTH_NONE = 0,
    BREAK_SESSION_AUTH_V2,
    BREAK_SESSION_AUTH_EXTERNAL_MTLS
} BreakSessionAuthMethod;

typedef enum BreakSessionEvent {
    BREAK_SESSION_EVENT_AUTHENTICATED = 0
} BreakSessionEvent;

typedef enum BreakSessionApplyResult {
    BREAK_SESSION_APPLY_OK = 0,
    BREAK_SESSION_APPLY_UNKNOWN,
    BREAK_SESSION_APPLY_STALE,
    BREAK_SESSION_APPLY_INVALID,
    BREAK_SESSION_APPLY_PHASE_REJECTED,
    BREAK_SESSION_APPLY_DUPLICATE,
    BREAK_SESSION_APPLY_HANDLER_FAILED,
    BREAK_SESSION_APPLY_RATE_LIMITED
} BreakSessionApplyResult;

typedef struct BreakSessionApplyStats {
    uint64_t applied;
    uint64_t unknown;
    uint64_t stale;
    uint64_t invalid;
    uint64_t phase_rejected;
    uint64_t duplicate;
    uint64_t handler_failed;
    uint64_t rate_limited;
} BreakSessionApplyStats;

/* Optional per-connection message/byte rate limit (break_msg_rate token
 * buckets). clock returns monotonic milliseconds; it is called on the
 * Logic thread only. Over-limit messages are dropped before dispatch and
 * recorded as RATE_LIMITED; the session stays open. */
typedef u64 (*BreakSessionClockMsFn)(void *user);
typedef struct BreakSessionMessageRateConfig {
    u32 msg_per_sec;
    u32 msg_burst;
    u32 byte_per_sec;
    u32 byte_burst;
    BreakSessionClockMsFn clock;
    void *clock_user;
} BreakSessionMessageRateConfig;

/* Optional per-identity limit (break_identity_rate): once a connection
 * authenticates with AUTH v2, every message it sends is also admitted
 * against the borrowed table under its 8-byte key_id, so all connections of
 * that identity share one budget and a reconnect does not refill it. The
 * table must outlive the manager and is used on the Logic thread only.
 * Traffic before authentication has no identity and is not gated here. A
 * refusal (bucket or full table) is recorded as RATE_LIMITED; the session
 * stays open. Without BREAK_ENABLE_CRYPTO no session has a key_id, so the
 * gate never applies. */
struct BreakIdentityRate;
typedef struct BreakSessionIdentityRateConfig {
    struct BreakIdentityRate *table;
    BreakSessionClockMsFn clock;
    void *clock_user;
} BreakSessionIdentityRateConfig;

typedef bool (*BreakSessionMessageHandler)(BreakConnectionKey connection,
                                           const BreakNetOwnedMessage *message,
                                           void *user_data);

typedef struct BreakSessionConfig {
    size_t max_sessions;
    BreakSessionId first_session_id;
    /* Borrowed immutable registry; it must outlive the manager. */
    const BreakNetMessageRegistry *registry;
} BreakSessionConfig;

/* The manager is logic-thread-owned and not thread-safe. */
BreakSessionManager *break_session_manager_create(const BreakSessionConfig *config);
void break_session_manager_destroy(BreakSessionManager *manager);
/* Advances close finalization and configured expiry without polling the reactor.
 * max_events bounds CLOSED finalization, not the capacity-bounded expiry scan. */
size_t break_session_manager_poll(BreakSessionManager *manager, uint32_t max_events);
bool break_session_manager_bind(BreakSessionManager *manager, BreakConnectionKey connection);
/* Directory connections always bind to a nonzero accept epoch. */
bool break_session_manager_bind_with_epoch(
    BreakSessionManager *manager, BreakConnectionKey connection, uint64_t epoch);
bool break_session_manager_begin_auth(BreakSessionManager *manager, BreakConnectionKey connection);
bool break_session_manager_auth_succeeded(BreakSessionManager *manager,
                                          BreakConnectionKey connection);
/* Authenticates a NEW session only while epoch names both its entry and the
 * live transport identity. External mTLS never manufactures an AUTH v2 key id. */
bool break_session_manager_auth_succeeded_external(
    BreakSessionManager *manager, BreakConnectionKey connection,
    uint64_t epoch, BreakSessionAuthMethod method);
bool break_session_manager_close(BreakSessionManager *manager,
                                  BreakConnectionKey connection, uint32_t reason);
bool break_session_manager_transition(BreakSessionManager *manager,
                                      BreakConnectionKey connection,
                                      BreakSessionState state);
bool break_session_manager_apply_event(BreakSessionManager *manager,
                                        BreakConnectionKey connection,
                                        BreakSessionEvent event);
/* Applies one adapter event; payload is borrowed for handler duration only.
 * Registry-rejected messages record INVALID and enter CLOSING. */
bool break_session_manager_apply_adapter_event(BreakSessionManager *manager,
                                                const BreakNetEvent *event);
/* Borrowed reactor; it must outlive detach (not currently exposed) or manager destroy. */
bool break_session_manager_attach_reactor(BreakSessionManager *manager,
                                          BreakNetReactor *reactor);
/* handler and user_data are borrowed; the handler is called only on the logic thread. */
bool break_session_manager_set_message_handler(BreakSessionManager *manager,
                                               uint16_t message_id,
                                               BreakSessionMessageHandler handler,
                                               void *user_data);
/* Enables (config) or disables (NULL) the limit. Only while no session is
 * bound; all four limits and the clock must be set. Each newly bound session
 * starts with full buckets. */
bool break_session_manager_set_message_rate(BreakSessionManager *manager,
                                            const BreakSessionMessageRateConfig *config);
/* Enables (config) or disables (NULL) the per-identity limit. Only while no
 * session is bound; table and clock must be set. */
bool break_session_manager_set_identity_rate(
    BreakSessionManager *manager, const BreakSessionIdentityRateConfig *config);
#ifdef BREAK_ENABLE_CRYPTO
/* key_id the built-in CHALLENGE client helper puts in its AUTH v2 reply, and
 * asks the auth callback to resolve. Copied; all zeros until set. Only while
 * no session is bound; NULL is refused. */
bool break_session_manager_set_client_key_id(BreakSessionManager *manager,
                                             const u8 key_id[8]);
/* Moves every authenticated session whose AUTH v2 key_id equals key_id to
 * CLOSING and returns how many. Logic thread. It does not close the
 * transport: the host must close the reactor connection of every CLOSING
 * session (as core_app's net_sync_sessions does). */
size_t break_session_manager_close_key_id(BreakSessionManager *manager,
                                          const u8 key_id[8]);
/* Copies the AUTH v2 key_id of the authenticated session on connection into
 * out_key_id and returns true. False, with out_key_id zeroed when it is not
 * NULL, when the manager or out_key_id is NULL, the connection has no
 * session, the session is not AUTHENTICATED, or it has no AUTH v2 key_id
 * (it authenticated another way, or close_key_id revoked it). */
bool break_session_manager_key_id(const BreakSessionManager *manager,
                                  BreakConnectionKey connection, u8 out_key_id[8]);
/* Borrowed enrollment table (network/break_enroll.h) that answers ENROLL;
 * it must outlive the manager and is used on the Logic thread only. Only
 * while no session is bound; NULL clears. Without a table (the default)
 * ENROLL is handled like an unregistered message: INVALID and CLOSING, no
 * reply. With a table, an ENROLL on a session that is not NEW is
 * PHASE_REJECTED and the session stays open; a payload of the wrong size
 * is INVALID and CLOSING. An ENROLL of BREAK_NET_ENROLL_PAYLOAD bytes on a
 * NEW session always ends the session (CLOSING), with one of:
 * - HANDLER_FAILED, nothing redeemed or sent: no reactor; the reactor is
 *   not TLS (the reply carries a PSK, so ENROLL is refused in plaintext);
 *   or the session has no AUTH server nonce (auth not configured when it
 *   opened), since the nonce is what binds the reply to the connection.
 * - STALE, nothing redeemed or sent and the transport not closed: the key
 *   no longer names the connection that sent the ENROLL (snow reused its
 *   slot for a new connection, or it is gone or already closing). The live
 *   identity's nonce is compared with the session's before the redeem.
 * - OK: the code was redeemed (or rejected) and ENROLL_RESULT (status 0
 *   with the new key id and PSK, or status 1 and zeros for any rejection)
 *   was queued with the request's correlation id; the reactor closes the
 *   transport once the reply is written
 *   (break_net_reactor_send_and_close_if_nonce).
 * - STALE or HANDLER_FAILED after the redeem: the reactor did not queue
 *   the reply (the connection went away in between, or OVERLOAD). The
 *   session tries break_enroll_cancel on an issued key. Only when the
 *   table's persistence rollback returns OK (or no persistence is set) is
 *   the key taken out of the ring and the code redeemable again; any other
 *   rollback result keeps the issue (key in the ring, code used up), and
 *   core_app then latches its persistence UNKNOWN state, which disables
 *   later enrollment. */
struct BreakEnroll;
bool break_session_manager_set_enroll(BreakSessionManager *manager,
                                      struct BreakEnroll *enroll);
#ifdef BREAK_NET_TESTING
/* Test-only (break_net_test): queues one ENROLL carrying code on connection
 * through the plain reactor send, so registry and reactor tests can inject
 * the message. It checks neither TLS nor that the key still names the
 * intended connection, so it is not a client API: a real client sends the
 * code on its own TLS connection. The shipped break_net does not contain it
 * (test_release_config_contract). False for a NULL argument or when the
 * reactor refuses the send. */
bool break_session_enroll_client_send(BreakNetReactor *reactor,
                                      BreakConnectionKey connection,
                                      const u8 code[16]);
/* Test-only (break_net_test): lets ENROLL be answered on a plaintext
 * reactor so loopback tests need no TLS client. Off by default; the
 * shipped break_net has no override. Process-wide. */
void break_session_enroll_allow_plaintext_for_test(bool allow);
#endif
#endif
/* Polls the borrowed reactor on the logic thread and applies up to max_events. */
size_t break_session_manager_poll_adapter(BreakSessionManager *manager,
                                           uint32_t max_events);
BreakSessionState break_session_manager_state(const BreakSessionManager *manager,
                                               BreakConnectionKey connection);
BreakSessionAuthMethod break_session_manager_auth_method(
    const BreakSessionManager *manager, BreakConnectionKey connection);
BreakSessionId break_session_manager_session_id(const BreakSessionManager *manager,
                                                BreakConnectionKey connection);
BreakSessionApplyResult break_session_manager_last_result(
    const BreakSessionManager *manager);
void break_session_manager_apply_stats(const BreakSessionManager *manager,
                                       BreakSessionApplyStats *stats);

#ifdef __cplusplus
}
#endif

#endif
