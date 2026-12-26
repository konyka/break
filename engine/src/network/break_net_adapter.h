#ifndef BREAK_NET_ADAPTER_H
#define BREAK_NET_ADAPTER_H

#include <stdbool.h>
#include <stdint.h>

#include "network/break_net_events.h"
#include "network/break_net_message_registry.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakNetReactor BreakNetReactor;
typedef struct BreakNetConnection BreakNetConnection;

typedef enum BreakNetDriveMode {
    BREAK_NET_DRIVE_THREAD = 0,
    BREAK_NET_DRIVE_STEP = 1
} BreakNetDriveMode;

typedef struct BreakNetReactorConfig {
    BreakNetDriveMode drive_mode;
    int logical_index;
    uint32_t max_connections;
    int empty_connection_timeout_ms;
    uint32_t watchdog_interval_ms;
    uint32_t step_timeout_ms;
    /* False (the zero-initialized default) preserves legacy global-256
     * admission. True gives each sender key a share of
     * max(1, 256 / max(1, active_count)); active identities are
     * valid && key != 0 && !retired, including closing identities that have
     * not retired. A key at its share returns OVERLOAD even when global
     * capacity remains; global full also rejects. Unknown keys do not count
     * as active, but their queued commands count toward their own key quota.
     * Late joins shrink shares without evicting old messages; global-full
     * admissions wait for drain. Per-key FIFO and message ownership are
     * unchanged. */
    bool fair_outbound_admission;
} BreakNetReactorConfig;

BreakNetReactor *break_net_reactor_create(const BreakNetReactorConfig *config);
void break_net_reactor_destroy(BreakNetReactor *reactor);
bool break_net_reactor_start(BreakNetReactor *reactor);
/* Borrowed caller-owned Snowflake acceptor; valid only before start. */
bool break_net_reactor_set_acceptor(BreakNetReactor *reactor, void *acceptor);
/* CREATED state only. The registry is borrowed and must outlive the reactor. */
bool break_net_reactor_set_registry(
    BreakNetReactor *reactor, const BreakNetMessageRegistry *registry);

typedef struct BreakNetTlsConfig {
    const char *cert_file;   /* PEM; server cert — required */
    const char *key_file;    /* PEM; matching key — required */
    const char *ca_file;     /* PEM; optional (NULL) — client verification CA */
    int verify_peer;         /* 0 = do not request client certs; 1 = require+verify */
    /* Optional OpenSSL TLS 1.2-and-earlier cipher list; NULL keeps the old default.
     * TLS 1.3 ciphersuites retain their OpenSSL defaults. */
    const char *ciphers;
} BreakNetTlsConfig;
/* CREATED state only; copies path strings and applies ciphers while constructing
 * the Snow context. TLS is a server-side acceptor mode:
 * with TLS set, EVERY accepted connection must complete a TLS handshake before any
 * envelope parses; handshake failure closes the connection (fail-closed).
 * false on: non-CREATED state, NULL, missing cert/key, snow built without OpenSSL.
 * Also false on verify_peer != 0 with ca_file == NULL: "require+verify" without
 * a CA silently degrades to verify-none in OpenSSL, so it is rejected outright.
 * A second call after a successful one is rejected. */
bool break_net_reactor_set_tls(BreakNetReactor *reactor, const BreakNetTlsConfig *cfg);
bool break_net_reactor_is_tls(const BreakNetReactor *reactor);

typedef struct BreakNetRateLimitConfig {
    uint32_t global_accept_per_sec;   /* token bucket rate; 0 = unlimited */
    uint32_t global_burst;            /* bucket capacity; 0 = unlimited */
    uint32_t per_ip_per_minute;       /* sliding-window accepts per source IP; 0 = unlimited */
} BreakNetRateLimitConfig;
/* CREATED state only. Uses snow ratelimiter/freqlimiter under the admit(ip,port) hook
 * (SnowNetThreadAddAcceptorWithHandlersEx). Per-IP table ≤ 1024 entries; a slot
 * whose IP has no accept left in its one-minute window is reused for a new IP,
 * so only a table full of IPs with live accepts denies NEW IPs (fail-closed);
 * known IPs are always measured.
 * All limiter state lives on the network driver thread (limiters are not thread-safe). */
