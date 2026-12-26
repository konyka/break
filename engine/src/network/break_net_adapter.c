#include "network/break_net_adapter.h"
#include "network/break_net_envelope.h"
#include "network/break_net_protocol.h"
#ifdef BREAK_ENABLE_CRYPTO
#include "crypto/break_crypto.h"
#endif

#include "core/platform_thread.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

#if defined(PLATFORM_THREAD_POSIX)
#include <errno.h>
#include <time.h>
extern int nanosleep(const struct timespec *, struct timespec *);
#endif

#include <snow/connection.h>
#include <snow/net_thread.h>
#include <snow/network_buffer.h>
#include <snow/openssl.h>
#include <snow/recv_context.h>
#include <snow/send_context.h>
#include <snow/socket.h>
#include <snow/transceiver.h>
#include <snow/ratelimiter.h>
#include <snow/freqlimiter.h>
#include <snow/common.h>

enum BreakNetState {
    BREAK_NET_STATE_CREATED,
    BREAK_NET_STATE_STARTING,
    BREAK_NET_STATE_STARTED,
    BREAK_NET_STATE_STOPPING,
    BREAK_NET_STATE_STOPPED,
    BREAK_NET_STATE_FAILED
};

#define BREAK_NET_ADDRESS_TEXT_CAPACITY 108u
#define BREAK_NET_ADMISSION_IP_CAPACITY 1024u

typedef struct BreakNetAdmissionIpEntry {
    char ip[BREAK_NET_ADDRESS_TEXT_CAPACITY];
    SnowFreqlimiter *limiter;
} BreakNetAdmissionIpEntry;

typedef struct BreakNetAdmissionState {
    BreakNetRateLimitConfig config;
    SnowRatelimiter *global;
    BreakNetAdmissionIpEntry per_ip[BREAK_NET_ADMISSION_IP_CAPACITY];
    _Atomic uint64_t denied;
} BreakNetAdmissionState;

typedef struct BreakNetOutboundCommand {
    uint64_t connection_key;
    BreakNetOwnedMessage message;
} BreakNetOutboundCommand;

typedef struct BreakNetConnectionContext {
    BreakNetEnvelopeContext envelope;
    /* TLS mode only: decrypted-stream accumulator the parser frames envelopes
     * from.  Created lazily on the first post-handshake decrypt; parser-only
     * object (driver thread), destroyed when the context dies in on_closed. */
    SnowNetworkBuffer *tls_plain;
} BreakNetConnectionContext;

typedef struct BreakNetConnectionIdentity {
    uint64_t key;
    uint64_t connection_epoch;
    SnowConnection *connection;
    uint32_t uid;
    int fd;
    int thread_index;
    uint16_t port;
    char ip[BREAK_NET_ADDRESS_TEXT_CAPACITY];
    SnowRecvContext *send_recv;
    size_t pending_send_count;
    uint32_t outbound_sequence;
    bool closing;
    bool valid;
    /* Server-side close (break_net_reactor_close): requested by any thread;
     * armed by the next outbound drain (so every send queued before the
     * request has already been handed to the transport); started by the
     * driver thread right after the step that delivered those sends. */
    bool close_requested;
    bool close_armed;
    bool close_started;
    bool drain_peer_close;
    /* A stale `closing` identity whose snow slot (hence key) was reused by a
     * new connection: its key is cleared at once so it can never shadow the
     * new connection, and it is freed after the current driver step, once
     * snow has consumed every send context still referencing its send_recv.
     * Snow drops a send to a dead connection without on_send_drained, so release
     * is gated by the step boundary rather than pending_send_count. */
    bool retired;
#ifdef BREAK_ENABLE_CRYPTO
    u8 auth_server_nonce[16];
    bool auth_server_nonce_valid;
#endif
    /* TLS mode only (both NULL in plaintext mode).  `ssl` is the per-connection
     * server-role session; `tls_scratch` is the drain-side ciphertext buffer.
     * Both are released ONLY through the identity lifecycle (post-step abort,
     * allocation-failure abort, or reactor-destroy sweep). A closing identity's
     * Snow objects live until the current driver step has returned;
     * pending_send_count does not gate their release.
     *
     * Threading contract: every SnowSsl touch — do_handshake/read inside
     * break_net_parser, write inside break_net_drain_outbound, free in the
     * identity lifecycle — happens on the reactor's single driver thread.
     * THREAD mode runs break_net_drain_outbound + SnowNetThreadStep (which
     * fires every connection callback) on break_net_reactor_thread_main; STEP
     * mode runs both inside break_net_reactor_step behind the step_driver
     * flag.  The SnowSsl single-thread contract is satisfied by
     * construction; no per-handle locking exists or is needed. */
    SnowSsl *ssl;
    SnowNetworkBuffer *tls_scratch;
} BreakNetConnectionIdentity;

#ifdef BREAK_ENABLE_CRYPTO
bool break_session_auth_configured_internal(void);
bool break_net_reactor_auth_server_nonce_for_session(
    BreakNetReactor *reactor, uint64_t connection_key, u8 out_nonce[16]);
#endif

static bool break_net_event_push(BreakNetReactor *reactor, BreakNetEvent *event);
static void break_net_reactor_fail(BreakNetReactor *reactor);
static BreakNetConnectionIdentity *break_net_identity_find(BreakNetReactor *reactor,
                                                            uint64_t key);
static BreakNetConnectionIdentity *break_net_identity_alloc(BreakNetReactor *reactor,
                                                            uint64_t key);
static uint64_t break_net_identity_epoch(BreakNetReactor *reactor,
                                         SnowConnection *connection);

static void break_net_drain_outbound(BreakNetReactor *reactor);
static void break_net_outbound_remove_at(BreakNetReactor *reactor, size_t index);
static void break_net_identity_abort(BreakNetConnectionIdentity *identity);
static void break_net_identity_mark_closed(BreakNetConnectionIdentity *identity);
static void break_net_identity_mark_send_drained(BreakNetConnectionIdentity *identity);
static uint64_t break_net_identity_on_closed(
    BreakNetReactor *reactor, SnowConnection *connection);
static uint64_t break_net_identity_on_send_drained(
    BreakNetReactor *reactor, SnowConnection *connection);
static void break_net_admission_destroy(BreakNetAdmissionState *admission);
static bool break_net_admission_admit(void *admit_ud, const char *ip, uint16_t port);
#ifdef BREAK_NET_TESTING
static unsigned int break_net_new_connection_failure_for_test;
static BreakNetStartFailureForTest break_net_start_failure_for_test;
#else
/* Release: the injection points below compare against constants and fold
 * away; no writable test state ships. */