bool break_net_reactor_set_rate_limits(BreakNetReactor *r, const BreakNetRateLimitConfig *cfg);
uint64_t break_net_reactor_admission_denied(const BreakNetReactor *r);   /* observable counter */

bool break_net_reactor_step(BreakNetReactor *reactor, int timeout_ms);
/* STEP mode only: flush queued output, shut down each connection's write side,
 * then pump input until no live identities remain or the deadline expires.
 * True means no live identities remain; inspect events for close reasons.
 * False leaves the reactor available for a subsequent forced stop; close and
 * stop keep their existing semantics. */
bool break_net_reactor_drain(BreakNetReactor *reactor, uint32_t timeout_ms);
/* Stop is not a graceful output drain: live connections receive a write-side
 * shutdown before the backend connection handles are destroyed. */
bool break_net_reactor_stop(BreakNetReactor *reactor, uint32_t timeout_ms);
bool break_net_reactor_is_ready(const BreakNetReactor *reactor);

#define BREAK_NET_EVENT_QUEUE_CAPACITY 256u
#define BREAK_NET_OUTBOUND_QUEUE_CAPACITY 256u
#define BREAK_NET_CONNECTION_IDENTITY_CAPACITY 256u

typedef enum BreakNetPollResult {
    BREAK_NET_EVENT_EMPTY = 0,
    BREAK_NET_EVENT_OK = 1
} BreakNetPollResult;

typedef enum BreakNetSendResult {
    BREAK_NET_SEND_OK = 0,
    BREAK_NET_SEND_INVALID,
    BREAK_NET_SEND_OVERLOAD,
    BREAK_NET_SEND_CLOSED,
    BREAK_NET_SEND_STALE
} BreakNetSendResult;

BreakNetPollResult break_net_reactor_poll_event(BreakNetReactor *reactor,
                                                BreakNetEvent *event);
bool break_net_reactor_event_queue_empty(BreakNetReactor *reactor);
BreakNetSendResult break_net_reactor_send(BreakNetReactor *reactor,
                                          uint64_t connection_key,
                                          uint16_t message_id,
                                          uint16_t protocol_version,
                                          const void *data, size_t size);
/* send() plus a correlation ID (0 = uncorrelated, same as send()). A
 * non-zero ID is written into the envelope correlation extension
 * (network/break_net_envelope.h), so only send it to peers that decode the
 * extension. Same queueing, errors and ownership as send(). */
BreakNetSendResult break_net_reactor_send_correlated(BreakNetReactor *reactor,
                                                     uint64_t connection_key,
                                                     uint16_t message_id,
                                                     uint16_t protocol_version,
                                                     uint64_t correlation_id,
                                                     const void *data, size_t size);
/* Epoch-checked operations bind a queued reply to one accepted connection,
 * even if a recycled transport slot later reuses its key. */
bool break_net_reactor_connection_matches_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch);
BreakNetSendResult break_net_reactor_send_if_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch,
    uint16_t message_id, uint16_t protocol_version,
    uint64_t correlation_id, const void *data, size_t size);
/* The epoch check, enqueue and close request share the identity lock. */
BreakNetSendResult break_net_reactor_send_and_close_if_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch,
    uint16_t message_id, uint16_t protocol_version,
    uint64_t correlation_id, const void *data, size_t size);
size_t break_net_reactor_outbound_count(BreakNetReactor *reactor);

#ifdef BREAK_ENABLE_CRYPTO
/* send_correlated() then close(), done only while connection_key still
 * names the connection whose AUTH server nonce (the CHALLENGE it was sent)
 * equals expected_nonce. The identity lookup, the constant-time nonce
 * comparison, the enqueue and the close request happen under one lock, so
 * a connection that reused the key after a snow slot was recycled can
 * never receive the message or be closed by it, in STEP or THREAD mode.
 * OK: queued and the close is pending. CLOSED: nothing was queued and no
 * close was requested (reactor not started; key unknown, retired, closing
 * or already closing; no nonce; nonce mismatch). OVERLOAD / INVALID: not
 * queued and no close requested, as for send(). */
BreakNetSendResult break_net_reactor_send_and_close_if_nonce(
    BreakNetReactor *reactor, uint64_t connection_key, const uint8_t expected_nonce[16],
    uint16_t message_id, uint16_t protocol_version, uint64_t correlation_id,
    const void *data, size_t size);
#endif

/* Server-side close of one connection. Safe from any thread; never blocks.
 * Every send queued for the key BEFORE this call is still written, then the
 * transport closes after its send buffer drains (snow close-after-flush) and
 * the normal CONNECTION_CLOSED event follows. Sends queued after the call
 * return BREAK_NET_SEND_CLOSED. Commands that cannot reach the transport by
 * then (TLS handshake unfinished, send failure) are dropped. Takes effect on
 * the driver thread's next step. Returns true when the close is (or already
 * was) pending; false for NULL/0, a reactor that is not started, or a key
 * with no live connection (unknown, or already closed by the peer).
 * TLS: the socket closes after the encrypted bytes are written, without a
 * TLS close_notify, so strict clients may report an unexpected EOF. */
bool break_net_reactor_close(BreakNetReactor *reactor, uint64_t connection_key);
/* Epoch-checked close for services that must not let a delayed callback close a
 * successor which recycled the same key. False performs no close. */
bool break_net_reactor_close_if_epoch(BreakNetReactor *reactor,
                                      uint64_t connection_key, uint64_t epoch);

/* Event hook (design: docs/design/runtime_message_model.md "网络事件接入总线").
 * Called once for every event the reactor produces, after it was queued
 * (queued=true) or dropped because the event queue was full (queued=false),
 * on the thread that produced it (the driver thread, or the stepping thread
 * in STEP mode). It runs with no reactor lock held and gets only the event's
 * identity, never the payload; it may poll the reactor but must not block.
 * Typical use: forward a notice to the runtime message bus so the owner
 * learns about network events from the same queue as everything else.
 * If a lifecycle event cannot be queued without evicting another lifecycle
 * event, the reactor enters FAILED instead of silently losing that event;
 * already queued lifecycle events retain their order and remain drainable.
 * Set it before start or while no step is running; NULL removes it. False
 * for a NULL reactor. */
typedef struct BreakNetEventInfo {
    BreakNetEventType type;
    uint64_t connection_key;
    uint32_t reason;
    uint16_t message_id;      /* MESSAGE_RECEIVED only, else 0 */
    uint64_t correlation_id;  /* MESSAGE_RECEIVED only, else 0 */
    size_t payload_size;      /* MESSAGE_RECEIVED only, else 0 */
    bool queued;
    uint64_t connection_epoch;
} BreakNetEventInfo;

typedef void (*BreakNetEventHookFn)(void *user, const BreakNetEventInfo *info);

bool break_net_reactor_set_event_hook(BreakNetReactor *reactor,
                                      BreakNetEventHookFn hook, void *user);

#ifdef BREAK_NET_TESTING
/* Test seams below exist only in the break_net_test library
 * (BREAK_NET_TESTING=1); the shipped break_net carries none of them. */

/* Test-only: exposes the adapter's registry selection, including NULL input. */
const BreakNetMessageRegistry *break_net_reactor_selected_registry_for_test(
    const BreakNetReactor *reactor);

/* Test-only: the per-IP admission table size. */
size_t break_net_reactor_admission_ip_capacity_for_test(void);
/* Test-only: run the admission check for ip at now_ms (monotonic ms) on the
 * caller's thread. Only before start (the table is driver-thread owned). */
bool break_net_reactor_admit_at_for_test(BreakNetReactor *reactor,
                                         const char *ip, uint64_t now_ms);

/* Test-only: returns outbound send attempts made by the reactor driver. */
size_t break_net_reactor_outbound_attempts_for_test(BreakNetReactor *reactor);

/* Test-only: returns the number of copied Snowflake connection identities. */
size_t break_net_reactor_connection_identity_count_for_test(BreakNetReactor *reactor);
/* Test-only: observes that a timed stop retained live lifecycle ownership. */
bool break_net_reactor_stop_pending_for_test(const BreakNetReactor *reactor);
/* Test-only: the stop shutdown ran after the driver exited, not while it could
 * still close or reap a connection. */
bool break_net_reactor_stop_shutdown_after_driver_exit_for_test(
    const BreakNetReactor *reactor);
/* Test-only: hold the next step call to make lifecycle races deterministic. */
bool break_net_reactor_step_delay_for_test(BreakNetReactor *reactor, uint32_t delay_ms);