#define break_net_new_connection_failure_for_test 0u
#endif
#ifdef BREAK_NET_TESTING
#define BREAK_NET_START_FAIL_IS(kind) \
    (break_net_start_failure_for_test == BREAK_NET_START_FAIL_##kind)
#else
#define BREAK_NET_START_FAIL_IS(kind) false
#endif

struct BreakNetReactor {
    BreakNetReactorConfig config;
    SnowNetThread *SnowThread;
    SnowAcceptor *acceptor;
    const BreakNetMessageRegistry *registry;
    enum BreakNetState state;
    atomic_flag step_driver;
    PlatformMutex lifecycle_mutex;
    PlatformCond lifecycle_cond;
    bool step_active;
#ifdef BREAK_NET_TESTING
    uint32_t step_delay_ms_for_test;
#endif
    PlatformThread host_thread;
    bool host_thread_valid;
    bool stop_cleanup_in_progress;
#ifdef BREAK_NET_TESTING
    bool stop_shutdown_after_driver_exit;
#endif
    bool start_in_progress;
    atomic_bool host_ready;
    atomic_bool host_active;
    atomic_bool host_exited;
    PlatformMutex queue_mutex;
    _Atomic(BreakNetEventHookFn) event_hook;
    _Atomic(void *) event_hook_user;
    BreakNetEvent events[BREAK_NET_EVENT_QUEUE_CAPACITY];
    size_t event_head;
    size_t event_count;
    BreakNetOutboundCommand outbound[BREAK_NET_OUTBOUND_QUEUE_CAPACITY];
    size_t outbound_head;
    size_t outbound_count;
    size_t outbound_attempts;
    uint64_t next_connection_epoch;
    BreakNetConnectionIdentity identities[BREAK_NET_CONNECTION_IDENTITY_CAPACITY];
    /* TLS acceptor mode (CREATED-state configuration; immutable once start
     * publishes it).  tls_ctx != NULL means TLS is required on every accepted
     * connection.  The strings are owned copies of BreakNetTlsConfig; the ctx
     * is owned and must outlive every derived SnowSsl, so it is freed in
     * break_net_reactor_destroy AFTER the identity sweep. */
    SnowSslCtx *tls_ctx;
    char *tls_cert_file;
    char *tls_key_file;
    char *tls_ca_file;
    int tls_verify_peer;
    /* Admission rate limiting (CREATED-state configuration; immutable once
     * start publishes it).  NULL means every admit is allowed.  Owned by the
     * network driver thread after start; config/counter reads are synchronized
     * through lifecycle_mutex. */
    BreakNetAdmissionState *admission;
};

static const BreakNetMessageRegistry *break_net_selected_registry(
    const BreakNetReactor *reactor)
{
    return reactor != NULL && reactor->registry != NULL
               ? reactor->registry : break_net_message_registry_default();
}

#ifdef BREAK_NET_TESTING
const BreakNetMessageRegistry *break_net_reactor_selected_registry_for_test(
    const BreakNetReactor *reactor)
{
    return break_net_selected_registry(reactor);
}
#endif

/* Received-message view over a decoded envelope, keeping its correlation
 * ID (the envelope correlation extension). */
static BreakNetMessageResult break_net_view_from_envelope(
    BreakNetMessageView *view, const BreakNetEnvelope *envelope)
{
    BreakNetMessageResult result = break_net_message_view_init(
        view, envelope->message_id, envelope->protocol_version,
        envelope->sequence, envelope->payload, envelope->payload_size);
    if (result == BREAK_NET_MESSAGE_OK) {
        view->correlation_id = envelope->correlation_id;
    }
    return result;
}

/* Frame exactly one envelope off a PLAINTEXT buffer (the wire buffer in
 * plaintext mode, the decrypted accumulator in TLS mode).  This is the
 * pre-TLS parser body, extracted unchanged: plaintext-mode wire behavior is
 * byte-identical to before. */
static SnowNbPacket break_net_parse_plaintext_frame(
    BreakNetReactor *reactor, SnowNetworkBuffer *buffer, SnowConnection *connection,
    BreakNetEnvelopeContext *envelope_context)
{
    uint8_t header[BREAK_NET_ENVELOPE_HEADER_SIZE];
    size_t available;
    size_t frame_size;
    uint32_t payload_size;
    BreakNetEnvelope envelope;
    available = SnowNetworkBufferLength(buffer);
    if (available < BREAK_NET_ENVELOPE_HEADER_SIZE) return kSnowNbPacketLess;
    if (SnowNetworkBufferGetHeader(buffer, sizeof(header), header,
                                       sizeof(header), &available) != SNOW_OK) {
        return kSnowNbPacketErr;
    }
    payload_size = (uint32_t)header[14] |
                   ((uint32_t)header[15] << 8u) |
                   ((uint32_t)header[16] << 16u) |
                   ((uint32_t)header[17] << 24u);
    /* Offset 14 is the body length (optional correlation extension +
     * payload); the codec re-validates it against the flags. */
    if (payload_size > BREAK_NET_ENVELOPE_MAX_BODY_SIZE) {
        return kSnowNbPacketErr;
    }
    frame_size = BREAK_NET_ENVELOPE_HEADER_SIZE + (size_t)payload_size;
    if (SnowNetworkBufferLength(buffer) < frame_size) return kSnowNbPacketLess;
    {
        unsigned char *frame_header = malloc(frame_size);
        if (frame_header == NULL || SnowNetworkBufferCopyTo(buffer, frame_header,
                                                                  frame_size, &available) != SNOW_OK) {
            free(frame_header);
            return kSnowNbPacketErr;
        }
        if (break_net_envelope_decode_with_context_and_registry(
                break_net_selected_registry(reactor), envelope_context,
                frame_header, frame_size, &envelope) != BREAK_NET_ENVELOPE_OK) {
            free(frame_header);
            return kSnowNbPacketErr;
        }
        free(frame_header);
    }
    {
        void *frame = malloc(frame_size);
        SnowRecvContext *context = NULL;
        if (frame == NULL || SnowNetworkBufferCopyTo(buffer, frame, frame_size,
                                                          &available) != SNOW_OK ||
            SnowRecvContextMakeForPacket(connection, frame, frame_size, 0,
                                              &context) != SNOW_OK ||
            SnowConnectionPushRecv(connection, context) != SNOW_OK) {
            free(frame);
            SnowRecvContextFree(context);
            return kSnowNbPacketErr;
        }
        free(frame);
    }
    if (SnowNetworkBufferMoveHeader(buffer, frame_size) != SNOW_OK) {
        return kSnowNbPacketErr;
    }
    return kSnowNbPacketFull;
}

/* Ship handshake/alert ciphertext produced by SnowSslDoHandshake to the
 * peer.  queue_mutex is NOT held across SnowConnectionSend: the eager
 * direct-send path can fire on_send_drained synchronously, and that handler
 * takes queue_mutex.  The send context references identity->send_recv
 * (non-owning); snow's drain/free paths only ever read the embedded payload
 * copy, so this reinjection does not join the pending_send_count accounting —
 * documented in the Task 2 report. */
static void break_net_tls_reinject(BreakNetReactor *reactor,
                                   SnowConnection *connection,
                                   SnowNetworkBuffer *out)
{
    size_t size = SnowNetworkBufferLength(out);
    size_t copied = 0u;
    uint8_t *flat;
    SnowRecvContext *send_recv = NULL;
    SnowSendContext *send = NULL;
    if (size == 0u) return;
    platform_mutex_lock(&reactor->queue_mutex);
    {
        BreakNetConnectionIdentity *identity =
            break_net_identity_find(reactor, (uint64_t)SnowConnectionUid(connection));
        if (identity != NULL && !identity->closing) {
            send_recv = identity->send_recv;
        }
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    if (send_recv == NULL) return;
    flat = (uint8_t *)malloc(size);
    if (flat == NULL) return;
    if (SnowNetworkBufferCopyTo(out, flat, size, &copied) != SNOW_OK ||
        copied != size ||
        SnowSendContextCreateWith(&send, send_recv, kSnowSendCmdData,
                                      flat, size) != SNOW_OK) {
        free(flat);
        SnowSendContextFree(send);
        return;
    }
    free(flat);
    if (SnowConnectionSend(connection, send) != SNOW_OK) {
        SnowSendContextFree(send);
    }
}

/* TLS-mode inbound split.  Consumes the whole ciphertext burst from the wire
 * buffer first (so the transceiver's FULL-advance invariant always holds),
 * then: pre-handshake, feed SnowSslDoHandshake (reply ciphertext
 * re-injected; failure -> ERR -> fail-closed close); post-handshake (or right
 * after a completing burst — OpenSSL keeps surplus app ciphertext in the
 * rbio), decrypt via SnowSslRead into the per-connection plaintext
 * accumulator and frame envelopes off it through the unchanged plaintext
 * path. */
static SnowNbPacket break_net_parser_tls(BreakNetReactor *reactor,
                                             SnowNetworkBuffer *buffer,
                                             SnowConnection *connection,
                                             BreakNetConnectionContext *connection_context)
{
    SnowSsl *ssl;
    uint8_t *cipher = NULL;
    size_t available = SnowNetworkBufferLength(buffer);
    size_t copied = 0u;

    if (connection_context == NULL) return kSnowNbPacketErr;
    platform_mutex_lock(&reactor->queue_mutex);
    {
        BreakNetConnectionIdentity *identity =
            break_net_identity_find(reactor, (uint64_t)SnowConnectionUid(connection));
        ssl = identity != NULL ? identity->ssl : NULL;
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    if (ssl == NULL) return kSnowNbPacketErr;

    if (available != 0u) {
        cipher = (uint8_t *)malloc(available);
        if (cipher == NULL ||
            SnowNetworkBufferCopyTo(buffer, cipher, available, &copied) != SNOW_OK ||
            copied != available ||
            SnowNetworkBufferMoveHeader(buffer, available) != SNOW_OK) {
            free(cipher);
            return kSnowNbPacketErr;
        }
    }
    if (!SnowSslIsHandshaked(ssl)) {
        SnowNetworkBuffer *out = NULL;
        int handshake_result;
        if (SnowNetworkBufferCreate(&out) != SNOW_OK) {
            free(cipher);
            return kSnowNbPacketErr;
        }
        handshake_result = SnowSslDoHandshake(ssl, out, cipher, available);
        free(cipher);
        cipher = NULL;
        available = 0u;
        break_net_tls_reinject(reactor, connection, out);
        SnowNetworkBufferDestroy(out);
        if (handshake_result != 0) return kSnowNbPacketErr;
        if (!SnowSslIsHandshaked(ssl)) return kSnowNbPacketLess;
    }
    if (connection_context->tls_plain == NULL &&
        SnowNetworkBufferCreate(&connection_context->tls_plain) != SNOW_OK) {
        free(cipher);
        return kSnowNbPacketErr;
    }
    if (SnowSslRead(ssl, cipher, available, connection_context->tls_plain) != 0) {
        free(cipher);
        return kSnowNbPacketErr;
    }
    free(cipher);
    /* The snow wrapper also appends every decrypted byte to its internal
     * recv_buf (snow_ssl_drain_decrypted); we consume via `out` only, so
     * drain the transcript here or it grows unboundedly for the connection's
     * lifetime (peer-controlled). */
    {
        SnowNetworkBuffer *wrapper_recv = SnowSslRecvBuffer(ssl);
        if (wrapper_recv != NULL &&
            SnowNetworkBufferMoveHeader(
                wrapper_recv, SnowNetworkBufferLength(wrapper_recv)) != SNOW_OK) {
            return kSnowNbPacketErr;
        }
    }
    /* Frame every complete envelope currently buffered in tls_plain and
     * pop it into a BreakNetEvent IMMEDIATELY (no recv_queue staging):
     * one ciphertext burst can carry many envelopes, but snow's drive
     * loop only fires on_packet for the tail entry pushed after a FULL
     * return (snow_connection_tx.c:210-245) and stops once the wire
     * buffer is empty (SnowTransceiver.c:627-629) — staged siblings
     * would sit until the next burst.  The FULL-advance invariant
     * (:652-655) compares the wire buffer across ONE parser call, so the
     * final call of a burst consumes the last ciphertext while reporting
     * LESS; intermediate FULLs each consumed ciphertext. */
    for (;;) {
        SnowNbPacket result =
            break_net_parse_plaintext_frame(reactor, connection_context->tls_plain,
                                            connection,
                                            &connection_context->envelope);
        SnowRecvContext *entry;
        if (result != kSnowNbPacketFull) return result;
        entry = SnowConnectionPopRecv(connection);
        if (entry == NULL) return kSnowNbPacketErr;  /* push without queue */
        {
            const void *data = NULL;
            size_t size = 0u;
            BreakNetEvent event = {0};
            BreakNetMessageView view;
            BreakNetEnvelope envelope;
            SnowRecvContextBuffer(entry, &data, &size);
            event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
            event.connection_key = (uint64_t)SnowConnectionUid(connection);
            event.connection_epoch = break_net_identity_epoch(reactor, connection);
            if (break_net_envelope_decode_with_registry(
                    break_net_selected_registry(reactor), (const uint8_t *)data,
                    size, &envelope) == BREAK_NET_ENVELOPE_OK &&
                break_net_view_from_envelope(&view, &envelope) == BREAK_NET_MESSAGE_OK &&
                break_net_message_copy(&event.message, &view) == BREAK_NET_MESSAGE_OK) {
                if (!break_net_event_push(reactor, &event)) {
                    break_net_event_release(&event);
                }
            } else {
                break_net_event_release(&event);
            }
        }
        SnowRecvContextFree(entry);
        if (SnowNetworkBufferEmpty(connection_context->tls_plain)) {
            /* Nothing more can be framed until new ciphertext arrives;
             * report LESS so the drive loop terminates on this burst. */
            return kSnowNbPacketLess;
        }
    }
}

static SnowNbPacket break_net_parser(SnowNetworkBuffer *buffer,
                                         SnowConnection *connection,
                                         void *ud)
{
    BreakNetReactor *reactor = (BreakNetReactor *)ud;
    BreakNetConnectionContext *connection_context =
        (BreakNetConnectionContext *)SnowConnectionUser(connection);
    if (reactor == NULL || reactor->tls_ctx == NULL) {
        return break_net_parse_plaintext_frame(reactor, buffer, connection,
            connection_context != NULL ? &connection_context->envelope : NULL);
    }
    return break_net_parser_tls(reactor, buffer, connection, connection_context);
}

/* Under queue_mutex: snow reused the slot of connection_key, so the live
 * identity holding that key belongs to a connection that is gone. */
static void break_net_identity_retire_key(BreakNetReactor *reactor, uint64_t connection_key)
{
    size_t i;
    bool retired = false;
    for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
        BreakNetConnectionIdentity *stale = &reactor->identities[i];
        if (stale->valid && !stale->retired && stale->key == connection_key) {
            stale->retired = true;
            stale->closing = true;
            stale->key = 0u;
            retired = true;
        }
    }
    if (retired) {
        /* Commands still queued for the old connection were addressed to
         * it; draining them now would write them to the successor. */
        size_t scanned = 0u;
        size_t index = reactor->outbound_head;
        while (scanned < reactor->outbound_count) {
            if (reactor->outbound[index].connection_key == connection_key) {
                break_net_outbound_remove_at(reactor, index);
                continue;
            }
            scanned++;
            index = (index + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
        }
    }
}

static void break_net_on_new_connection(SnowConnection *connection, void *ud)
{
    BreakNetReactor *reactor = (BreakNetReactor *)ud;
    BreakNetConnectionContext *context =
        (BreakNetConnectionContext *)calloc(1u, sizeof(*context));
    BreakNetEvent event = {0};
    BreakNetConnectionIdentity *identity;
    uint64_t connection_key = (uint64_t)SnowConnectionUid(connection);
#ifdef BREAK_ENABLE_CRYPTO
    u8 auth_nonce[16];
    bool auth_nonce_valid = false;
#endif
    if (context == NULL || break_net_new_connection_failure_for_test == 1) {
        free(context);
#ifdef BREAK_NET_TESTING
        break_net_new_connection_failure_for_test = 0;
#endif
        break_net_reactor_fail(reactor);
        return;
    }
    platform_mutex_lock(&reactor->queue_mutex);
    {
        break_net_identity_retire_key(reactor, connection_key);
        identity = break_net_new_connection_failure_for_test == 2
                ? NULL
                : break_net_identity_alloc(reactor, connection_key);
        SnowSocketAddr *addr = NULL;
        if (identity == NULL || break_net_new_connection_failure_for_test == 3 ||
            SnowSocketAddrAlloc(&addr) != SNOW_OK ||
            SnowSocketAddrFromInet(addr, SnowConnectionIp(connection),
                                       SnowConnectionPort(connection)) != SNOW_OK ||
            SnowSocketAddrToString(addr, identity->ip, sizeof(identity->ip)) != SNOW_OK ||
            break_net_new_connection_failure_for_test == 4 ||
            SnowRecvContextCreate(&identity->send_recv,
                0, SnowConnectionUid(connection), addr, SnowConnectionFd(connection),
                NULL, false, kSnowCloseClient, 0) != SNOW_OK) {
            SnowSocketAddrFree(addr);
            break_net_identity_abort(identity);
            platform_mutex_unlock(&reactor->queue_mutex);
            free(context);
            break_net_reactor_fail(reactor);
            return;
        }
        identity->uid = SnowConnectionUid(connection);
        identity->fd = SnowConnectionFd(connection);
        identity->thread_index = SnowNetThreadIndex(
            (const SnowNetThread *)SnowConnectionNetThread(connection));
        identity->port = SnowConnectionPort(connection);
        /* TLS acceptor mode: every accepted connection gets its server-role
         * SnowSsl before any I/O callback can fire; the parser refuses to
         * frame envelopes until the handshake completes.  tls_ctx is immutable
         * after CREATED, so this read needs no lock (creation is ordered before
         * break_net_reactor_start, which publishes the configuration to the
         * driver thread via the host-thread spawn / step_driver flag). */
        if (reactor->tls_ctx != NULL) {
            identity->ssl = SnowSslNew(reactor->tls_ctx);
            if (identity->ssl == NULL ||
                SnowSslInit(identity->ssl, true) != SNOW_OK ||
                SnowNetworkBufferCreate(&identity->tls_scratch) != SNOW_OK) {
                SnowSocketAddrFree(addr);
                break_net_identity_abort(identity);
                platform_mutex_unlock(&reactor->queue_mutex);
                free(context);
                break_net_reactor_fail(reactor);
                return;
            }
        }
#ifdef BREAK_ENABLE_CRYPTO
        if (break_session_auth_configured_internal()) {
            if (!break_crypto_random(identity->auth_server_nonce, 16u)) {
                SnowSocketAddrFree(addr);
                break_net_identity_abort(identity);
                platform_mutex_unlock(&reactor->queue_mutex);
                free(context);
                break_net_reactor_fail(reactor);
                return;
            }
            identity->auth_server_nonce_valid = true;
            memcpy(auth_nonce, identity->auth_server_nonce, 16u);
            auth_nonce_valid = true;
        }
#endif
        if (reactor->next_connection_epoch == 0u) {
            SnowSocketAddrFree(addr);
            break_net_identity_abort(identity);
            platform_mutex_unlock(&reactor->queue_mutex);
            free(context);
            break_net_reactor_fail(reactor);
            return;
        }
        identity->connection = connection;
        identity->connection_epoch = reactor->next_connection_epoch++;
        event.connection_epoch = identity->connection_epoch;
        SnowSocketAddrFree(addr);
    }
    platform_mutex_unlock(&reactor->queue_mutex);
#ifdef BREAK_ENABLE_CRYPTO
    /* break_net_reactor_send takes queue_mutex itself, so the CHALLENGE must
     * be queued only after the identity updates above are unlocked; keeping
     * it inside that lock self-deadlocks the accept path. */
    if (auth_nonce_valid &&
        break_net_reactor_send(reactor, connection_key,
                               BREAK_NET_MESSAGE_ID_CHALLENGE, 1u,
                               auth_nonce, 16u) != BREAK_NET_SEND_OK) {
        break_net_reactor_fail(reactor);
        free(context);
        return;
    }
#endif
    SnowConnectionSetUser(connection, context);
    event.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    event.connection_key = connection_key;
    (void)break_net_event_push(reactor, &event);
}

static void break_net_on_packet(SnowConnection *connection,
                                SnowRecvContext *context, void *ud)
{
    BreakNetReactor *reactor = (BreakNetReactor *)ud;
    /* `context` is only the hook's tail-entry hint; drain the whole queue
     * from the front (snow's fwd hook fires at most once per complete
     * package — snow_connection_tx.c:210-245).  TLS mode stages nothing
     * here (break_net_parser_tls converts frames to events directly), so
     * in practice the queue holds at most the plaintext path's one entry. */
    (void)context;
    for (;;) {
        SnowRecvContext *entry = SnowConnectionPopRecv(connection);
        const void *data = NULL;
        size_t size = 0u;
        BreakNetEvent event = {0};
        BreakNetMessageView view;
        BreakNetEnvelope envelope;
        if (entry == NULL) return;
        SnowRecvContextBuffer(entry, &data, &size);
        event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
        event.connection_key = (uint64_t)SnowConnectionUid(connection);
        event.connection_epoch = break_net_identity_epoch(reactor, connection);
        if (break_net_envelope_decode_with_registry(
                break_net_selected_registry(reactor), (const uint8_t *)data,
                size, &envelope) != BREAK_NET_ENVELOPE_OK ||
            break_net_view_from_envelope(&view, &envelope) != BREAK_NET_MESSAGE_OK ||
            break_net_message_copy(&event.message, &view) != BREAK_NET_MESSAGE_OK) {
            break_net_event_release(&event);
            SnowRecvContextFree(entry);
            return;
        }
        if (!break_net_event_push(reactor, &event)) {
            break_net_event_release(&event);
        }
        SnowRecvContextFree(entry);
    }
}

static void break_net_on_send_drained(SnowConnection *connection, void *ud)
{
    BreakNetReactor *reactor = (BreakNetReactor *)ud;
    BreakNetEvent event = {0};
    event.type = BREAK_NET_EVENT_SEND_DRAINED;
    event.connection_key = (uint64_t)SnowConnectionUid(connection);
    event.connection_epoch = break_net_identity_on_send_drained(reactor, connection);
    (void)break_net_event_push(reactor, &event);
}

static void break_net_on_closed(SnowConnection *connection, SnowClose reason,
                                const char *error, void *ud)
{
    BreakNetReactor *reactor = (BreakNetReactor *)ud;
    BreakNetEvent event = {0};
    event.type = error != NULL ? BREAK_NET_EVENT_TRANSPORT_ERROR : BREAK_NET_EVENT_CONNECTION_CLOSED;
    event.connection_key = (uint64_t)SnowConnectionUid(connection);
    event.connection_epoch = break_net_identity_on_closed(reactor, connection);
    event.reason = (uint32_t)reason;
    (void)break_net_event_push(reactor, &event);
    {
        BreakNetConnectionContext *context =
            (BreakNetConnectionContext *)SnowConnectionUser(connection);
        if (context != NULL) {
            SnowNetworkBufferDestroy(context->tls_plain);
            free(context);
        }
    }
    SnowConnectionSetUser(connection, NULL);
}

static bool break_net_wait_for_step_exit(BreakNetReactor *reactor, uint32_t timeout_ms)
{
#if defined(PLATFORM_THREAD_POSIX)
    struct timespec deadline;
    if (timespec_get(&deadline, TIME_UTC) != TIME_UTC) return false;
    deadline.tv_sec += (time_t)(timeout_ms / 1000u);
    deadline.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    while (reactor->step_active) {
        int result = pthread_cond_timedwait(&reactor->lifecycle_cond,
                                            &reactor->lifecycle_mutex, &deadline);
        if (result == ETIMEDOUT) break;
        if (result != 0) return false;
    }
#else
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeout_ms;
    while (reactor->step_active) {
        ULONGLONG now = GetTickCount64();
        DWORD remaining = now >= deadline ? 0u : (DWORD)(deadline - now);
        if (!SleepConditionVariableCS(&reactor->lifecycle_cond,
                                      &reactor->lifecycle_mutex, remaining)) {
            if (GetLastError() == ERROR_TIMEOUT) break;
            return false;
        }
    }
#endif
    return !reactor->step_active;
}

static bool break_net_wait_for_host_exit(BreakNetReactor *reactor, uint32_t timeout_ms)
{
#if defined(PLATFORM_THREAD_POSIX)
    struct timespec deadline;
    if (timespec_get(&deadline, TIME_UTC) != TIME_UTC) return false;
    deadline.tv_sec += (time_t)(timeout_ms / 1000u);
    deadline.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    while (!atomic_load_explicit(&reactor->host_exited, memory_order_acquire)) {
        int result = pthread_cond_timedwait(&reactor->lifecycle_cond,
                                            &reactor->lifecycle_mutex, &deadline);
        if (result == ETIMEDOUT) break;
        if (result != 0) return false;
    }
    return atomic_load_explicit(&reactor->host_exited, memory_order_acquire);
#else
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeout_ms;
    while (!atomic_load_explicit(&reactor->host_exited, memory_order_acquire)) {
        ULONGLONG now = GetTickCount64();
        DWORD remaining = now >= deadline ? 0u : (DWORD)(deadline - now);
        if (!SleepConditionVariableCS(&reactor->lifecycle_cond,
                                      &reactor->lifecycle_mutex, remaining)) {
            if (GetLastError() == ERROR_TIMEOUT) break;
            return false;
        }
    }
    return atomic_load_explicit(&reactor->host_exited, memory_order_acquire);
#endif
}

static BreakNetConnectionIdentity *break_net_identity_find(BreakNetReactor *reactor,
                                                            uint64_t key)
{
    size_t i;
    for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
        if (reactor->identities[i].valid && !reactor->identities[i].retired &&
            reactor->identities[i].key == key)
            return &reactor->identities[i];
    }
    return NULL;
}

static BreakNetConnectionIdentity *break_net_identity_find_source(
    BreakNetReactor *reactor, SnowConnection *connection)
{
    size_t i;
    for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
        BreakNetConnectionIdentity *identity = &reactor->identities[i];
        if (identity->valid && identity->connection == connection) return identity;
    }
    return NULL;
}

static uint64_t break_net_identity_epoch(BreakNetReactor *reactor,
                                         SnowConnection *connection)
{
    BreakNetConnectionIdentity *identity;
    uint64_t epoch = 0u;
    if (reactor == NULL || connection == NULL) return 0u;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find_source(reactor, connection);
    if (identity != NULL) epoch = identity->connection_epoch;
    platform_mutex_unlock(&reactor->queue_mutex);
    return epoch;
}

#ifdef BREAK_ENABLE_CRYPTO
bool break_net_reactor_auth_server_nonce_for_session(
    BreakNetReactor *reactor, uint64_t connection_key, u8 out_nonce[16])
{
    BreakNetConnectionIdentity *identity;
    bool available = false;
    if (reactor == NULL || connection_key == 0u || out_nonce == NULL) return false;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find(reactor, connection_key);
    if (identity != NULL && identity->auth_server_nonce_valid) {
        memcpy(out_nonce, identity->auth_server_nonce, 16u);
        available = true;
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    return available;
}
#endif

static void break_net_identity_abort(BreakNetConnectionIdentity *identity)
{
    if (identity != NULL) {
        SnowRecvContextFree(identity->send_recv);
        SnowSslFree(identity->ssl);
        SnowNetworkBufferDestroy(identity->tls_scratch);
        memset(identity, 0, sizeof(*identity));
    }
}

static void break_net_identity_mark_closed(BreakNetConnectionIdentity *identity)
{
    if (identity != NULL) identity->closing = true;
}

static void break_net_identity_mark_send_drained(BreakNetConnectionIdentity *identity)
{
    if (identity != NULL) identity->pending_send_count = 0u;
}

static uint64_t break_net_identity_on_closed(
    BreakNetReactor *reactor, SnowConnection *connection)
{
    BreakNetConnectionIdentity *identity;
    uint64_t epoch = 0u;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find_source(reactor, connection);
    if (identity != NULL) {
        epoch = identity->connection_epoch;
        break_net_identity_mark_closed(identity);
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    return epoch;
}

static uint64_t break_net_identity_on_send_drained(
    BreakNetReactor *reactor, SnowConnection *connection)
{
    BreakNetConnectionIdentity *identity;
    uint64_t epoch = 0u;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find_source(reactor, connection);
    if (identity != NULL) {
        epoch = identity->connection_epoch;
        break_net_identity_mark_send_drained(identity);
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    return epoch;
}

/* TLS-mode outbound: encrypt the freshly encoded envelope via the
 * connection's SnowSsl into the per-identity scratch buffer, then build
 * the send context from the ciphertext.  Runs under queue_mutex from
 * break_net_drain_outbound on the driver thread; SnowSslWrite over memory
 * BIOs cannot re-enter the adapter, so the lock is safe to hold. */
static SnowStatus break_net_tls_send_context_create(SnowSendContext **out,
                                                       BreakNetConnectionIdentity *identity,
                                                       const uint8_t *encoded,
                                                       size_t encoded_size)
{
    uint8_t *wire;
    size_t wire_size;
    size_t copied = 0u;
    SnowStatus status;
    SnowNetworkBufferClear(identity->tls_scratch);
    if (SnowSslWrite(identity->ssl, (const char *)encoded, encoded_size,
                       identity->tls_scratch) != 0) {
        return SNOW_ERR_INVAL;
    }
    wire_size = SnowNetworkBufferLength(identity->tls_scratch);
    wire = (uint8_t *)malloc(wire_size);
    if (wire == NULL) {
        return SNOW_ERR_NOMEM;
    }
    if (SnowNetworkBufferCopyTo(identity->tls_scratch, wire, wire_size,
                                    &copied) == SNOW_OK &&
        copied == wire_size) {
        status = SnowSendContextCreateWith(out, identity->send_recv,
                                               kSnowSendCmdData, wire, wire_size);
    } else {
        status = SNOW_ERR_INVAL;
    }
    free(wire);
    return status;
}

/* The encoded frame holds the payload in clear (an ENROLL_RESULT PSK);
 * the send context and TLS scratch keep their own copies. */
static void break_net_wipe(void *p, size_t n)
{
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n-- != 0u) {
        *v++ = 0u;
    }
}

static void break_net_outbound_remove_at(BreakNetReactor *reactor, size_t index)
{
    /* Shift successors left starting at `index`.  The move source bound must
     * be the last ACTIVE slot: with a full ring, (head + count) % capacity
     * == head and a one-past-end bound would skip the shift entirely when
     * removing the head — leaving a zeroed hole at the head and orphaning
     * the tail command (lost send + leaked payload). */
    size_t last = (reactor->outbound_head + reactor->outbound_count - 1u) %
                  BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
    size_t current = index;

    break_net_message_release(&reactor->outbound[current].message);
    while (current != last) {
        size_t next = (current + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
        reactor->outbound[current] = reactor->outbound[next];
        current = next;
    }
    memset(&reactor->outbound[current], 0, sizeof(reactor->outbound[current]));
    reactor->outbound_count--;
}

static bool break_net_outbound_key_failed(const uint64_t *failed_keys,
                                          size_t failed_count, uint64_t key)
{
    size_t i;
    for (i = 0u; i < failed_count; ++i) {
        if (failed_keys[i] == key) return true;
    }
    return false;
}

static void break_net_drain_outbound(BreakNetReactor *reactor)
{
    /* N2: keys whose head command failed (encode / send-context / pipe send)
     * during THIS drain call; their queued successors are skipped so a later
     * same-connection command can never overtake a failed one.  Other keys
     * keep flowing.  Bounded by the queue capacity. */
    uint64_t failed_keys[BREAK_NET_OUTBOUND_QUEUE_CAPACITY];
    size_t failed_count = 0u;

    /* Arm pending server closes BEFORE draining: a close requested before
     * this point takes effect after the commands drained below are on the
     * transport; one requested later waits for the next drain. */
    platform_mutex_lock(&reactor->queue_mutex);
    {
        size_t i;
        for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
            BreakNetConnectionIdentity *identity = &reactor->identities[i];
            if (identity->valid && identity->close_requested &&
                !identity->close_started) {
                identity->close_armed = true;
            }
        }
    }
    platform_mutex_unlock(&reactor->queue_mutex);

    for (;;) {
        size_t scanned = 0u;
        size_t index;
        bool made_progress = false;

        platform_mutex_lock(&reactor->queue_mutex);
        if (reactor->outbound_count == 0u) {
            platform_mutex_unlock(&reactor->queue_mutex);
            return;
        }
        index = reactor->outbound_head;
        while (scanned < reactor->outbound_count) {
            BreakNetOutboundCommand *command = &reactor->outbound[index];
            BreakNetConnectionIdentity *identity;
            BreakNetEnvelope envelope = {0};
            uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE];
            size_t encoded_size = 0u;
            SnowSendContext *send = NULL;
            SnowStatus status;

            if (break_net_outbound_key_failed(failed_keys, failed_count,
                                              command->connection_key)) {
                scanned++;
                index = (index + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
                continue;
            }
            reactor->outbound_attempts++;
            identity = break_net_identity_find(reactor, command->connection_key);
            if (identity == NULL || identity->send_recv == NULL || identity->closing) {
                break_net_outbound_remove_at(reactor, index);
                made_progress = true;
                break;
            }
            /* TLS: a command blocked by an unfinished handshake (or a failed
             * send) must not freeze other connections.  Inspect each queued
             * command at its actual ring index instead of rotating the head:
             * removing a later ready command shifts the remaining entries
             * left, preserving both the ring invariant and per-connection
             * FIFO order.  Each scan is bounded by the current queue count. */
            if (identity->ssl != NULL && !SnowSslIsHandshaked(identity->ssl)) {
                scanned++;
                index = (index + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
                continue;
            }
            if (command->message.sequence == 0u &&
                identity->outbound_sequence != UINT32_MAX) {
                command->message.sequence = ++identity->outbound_sequence;
            }
            envelope.protocol_version = command->message.protocol_version;
            envelope.message_id = command->message.message_id;
            envelope.sequence = command->message.sequence;
            envelope.correlation_id = command->message.correlation_id;
            envelope.payload = command->message.data;
            envelope.payload_size = command->message.size;
            status = command->message.sequence != 0u &&
                     break_net_envelope_encode_with_registry(
                         break_net_selected_registry(reactor), &envelope,
                         encoded, sizeof(encoded), &encoded_size) == BREAK_NET_ENVELOPE_OK
                         ? SNOW_OK
                         : SNOW_ERR_INVAL;
            if (status == SNOW_OK) {
                status = identity->ssl == NULL
                             ? SnowSendContextCreateWith(&send, identity->send_recv,
                                                             kSnowSendCmdData, encoded, encoded_size)
                             : break_net_tls_send_context_create(&send, identity, encoded, encoded_size);
            }
            break_net_wipe(encoded, encoded_size);
            if (status == SNOW_OK) status = SnowNetThreadSend(reactor->SnowThread, send);
            if (status == SNOW_OK) {
                send = NULL;
                identity->pending_send_count++;
                break_net_outbound_remove_at(reactor, index);
                made_progress = true;
            } else if (failed_count < BREAK_NET_OUTBOUND_QUEUE_CAPACITY) {
                /* Command stays queued; mark the key so later same-connection
                 * commands are not attempted (FIFO), then keep scanning other
                 * connections.  Permanent failures (e.g. an unregistered
                 * message id that only envelope encode rejects) retry once per
                 * drain call at worst. */
                failed_keys[failed_count++] = command->connection_key;
            }
            SnowSendContextFree(send);
            if (made_progress) break;
            scanned++;
            index = (index + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
        }
        platform_mutex_unlock(&reactor->queue_mutex);
        if (!made_progress) return;
    }
}

static BreakNetConnectionIdentity *break_net_identity_alloc(BreakNetReactor *reactor,
                                                            uint64_t key)
{
    size_t i;
    for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
        if (!reactor->identities[i].valid) {
            memset(&reactor->identities[i], 0, sizeof(reactor->identities[i]));
            reactor->identities[i].key = key;
            reactor->identities[i].valid = true;
            return &reactor->identities[i];
        }
    }
    return NULL;
}

static bool break_net_reactor_config_valid(const BreakNetReactorConfig *config)
{
    return config != NULL &&
           (config->drive_mode == BREAK_NET_DRIVE_STEP ||
            config->drive_mode == BREAK_NET_DRIVE_THREAD) &&
           config->logical_index >= 0 &&
           config->max_connections <= BREAK_NET_CONNECTION_IDENTITY_CAPACITY;
}

static void break_net_reactor_fail(BreakNetReactor *reactor)
{
    platform_mutex_lock(&reactor->lifecycle_mutex);
    reactor->state = BREAK_NET_STATE_FAILED;
    platform_cond_broadcast(&reactor->lifecycle_cond);
    platform_mutex_unlock(&reactor->lifecycle_mutex);
}

static void break_net_reactor_start_failure_cleanup(BreakNetReactor *reactor)
{
    if (reactor->SnowThread != NULL) {
        SnowNetThreadTerminate(reactor->SnowThread);
        SnowNetThreadDestroy(reactor->SnowThread);
        reactor->SnowThread = NULL;
    }
    platform_mutex_lock(&reactor->lifecycle_mutex);
    reactor->start_in_progress = false;
    reactor->state = BREAK_NET_STATE_FAILED;
    platform_cond_broadcast(&reactor->lifecycle_cond);
    platform_mutex_unlock(&reactor->lifecycle_mutex);
}

static void break_net_reactor_publish_ready(BreakNetReactor *reactor)
{
    platform_mutex_lock(&reactor->lifecycle_mutex);
    atomic_store_explicit(&reactor->host_ready, true, memory_order_release);
    platform_cond_broadcast(&reactor->lifecycle_cond);
    platform_mutex_unlock(&reactor->lifecycle_mutex);
}

/* Driver thread, right after a snow step: frees every closing identity,
 * including retired identities (see BreakNetConnectionIdentity.retired), then
 * starts every armed server close. A closing identity's Snow objects live until
 * the current driver step has returned; pending_send_count does not gate release.
 * Commands still queued for the key at this point could not be handed to
 * the transport (TLS handshake unfinished, or a send failure); they are
 * dropped, since the connection is going away. The close itself is
 * snow's close-after-flush: whatever the transport already accepted is
 * written first, then the socket closes and the normal on_closed path runs
 * (CONNECTION_CLOSED event, identity release on the next post-step pass, reap).
 * A drain_peer_close identity instead keeps reading after SHUT_WR until its
 * peer observes the final bytes and closes; forced stop remains the timeout
 * fallback. */
static void break_net_process_server_closes(BreakNetReactor *reactor,
                                            SnowNetThread *SnowThread)
{
    uint32_t uids[BREAK_NET_CONNECTION_IDENTITY_CAPACITY];
    bool wait_peer[BREAK_NET_CONNECTION_IDENTITY_CAPACITY];
    bool adapter_pending[BREAK_NET_CONNECTION_IDENTITY_CAPACITY];
    size_t count = 0u;
    size_t i;
    SnowConnectionList *list;

    platform_mutex_lock(&reactor->queue_mutex);
    for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
        BreakNetConnectionIdentity *identity = &reactor->identities[i];
        size_t scanned = 0u;
        size_t index;
        if (identity->valid && identity->closing) {
            break_net_identity_abort(identity);
            continue;
        }
        if (identity->valid && identity->drain_peer_close) {
            adapter_pending[count] = false;
            index = reactor->outbound_head;
            while (scanned < reactor->outbound_count) {
                if (reactor->outbound[index].connection_key == identity->key) {
                    adapter_pending[count] = true;
                    break;
                }
                scanned++;
                index = (index + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
            }
            wait_peer[count] = true;
            uids[count++] = identity->uid;
            continue;
        }
        if (!identity->valid || !identity->close_armed || identity->close_started) {
            continue;
        }
        identity->close_armed = false;
        identity->close_started = true;
        index = reactor->outbound_head;
        while (scanned < reactor->outbound_count) {
            if (reactor->outbound[index].connection_key == identity->key) {
                break_net_outbound_remove_at(reactor, index);
                continue; /* the successor shifted into `index` */
            }
            scanned++;
            index = (index + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
        }
        if (!identity->closing) {
            adapter_pending[count] = false;
            wait_peer[count] = false;
            uids[count++] = identity->uid;
        }
    }
    platform_mutex_unlock(&reactor->queue_mutex);

    if (count == 0u || SnowThread == NULL) return;
    list = SnowNetThreadConnectionList(SnowThread);
    if (list == NULL) return;
    /* Outside queue_mutex: a close that completes immediately fires
     * break_net_on_closed, which takes the mutex itself. */
    for (i = 0u; i < count; ++i) {
        SnowConnection *connection = SnowConnectionListGet(list, uids[i]);
        if (connection == NULL || SnowConnectionTransceiver(connection) == NULL) {
            continue;
        }
        /* Flush accepted output before shutting down writes, so peers see the
         * data followed by EOF even if backend handle teardown is deferred. */
        (void)SnowConnectionHandleOutput(connection);
        SnowNetworkBuffer *pending = SnowTransceiverSendBuffer(
            SnowConnectionTransceiver(connection));
        if (!adapter_pending[i] &&
            (pending == NULL || SnowNetworkBufferEmpty(pending)) &&
            (!wait_peer[i] || SnowConnectionSendQueueSize(connection) == 0u)) {
            int fd = SnowConnectionFd(connection);
            if (fd >= 0) {
#ifdef _WIN32
                (void)shutdown(fd, SD_SEND);
#else
                (void)shutdown(fd, SHUT_WR);
#endif
            }
        }
        if (!wait_peer[i]) SnowConnectionSetClose(connection);
        (void)SnowConnectionHandleOutput(connection);
    }
}

static void break_net_shutdown_connections(BreakNetReactor *reactor)
{
#ifdef BREAK_NET_TESTING
    reactor->stop_shutdown_after_driver_exit =
        !reactor->step_active &&
        (!reactor->host_thread_valid ||
         atomic_load_explicit(&reactor->host_exited, memory_order_acquire));
#endif
    SnowConnectionList *list = reactor->SnowThread
                                   ? SnowNetThreadConnectionList(reactor->SnowThread)
                                   : NULL;
    if (list == NULL) return;
    platform_mutex_lock(&reactor->queue_mutex);
    for (size_t i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
        const BreakNetConnectionIdentity *identity = &reactor->identities[i];
        if (!identity->valid || identity->uid == 0u) continue;
        SnowConnection *connection = SnowConnectionListGet(list, identity->uid);
        if (connection == NULL) continue;
        int fd = SnowConnectionFd(connection);
        if (fd < 0) continue;
#ifdef _WIN32
        (void)shutdown(fd, SD_SEND);
#else
        (void)shutdown(fd, SHUT_WR);
#endif
    }
    platform_mutex_unlock(&reactor->queue_mutex);
}

#ifdef BREAK_NET_TESTING
bool break_net_reactor_stop_shutdown_after_driver_exit_for_test(
    const BreakNetReactor *reactor)
{
    return reactor != NULL && reactor->stop_shutdown_after_driver_exit;
}
#endif

static PLATFORM_THREAD_RET break_net_reactor_thread_main(PLATFORM_THREAD_ARG arg)
{
    BreakNetReactor *reactor = (BreakNetReactor *)arg;
    SnowStatus status;

    atomic_store_explicit(&reactor->host_active, true, memory_order_release);
    break_net_drain_outbound(reactor);
    status = SnowNetThreadStep(reactor->SnowThread,
                                  (int)reactor->config.step_timeout_ms);
    if (status == SNOW_OK) {
        break_net_process_server_closes(reactor, reactor->SnowThread);
        break_net_reactor_publish_ready(reactor);
        for (;;) {
            break_net_drain_outbound(reactor);
            status = SnowNetThreadStep(reactor->SnowThread,
                                          (int)reactor->config.step_timeout_ms);
            if (status != SNOW_OK) {
                break;
            }
            break_net_process_server_closes(reactor, reactor->SnowThread);
            platform_mutex_lock(&reactor->lifecycle_mutex);
            if (reactor->state == BREAK_NET_STATE_STOPPING ||
                reactor->state == BREAK_NET_STATE_FAILED) {
                platform_mutex_unlock(&reactor->lifecycle_mutex);
                break;
            }
            platform_mutex_unlock(&reactor->lifecycle_mutex);
        }
    }

    platform_mutex_lock(&reactor->lifecycle_mutex);
    atomic_store_explicit(&reactor->host_active, false, memory_order_release);
    atomic_store_explicit(&reactor->host_exited, true, memory_order_release);
    if (status != SNOW_OK && reactor->state != BREAK_NET_STATE_STOPPING) {
        reactor->state = BREAK_NET_STATE_FAILED;
    }
    platform_cond_broadcast(&reactor->lifecycle_cond);
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    return PLATFORM_THREAD_RETURN;
}

BreakNetReactor *break_net_reactor_create(const BreakNetReactorConfig *config)
{
    BreakNetReactor *reactor;

    if (!break_net_reactor_config_valid(config)) {
        return NULL;
    }
    reactor = (BreakNetReactor *)calloc(1, sizeof(*reactor));
    if (reactor == NULL) {
        return NULL;
    }
    reactor->config = *config;
    reactor->state = BREAK_NET_STATE_CREATED;
    reactor->next_connection_epoch = 1u;
    atomic_flag_clear(&reactor->step_driver);
    platform_mutex_init(&reactor->lifecycle_mutex);
    platform_cond_init(&reactor->lifecycle_cond);
    platform_mutex_init(&reactor->queue_mutex);
    return reactor;
}

bool break_net_reactor_set_acceptor(BreakNetReactor *reactor, void *acceptor)
{
    bool accepted = false;
    if (reactor == NULL || acceptor == NULL) return false;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state == BREAK_NET_STATE_CREATED) {
        reactor->acceptor = (SnowAcceptor *)acceptor;
        accepted = true;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    return accepted;
}

bool break_net_reactor_set_registry(BreakNetReactor *reactor,
                                    const BreakNetMessageRegistry *registry)
{
    bool accepted = false;
    if (reactor == NULL || registry == NULL) return false;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state == BREAK_NET_STATE_CREATED) {
        reactor->registry = registry;
        accepted = true;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    return accepted;
}

static char *break_net_tls_strdup(const char *s)
{
    size_t size = strlen(s) + 1u;
    char *copy = (char *)malloc(size);
    if (copy != NULL) memcpy(copy, s, size);
    return copy;
}

bool break_net_reactor_set_tls(BreakNetReactor *reactor, const BreakNetTlsConfig *cfg)
{
    SnowSslCtxOpts opts;
    SnowSslCtx *ctx;
    char *cert_copy;
    char *key_copy;
    char *ca_copy = NULL;

    if (reactor == NULL || cfg == NULL ||
        cfg->cert_file == NULL || cfg->key_file == NULL) {
        return false;
    }
    /* verify_peer without a CA is VERIFY_NONE in disguise (OpenSSL ignores
     * SSL_VERIFY_FAIL_IF_NO_PEER_CERT unless SSL_VERIFY_PEER is set, and
     * PEER is only armed by ca_file); reject instead of silently degrading. */
    if (cfg->verify_peer != 0 && cfg->ca_file == NULL) {
        return false;
    }
    memset(&opts, 0, sizeof(opts));
    opts.cert_file = cfg->cert_file;
    opts.key_file = cfg->key_file;
    opts.ca_file = cfg->ca_file;
    opts.verify_peer = cfg->verify_peer != 0;
    opts.ciphers = cfg->ciphers;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state != BREAK_NET_STATE_CREATED || reactor->tls_ctx != NULL) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    /* The factory loads + cross-checks the PEM pair (mismatched key fails
     * closed) and returns NULL when snow is built without OpenSSL. */
    ctx = SnowSslCtxNew(&opts, NULL);
    if (ctx == NULL) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    cert_copy = break_net_tls_strdup(cfg->cert_file);
    key_copy = break_net_tls_strdup(cfg->key_file);
    if (cfg->ca_file != NULL) ca_copy = break_net_tls_strdup(cfg->ca_file);
    if (cert_copy == NULL || key_copy == NULL ||
        (cfg->ca_file != NULL && ca_copy == NULL)) {
        free(cert_copy);
        free(key_copy);
        free(ca_copy);
        SnowSslCtxFree(ctx);
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    reactor->tls_ctx = ctx;
    reactor->tls_cert_file = cert_copy;
    reactor->tls_key_file = key_copy;
    reactor->tls_ca_file = ca_copy;
    reactor->tls_verify_peer = cfg->verify_peer;
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    return true;
}

bool break_net_reactor_is_tls(const BreakNetReactor *reactor)
{
    bool tls;
    if (reactor == NULL) {
        return false;
    }
    platform_mutex_lock((PlatformMutex *)(uintptr_t)&reactor->lifecycle_mutex);
    tls = reactor->tls_ctx != NULL;
    platform_mutex_unlock((PlatformMutex *)(uintptr_t)&reactor->lifecycle_mutex);
    return tls;
}

static void break_net_admission_destroy(BreakNetAdmissionState *admission)
{
    size_t i;
    if (admission == NULL) return;
    SnowRatelimiterFree(admission->global);
    for (i = 0u; i < BREAK_NET_ADMISSION_IP_CAPACITY; ++i) {
        SnowFreqlimiterFree(admission->per_ip[i].limiter);
    }
    free(admission);
}

static bool break_net_admission_is_enabled(const BreakNetRateLimitConfig *config)
{
    return config->global_accept_per_sec != 0u || config->global_burst != 0u ||
           config->per_ip_per_minute != 0u;
}

static bool break_net_admission_config_valid(const BreakNetRateLimitConfig *config)
{
    if (!break_net_admission_is_enabled(config)) return true;
    if ((config->global_accept_per_sec != 0u) != (config->global_burst != 0u)) {
        return false;
    }
    return true;
}

/* Admission at now_ms (monotonic milliseconds, the clock
 * SnowFreqlimiterAllow uses). A slot whose IP has no event left in its
 * window can never deny that IP again, so it is reused for a new IP: the
 * table fails closed only while every slot holds an IP with live events. */
static bool break_net_admission_admit_at(BreakNetAdmissionState *admission,
                                         const char *ip, uint64_t now_ms)
{
    size_t first_free = BREAK_NET_ADMISSION_IP_CAPACITY;
    size_t first_idle = BREAK_NET_ADMISSION_IP_CAPACITY;
    size_t i;
    bool allowed = true;

    if (admission == NULL) return true;
    if (ip == NULL) {
        atomic_fetch_add_explicit(&admission->denied, UINT64_C(1), memory_order_relaxed);
        return false;
    }
    if (admission->global != NULL &&
        !SnowRatelimiterTryAcquire(admission->global, 1u)) {
        allowed = false;
    }
    if (allowed && admission->config.per_ip_per_minute != 0u) {
        for (i = 0u; i < BREAK_NET_ADMISSION_IP_CAPACITY; ++i) {
            BreakNetAdmissionIpEntry *entry = &admission->per_ip[i];
            if (entry->limiter == NULL) {
                if (first_free == BREAK_NET_ADMISSION_IP_CAPACITY) first_free = i;
                continue;
            }
            if (strncmp(entry->ip, ip, sizeof(entry->ip)) == 0) {
                allowed = SnowFreqlimiterAllowAt(entry->limiter, now_ms);
                goto done;
            }
            if (first_idle == BREAK_NET_ADMISSION_IP_CAPACITY &&
                SnowFreqlimiterCountAt(entry->limiter, now_ms) == 0u) {
                first_idle = i;
            }
        }
        if (first_free != BREAK_NET_ADMISSION_IP_CAPACITY) {
            BreakNetAdmissionIpEntry *entry = &admission->per_ip[first_free];
            entry->limiter = SnowFreqlimiterNew(
                admission->config.per_ip_per_minute, UINT64_C(60000));
            if (entry->limiter == NULL) {
                atomic_fetch_add_explicit(&admission->denied, UINT64_C(1),
                                          memory_order_relaxed);
                return false;
            }
            snprintf(entry->ip, sizeof(entry->ip), "%s", ip);
            allowed = SnowFreqlimiterAllowAt(entry->limiter, now_ms);
        } else if (first_idle != BREAK_NET_ADMISSION_IP_CAPACITY) {
            /* The idle IP has no live event, so its window is already empty:
             * the new IP takes the slot with a fresh window, and the idle IP
             * starts over as a new IP if it returns. */
            BreakNetAdmissionIpEntry *entry = &admission->per_ip[first_idle];
            snprintf(entry->ip, sizeof(entry->ip), "%s", ip);
            allowed = SnowFreqlimiterAllowAt(entry->limiter, now_ms);
        } else {
            /* Table full of IPs with live events: fail closed for NEW IPs
             * only.  Known IPs still get measured instead of being mistaken
             * for new ones. */
            allowed = false;
        }
    }

done:
    if (!allowed) {
        atomic_fetch_add_explicit(&admission->denied, UINT64_C(1),
                                  memory_order_relaxed);
    }
    return allowed;
}

static bool break_net_admission_admit(void *admit_ud, const char *ip, uint16_t port)
{
    (void)port;
    return break_net_admission_admit_at((BreakNetAdmissionState *)admit_ud, ip,
                                        SnowNowMonotonicNs() / UINT64_C(1000000));
}

#ifdef BREAK_NET_TESTING
size_t break_net_reactor_admission_ip_capacity_for_test(void)
{
    return BREAK_NET_ADMISSION_IP_CAPACITY;
}

bool break_net_reactor_admit_at_for_test(BreakNetReactor *reactor,
                                         const char *ip, uint64_t now_ms)
{
    if (reactor == NULL) return false;
    return break_net_admission_admit_at(reactor->admission, ip, now_ms);
}
#endif

bool break_net_reactor_set_rate_limits(BreakNetReactor *r,
                                        const BreakNetRateLimitConfig *cfg)
{
    BreakNetAdmissionState *admission = NULL;
    bool accepted = false;
    if (r == NULL || cfg == NULL || !break_net_admission_config_valid(cfg)) {
        return false;
    }
    if (break_net_admission_is_enabled(cfg)) {
        size_t i;
        admission = (BreakNetAdmissionState *)calloc(1u, sizeof(*admission));
        if (admission == NULL) return false;
        admission->config = *cfg;
        if (cfg->global_accept_per_sec != 0u) {
            admission->global = SnowRatelimiterNew(
                (double)cfg->global_accept_per_sec, cfg->global_burst);
            if (admission->global == NULL) {
                break_net_admission_destroy(admission);
                return false;
            }
        }
        for (i = 0u; i < BREAK_NET_ADMISSION_IP_CAPACITY; ++i) {
            admission->per_ip[i].limiter = NULL;
        }
    }
    platform_mutex_lock(&r->lifecycle_mutex);
    if (r->state == BREAK_NET_STATE_CREATED && r->admission == NULL) {
        r->admission = admission;
        accepted = true;
    }
    platform_mutex_unlock(&r->lifecycle_mutex);
    if (!accepted) break_net_admission_destroy(admission);
    return accepted;
}

uint64_t break_net_reactor_admission_denied(const BreakNetReactor *r)
{
    BreakNetAdmissionState *admission;
    if (r == NULL) return 0u;
    platform_mutex_lock((PlatformMutex *)(uintptr_t)&r->lifecycle_mutex);
    admission = r->admission;
    platform_mutex_unlock((PlatformMutex *)(uintptr_t)&r->lifecycle_mutex);
    return admission == NULL ? 0u
                             : atomic_load_explicit(&admission->denied,
                                                    memory_order_relaxed);
}

void break_net_reactor_destroy(BreakNetReactor *reactor)
{
    bool can_destroy;

    if (reactor == NULL) {
        return;
    }
    platform_mutex_lock(&reactor->lifecycle_mutex);
    can_destroy = reactor->state != BREAK_NET_STATE_STARTING &&
                  reactor->state != BREAK_NET_STATE_STARTED &&
                  reactor->state != BREAK_NET_STATE_STOPPING &&
                  !reactor->start_in_progress && !reactor->host_thread_valid;
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    if (!can_destroy) {
        return;
    }
    if (reactor->SnowThread != NULL) {
        SnowNetThreadDestroy(reactor->SnowThread);
        reactor->SnowThread = NULL;
    }
    platform_mutex_lock(&reactor->queue_mutex);
    {
        size_t i;
        for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
            SnowRecvContextFree(reactor->identities[i].send_recv);
            SnowSslFree(reactor->identities[i].ssl);
            SnowNetworkBufferDestroy(reactor->identities[i].tls_scratch);
            memset(&reactor->identities[i], 0, sizeof(reactor->identities[i]));
        }
    }
    while (reactor->event_count != 0u) {
        break_net_event_release(&reactor->events[reactor->event_head]);
        reactor->event_head = (reactor->event_head + 1u) % BREAK_NET_EVENT_QUEUE_CAPACITY;
        reactor->event_count--;
    }
    while (reactor->outbound_count != 0u) {
        break_net_message_release(&reactor->outbound[reactor->outbound_head].message);
        reactor->outbound_head = (reactor->outbound_head + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
        reactor->outbound_count--;
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    break_net_admission_destroy(reactor->admission);
    /* Every derived SnowSsl died in the identity sweep above; the ctx may
     * go now (SnowSslCtxFree requires no live handles). */
    SnowSslCtxFree(reactor->tls_ctx);
    free(reactor->tls_cert_file);
    free(reactor->tls_key_file);
    free(reactor->tls_ca_file);
    platform_mutex_destroy(&reactor->queue_mutex);
    platform_cond_destroy(&reactor->lifecycle_cond);
    platform_mutex_destroy(&reactor->lifecycle_mutex);
    free(reactor);
}

#ifdef BREAK_NET_TESTING
bool break_net_reactor_start_failure_for_test(BreakNetReactor *reactor,
                                              BreakNetStartFailureForTest failure)
{
    bool result;
    if (reactor == NULL || failure == BREAK_NET_START_FAIL_NONE) return false;
    break_net_start_failure_for_test = failure;
    result = break_net_reactor_start(reactor);
    break_net_start_failure_for_test = BREAK_NET_START_FAIL_NONE;
    return result;
}
#endif

#ifdef BREAK_NET_TESTING
int break_net_reactor_state_for_test(const BreakNetReactor *reactor)
{
    int state;
    if (reactor == NULL) return -1;
    platform_mutex_lock((PlatformMutex *)(uintptr_t)&reactor->lifecycle_mutex);
    state = (int)reactor->state;
    platform_mutex_unlock((PlatformMutex *)(uintptr_t)&reactor->lifecycle_mutex);
    return state;
}
#endif

bool break_net_reactor_start(BreakNetReactor *reactor)
{
    SnowStatus status;

    if (reactor == NULL) {
        return false;
    }
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state != BREAK_NET_STATE_CREATED || reactor->start_in_progress) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    reactor->start_in_progress = true;
    reactor->stop_cleanup_in_progress = false;
    atomic_store_explicit(&reactor->host_exited, false, memory_order_release);
    reactor->state = BREAK_NET_STATE_STARTING;
    platform_mutex_unlock(&reactor->lifecycle_mutex);

    if (SnowNetThreadCreate(reactor->config.logical_index,
                               &reactor->SnowThread) != SNOW_OK) {
        break_net_reactor_start_failure_cleanup(reactor);
        return false;
    }
    if (reactor->acceptor == NULL) {
        break_net_reactor_start_failure_cleanup(reactor);
        return false;
    }
    status = BREAK_NET_START_FAIL_IS(SETTER)
                 ? SNOW_ERR_INVAL
                 : SnowNetThreadSetMaxConn(reactor->SnowThread,
                                                reactor->config.max_connections);
    if (status == SNOW_OK) {
        status = SnowNetThreadSetEmptyTimeout(
            reactor->SnowThread, reactor->config.empty_connection_timeout_ms);
    }
    if (status == SNOW_OK) {
        status = SnowNetThreadSetWatchdogIntervalMs(
            reactor->SnowThread, reactor->config.watchdog_interval_ms);
    }
    if (status == SNOW_OK) {
        SnowConnHandlers handlers = {0};
        handlers.parser = break_net_parser;
        handlers.on_new_connection = break_net_on_new_connection;
        handlers.on_packet = break_net_on_packet;
        handlers.on_send_drained = break_net_on_send_drained;
        handlers.on_closed = break_net_on_closed;
        status = BREAK_NET_START_FAIL_IS(REGISTRATION)
                     ? SNOW_ERR_INVAL
                     : SnowNetThreadAddAcceptorWithHandlersEx(
                           reactor->SnowThread, reactor->acceptor, handlers, reactor,
                           reactor->admission != NULL ? break_net_admission_admit : NULL,
                           reactor->admission);
    }
    if (status != SNOW_OK) {
        break_net_reactor_start_failure_cleanup(reactor);
        return false;
    }

    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state != BREAK_NET_STATE_STARTING) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        SnowNetThreadDestroy(reactor->SnowThread);
        reactor->SnowThread = NULL;
        platform_mutex_lock(&reactor->lifecycle_mutex);
        reactor->start_in_progress = false;
        reactor->state = BREAK_NET_STATE_STOPPED;
        platform_cond_broadcast(&reactor->lifecycle_cond);
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    reactor->state = BREAK_NET_STATE_STARTED;
    if (reactor->config.drive_mode == BREAK_NET_DRIVE_STEP) {
        reactor->start_in_progress = false;
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return break_net_reactor_step(reactor, 0);
    }
    reactor->host_thread_valid = platform_thread_create(
        &reactor->host_thread, break_net_reactor_thread_main, reactor);
    if (!reactor->host_thread_valid) {
        reactor->state = BREAK_NET_STATE_FAILED;
        reactor->start_in_progress = false;
        platform_cond_broadcast(&reactor->lifecycle_cond);
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);

    platform_mutex_lock(&reactor->lifecycle_mutex);
    while (!atomic_load_explicit(&reactor->host_ready, memory_order_acquire) &&
           reactor->state == BREAK_NET_STATE_STARTED) {
        platform_cond_wait(&reactor->lifecycle_cond, &reactor->lifecycle_mutex);
    }
    status = atomic_load_explicit(&reactor->host_ready, memory_order_acquire)
                 ? SNOW_OK
                 : SNOW_ERR_INVAL;
    reactor->start_in_progress = false;
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    return status == SNOW_OK;
}

bool break_net_reactor_step(BreakNetReactor *reactor, int timeout_ms)
{
    SnowStatus status;
    uint32_t delay_ms;
    SnowNetThread *SnowThread;

    if (reactor == NULL || reactor->config.drive_mode != BREAK_NET_DRIVE_STEP ||
        timeout_ms < 0) {
        return false;
    }
    if (atomic_flag_test_and_set(&reactor->step_driver)) {
        return false;
    }
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state != BREAK_NET_STATE_STARTED || reactor->SnowThread == NULL) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        atomic_flag_clear(&reactor->step_driver);
        return false;
    }
    reactor->step_active = true;
#ifdef BREAK_NET_TESTING
    delay_ms = reactor->step_delay_ms_for_test;
    reactor->step_delay_ms_for_test = 0u;
#else
    delay_ms = 0u;
#endif
    SnowThread = reactor->SnowThread;
    platform_mutex_unlock(&reactor->lifecycle_mutex);

    if (delay_ms != 0u) {
#if defined(PLATFORM_THREAD_POSIX)
        struct timespec delay = {(time_t)(delay_ms / 1000u),
                                 (long)(delay_ms % 1000u) * 1000000L};
        nanosleep(&delay, NULL);
#else
        Sleep((DWORD)delay_ms);
#endif
    }
    break_net_drain_outbound(reactor);
    status = SnowNetThreadStep(SnowThread, timeout_ms);
    if (status == SNOW_OK) {
        break_net_process_server_closes(reactor, SnowThread);
    }
    platform_mutex_lock(&reactor->lifecycle_mutex);
    reactor->step_active = false;
    platform_cond_broadcast(&reactor->lifecycle_cond);
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    atomic_flag_clear(&reactor->step_driver);
    if (status != SNOW_OK) {
        break_net_reactor_fail(reactor);
        return false;
    }
    return true;
}

bool break_net_reactor_drain(BreakNetReactor *reactor, uint32_t timeout_ms)
{
    uint64_t now;
    uint64_t deadline;
    if (reactor == NULL || reactor->config.drive_mode != BREAK_NET_DRIVE_STEP) return false;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state != BREAK_NET_STATE_STARTED || reactor->SnowThread == NULL) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    now = SnowNowMonotonicNs() / UINT64_C(1000000);
    deadline = now + (uint64_t)timeout_ms;
    for (;;) {
        bool live = false;
        size_t i;
        platform_mutex_lock(&reactor->queue_mutex);
        for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
            BreakNetConnectionIdentity *identity = &reactor->identities[i];
            if (identity->valid && !identity->retired && !identity->closing &&
                !identity->close_requested) {
                identity->drain_peer_close = true;
                identity->close_requested = true;
            }
        }
        platform_mutex_unlock(&reactor->queue_mutex);
        now = SnowNowMonotonicNs() / UINT64_C(1000000);
        if (!break_net_reactor_step(
                reactor, now >= deadline ? 0 : (deadline - now > 10u ? 10 : (int)(deadline - now)))) {
            return false;
        }
        platform_mutex_lock(&reactor->queue_mutex);
        for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
            const BreakNetConnectionIdentity *identity = &reactor->identities[i];
            if (identity->valid && !identity->retired) {
                live = true;
                break;
            }
        }
        platform_mutex_unlock(&reactor->queue_mutex);
        if (!live) return true;
        now = SnowNowMonotonicNs() / UINT64_C(1000000);
        if (now >= deadline) return false;
    }
}

bool break_net_reactor_stop(BreakNetReactor *reactor, uint32_t timeout_ms)
{
    bool join_thread = false;
    bool do_terminate = false;

    if (reactor == NULL) return false;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    for (;;) {
        if (reactor->state == BREAK_NET_STATE_STOPPED) {
            platform_mutex_unlock(&reactor->lifecycle_mutex);
            return true;
        }
        if (reactor->state == BREAK_NET_STATE_CREATED) {
            reactor->state = BREAK_NET_STATE_STOPPED;
            platform_cond_broadcast(&reactor->lifecycle_cond);
            platform_mutex_unlock(&reactor->lifecycle_mutex);
            return true;
        }
        if (reactor->state != BREAK_NET_STATE_STARTED &&
            reactor->state != BREAK_NET_STATE_FAILED &&
            reactor->state != BREAK_NET_STATE_STOPPING) {
            platform_mutex_unlock(&reactor->lifecycle_mutex);
            return false;
        }
        if (reactor->state != BREAK_NET_STATE_STOPPING) {
            reactor->state = BREAK_NET_STATE_STOPPING;
            do_terminate = true;
        }
        if (reactor->host_thread_valid && !reactor->stop_cleanup_in_progress) {
            reactor->stop_cleanup_in_progress = true;
            join_thread = true;
            break;
        }
        if (!reactor->host_thread_valid) break;
        if (!break_net_wait_for_host_exit(reactor, timeout_ms)) {
            platform_mutex_unlock(&reactor->lifecycle_mutex);
            return false;
        }
        if (reactor->stop_cleanup_in_progress) continue;
        reactor->stop_cleanup_in_progress = true;
        join_thread = true;
        break;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);

    if (do_terminate && reactor->SnowThread != NULL)
        SnowNetThreadTerminate(reactor->SnowThread);

    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->step_active && !break_net_wait_for_step_exit(reactor, timeout_ms)) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);

    if (join_thread) {
        platform_mutex_lock(&reactor->lifecycle_mutex);
        if (!atomic_load_explicit(&reactor->host_exited, memory_order_acquire)) {
            if (!break_net_wait_for_host_exit(reactor, timeout_ms)) {
                reactor->stop_cleanup_in_progress = false;
                platform_cond_broadcast(&reactor->lifecycle_cond);
                platform_mutex_unlock(&reactor->lifecycle_mutex);
                return false;
            }
        }
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        platform_thread_join(reactor->host_thread);
    }
    if (reactor->SnowThread != NULL) {
        /* The driver no longer owns connection fds, so shutdown cannot race a
         * close callback or touch a descriptor reused by a later reap. */
        break_net_shutdown_connections(reactor);
        SnowNetThreadDestroy(reactor->SnowThread);
        reactor->SnowThread = NULL;
    }
    platform_mutex_lock(&reactor->lifecycle_mutex);
    reactor->host_thread_valid = false;
    reactor->stop_cleanup_in_progress = false;
    reactor->state = BREAK_NET_STATE_STOPPED;
    platform_cond_broadcast(&reactor->lifecycle_cond);
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    return true;
}