typedef enum BreakNetNewConnectionFailureForTest {
    BREAK_NET_NEW_CONNECTION_FAIL_CONTEXT = 1,
    BREAK_NET_NEW_CONNECTION_FAIL_IDENTITY,
    BREAK_NET_NEW_CONNECTION_FAIL_ADDRESS,
    BREAK_NET_NEW_CONNECTION_FAIL_RECV_CONTEXT
} BreakNetNewConnectionFailureForTest;

typedef enum BreakNetStartFailureForTest {
    BREAK_NET_START_FAIL_NONE = 0,
    BREAK_NET_START_FAIL_SETTER,
    BREAK_NET_START_FAIL_REGISTRATION
} BreakNetStartFailureForTest;

bool break_net_reactor_start_failure_for_test(BreakNetReactor *reactor,
                                              BreakNetStartFailureForTest failure);
int break_net_reactor_state_for_test(const BreakNetReactor *reactor);

/* Test-only: inject one open-callback failure and verify its cleanup contract. */
bool break_net_reactor_new_connection_failure_cleanup_for_test(
    BreakNetReactor *reactor, BreakNetNewConnectionFailureForTest failure);

/* Test-only dequeue helper; ownership transfers to the caller. */
BreakNetPollResult break_net_reactor_poll_outbound_for_test(
    BreakNetReactor *reactor, uint64_t *connection_key, BreakNetOwnedMessage *message);

/* Test-only injection helpers; they exercise the same owned event queue. */
bool break_net_reactor_enqueue_opened_for_test(BreakNetReactor *reactor,
                                               uint64_t connection_key);
bool break_net_reactor_enqueue_close_for_test(BreakNetReactor *reactor,
                                              uint64_t connection_key);
bool break_net_reactor_enqueue_message_for_test(BreakNetReactor *reactor,
                                                uint64_t connection_key,
                                                uint16_t message_id,
                                                uint16_t protocol_version,
                                                const void *data, size_t size);
bool break_net_reactor_enqueue_sequenced_message_for_test(
    BreakNetReactor *reactor, uint64_t connection_key, uint16_t message_id,
    uint16_t protocol_version, uint32_t sequence, const void *data, size_t size);
bool break_net_reactor_enqueue_correlated_message_for_test(
    BreakNetReactor *reactor, uint64_t connection_key, uint16_t message_id,
    uint16_t protocol_version, uint64_t correlation_id, const void *data,
    size_t size);
bool break_net_reactor_enqueue_correlated_message_with_epoch_for_test(
    BreakNetReactor *reactor, uint64_t connection_key, uint16_t message_id,
    uint16_t protocol_version, uint64_t connection_epoch,
    uint64_t correlation_id, const void *data, size_t size);
/* Test-only: adds a live identity for key with no transport (sends to it
 * are queued but never written; do not step the reactor afterwards). With
 * BREAK_ENABLE_CRYPTO and a non-NULL nonce it carries that AUTH server
 * nonce. False when the key is already live or the table is full. */
bool break_net_reactor_add_identity_for_test(BreakNetReactor *reactor, uint64_t key,
                                             const uint8_t nonce[16]);
bool break_net_reactor_add_identity_with_epoch_for_test(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch,
    const uint8_t nonce[16]);
/* Test-only: forces the next accept epoch; zero exercises exhaustion. */
bool break_net_reactor_set_next_connection_epoch_for_test(
    BreakNetReactor *reactor, uint64_t epoch);
/* Test-only: runs the retirement a reused snow slot triggers for key. */
void break_net_reactor_retire_key_for_test(BreakNetReactor *reactor, uint64_t key);
/* Test-only: true when the live identity of key has a server close pending. */
bool break_net_reactor_close_requested_for_test(BreakNetReactor *reactor, uint64_t key);
/* Exercises the callback's malformed-frame cleanup path. */
bool break_net_reactor_malformed_packet_cleanup_for_test(BreakNetReactor *reactor);
/* Verifies close-only, close+drained, and retired identities remain alive
 * until the post-step pass releases them; pending_send_count never gates release. */
bool break_net_reactor_pending_send_close_contract_for_test(BreakNetReactor *reactor);
/* Test-only: A's source callback arrives after B reused its key. */
bool break_net_reactor_late_source_callback_contract_for_test(
    BreakNetReactor *reactor, bool close_callback);
#endif /* BREAK_NET_TESTING */

#ifdef __cplusplus
}
#endif

#endif /* BREAK_NET_ADAPTER_H */