bool break_net_reactor_is_ready(const BreakNetReactor *reactor)
{
    bool ready;
    if (reactor == NULL) {
        return false;
    }
    platform_mutex_lock((PlatformMutex *)(uintptr_t)&reactor->lifecycle_mutex);
    if (reactor->config.drive_mode == BREAK_NET_DRIVE_THREAD) {
        ready = atomic_load_explicit(&reactor->host_ready, memory_order_acquire);
    } else {
        ready = reactor->state == BREAK_NET_STATE_STARTED &&
                reactor->SnowThread != NULL &&
                SnowNetThreadIsReady(reactor->SnowThread);
    }
    platform_mutex_unlock((PlatformMutex *)(uintptr_t)&reactor->lifecycle_mutex);
    return ready;
}

bool break_net_reactor_set_event_hook(BreakNetReactor *reactor,
                                      BreakNetEventHookFn hook, void *user)
{
    if (reactor == NULL) return false;
    atomic_store(&reactor->event_hook, (BreakNetEventHookFn)NULL);
    atomic_store(&reactor->event_hook_user, user);
    atomic_store(&reactor->event_hook, hook);
    return true;
}

static bool break_net_event_is_control(BreakNetEventType type)
{
    return type == BREAK_NET_EVENT_CONNECTION_OPENED ||
           type == BREAK_NET_EVENT_CONNECTION_CLOSED ||
           type == BREAK_NET_EVENT_TRANSPORT_ERROR;
}

static void break_net_event_discard_at(BreakNetReactor *reactor, size_t index)
{
    size_t last = (reactor->event_head + reactor->event_count - 1u) %
                  BREAK_NET_EVENT_QUEUE_CAPACITY;
    break_net_event_release(&reactor->events[index]);
    while (index != last) {
        size_t next = (index + 1u) % BREAK_NET_EVENT_QUEUE_CAPACITY;
        reactor->events[index] = reactor->events[next];
        index = next;
    }
    memset(&reactor->events[last], 0, sizeof(reactor->events[last]));
    reactor->event_count--;
}

static bool break_net_event_push(BreakNetReactor *reactor, BreakNetEvent *event)
{
    size_t index;
    bool queued = false;
    BreakNetEventInfo info;
    BreakNetEventHookFn hook;
    if (reactor == NULL || event == NULL) return false;
    memset(&info, 0, sizeof(info));
    info.type = event->type;
    info.connection_key = event->connection_key;
    info.connection_epoch = event->connection_epoch;
    info.reason = event->reason;
    if (event->type == BREAK_NET_EVENT_MESSAGE_RECEIVED) {
        info.message_id = event->message.message_id;
        info.correlation_id = event->message.correlation_id;
        info.payload_size = event->message.size;
    }
    platform_mutex_lock(&reactor->queue_mutex);
    if (reactor->event_count == BREAK_NET_EVENT_QUEUE_CAPACITY &&
        break_net_event_is_control(event->type)) {
        for (size_t scanned = 0u; scanned < reactor->event_count; ++scanned) {
            index = (reactor->event_head + scanned) % BREAK_NET_EVENT_QUEUE_CAPACITY;
            if (!break_net_event_is_control(reactor->events[index].type)) {
                break_net_event_discard_at(reactor, index);
                break;
            }
        }
    }
    if (reactor->event_count < BREAK_NET_EVENT_QUEUE_CAPACITY) {
        index = (reactor->event_head + reactor->event_count) % BREAK_NET_EVENT_QUEUE_CAPACITY;
        reactor->events[index] = *event;
        memset(event, 0, sizeof(*event));
        reactor->event_count++;
        queued = true;
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    if (!queued && break_net_event_is_control(event->type)) {
        break_net_reactor_fail(reactor);
    }
    hook = atomic_load(&reactor->event_hook);
    if (hook != NULL) {
        info.queued = queued;
        hook(atomic_load(&reactor->event_hook_user), &info);
    }
    return queued;
}

BreakNetPollResult break_net_reactor_poll_event(BreakNetReactor *reactor,
                                                BreakNetEvent *event)
{
    if (reactor == NULL || event == NULL) return BREAK_NET_EVENT_EMPTY;
    memset(event, 0, sizeof(*event));
    platform_mutex_lock(&reactor->queue_mutex);
    if (reactor->event_count == 0u) {
        platform_mutex_unlock(&reactor->queue_mutex);
        return BREAK_NET_EVENT_EMPTY;
    }
    *event = reactor->events[reactor->event_head];
    memset(&reactor->events[reactor->event_head], 0, sizeof(*event));
    reactor->event_head = (reactor->event_head + 1u) % BREAK_NET_EVENT_QUEUE_CAPACITY;
    reactor->event_count--;
    platform_mutex_unlock(&reactor->queue_mutex);
    return BREAK_NET_EVENT_OK;
}

bool break_net_reactor_event_queue_empty(BreakNetReactor *reactor)
{
    bool empty;
    if (reactor == NULL) return true;
    platform_mutex_lock(&reactor->queue_mutex);
    empty = reactor->event_count == 0u;
    platform_mutex_unlock(&reactor->queue_mutex);
    return empty;
}

#ifdef BREAK_NET_TESTING
bool break_net_reactor_enqueue_opened_for_test(BreakNetReactor *reactor,
                                               uint64_t connection_key)
{
    BreakNetEvent event = {0};
    event.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    event.connection_key = connection_key;
    if (!break_net_event_push(reactor, &event)) return false;
    return true;
}

bool break_net_reactor_enqueue_close_for_test(BreakNetReactor *reactor,
                                              uint64_t connection_key)
{
    BreakNetEvent event = {0};
    event.type = BREAK_NET_EVENT_CONNECTION_CLOSED;
    event.connection_key = connection_key;
    return break_net_event_push(reactor, &event);
}
#endif

#ifdef BREAK_NET_TESTING
static BreakNetSendResult break_net_outbound_enqueue_locked(
    BreakNetReactor *reactor, uint64_t connection_key, const BreakNetMessageView *view);

static bool break_net_close_contract_case_for_test(BreakNetReactor *reactor,
                                                   bool drain_send)
{
    BreakNetConnectionIdentity *identity;
    SnowSocketAddr *addr = NULL;
    bool deferred;
    bool released;
    if (reactor == NULL || SnowSocketAddrAlloc(&addr) != SNOW_OK ||
        SnowSocketAddrFromInet(addr, "127.0.0.1", 1u) != SNOW_OK) {
        SnowSocketAddrFree(addr);
        return false;
    }
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_alloc(reactor, UINT64_C(0xffff));
    if (identity != NULL &&
        SnowRecvContextCreate(&identity->send_recv, 0u, UINT32_C(0xffff), addr, 1,
                                 NULL, false, kSnowCloseClient, 0) == SNOW_OK) {
        identity->pending_send_count = drain_send ? 1u : 0u;
        break_net_identity_mark_closed(identity);
        if (drain_send) break_net_identity_mark_send_drained(identity);
        deferred = identity->valid && identity->send_recv != NULL;
    } else {
        deferred = false;
        break_net_identity_abort(identity);
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    break_net_process_server_closes(reactor, NULL);
    released = identity != NULL && !identity->valid && identity->send_recv == NULL;
    SnowSocketAddrFree(addr);
    return deferred && released;
}

static bool break_net_retired_contract_case_for_test(BreakNetReactor *reactor)
{
    const uint64_t key = UINT64_C(0xeeee);
    BreakNetConnectionIdentity *old = NULL;
    BreakNetConnectionIdentity *successor = NULL;
    SnowRecvContext *successor_recv = NULL;
    SnowSocketAddr *addr = NULL;
    BreakNetMessageView view;
    unsigned char payload = 0x5au;
    bool prepared = false;
    bool released = false;
    if (reactor == NULL || SnowSocketAddrAlloc(&addr) != SNOW_OK ||
        SnowSocketAddrFromInet(addr, "127.0.0.1", 1u) != SNOW_OK ||
        break_net_message_view_init(&view, BREAK_NET_MESSAGE_ID_PING,
                                    BREAK_NET_PROTOCOL_VERSION, 0u,
                                    &payload, sizeof(payload)) != BREAK_NET_MESSAGE_OK) {
        SnowSocketAddrFree(addr);
        return false;
    }
    platform_mutex_lock(&reactor->queue_mutex);
    old = break_net_identity_alloc(reactor, key);
    if (old == NULL ||
        SnowRecvContextCreate(&old->send_recv, 0u, (uint32_t)key, addr, 1,
                              NULL, false, kSnowCloseClient, 0) != SNOW_OK ||
        break_net_outbound_enqueue_locked(reactor, key, &view) != BREAK_NET_SEND_OK ||
        reactor->outbound_count != 1u) {
        goto done;
    }
    break_net_identity_retire_key(reactor, key);
    if (!old->valid || !old->retired || !old->closing || old->key != 0u ||
        old->send_recv == NULL || reactor->outbound_count != 0u) {
        goto done;
    }
    successor = break_net_identity_alloc(reactor, key);
    if (successor == NULL ||
        SnowRecvContextCreate(&successor->send_recv, 0u, (uint32_t)key, addr, 1,
                              NULL, false, kSnowCloseClient, 0) != SNOW_OK ||
        break_net_outbound_enqueue_locked(reactor, key, &view) != BREAK_NET_SEND_OK ||
        reactor->outbound_count != 1u) {
        goto done;
    }
    successor->uid = (uint32_t)key;
    successor_recv = successor->send_recv;
    prepared = true;

done:
    platform_mutex_unlock(&reactor->queue_mutex);
    if (prepared) {
        break_net_process_server_closes(reactor, NULL);
        released = !old->valid && old->send_recv == NULL &&
                   successor->valid && successor->key == key &&
                   successor->uid == (uint32_t)key && !successor->closing &&
                   !successor->retired && successor->send_recv == successor_recv &&
                   reactor->outbound_count == 1u &&
                   reactor->outbound[reactor->outbound_head].connection_key == key;
    }
    SnowSocketAddrFree(addr);
    return released;
}

bool break_net_reactor_pending_send_close_contract_for_test(BreakNetReactor *reactor)
{
    bool close_only = break_net_close_contract_case_for_test(reactor, false);
    bool close_and_drained = break_net_close_contract_case_for_test(reactor, true);
    bool retired = break_net_retired_contract_case_for_test(reactor);
    return close_only && close_and_drained && retired;
}

bool break_net_reactor_late_source_callback_contract_for_test(
    BreakNetReactor *reactor, bool close_callback)
{
    const uint64_t key = 0xabcdu;
    SnowConnection *connections[2] = {NULL, NULL};
    BreakNetConnectionIdentity *old = NULL;
    BreakNetConnectionIdentity *successor = NULL;
    SnowRecvContext *successor_recv = NULL;
    unsigned char payload = 0x5au;
    BreakNetSendResult sent = BREAK_NET_SEND_INVALID;
    size_t pending = 0u;
    size_t i;
    bool prepared = false;
    bool matches = false;
    bool retained = false;
    if (reactor == NULL ||
        SnowConnectionCreateTcp(&connections[0], 0, "127.0.0.1", 1u) != SNOW_OK ||
        SnowConnectionCreateTcp(&connections[1], 0, "127.0.0.1", 1u) != SNOW_OK) {
        goto cleanup;
    }
    SnowConnectionSetUid(connections[0], (uint32_t)key);
    SnowConnectionSetUid(connections[1], (uint32_t)key);
    break_net_on_new_connection(connections[0], reactor);
    break_net_on_new_connection(connections[1], reactor);
    platform_mutex_lock(&reactor->queue_mutex);
    for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
        BreakNetConnectionIdentity *identity = &reactor->identities[i];
        if (!identity->valid) continue;
        if (identity->connection == connections[0]) old = identity;
        if (identity->connection == connections[1]) successor = identity;
    }
    if (old != NULL && successor != NULL && old->retired && old->closing &&
        old->connection_epoch == 1u && successor->connection_epoch == 2u &&
        !successor->closing && successor->send_recv != NULL) {
        successor_recv = successor->send_recv;
        successor->pending_send_count = 4u;
        prepared = true;
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    if (!prepared) goto cleanup;

    if (close_callback) {
        break_net_on_closed(connections[0], kSnowCloseClient, NULL, reactor);
    } else {
        break_net_on_send_drained(connections[0], reactor);
    }
    break_net_process_server_closes(reactor, NULL);
    matches = break_net_reactor_connection_matches_epoch(reactor, key, 2u);
    platform_mutex_lock(&reactor->queue_mutex);
    retained = successor->valid && !successor->retired && !successor->closing &&
               successor->key == key && successor->connection == connections[1] &&
               successor->connection_epoch == 2u && successor->send_recv == successor_recv;
    pending = successor->pending_send_count;
    platform_mutex_unlock(&reactor->queue_mutex);
    sent = break_net_reactor_send_if_epoch(
        reactor, key, 2u, BREAK_NET_MESSAGE_ID_PING, 1u, 9u, &payload, sizeof(payload));

cleanup:
    if (reactor != NULL) {
        platform_mutex_lock(&reactor->queue_mutex);
        for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i) {
            break_net_identity_abort(&reactor->identities[i]);
        }
        platform_mutex_unlock(&reactor->queue_mutex);
    }
    for (i = 0u; i < 2u; ++i) {
        if (connections[i] != NULL) {
            BreakNetConnectionContext *context =
                (BreakNetConnectionContext *)SnowConnectionUser(connections[i]);
            if (context != NULL) {
                SnowNetworkBufferDestroy(context->tls_plain);
                free(context);
            }
            SnowConnectionSetUser(connections[i], NULL);
            SnowConnectionFree(connections[i]);
        }
    }
    return prepared && matches && retained && pending == 4u &&
           sent == BREAK_NET_SEND_OK;
}
#endif

#ifdef BREAK_NET_TESTING
bool break_net_reactor_new_connection_failure_cleanup_for_test(
    BreakNetReactor *reactor, BreakNetNewConnectionFailureForTest failure)
{
    SnowConnection *connection = NULL;
    bool cleaned;
    bool reusable;
    if (reactor == NULL || failure < BREAK_NET_NEW_CONNECTION_FAIL_CONTEXT ||
        failure > BREAK_NET_NEW_CONNECTION_FAIL_RECV_CONTEXT ||
        SnowConnectionCreateTcp(&connection, 0, "127.0.0.1", 1) != SNOW_OK) {
        return false;
    }
    break_net_new_connection_failure_for_test = (unsigned int)failure;
    break_net_on_new_connection(connection, reactor);
    cleaned = break_net_reactor_connection_identity_count_for_test(reactor) == 0u;
    break_net_new_connection_failure_for_test = 0u;
    break_net_on_new_connection(connection, reactor);
    reusable = break_net_reactor_connection_identity_count_for_test(reactor) == 1u;
    platform_mutex_lock(&reactor->queue_mutex);
    break_net_identity_abort(break_net_identity_find(
        reactor, (uint64_t)SnowConnectionUid(connection)));
    platform_mutex_unlock(&reactor->queue_mutex);
    free(SnowConnectionUser(connection));
    SnowConnectionSetUser(connection, NULL);
    SnowConnectionFree(connection);
    return cleaned && reusable;
}
#endif

#ifdef BREAK_NET_TESTING
bool break_net_reactor_malformed_packet_cleanup_for_test(BreakNetReactor *reactor)
{
    SnowConnection *connection = NULL;
    SnowRecvContext *context = NULL;
    unsigned char malformed[BREAK_NET_ENVELOPE_HEADER_SIZE] = {0};
    bool empty;
    if (reactor == NULL || SnowConnectionCreateTcp(&connection, 0,
                                                       "127.0.0.1", 1) != SNOW_OK) {
        return false;
    }
    if (SnowRecvContextMakeForPacket(connection, malformed, sizeof(malformed),
                                          0, &context) != SNOW_OK ||
        SnowConnectionPushRecv(connection, context) != SNOW_OK) {
        SnowRecvContextFree(context);
        SnowConnectionFree(connection);
        return false;
    }
    break_net_on_packet(connection, context, reactor);
    empty = SnowConnectionRecvQueueSize(connection) == 0u;
    SnowConnectionFree(connection);
    return empty;
}
#endif

#ifdef BREAK_NET_TESTING
bool break_net_reactor_add_identity_for_test(BreakNetReactor *reactor, uint64_t key,
                                             const uint8_t nonce[16])
{
    return break_net_reactor_add_identity_with_epoch_for_test(
        reactor, key, 0u, nonce);
}

bool break_net_reactor_add_identity_with_epoch_for_test(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch,
    const uint8_t nonce[16])
{
    BreakNetConnectionIdentity *identity;
    if (reactor == NULL || key == 0u) return false;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find(reactor, key) == NULL
                   ? break_net_identity_alloc(reactor, key) : NULL;
    if (identity != NULL) identity->connection_epoch = epoch;
#ifdef BREAK_ENABLE_CRYPTO
    if (identity != NULL && nonce != NULL) {
        memcpy(identity->auth_server_nonce, nonce, 16u);
        identity->auth_server_nonce_valid = true;
    }
#else
    (void)nonce;
#endif
    platform_mutex_unlock(&reactor->queue_mutex);
    return identity != NULL;
}

bool break_net_reactor_set_next_connection_epoch_for_test(
    BreakNetReactor *reactor, uint64_t epoch)
{
    if (reactor == NULL) return false;
    platform_mutex_lock(&reactor->queue_mutex);
    reactor->next_connection_epoch = epoch;
    platform_mutex_unlock(&reactor->queue_mutex);
    return true;
}

void break_net_reactor_retire_key_for_test(BreakNetReactor *reactor, uint64_t key)
{
    if (reactor == NULL) return;
    platform_mutex_lock(&reactor->queue_mutex);
    break_net_identity_retire_key(reactor, key);
    platform_mutex_unlock(&reactor->queue_mutex);
}

bool break_net_reactor_close_requested_for_test(BreakNetReactor *reactor, uint64_t key)
{
    BreakNetConnectionIdentity *identity;
    bool requested;
    if (reactor == NULL) return false;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find(reactor, key);
    requested = identity != NULL && identity->close_requested;
    platform_mutex_unlock(&reactor->queue_mutex);
    return requested;
}

bool break_net_reactor_enqueue_message_for_test(BreakNetReactor *reactor,
                                                uint64_t connection_key,
                                                uint16_t message_id,
                                                uint16_t protocol_version,
                                                const void *data, size_t size)
{
    return break_net_reactor_enqueue_correlated_message_for_test(
        reactor, connection_key, message_id, protocol_version, 0u, data, size);
}

bool break_net_reactor_enqueue_sequenced_message_for_test(
    BreakNetReactor *reactor, uint64_t connection_key, uint16_t message_id,
    uint16_t protocol_version, uint32_t sequence, const void *data, size_t size)
{
    BreakNetEvent event = {0};
    BreakNetMessageView view;
    if (break_net_message_view_init(&view, message_id, protocol_version, sequence,
                                    data, size) != BREAK_NET_MESSAGE_OK) return false;
    if (break_net_message_copy(&event.message, &view) != BREAK_NET_MESSAGE_OK) return false;
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = connection_key;
    if (!break_net_event_push(reactor, &event)) {
        break_net_event_release(&event);
        return false;
    }
    return true;
}

bool break_net_reactor_enqueue_correlated_message_for_test(
    BreakNetReactor *reactor, uint64_t connection_key, uint16_t message_id,
    uint16_t protocol_version, uint64_t correlation_id, const void *data,
    size_t size)
{
    return break_net_reactor_enqueue_correlated_message_with_epoch_for_test(
        reactor, connection_key, message_id, protocol_version, 0u,
        correlation_id, data, size);
}

bool break_net_reactor_enqueue_correlated_message_with_epoch_for_test(
    BreakNetReactor *reactor, uint64_t connection_key, uint16_t message_id,
    uint16_t protocol_version, uint64_t connection_epoch,
    uint64_t correlation_id, const void *data, size_t size)
{
    BreakNetEvent event = {0};
    BreakNetMessageView view;
    if (break_net_message_view_init(&view, message_id, protocol_version, 0u,
                                    data, size) != BREAK_NET_MESSAGE_OK) return false;
    view.correlation_id = correlation_id;
    if (break_net_message_copy(&event.message, &view) != BREAK_NET_MESSAGE_OK) return false;
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = connection_key;
    event.connection_epoch = connection_epoch;
    if (!break_net_event_push(reactor, &event)) {
        break_net_event_release(&event);
        return false;
    }
    return true;
}
#endif

BreakNetSendResult break_net_reactor_send(BreakNetReactor *reactor,
                                          uint64_t connection_key,
                                          uint16_t message_id,
                                          uint16_t protocol_version,
                                          const void *data, size_t size)
{
    return break_net_reactor_send_correlated(reactor, connection_key, message_id,
                                             protocol_version, 0u, data, size);
}

/* Under queue_mutex: admission and enqueue for one command. */
static BreakNetSendResult break_net_outbound_enqueue_locked(BreakNetReactor *reactor,
                                                            uint64_t connection_key,
                                                            const BreakNetMessageView *view)
{
    size_t index;
    size_t active_count = 0u;
    size_t key_queued = 0u;
    size_t share;
    if (reactor->config.fair_outbound_admission) {
        /* Identities not yet retired count, closing ones included; with none
         * the whole queue is the share. */
        for (index = 0u; index < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++index) {
            const BreakNetConnectionIdentity *identity = &reactor->identities[index];
            if (identity->valid && identity->key != 0u && !identity->retired) active_count++;
        }
        for (index = 0u; index < reactor->outbound_count; ++index) {
            size_t queued_index = (reactor->outbound_head + index) %
                                  BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
            if (reactor->outbound[queued_index].connection_key == connection_key) key_queued++;
        }
        share = BREAK_NET_OUTBOUND_QUEUE_CAPACITY /
                (active_count != 0u ? active_count : 1u);
        if (share == 0u) share = 1u;
        if (key_queued >= share) return BREAK_NET_SEND_OVERLOAD;
    }
    if (reactor->outbound_count == BREAK_NET_OUTBOUND_QUEUE_CAPACITY) {
        return BREAK_NET_SEND_OVERLOAD;
    }
    index = (reactor->outbound_head + reactor->outbound_count) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
    memset(&reactor->outbound[index], 0, sizeof(reactor->outbound[index]));
    if (break_net_message_copy(&reactor->outbound[index].message, view) != BREAK_NET_MESSAGE_OK) {
        return BREAK_NET_SEND_INVALID;
    }
    reactor->outbound[index].connection_key = connection_key;
    reactor->outbound_count++;
    return BREAK_NET_SEND_OK;
}

static bool break_net_reactor_started(BreakNetReactor *reactor)
{
    bool started;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    started = reactor->state == BREAK_NET_STATE_STARTED;
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    return started;
}

BreakNetSendResult break_net_reactor_send_correlated(BreakNetReactor *reactor,
                                                     uint64_t connection_key,
                                                     uint16_t message_id,
                                                     uint16_t protocol_version,
                                                     uint64_t correlation_id,
                                                     const void *data, size_t size)
{
    BreakNetMessageView view;
    BreakNetConnectionIdentity *identity;
    BreakNetSendResult result;
    if (reactor == NULL || (size != 0u && data == NULL)) return BREAK_NET_SEND_INVALID;
    if (break_net_message_view_init(&view, message_id, protocol_version, 0u,
                                    data, size) != BREAK_NET_MESSAGE_OK) return BREAK_NET_SEND_INVALID;
    view.correlation_id = correlation_id;
    if (!break_net_reactor_started(reactor)) return BREAK_NET_SEND_CLOSED;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find(reactor, connection_key);
    result = identity != NULL && identity->close_requested
                 ? BREAK_NET_SEND_CLOSED
                 : break_net_outbound_enqueue_locked(reactor, connection_key, &view);
    platform_mutex_unlock(&reactor->queue_mutex);
    return result;
}

bool break_net_reactor_connection_matches_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch)
{
    BreakNetConnectionIdentity *identity;
    bool matches;
    if (reactor == NULL || key == 0u || epoch == 0u) return false;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find(reactor, key);
    matches = identity != NULL && !identity->closing && !identity->close_requested &&
              identity->connection_epoch == epoch;
    platform_mutex_unlock(&reactor->queue_mutex);
    return matches;
}

BreakNetSendResult break_net_reactor_send_if_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch,
    uint16_t message_id, uint16_t protocol_version,
    uint64_t correlation_id, const void *data, size_t size)
{
    BreakNetMessageView view;
    BreakNetConnectionIdentity *identity;
    BreakNetSendResult result;
    bool started;
    if (reactor == NULL || (size != 0u && data == NULL)) return BREAK_NET_SEND_INVALID;
    if (break_net_message_view_init(&view, message_id, protocol_version, 0u,
                                    data, size) != BREAK_NET_MESSAGE_OK) {
        return BREAK_NET_SEND_INVALID;
    }
    view.correlation_id = correlation_id;
    started = break_net_reactor_started(reactor);
    platform_mutex_lock(&reactor->queue_mutex);
    identity = key != 0u && epoch != 0u
                   ? break_net_identity_find(reactor, key) : NULL;
    if (identity == NULL || identity->connection_epoch != epoch) {
        result = BREAK_NET_SEND_STALE;
    } else if (!started || identity->closing || identity->close_requested) {
        result = BREAK_NET_SEND_CLOSED;
    } else {
        result = break_net_outbound_enqueue_locked(reactor, key, &view);
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    return result;
}

BreakNetSendResult break_net_reactor_send_and_close_if_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch,
    uint16_t message_id, uint16_t protocol_version,
    uint64_t correlation_id, const void *data, size_t size)
{
    BreakNetMessageView view;
    BreakNetConnectionIdentity *identity;
    BreakNetSendResult result;
    bool started;
    if (reactor == NULL || (size != 0u && data == NULL)) return BREAK_NET_SEND_INVALID;
    if (break_net_message_view_init(&view, message_id, protocol_version, 0u,
                                    data, size) != BREAK_NET_MESSAGE_OK) {
        return BREAK_NET_SEND_INVALID;
    }
    view.correlation_id = correlation_id;
    started = break_net_reactor_started(reactor);
    platform_mutex_lock(&reactor->queue_mutex);
    identity = key != 0u && epoch != 0u
                   ? break_net_identity_find(reactor, key) : NULL;
    if (identity == NULL || identity->connection_epoch != epoch) {
        result = BREAK_NET_SEND_STALE;
    } else if (!started || identity->closing || identity->close_requested) {
        result = BREAK_NET_SEND_CLOSED;
    } else {
        result = break_net_outbound_enqueue_locked(reactor, key, &view);
        if (result == BREAK_NET_SEND_OK) identity->close_requested = true;
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    return result;
}

#ifdef BREAK_ENABLE_CRYPTO
BreakNetSendResult break_net_reactor_send_and_close_if_nonce(
    BreakNetReactor *reactor, uint64_t connection_key, const uint8_t expected_nonce[16],
    uint16_t message_id, uint16_t protocol_version, uint64_t correlation_id,
    const void *data, size_t size)
{
    BreakNetMessageView view;
    BreakNetConnectionIdentity *identity;
    BreakNetSendResult result = BREAK_NET_SEND_CLOSED;
    if (reactor == NULL || connection_key == 0u || expected_nonce == NULL ||
        (size != 0u && data == NULL)) {
        return BREAK_NET_SEND_INVALID;
    }
    if (break_net_message_view_init(&view, message_id, protocol_version, 0u,
                                    data, size) != BREAK_NET_MESSAGE_OK) return BREAK_NET_SEND_INVALID;
    view.correlation_id = correlation_id;
    if (!break_net_reactor_started(reactor)) return BREAK_NET_SEND_CLOSED;
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find(reactor, connection_key);
    if (identity != NULL && identity->auth_server_nonce_valid && !identity->closing &&
        !identity->close_requested) {
        u8 difference = 0u;
        size_t i;
        for (i = 0u; i < 16u; ++i) {
            difference |= (u8)(identity->auth_server_nonce[i] ^ expected_nonce[i]);
        }
        if (difference == 0u) {
            result = break_net_outbound_enqueue_locked(reactor, connection_key, &view);
            if (result == BREAK_NET_SEND_OK) identity->close_requested = true;
        }
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    return result;
}
#endif

bool break_net_reactor_close(BreakNetReactor *reactor, uint64_t connection_key)
{
    BreakNetConnectionIdentity *identity;
    bool accepted = false;
    if (reactor == NULL || connection_key == 0u) return false;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state != BREAK_NET_STATE_STARTED) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find(reactor, connection_key);
    if (identity != NULL && !identity->closing) {
        identity->drain_peer_close = false;
        identity->close_requested = true; /* idempotent */
        accepted = true;
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    return accepted;
}

bool break_net_reactor_close_if_epoch(BreakNetReactor *reactor,
                                      uint64_t connection_key, uint64_t epoch)
{
    BreakNetConnectionIdentity *identity;
    bool accepted = false;
    if (reactor == NULL || connection_key == 0u || epoch == 0u) return false;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state != BREAK_NET_STATE_STARTED) {
        platform_mutex_unlock(&reactor->lifecycle_mutex);
        return false;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    platform_mutex_lock(&reactor->queue_mutex);
    identity = break_net_identity_find(reactor, connection_key);
    if (identity != NULL && !identity->closing && identity->connection_epoch == epoch) {
        identity->drain_peer_close = false;
        identity->close_requested = true;
        accepted = true;
    }
    platform_mutex_unlock(&reactor->queue_mutex);
    return accepted;
}

size_t break_net_reactor_outbound_count(BreakNetReactor *reactor)
{
    size_t count;
    if (reactor == NULL) return 0u;
    platform_mutex_lock(&reactor->queue_mutex);
    count = reactor->outbound_count;
    platform_mutex_unlock(&reactor->queue_mutex);
    return count;
}

#ifdef BREAK_NET_TESTING
size_t break_net_reactor_outbound_attempts_for_test(BreakNetReactor *reactor)
{
    size_t attempts;
    if (reactor == NULL) return 0u;
    platform_mutex_lock(&reactor->queue_mutex);
    attempts = reactor->outbound_attempts;
    platform_mutex_unlock(&reactor->queue_mutex);
    return attempts;
}
#endif

#ifdef BREAK_NET_TESTING
size_t break_net_reactor_connection_identity_count_for_test(BreakNetReactor *reactor)
{
    size_t count = 0u;
    size_t i;
    if (reactor == NULL) return 0u;
    platform_mutex_lock(&reactor->queue_mutex);
    for (i = 0u; i < BREAK_NET_CONNECTION_IDENTITY_CAPACITY; ++i)
        if (reactor->identities[i].valid) count++;
    platform_mutex_unlock(&reactor->queue_mutex);
    return count;
}
#endif

#ifdef BREAK_NET_TESTING
bool break_net_reactor_stop_pending_for_test(const BreakNetReactor *reactor)
{
    bool pending;
    if (reactor == NULL) return false;
    platform_mutex_lock((PlatformMutex *)(uintptr_t)&reactor->lifecycle_mutex);
    pending = reactor->state == BREAK_NET_STATE_STOPPING &&
              (reactor->host_thread_valid || reactor->SnowThread != NULL);
    platform_mutex_unlock((PlatformMutex *)(uintptr_t)&reactor->lifecycle_mutex);
    return pending;
}
#endif

#ifdef BREAK_NET_TESTING
bool break_net_reactor_step_delay_for_test(BreakNetReactor *reactor, uint32_t delay_ms)
{
    bool accepted = false;
    if (reactor == NULL || reactor->config.drive_mode != BREAK_NET_DRIVE_STEP) return false;
    platform_mutex_lock(&reactor->lifecycle_mutex);
    if (reactor->state == BREAK_NET_STATE_STARTED && !reactor->step_active) {
        reactor->step_delay_ms_for_test = delay_ms;
        accepted = true;
    }
    platform_mutex_unlock(&reactor->lifecycle_mutex);
    return accepted;
}
#endif

#ifdef BREAK_NET_TESTING
BreakNetPollResult break_net_reactor_poll_outbound_for_test(
    BreakNetReactor *reactor, uint64_t *connection_key, BreakNetOwnedMessage *message)
{
    BreakNetOutboundCommand *command;
    if (reactor == NULL || connection_key == NULL || message == NULL) {
        return BREAK_NET_EVENT_EMPTY;
    }
    memset(message, 0, sizeof(*message));
    platform_mutex_lock(&reactor->queue_mutex);
    if (reactor->outbound_count == 0u) {
        platform_mutex_unlock(&reactor->queue_mutex);
        return BREAK_NET_EVENT_EMPTY;
    }
    command = &reactor->outbound[reactor->outbound_head];
    *connection_key = command->connection_key;
    *message = command->message;
    memset(command, 0, sizeof(*command));
    reactor->outbound_head = (reactor->outbound_head + 1u) % BREAK_NET_OUTBOUND_QUEUE_CAPACITY;
    reactor->outbound_count--;
    platform_mutex_unlock(&reactor->queue_mutex);
    return BREAK_NET_EVENT_OK;
}
#endif
