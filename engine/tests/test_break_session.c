/* clock_gettime needs _POSIX_C_SOURCE >= 199309L before any system header;
 * a manual extern declaration conflicts with <time.h> once Snowflake headers
 * (pulled in via break_net_adapter.h) provide the real prototype. */
#if !defined(_WIN32) && !defined(ENGINE_PLATFORM_WINDOWS)
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 199309L
#endif
#endif

#include "test_framework.h"
#include <network/break_net_adapter.h>
#include <network/break_net_envelope.h>
#include <network/break_net_message_registry.h>
#include <network/break_net_events.h>
#include <network/break_session.h>
#include <network/break_identity_rate.h>
#include <network/break_online_lobby.h>
#include <network/break_online_session.h>
#include <network/break_online_voice.h>
#include <physics/physics_sync.h>
#include <network/break_prediction_wire.h>
#ifdef BREAK_ENABLE_CRYPTO
#include <crypto/break_crypto.h>
#include <network/break_keyring.h>
#include <network/break_enroll.h>
#endif

#include <stdint.h>
#include <time.h>
#include <string.h>
#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <snow/acceptor.h>
#include <snow/endpoint.h>

extern int usleep(unsigned int);
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 1
#endif

static uint64_t break_session_monotonic_us(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000) +
           (uint64_t)now.tv_nsec / UINT64_C(1000);
}

static const BreakNetMessageRegistry *test_directory_registry(void)
{
    static BreakNetMessageRegistry registry;
    static bool initialized;
    if (!initialized) {
        break_net_message_registry_init(&registry);
        const u16 ids[4] = {0x4010u, 0x4011u, 0x4012u, 0x4013u};
        const usize sizes[4] = {12u, 40u, 64u, 12352u};
        for (u32 i = 0; i < 4u; ++i) {
            const BreakNetMessageDefinition definition = {
                ids[i], 1u, 1u, sizes[i], BREAK_NET_MESSAGE_PHASE_AUTHENTICATED,
                BREAK_NET_DUPLICATE_IDEMPOTENT
            };
            if (!break_net_message_registry_register(&registry, &definition)) abort();
        }
        initialized = true;
    }
    return &registry;
}

static BreakNetReactor *make_step_reactor_with_registry(void)
{
    BreakNetReactorConfig config = {0};
    config.drive_mode = BREAK_NET_DRIVE_STEP;
    config.max_connections = 4u;
    BreakNetReactor *reactor = break_net_reactor_create(&config);
    if (reactor == NULL || !break_net_reactor_set_registry(
                              reactor, test_directory_registry())) {
        break_net_reactor_destroy(reactor);
        return NULL;
    }
    return reactor;
}

static BreakSessionManager *make_manager(BreakNetReactor *reactor, u64 first_id)
{
    BreakSessionConfig config = {0};
    config.max_sessions = 4u;
    config.first_session_id = first_id;
    config.registry = test_directory_registry();
    BreakSessionManager *manager = break_session_manager_create(&config);
    if (manager == NULL || !break_session_manager_attach_reactor(manager, reactor)) {
        break_session_manager_destroy(manager);
        return NULL;
    }
    return manager;
}

static const uint8_t k_payload[] = {0x10u, 0x20u, 0x30u, 0x40u};
static size_t g_auth_dispatches;
static bool g_handler_result = true;
static bool break_test_auth_handler(BreakConnectionKey connection,
                                    const BreakNetOwnedMessage *message,
                                    void *user_data)
{
    (void)connection;
    (void)message;
    (void)user_data;
    ++g_auth_dispatches;
    return g_handler_result;
}

static BreakNetEnvelope break_test_envelope(uint16_t version, uint16_t message_id,
                                            uint16_t flags, uint32_t sequence,
                                            const void *payload, size_t payload_size)
{
    BreakNetEnvelope envelope = {0};
    envelope.protocol_version = version;
    envelope.message_id = message_id;
    envelope.flags = flags;
    envelope.sequence = sequence;
    envelope.payload = payload;
    envelope.payload_size = payload_size;
    return envelope;
}

TEST(break_envelope_round_trip_preserves_fields)
{
    uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE];
    BreakNetEnvelope input = break_test_envelope(
        BREAK_NET_PROTOCOL_VERSION, BREAK_NET_MESSAGE_ID_AUTH, 0x0003u,
        0x01020304u, k_payload, sizeof(k_payload));
    BreakNetEnvelope output = {0};
    size_t encoded_size = 0u;

    ASSERT_EQ(break_net_envelope_encode(&input, encoded, sizeof(encoded),
                                        &encoded_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(break_net_envelope_decode(encoded, encoded_size, &output),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(output.protocol_version, input.protocol_version);
    ASSERT_EQ(output.message_id, input.message_id);
    ASSERT_EQ(output.flags, input.flags);
    ASSERT_EQ(output.sequence, input.sequence);
    ASSERT_EQ(output.payload_size, sizeof(k_payload));
    ASSERT_TRUE(memcmp(output.payload, k_payload, sizeof(k_payload)) == 0);
}

TEST(break_envelope_uses_little_endian_wire_order)
{
    uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE] = {0};
    BreakNetEnvelope input = break_test_envelope(
        BREAK_NET_PROTOCOL_VERSION, BREAK_NET_MESSAGE_ID_PING, 0x0006u,
        0x0708090au, NULL, 0u);
    size_t encoded_size = 0u;

    ASSERT_EQ(break_net_envelope_encode(&input, encoded, sizeof(encoded),
                                        &encoded_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(encoded_size, BREAK_NET_ENVELOPE_HEADER_SIZE);
    ASSERT_EQ(encoded[0], 0x31u);
    ASSERT_EQ(encoded[1], 0x4bu);
    ASSERT_EQ(encoded[2], 0x52u);
    ASSERT_EQ(encoded[3], 0x42u);
    ASSERT_EQ(encoded[4], 0x01u);
    ASSERT_EQ(encoded[5], 0x00u);
    ASSERT_EQ(encoded[6], 0x02u);
    ASSERT_EQ(encoded[7], 0x00u);
    ASSERT_EQ(encoded[8], 0x06u);
    ASSERT_EQ(encoded[9], 0x00u);
    ASSERT_EQ(encoded[10], 0x0au);
    ASSERT_EQ(encoded[11], 0x09u);
    ASSERT_EQ(encoded[12], 0x08u);
    ASSERT_EQ(encoded[13], 0x07u);
    ASSERT_EQ(encoded[14], 0x00u);
    ASSERT_EQ(encoded[15], 0x00u);
    ASSERT_EQ(encoded[16], 0x00u);
    ASSERT_EQ(encoded[17], 0x00u);
}

TEST(break_envelope_accepts_minimum_zero_and_exact_max_payloads)
{
    uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE + BREAK_NET_ENVELOPE_HEADER_SIZE];
    uint8_t max_payload[BREAK_NET_ENVELOPE_MAX_PAYLOAD_SIZE];
    BreakNetEnvelope envelope;
    size_t encoded_size = 0u;

    memset(max_payload, 0x7fu, sizeof(max_payload));
    envelope = break_test_envelope(BREAK_NET_PROTOCOL_VERSION,
                                   BREAK_NET_MESSAGE_ID_PING, 0u, 1u, NULL, 0u);
    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size), BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(encoded_size, BREAK_NET_ENVELOPE_HEADER_SIZE);

    envelope.payload = max_payload;
    envelope.payload_size = sizeof(max_payload);
    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size), BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(encoded_size, sizeof(max_payload) + BREAK_NET_ENVELOPE_HEADER_SIZE);
}

TEST(break_envelope_rejects_over_limit_unknown_id_and_version)
{
    uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE + BREAK_NET_ENVELOPE_HEADER_SIZE];
    uint8_t over_limit[BREAK_NET_ENVELOPE_MAX_PAYLOAD_SIZE + 1u];
    BreakNetEnvelope envelope;
    size_t encoded_size = 0u;

    envelope = break_test_envelope(BREAK_NET_PROTOCOL_VERSION,
                                   BREAK_NET_MESSAGE_ID_PING, 0u, 1u,
                                   over_limit, sizeof(over_limit));
    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size), BREAK_NET_ENVELOPE_OVER_LIMIT);

    envelope = break_test_envelope(BREAK_NET_PROTOCOL_VERSION, 0xffffu, 0u, 1u,
                                   NULL, 0u);
    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size), BREAK_NET_ENVELOPE_UNKNOWN_MESSAGE);

    envelope = break_test_envelope(BREAK_NET_PROTOCOL_VERSION + 1u,
                                   BREAK_NET_MESSAGE_ID_PING, 0u, 1u,
                                   NULL, 0u);
    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size), BREAK_NET_ENVELOPE_UNSUPPORTED_VERSION);
}

TEST(break_envelope_rejects_malformed_lengths_and_bad_sequence)
{
    uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE] = {0};
    BreakNetEnvelope envelope = break_test_envelope(
        BREAK_NET_PROTOCOL_VERSION, BREAK_NET_MESSAGE_ID_PING, 0u, 10u,
        NULL, 0u);
    BreakNetEnvelope decoded = {0};
    BreakNetEnvelopeContext context = {0};
    size_t encoded_size = 0u;

    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size), BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(break_net_envelope_decode_with_context(&context, encoded,
                                                     encoded_size, &decoded),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(break_net_envelope_decode_with_context(&context, encoded,
                                                     encoded_size, &decoded),
              BREAK_NET_ENVELOPE_INVALID_SEQUENCE);
    encoded[14u] = 1u;
    ASSERT_EQ(break_net_envelope_decode(encoded, encoded_size, &decoded),
              BREAK_NET_ENVELOPE_INVALID_LENGTH);
}

TEST(break_envelope_correlation_id_round_trips_on_the_wire)
{
    uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE] = {0};
    BreakNetEnvelope input = break_test_envelope(
        BREAK_NET_PROTOCOL_VERSION, BREAK_NET_MESSAGE_ID_AUTH, 0x0003u,
        0x01020304u, k_payload, sizeof(k_payload));
    BreakNetEnvelope output = {0};
    size_t encoded_size = 0u;

    input.correlation_id = 0x1122334455667788ull;
    ASSERT_EQ(break_net_envelope_encode(&input, encoded, sizeof(encoded),
                                        &encoded_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(encoded_size, BREAK_NET_ENVELOPE_HEADER_SIZE +
                                BREAK_NET_ENVELOPE_CORRELATION_SIZE +
                                sizeof(k_payload));
    ASSERT_EQ(encoded[8], 0x13u);
    ASSERT_EQ(encoded[9], 0x00u);
    ASSERT_EQ(encoded[14], 12u);
    ASSERT_EQ(encoded[15], 0u);
    ASSERT_EQ(encoded[18], 0x88u);
    ASSERT_EQ(encoded[19], 0x77u);
    ASSERT_EQ(encoded[24], 0x22u);
    ASSERT_EQ(encoded[25], 0x11u);
    ASSERT_TRUE(memcmp(encoded + 26u, k_payload, sizeof(k_payload)) == 0);

    ASSERT_EQ(break_net_envelope_decode(encoded, encoded_size, &output),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(output.flags, 0x0003u);
    ASSERT_EQ(output.sequence, input.sequence);
    ASSERT_TRUE(output.correlation_id == 0x1122334455667788ull);
    ASSERT_EQ(output.payload_size, sizeof(k_payload));
    ASSERT_TRUE(memcmp(output.payload, k_payload, sizeof(k_payload)) == 0);
}

TEST(break_envelope_uncorrelated_frames_keep_the_base_layout)
{
    uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE] = {0};
    BreakNetEnvelope input = break_test_envelope(
        BREAK_NET_PROTOCOL_VERSION, BREAK_NET_MESSAGE_ID_AUTH, 0x0001u, 7u,
        k_payload, sizeof(k_payload));
    BreakNetEnvelope output = {0};
    size_t encoded_size = 0u;

    ASSERT_EQ(break_net_envelope_encode(&input, encoded, sizeof(encoded),
                                        &encoded_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(encoded_size, BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(k_payload));
    ASSERT_EQ(encoded[8], 0x01u);
    ASSERT_EQ(encoded[14], (uint8_t)sizeof(k_payload));
    ASSERT_TRUE(memcmp(encoded + 18u, k_payload, sizeof(k_payload)) == 0);
    output.correlation_id = 99u;
    ASSERT_EQ(break_net_envelope_decode(encoded, encoded_size, &output),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_TRUE(output.correlation_id == 0u);
}

TEST(break_envelope_correlation_rejects_malformed_extension)
{
    uint8_t encoded[BREAK_NET_ENVELOPE_MAX_SIZE] = {0};
    uint8_t max_payload[BREAK_NET_ENVELOPE_MAX_PAYLOAD_SIZE];
    BreakNetEnvelope envelope = break_test_envelope(
        BREAK_NET_PROTOCOL_VERSION, BREAK_NET_MESSAGE_ID_PING,
        BREAK_NET_ENVELOPE_FLAG_CORRELATED, 1u, NULL, 0u);
    BreakNetEnvelope decoded = {0};
    size_t encoded_size = 0u;
    size_t i;

    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size),
              BREAK_NET_ENVELOPE_INVALID_FLAGS);

    envelope.flags = 0u;
    envelope.correlation_id = 5u;
    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded,
                                        BREAK_NET_ENVELOPE_HEADER_SIZE +
                                            BREAK_NET_ENVELOPE_CORRELATION_SIZE - 1u,
                                        &encoded_size),
              BREAK_NET_ENVELOPE_BUFFER_TOO_SMALL);
    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(encoded_size, BREAK_NET_ENVELOPE_HEADER_SIZE +
                                BREAK_NET_ENVELOPE_CORRELATION_SIZE);

    for (i = 18u; i < 26u; ++i) {
        encoded[i] = 0u;
    }
    ASSERT_EQ(break_net_envelope_decode(encoded, encoded_size, &decoded),
              BREAK_NET_ENVELOPE_INVALID_FLAGS);

    encoded[18] = 5u;
    encoded[14] = 7u;
    ASSERT_EQ(break_net_envelope_decode(encoded, BREAK_NET_ENVELOPE_HEADER_SIZE + 7u,
                                        &decoded),
              BREAK_NET_ENVELOPE_INVALID_LENGTH);
    encoded[14] = 8u;
    ASSERT_EQ(break_net_envelope_decode(encoded, encoded_size, &decoded),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_TRUE(decoded.correlation_id == 5u);

    memset(max_payload, 0x5au, sizeof(max_payload));
    envelope.payload = max_payload;
    envelope.payload_size = sizeof(max_payload);
    envelope.correlation_id = UINT64_MAX;
    ASSERT_EQ(break_net_envelope_encode(&envelope, encoded, sizeof(encoded),
                                        &encoded_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(encoded_size, (size_t)BREAK_NET_ENVELOPE_MAX_SIZE);
    ASSERT_EQ(break_net_envelope_decode(encoded, encoded_size, &decoded),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_TRUE(decoded.correlation_id == UINT64_MAX);
    ASSERT_EQ(decoded.payload_size, sizeof(max_payload));
}

TEST(stale_message_cannot_auth_write_reply_or_close_successor)
{
    BreakNetReactor *reactor = make_step_reactor_with_registry();
    BreakSessionManager *manager = make_manager(reactor, 1u);
    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(manager);
    const uint64_t key = 41u;
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(
        reactor, key, 2u, NULL));
    ASSERT_TRUE(break_session_manager_bind_with_epoch(manager, key, 1u));
    ASSERT_FALSE(break_session_manager_auth_succeeded_external(
        manager, key, 1u, BREAK_SESSION_AUTH_EXTERNAL_MTLS));
    ASSERT_FALSE(break_session_manager_auth_succeeded_external(
        manager, key, 2u, BREAK_SESSION_AUTH_EXTERNAL_MTLS));
    ASSERT_EQ(break_session_manager_auth_method(manager, key),
              BREAK_SESSION_AUTH_NONE);
    const u8 request[40] = {0};
    ASSERT_EQ(break_net_reactor_send_if_epoch(
                  reactor, key, 1u, 0x4011u, 1u, 9u, request, sizeof(request)),
              BREAK_NET_SEND_STALE);
    ASSERT_EQ(break_net_reactor_send_and_close_if_epoch(
                  reactor, key, 1u, 0x4011u, 1u, 9u, request, sizeof(request)),
              BREAK_NET_SEND_STALE);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 0u);
    ASSERT_FALSE(break_net_reactor_close_requested_for_test(reactor, key));
    ASSERT_TRUE(break_net_reactor_connection_matches_epoch(reactor, key, 2u));
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
}

TEST(external_mtls_authenticates_without_auth_v2_key_id)
{
    BreakNetReactor *reactor = make_step_reactor_with_registry();
    BreakSessionManager *manager = make_manager(reactor, 10u);
    const uint64_t key = 42u;
    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(manager);
    ASSERT_FALSE(break_session_manager_bind_with_epoch(manager, key, 0u));
    ASSERT_EQ(break_session_manager_state(manager, key), BREAK_SESSION_UNKNOWN);
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(
        reactor, key, 7u, NULL));
    ASSERT_TRUE(break_session_manager_bind_with_epoch(manager, key, 7u));
    ASSERT_FALSE(break_session_manager_auth_succeeded_external(
        manager, key, 0u, BREAK_SESSION_AUTH_EXTERNAL_MTLS));
    ASSERT_FALSE(break_session_manager_auth_succeeded_external(
        manager, key, 7u, BREAK_SESSION_AUTH_V2));
    ASSERT_FALSE(break_session_manager_auth_succeeded_external(
        manager, key, 8u, BREAK_SESSION_AUTH_EXTERNAL_MTLS));
    ASSERT_EQ(break_session_manager_state(manager, key), BREAK_SESSION_NEW);
    ASSERT_TRUE(break_session_manager_auth_succeeded_external(
        manager, key, 7u, BREAK_SESSION_AUTH_EXTERNAL_MTLS));
    ASSERT_EQ(break_session_manager_state(manager, key), BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(break_session_manager_auth_method(manager, key),
              BREAK_SESSION_AUTH_EXTERNAL_MTLS);
    ASSERT_FALSE(break_session_manager_auth_succeeded_external(
        manager, key, 7u, BREAK_SESSION_AUTH_EXTERNAL_MTLS));
#ifdef BREAK_ENABLE_CRYPTO
    {
        u8 key_id[8];
        ASSERT_FALSE(break_session_manager_key_id(manager, key, key_id));
    }
#endif
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
}

TEST(old_close_cannot_clear_successor_session)
{
    BreakNetReactor *reactor = make_step_reactor_with_registry();
    BreakSessionManager *manager = make_manager(reactor, 20u);
    const uint64_t key = 43u;
    BreakNetEvent event = {0};
    BreakSessionId first_id;
    const u8 request[40] = {0};
    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(manager);
    event.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    event.connection_key = key;
    event.connection_epoch = 1u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &event));
    first_id = break_session_manager_session_id(manager, key);
    event.connection_epoch = 2u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &event));
    ASSERT_EQ(break_session_manager_state(manager, key), BREAK_SESSION_NEW);
    ASSERT_TRUE(break_session_manager_session_id(manager, key) != first_id);

    event.type = BREAK_NET_EVENT_CONNECTION_CLOSED;
    event.connection_epoch = 1u;
    ASSERT_FALSE(break_session_manager_apply_adapter_event(manager, &event));
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_STALE);
    ASSERT_EQ(break_session_manager_state(manager, key), BREAK_SESSION_NEW);
    ASSERT_TRUE(break_net_reactor_enqueue_correlated_message_with_epoch_for_test(
        reactor, key, 0x4011u, 1u, 1u, 9u, request, sizeof(request)));
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_STALE);
    ASSERT_EQ(break_session_manager_state(manager, key), BREAK_SESSION_NEW);

    event.connection_epoch = 2u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &event));
    ASSERT_EQ(break_session_manager_state(manager, key), BREAK_SESSION_CLOSING);
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
}

#ifdef BREAK_ENABLE_CRYPTO
TEST(successor_recycling_preserves_auth_configuration_accounting)
{
    BreakNetReactor *reactor = make_step_reactor_with_registry();
    BreakSessionManager *manager = make_manager(reactor, 30u);
    BreakSessionConfig other_config = {0};
    BreakSessionManager *other = break_session_manager_create(&other_config);
    BreakNetEvent opened = {0};
    bool clear_rejected;
    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(manager);
    ASSERT_NOT_NULL(other);
    ASSERT_TRUE(break_session_manager_bind(other, 0x999u));
    ASSERT_TRUE(break_session_manager_begin_auth(other, 0x999u));
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 44u;
    opened.connection_epoch = 1u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    opened.connection_epoch = 2u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    clear_rejected = !break_session_set_auth(NULL, NULL);
    break_session_manager_destroy(other);
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
    ASSERT_TRUE(clear_rejected);
}
#endif

TEST(break_session_legal_transitions_and_unknown_connection)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    const BreakConnectionKey connection = 0x11u;

    ASSERT_NOT_NULL(manager);
    ASSERT_EQ(break_session_manager_state(manager, 0x99u), BREAK_SESSION_UNKNOWN);
    ASSERT_TRUE(break_session_manager_bind(manager, 0x99u));
    ASSERT_EQ(break_session_manager_state(manager, 0x99u), BREAK_SESSION_NEW);
    ASSERT_TRUE(break_session_manager_bind(manager, connection));
    ASSERT_EQ(break_session_manager_state(manager, connection), BREAK_SESSION_NEW);
    ASSERT_TRUE(break_session_manager_begin_auth(manager, connection));
    ASSERT_EQ(break_session_manager_state(manager, connection),
              BREAK_SESSION_AUTHENTICATING);
    ASSERT_TRUE(break_session_manager_auth_succeeded(manager, connection));
    ASSERT_EQ(break_session_manager_state(manager, connection),
              BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(break_session_manager_close(manager, connection, 0u));
    ASSERT_EQ(break_session_manager_state(manager, connection), BREAK_SESSION_CLOSING);
    ASSERT_TRUE(break_session_manager_poll(manager, 16u) >= 0u);
    ASSERT_EQ(break_session_manager_state(manager, connection), BREAK_SESSION_CLOSED);
    ASSERT_EQ(break_session_manager_state(manager, 0xaau), BREAK_SESSION_UNKNOWN);
    break_session_manager_destroy(manager);
}

TEST(break_session_rejects_backward_transition_and_duplicate_auth)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    const BreakConnectionKey connection = 0x22u;

    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_bind(manager, connection));
    ASSERT_TRUE(break_session_manager_begin_auth(manager, connection));
    ASSERT_TRUE(break_session_manager_auth_succeeded(manager, connection));
    ASSERT_FALSE(break_session_manager_begin_auth(manager, connection));
    ASSERT_FALSE(break_session_manager_transition(manager, connection,
                                                   BREAK_SESSION_NEW));
    break_session_manager_destroy(manager);
}

TEST(break_session_rejects_stale_event_after_close)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    const BreakConnectionKey connection = 0x33u;

    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_bind(manager, connection));
    ASSERT_TRUE(break_session_manager_close(manager, connection, 7u));
    ASSERT_FALSE(break_session_manager_apply_event(
        manager, connection, BREAK_SESSION_EVENT_AUTHENTICATED));
    ASSERT_TRUE(break_session_manager_poll(manager, 16u) >= 0u);
    ASSERT_EQ(break_session_manager_state(manager, connection), BREAK_SESSION_CLOSED);
    break_session_manager_destroy(manager);
}

TEST(break_session_enforces_capacity_duplicate_bind_and_closed_rebind_policy)
{
    BreakSessionConfig config = {2u, 100u, NULL};
    BreakSessionManager *manager = break_session_manager_create(&config);
    const BreakConnectionKey first = 0x44u;
    const BreakConnectionKey second = 0x55u;
    const BreakConnectionKey third = 0x66u;

    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_bind(manager, first));
    ASSERT_TRUE(break_session_manager_bind(manager, second));
    ASSERT_FALSE(break_session_manager_bind(manager, first));
    ASSERT_FALSE(break_session_manager_bind(manager, third));
    ASSERT_TRUE(break_session_manager_close(manager, first, 0u));
    ASSERT_TRUE(break_session_manager_close(manager, second, 0u));
    ASSERT_EQ(break_session_manager_poll(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_state(manager, first), BREAK_SESSION_CLOSED);
    ASSERT_EQ(break_session_manager_state(manager, second), BREAK_SESSION_CLOSING);
    ASSERT_EQ(break_session_manager_poll(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_state(manager, second), BREAK_SESSION_CLOSED);
    ASSERT_FALSE(break_session_manager_bind(manager, first));
    ASSERT_FALSE(break_session_manager_bind(manager, third));
    break_session_manager_destroy(manager);
}

TEST(break_session_rejects_session_id_overflow)
{
    BreakSessionConfig config = {2u, UINT64_MAX, NULL};
    BreakSessionManager *manager = break_session_manager_create(&config);

    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_bind(manager, 0x66u));
    ASSERT_EQ(break_session_manager_session_id(manager, 0x66u), UINT64_MAX);
    ASSERT_FALSE(break_session_manager_bind(manager, 0x77u));
    break_session_manager_destroy(manager);
}

TEST(break_session_applies_adapter_lifecycle_without_taking_payload_ownership)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent opened = {0};
    BreakNetEvent message = {0};
    BreakNetEvent closed = {0};
    unsigned char payload = 0x5au;
    BreakNetMessageView view = {BREAK_NET_MESSAGE_ID_PING, 1u, 1u, &payload, 1u, 0u};

    ASSERT_NOT_NULL(manager);
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x88u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_EQ(break_session_manager_state(manager, 0x88u), BREAK_SESSION_NEW);
    ASSERT_FALSE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_DUPLICATE);

    message.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    message.connection_key = 0x88u;
    ASSERT_EQ(break_net_message_copy(&message.message, &view), BREAK_NET_MESSAGE_OK);
    ASSERT_FALSE(break_session_manager_apply_adapter_event(manager, &message));
    ASSERT_NOT_NULL(message.message.data);
    break_net_event_release(&message);

    closed.type = BREAK_NET_EVENT_CONNECTION_CLOSED;
    closed.connection_key = 0x88u;
    closed.reason = 9u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &closed));
    ASSERT_EQ(break_session_manager_state(manager, 0x88u), BREAK_SESSION_CLOSING);
    ASSERT_TRUE(break_session_manager_poll(manager, 1u) == 1u);
    ASSERT_EQ(break_session_manager_state(manager, 0x88u), BREAK_SESSION_CLOSED);
    ASSERT_FALSE(break_session_manager_apply_adapter_event(manager, &message));
    ASSERT_FALSE(break_session_manager_apply_adapter_event(manager, &closed));
    ASSERT_FALSE(break_session_manager_apply_adapter_event(manager, &(BreakNetEvent){
        BREAK_NET_EVENT_MESSAGE_RECEIVED, 0x99u, 0u, {0}, 0u
    }));

    break_net_event_release(&opened);
    break_net_event_release(&closed);
    break_session_manager_destroy(manager);
}

TEST(break_session_polls_adapter_and_dispatches_auth_phase)
{
    BreakSessionConfig config = {0};
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u, 0, 0u, 0u, false};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetReactor *reactor = break_net_reactor_create(&reactor_config);
    const unsigned char auth_payload = 0x01u;

    ASSERT_NOT_NULL(manager);
    ASSERT_NOT_NULL(reactor);
    ASSERT_TRUE(break_session_manager_attach_reactor(manager, reactor));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_AUTH, break_test_auth_handler, NULL));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 0x101u));
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        reactor, 0x101u, BREAK_NET_MESSAGE_ID_AUTH, BREAK_NET_PROTOCOL_VERSION,
        &auth_payload, sizeof(auth_payload)));
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 8u), 2u);
    ASSERT_EQ(break_session_manager_state(manager, 0x101u),
              BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(g_auth_dispatches, 1u);
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 8u), 0u);

    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
}

TEST(break_session_stale_close_watermark_rejects_queued_message)
{
    BreakSessionConfig config = {0};
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u, 0, 0u, 0u, false};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetReactor *reactor = break_net_reactor_create(&reactor_config);
    const unsigned char auth_payload = 0x02u;
    BreakSessionApplyStats stats = {0};

    ASSERT_NOT_NULL(manager);
    ASSERT_NOT_NULL(reactor);
    ASSERT_TRUE(break_session_manager_attach_reactor(manager, reactor));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 0x202u));
    ASSERT_TRUE(break_session_manager_poll_adapter(manager, 1u) == 1u);
    ASSERT_TRUE(break_session_manager_begin_auth(manager, 0x202u));
    ASSERT_TRUE(break_session_manager_close(manager, 0x202u, 9u));
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        reactor, 0x202u, BREAK_NET_MESSAGE_ID_AUTH, BREAK_NET_PROTOCOL_VERSION,
        &auth_payload, sizeof(auth_payload)));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 0x202u));
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_state(manager, 0x202u), BREAK_SESSION_CLOSING);
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_STALE);
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_state(manager, 0x202u), BREAK_SESSION_CLOSED);
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_STALE);
    break_session_manager_apply_stats(manager, &stats);
    ASSERT_EQ(stats.stale, 2u);
    ASSERT_EQ(stats.duplicate, 0u);

    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
}

TEST(break_session_auth_handler_failure_closes_without_authenticating)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent opened = {0};
    BreakNetEvent message = {0};
    const unsigned char payload = 0x03u;
    BreakNetMessageView view = {BREAK_NET_MESSAGE_ID_AUTH, 1u, 1u,
                                &payload, sizeof(payload), 0u};

    ASSERT_NOT_NULL(manager);
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x303u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_AUTH, break_test_auth_handler, NULL));
    g_handler_result = false;
    ASSERT_EQ(break_net_message_copy(&message.message, &view), BREAK_NET_MESSAGE_OK);
    message.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    message.connection_key = 0x303u;
    ASSERT_FALSE(break_session_manager_apply_adapter_event(manager, &message));
    ASSERT_EQ(break_session_manager_state(manager, 0x303u), BREAK_SESSION_CLOSING);
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_HANDLER_FAILED);
    {
        BreakSessionApplyStats stats = {0};
        break_session_manager_apply_stats(manager, &stats);
        ASSERT_EQ(stats.applied, 1u);
        ASSERT_EQ(stats.handler_failed, 1u);
    }
    g_handler_result = true;
    break_net_event_release(&message);
    break_session_manager_destroy(manager);
}

TEST(break_session_ping_duplicate_is_idempotent_and_observable)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent opened = {0};
    BreakNetEvent first = {0};
    BreakNetEvent duplicate = {0};
    const unsigned char payload = 0x04u;
    BreakNetMessageView view = {BREAK_NET_MESSAGE_ID_PING, 1u, 77u,
                                &payload, sizeof(payload), 0u};
    BreakSessionApplyStats stats = {0};

    ASSERT_NOT_NULL(manager);
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x404u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_PING, break_test_auth_handler, NULL));
    g_auth_dispatches = 0u;
    ASSERT_EQ(break_net_message_copy(&first.message, &view), BREAK_NET_MESSAGE_OK);
    ASSERT_EQ(break_net_message_copy(&duplicate.message, &view), BREAK_NET_MESSAGE_OK);
    first.type = duplicate.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    first.connection_key = duplicate.connection_key = 0x404u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &first));
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &duplicate));
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_OK);
    break_session_manager_apply_stats(manager, &stats);
    ASSERT_EQ(stats.duplicate, 0u);
    ASSERT_EQ(g_auth_dispatches, 1u);
    break_net_event_release(&first);
    break_net_event_release(&duplicate);
    break_session_manager_destroy(manager);
}

static u64 g_rate_clock_ms;
static u64 break_test_rate_clock(void *user)
{
    (void)user;
    return g_rate_clock_ms;
}

static bool break_test_send_ping(BreakSessionManager *manager,
                                 BreakConnectionKey key, uint32_t sequence,
                                 size_t size)
{
    static unsigned char payload[64];
    BreakNetEvent event = {0};
    BreakNetMessageView view = {BREAK_NET_MESSAGE_ID_PING, 1u, sequence,
                                payload, size, 0u};
    bool ok;
    if (break_net_message_copy(&event.message, &view) != BREAK_NET_MESSAGE_OK) {
        return false;
    }
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = key;
    ok = break_session_manager_apply_adapter_event(manager, &event);
    break_net_event_release(&event);
    return ok;
}

TEST(break_session_message_rate_limit_drops_excess_per_connection)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakSessionMessageRateConfig rate = {0};
    BreakNetEvent opened = {0};
    BreakSessionApplyStats stats = {0};

    ASSERT_NOT_NULL(manager);
    /* invalid configurations are refused */
    ASSERT_FALSE(break_session_manager_set_message_rate(NULL, &rate));
    ASSERT_FALSE(break_session_manager_set_message_rate(manager, &rate));
    rate.msg_per_sec = 10u;
    rate.msg_burst = 2u;
    rate.byte_per_sec = 1000u;
    rate.byte_burst = 100u;
    ASSERT_FALSE(break_session_manager_set_message_rate(manager, &rate)); /* no clock */
    rate.clock = break_test_rate_clock;
    g_rate_clock_ms = 1000u;
    ASSERT_TRUE(break_session_manager_set_message_rate(manager, &rate));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_PING, break_test_auth_handler, NULL));
    g_auth_dispatches = 0u;

    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x701u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    opened.connection_key = 0x702u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    /* configuration is frozen once sessions exist */
    ASSERT_FALSE(break_session_manager_set_message_rate(manager, &rate));

    ASSERT_TRUE(break_test_send_ping(manager, 0x701u, 1u, 1u));
    ASSERT_TRUE(break_test_send_ping(manager, 0x701u, 2u, 1u));
    ASSERT_FALSE(break_test_send_ping(manager, 0x701u, 3u, 1u));
    ASSERT_EQ(break_session_manager_last_result(manager),
              BREAK_SESSION_APPLY_RATE_LIMITED);
    /* dropped, not dispatched, and the session stays open */
    ASSERT_EQ(g_auth_dispatches, 2u);
    ASSERT_EQ(break_session_manager_state(manager, 0x701u), BREAK_SESSION_NEW);
    /* buckets are per connection */
    ASSERT_TRUE(break_test_send_ping(manager, 0x702u, 1u, 1u));
    /* 100 ms refills one message token for 0x701 */
    g_rate_clock_ms = 1100u;
    ASSERT_TRUE(break_test_send_ping(manager, 0x701u, 4u, 1u));
    /* byte bucket (100 B burst): one 64-byte ping fits, a second does not */
    g_rate_clock_ms = 2000u;
    ASSERT_TRUE(break_test_send_ping(manager, 0x702u, 2u, 64u));
    ASSERT_FALSE(break_test_send_ping(manager, 0x702u, 3u, 64u));
    ASSERT_EQ(break_session_manager_last_result(manager),
              BREAK_SESSION_APPLY_RATE_LIMITED);
    break_session_manager_apply_stats(manager, &stats);
    ASSERT_EQ(stats.rate_limited, 2u);
    ASSERT_EQ(g_auth_dispatches, 5u);
    break_session_manager_destroy(manager);
}

TEST(break_session_message_rate_limit_resets_with_rebound_connection)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakSessionMessageRateConfig rate = {1u, 1u, 1000u, 1000u,
                                          break_test_rate_clock, NULL};
    BreakNetEvent opened = {0};
    BreakNetEvent closed = {0};

    ASSERT_NOT_NULL(manager);
    g_rate_clock_ms = 5u;
    ASSERT_TRUE(break_session_manager_set_message_rate(manager, &rate));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_PING, break_test_auth_handler, NULL));
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x710u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_TRUE(break_test_send_ping(manager, 0x710u, 1u, 1u));
    ASSERT_FALSE(break_test_send_ping(manager, 0x710u, 2u, 1u));
    /* passing NULL after sessions exist is also refused */
    ASSERT_FALSE(break_session_manager_set_message_rate(manager, NULL));
    closed.type = BREAK_NET_EVENT_CONNECTION_CLOSED;
    closed.connection_key = 0x710u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &closed));
    (void)break_session_manager_poll(manager, 16u);
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_EQ(break_session_manager_state(manager, 0x710u), BREAK_SESSION_NEW);
    /* a rebound connection starts with a full bucket */
    ASSERT_TRUE(break_test_send_ping(manager, 0x710u, 1u, 1u));
    break_session_manager_destroy(manager);
}

TEST(break_session_uses_attached_registry_phase_and_duplicate_policy)
{
    BreakNetMessageRegistry registry;
    BreakSessionConfig config = {0};
    BreakSessionManager *manager;
    BreakNetEvent opened = {0};
    BreakNetEvent first = {0};
    BreakNetEvent duplicate = {0};
    const unsigned char payload = 0x05u;
    BreakNetMessageDefinition definition = {
        77u, 1u, 1u, BREAK_NET_MAX_PAYLOAD_SIZE,
        BREAK_NET_MESSAGE_PHASE_AUTHENTICATING,
        BREAK_NET_DUPLICATE_IDEMPOTENT
    };
    BreakNetMessageView view = {77u, 1u, 9u, &payload, sizeof(payload), 0u};

    break_net_message_registry_init(&registry);
    ASSERT_TRUE(break_net_message_registry_register(&registry, &definition));
    config.registry = &registry;
    g_auth_dispatches = 0u;
    manager = break_session_manager_create(&config);
    ASSERT_NOT_NULL(manager);
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x505u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_EQ(break_net_message_copy(&first.message, &view), BREAK_NET_MESSAGE_OK);
    ASSERT_EQ(break_net_message_copy(&duplicate.message, &view), BREAK_NET_MESSAGE_OK);
    first.type = duplicate.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    first.connection_key = duplicate.connection_key = 0x505u;
    ASSERT_EQ(break_session_manager_apply_adapter_event(manager, &first), false);
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_PHASE_REJECTED);
    ASSERT_TRUE(break_session_manager_begin_auth(manager, 0x505u));
    ASSERT_TRUE(break_session_manager_set_message_handler(manager, 77u,
                                                           break_test_auth_handler,
                                                           NULL));
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &first));
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &duplicate));
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(g_auth_dispatches, 1u);
    break_net_event_release(&first);
    break_net_event_release(&duplicate);
    break_session_manager_destroy(manager);
}

TEST(break_session_default_registry_allows_auth_in_new_and_ping_pre_auth)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent opened = {0};
    BreakNetEvent auth = {0};
    BreakNetEvent ping = {0};
    const unsigned char payload = 0x06u;
    BreakNetMessageView auth_view = {BREAK_NET_MESSAGE_ID_AUTH, 1u, 1u,
                                     &payload, sizeof(payload), 0u};
    BreakNetMessageView ping_view = {BREAK_NET_MESSAGE_ID_PING, 1u, 2u,
                                     &payload, sizeof(payload), 0u};

    ASSERT_NOT_NULL(manager);
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x606u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_EQ(break_session_manager_state(manager, 0x606u), BREAK_SESSION_NEW);
    ASSERT_EQ(break_net_message_copy(&auth.message, &auth_view), BREAK_NET_MESSAGE_OK);
    auth.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    auth.connection_key = 0x606u;
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_AUTH, break_test_auth_handler, NULL));
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &auth));
    ASSERT_EQ(break_session_manager_state(manager, 0x606u),
              BREAK_SESSION_AUTHENTICATED);
    break_net_event_release(&auth);

    opened.connection_key = 0x607u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_EQ(break_net_message_copy(&ping.message, &ping_view), BREAK_NET_MESSAGE_OK);
    ping.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    ping.connection_key = 0x607u;
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_PING, break_test_auth_handler, NULL));
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &ping));
    ASSERT_EQ(break_session_manager_state(manager, 0x607u), BREAK_SESSION_NEW);

    break_net_event_release(&ping);
    break_session_manager_destroy(manager);
}

TEST(break_session_rejects_public_registry_count_out_of_bounds)
{
    BreakNetMessageRegistry registry = {0};
    BreakSessionConfig config = {0};

    registry.count = BREAK_NET_REGISTRY_MAX_MESSAGES + 1u;
    config.registry = &registry;
    ASSERT_EQ(break_session_manager_create(&config), NULL);
}

TEST(break_session_poll_is_low_level_close_finalization)
{
    BreakSessionConfig config = {0};
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u, 0, 0u, 0u, false};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetReactor *reactor = break_net_reactor_create(&reactor_config);

    ASSERT_NOT_NULL(manager);
    ASSERT_NOT_NULL(reactor);
    ASSERT_TRUE(break_session_manager_attach_reactor(manager, reactor));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 0x608u));
    ASSERT_EQ(break_session_manager_poll(manager, 1u), 0u);
    ASSERT_EQ(break_session_manager_state(manager, 0x608u), BREAK_SESSION_UNKNOWN);
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_state(manager, 0x608u), BREAK_SESSION_NEW);

    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
}

typedef struct BreakSessionWireHandlerState {
    BreakNetReactor *reactor;
    BreakConnectionKey connection;
    uint16_t message_id;
    uint16_t protocol_version;
    uint32_t sequence;
    uint8_t payload[4];
    size_t payload_size;
    size_t calls;
    bool send_ok;
} BreakSessionWireHandlerState;

static bool break_session_wire_auth_handler(BreakConnectionKey connection,
                                            const BreakNetOwnedMessage *message,
                                            void *user_data)
{
    BreakSessionWireHandlerState *state = (BreakSessionWireHandlerState *)user_data;
    state->connection = connection;
    state->message_id = message->message_id;
    state->protocol_version = message->protocol_version;
    state->sequence = message->sequence;
    state->payload_size = message->size;
    if (message->size <= sizeof(state->payload) && message->size != 0u) {
        memcpy(state->payload, message->data, message->size);
    }
    ++state->calls;
    state->send_ok = break_net_reactor_send(state->reactor, connection,
                                            BREAK_NET_MESSAGE_ID_PING,
                                            BREAK_NET_PROTOCOL_VERSION,
                                            "pong", 4u) == BREAK_NET_SEND_OK;
    return true;
}

static ssize_t break_session_wire_write_all(int fd, const void *data, size_t size)
{
    const uint8_t *bytes = (const uint8_t *)data;
    size_t offset = 0u;
    while (offset < size) {
        ssize_t written = write(fd, bytes + offset, size - offset);
        if (written <= 0) return -1;
        offset += (size_t)written;
    }
    return (ssize_t)offset;
}

static ssize_t break_session_wire_read_all(int fd, void *data, size_t size)
{
    uint8_t *bytes = (uint8_t *)data;
    size_t offset = 0u;
    while (offset < size) {
        struct pollfd descriptor = {fd, POLLIN, 0};
        int ready = poll(&descriptor, 1u, 1000);
        ssize_t received;
        if (ready <= 0) return -1;
        received = read(fd, bytes + offset, size - offset);
        if (received <= 0) return -1;
        offset += (size_t)received;
    }
    return (ssize_t)offset;
}

TEST(break_session_wire_auth_reaches_handler_and_sends_response)
{
    BreakSessionConfig session_config = {0};
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_THREAD, 0, 4u,
                                             1000, 1000u, 10u, false};
    BreakSessionWireHandlerState handler_state = {0};
    BreakNetEnvelope auth = break_test_envelope(
        BREAK_NET_PROTOCOL_VERSION, BREAK_NET_MESSAGE_ID_AUTH, 0u, 1u,
        "auth", 4u);
    BreakNetEnvelope response = {0};
    uint8_t auth_wire[BREAK_NET_ENVELOPE_MAX_SIZE];
    uint8_t response_wire[BREAK_NET_ENVELOPE_MAX_SIZE];
    size_t auth_size = 0u;
    int client_fd = -1;
    SnowEndpoint *endpoint = NULL;
    SnowAcceptor *acceptor = NULL;
    BreakNetReactor *reactor = break_net_reactor_create(&reactor_config);
    BreakSessionManager *manager = break_session_manager_create(&session_config);
    size_t i;

    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(manager);
    ASSERT_EQ(SnowEndpointCreate(&endpoint), SNOW_OK);
    ASSERT_EQ(SnowEndpointSetHost(endpoint, "127.0.0.1"), SNOW_OK);
    ASSERT_EQ(SnowEndpointSetPort(endpoint, 0), SNOW_OK);
    ASSERT_EQ(SnowAcceptorCreate(endpoint, &acceptor), SNOW_OK);
    SnowEndpointDestroy(endpoint);
    endpoint = NULL;
    ASSERT_EQ(SnowAcceptorBind(acceptor, 1), SNOW_OK);
    {
        const SnowEndpoint *bound = SnowAcceptorEndpoint(acceptor);
        struct sockaddr_in address = {0};
        client_fd = socket(AF_INET, SOCK_STREAM, 0);
        ASSERT_TRUE(client_fd >= 0);
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons((uint16_t)SnowEndpointPort(bound));
        ASSERT_EQ(connect(client_fd, (const struct sockaddr *)&address,
                          sizeof(address)), 0);
    }
    ASSERT_TRUE(break_net_reactor_set_acceptor(reactor, acceptor));
    ASSERT_TRUE(break_session_manager_attach_reactor(manager, reactor));
    handler_state.reactor = reactor;
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_AUTH, break_session_wire_auth_handler,
        &handler_state));
    ASSERT_TRUE(break_net_reactor_start(reactor));
    ASSERT_EQ(break_net_envelope_encode(&auth, auth_wire, sizeof(auth_wire),
                                        &auth_size), BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(break_session_wire_write_all(client_fd, auth_wire, auth_size),
              (ssize_t)auth_size);

    for (i = 0u; i < 100u && handler_state.calls == 0u; ++i) {
        (void)break_session_manager_poll_adapter(manager, 8u);
        usleep(1000u);
    }
    ASSERT_EQ(handler_state.calls, 1u);
    ASSERT_EQ(handler_state.message_id, BREAK_NET_MESSAGE_ID_AUTH);
    ASSERT_EQ(handler_state.protocol_version, BREAK_NET_PROTOCOL_VERSION);
    ASSERT_EQ(handler_state.sequence, 1u);
    ASSERT_EQ(handler_state.payload_size, 4u);
    ASSERT_TRUE(memcmp(handler_state.payload, "auth", 4u) == 0);
    ASSERT_TRUE(handler_state.send_ok);
    ASSERT_EQ(break_session_manager_state(manager, handler_state.connection),
              BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(break_session_wire_read_all(client_fd, response_wire,
                                          BREAK_NET_ENVELOPE_HEADER_SIZE),
              (ssize_t)BREAK_NET_ENVELOPE_HEADER_SIZE);
    {
        uint32_t payload_size = (uint32_t)response_wire[14] |
            ((uint32_t)response_wire[15] << 8u) |
            ((uint32_t)response_wire[16] << 16u) |
            ((uint32_t)response_wire[17] << 24u);
        ASSERT_EQ(payload_size, 4u);
        ASSERT_EQ(break_session_wire_read_all(
                      client_fd, response_wire + BREAK_NET_ENVELOPE_HEADER_SIZE,
                      payload_size), (ssize_t)payload_size);
    }
    ASSERT_EQ(break_net_envelope_decode(response_wire,
                                        BREAK_NET_ENVELOPE_HEADER_SIZE + 4u,
                                        &response), BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(response.message_id, BREAK_NET_MESSAGE_ID_PING);
    ASSERT_EQ(response.protocol_version, BREAK_NET_PROTOCOL_VERSION);
    ASSERT_EQ(response.sequence, 1u);
    ASSERT_EQ(response.payload_size, 4u);
    ASSERT_TRUE(memcmp(response.payload, "pong", 4u) == 0);

    close(client_fd);
    {
        uint64_t deadline = 0u;
        bool saw_closed = false;
        BreakNetEvent stale_message = {0};
        BreakNetMessageView stale_view = {
            BREAK_NET_MESSAGE_ID_PING, BREAK_NET_PROTOCOL_VERSION, 2u,
            "stale", 5u, 0u
        };

        deadline = break_session_monotonic_us() + UINT64_C(2000000);
        while (break_session_monotonic_us() < deadline && !saw_closed) {
            (void)break_session_manager_poll_adapter(manager, 8u);
            saw_closed = break_session_manager_state(
                manager, handler_state.connection) == BREAK_SESSION_CLOSED;
            if (!saw_closed) usleep(1000u);
        }
        ASSERT_TRUE(saw_closed);
        stale_message.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
        stale_message.connection_key = handler_state.connection;
        ASSERT_EQ(break_net_message_copy(&stale_message.message, &stale_view),
                  BREAK_NET_MESSAGE_OK);
        ASSERT_FALSE(break_session_manager_apply_adapter_event(manager,
                                                                &stale_message));
        ASSERT_EQ(break_session_manager_last_result(manager),
                  BREAK_SESSION_APPLY_STALE);
        break_net_event_release(&stale_message);
    }
    ASSERT_TRUE(break_net_reactor_stop(reactor, 1000u));
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
    SnowAcceptorDestroy(acceptor);
}

TEST(break_session_registry_auth_versions_match_crypto_mode)
{
    const BreakNetMessageRegistry *registry = break_net_message_registry_default();
    const BreakNetMessageDefinition *auth = break_net_message_registry_lookup(
        registry, BREAK_NET_MESSAGE_ID_AUTH);
    const BreakNetMessageDefinition *challenge = break_net_message_registry_lookup(
        registry, BREAK_NET_MESSAGE_ID_CHALLENGE);

    ASSERT_NOT_NULL(auth);
    ASSERT_TRUE(break_net_message_definition_supports_version(auth, 1u));
#ifdef BREAK_ENABLE_CRYPTO
    ASSERT_TRUE(break_net_message_definition_supports_version(auth, 2u));
    ASSERT_NOT_NULL(challenge);
    ASSERT_EQ(challenge->payload_limit, 16u);
    ASSERT_TRUE(break_net_message_definition_supports_version(challenge, 1u));
#else
    ASSERT_FALSE(break_net_message_definition_supports_version(auth, 2u));
    ASSERT_TRUE(challenge == NULL);
#endif
}

TEST(break_session_registry_enroll_messages_match_crypto_mode)
{
    const BreakNetMessageRegistry *registry = break_net_message_registry_default();
    const BreakNetMessageDefinition *enroll = break_net_message_registry_lookup(
        registry, BREAK_NET_MESSAGE_ID_ENROLL);
    const BreakNetMessageDefinition *result = break_net_message_registry_lookup(
        registry, BREAK_NET_MESSAGE_ID_ENROLL_RESULT);

    ASSERT_EQ(BREAK_NET_MESSAGE_ID_ENROLL, 0x400eu);
    ASSERT_EQ(BREAK_NET_MESSAGE_ID_ENROLL_RESULT, 0x400fu);
    ASSERT_EQ(BREAK_NET_ENROLL_PAYLOAD, 16u);
    ASSERT_EQ(BREAK_NET_ENROLL_RESULT_PAYLOAD, 41u);
#ifdef BREAK_ENABLE_CRYPTO
    ASSERT_NOT_NULL(enroll);
    ASSERT_NOT_NULL(result);
    ASSERT_EQ(enroll->minimum_version, 1u);
    ASSERT_EQ(enroll->maximum_version, 1u);
    ASSERT_EQ(enroll->payload_limit, (size_t)BREAK_NET_ENROLL_PAYLOAD);
    ASSERT_EQ(enroll->phase, BREAK_NET_MESSAGE_PHASE_ANY);
    ASSERT_EQ(enroll->duplicate_policy, BREAK_NET_DUPLICATE_REJECT);
    ASSERT_EQ(result->minimum_version, 1u);
    ASSERT_EQ(result->maximum_version, 1u);
    ASSERT_EQ(result->payload_limit, (size_t)BREAK_NET_ENROLL_RESULT_PAYLOAD);
    ASSERT_EQ(result->phase, BREAK_NET_MESSAGE_PHASE_ANY);
    ASSERT_EQ(result->duplicate_policy, BREAK_NET_DUPLICATE_REJECT);
#else
    ASSERT_TRUE(enroll == NULL);
    ASSERT_TRUE(result == NULL);
#endif
}

TEST(break_session_registry_has_physics_sync_messages)
{
    const BreakNetMessageRegistry *registry = break_net_message_registry_default();
    const BreakNetMessageDefinition *report = break_net_message_registry_lookup(
        registry, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT);
    const BreakNetMessageDefinition *correction = break_net_message_registry_lookup(
        registry, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_CORRECTION);
    uint8_t payload[PHYSICS_SYNC_REPORT_BYTES + 1u];
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload)];
    BreakNetEnvelope env = {0};
    BreakNetEnvelope decoded = {0};
    size_t wire_size = 0u;

    ASSERT_EQ(BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, 0x4002u);
    ASSERT_EQ(BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_CORRECTION, 0x4003u);
    ASSERT_NOT_NULL(report);
    ASSERT_NOT_NULL(correction);
    ASSERT_EQ(report->minimum_version, 1u);
    ASSERT_EQ(report->maximum_version, 1u);
    ASSERT_EQ(report->payload_limit, (size_t)PHYSICS_SYNC_REPORT_BYTES);
    ASSERT_EQ(BREAK_NET_PHYSICS_SYNC_REPORT_PAYLOAD, PHYSICS_SYNC_REPORT_BYTES);
    ASSERT_EQ(report->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
    ASSERT_EQ(report->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    ASSERT_EQ(correction->minimum_version, 1u);
    ASSERT_EQ(correction->maximum_version, 1u);
    ASSERT_EQ(correction->payload_limit, (size_t)BREAK_NET_MAX_PAYLOAD_SIZE);
    ASSERT_EQ(correction->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
    ASSERT_EQ(correction->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
#ifdef BREAK_ENABLE_CRYPTO
    ASSERT_EQ(registry->count, 40u);
#else
    ASSERT_EQ(registry->count, 37u);
#endif
    {
        const BreakNetMessageDefinition *replication = break_net_message_registry_lookup(
            registry, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT);
        ASSERT_EQ(BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT, 0x4009u);
        ASSERT_NOT_NULL(replication);
        ASSERT_EQ(replication->minimum_version, 1u);
        ASSERT_EQ(replication->maximum_version, 1u);
        ASSERT_EQ(replication->payload_limit, (size_t)BREAK_NET_MAX_PAYLOAD_SIZE);
        ASSERT_EQ(replication->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(replication->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    }
    {
        const BreakNetMessageDefinition *delta = break_net_message_registry_lookup(
            registry, 0x400au);
        const BreakNetMessageDefinition *control = break_net_message_registry_lookup(
            registry, 0x400bu);
        ASSERT_NOT_NULL(delta);
        ASSERT_NOT_NULL(control);
        ASSERT_EQ(delta->minimum_version, 1u);
        ASSERT_EQ(delta->maximum_version, 1u);
        ASSERT_EQ(delta->payload_limit, (size_t)BREAK_NET_MAX_PAYLOAD_SIZE);
        ASSERT_EQ(delta->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(delta->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
        ASSERT_EQ(control->minimum_version, 1u);
        ASSERT_EQ(control->maximum_version, 2u);
        ASSERT_TRUE(break_net_message_definition_supports_version(control, 1u));
        ASSERT_TRUE(break_net_message_definition_supports_version(control, 2u));
        ASSERT_FALSE(break_net_message_definition_supports_version(control, 0u));
        ASSERT_FALSE(break_net_message_definition_supports_version(control, 3u));
        ASSERT_EQ(control->payload_limit, (size_t)BREAK_NET_MAX_PAYLOAD_SIZE);
        ASSERT_EQ(control->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(control->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    }
    {
        /* Prediction (network/break_prediction_wire.h): a client input batch
         * and a server snapshot. The limits are the largest messages the
         * decoders can accept, so the envelope refuses anything larger
         * before the decoder sees it. */
        const BreakNetMessageDefinition *inputs = break_net_message_registry_lookup(
            registry, BREAK_NET_MESSAGE_ID_PREDICTION_INPUT);
        const BreakNetMessageDefinition *snap = break_net_message_registry_lookup(
            registry, BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT);
        uint8_t big[BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_NET_PREDICTION_INPUT_MAX_PAYLOAD + 1u];
        uint8_t body[BREAK_NET_PREDICTION_INPUT_MAX_PAYLOAD + 1u];
        BreakNetEnvelope in_env = {0};
        size_t n = 0u;
        ASSERT_EQ(BREAK_NET_MESSAGE_ID_PREDICTION_INPUT, 0x400cu);
        ASSERT_EQ(BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT, 0x400du);
        ASSERT_NOT_NULL(inputs);
        ASSERT_NOT_NULL(snap);
        ASSERT_EQ(BREAK_NET_PREDICTION_INPUT_MAX_PAYLOAD,
                  (size_t)BREAK_PREDICTION_WIRE_MAX_INPUT_MESSAGE);
        ASSERT_EQ(BREAK_NET_PREDICTION_SNAPSHOT_MAX_PAYLOAD,
                  (size_t)BREAK_PREDICTION_WIRE_STEPPED_SNAPSHOT_SIZE(
                      BREAK_PREDICTION_MAX_STATE_BYTES));
        ASSERT_TRUE(BREAK_NET_PREDICTION_INPUT_MAX_PAYLOAD <= BREAK_NET_MAX_PAYLOAD_SIZE);
        ASSERT_TRUE(BREAK_NET_PREDICTION_SNAPSHOT_MAX_PAYLOAD <= BREAK_NET_MAX_PAYLOAD_SIZE);
        ASSERT_EQ(inputs->payload_limit, (size_t)BREAK_NET_PREDICTION_INPUT_MAX_PAYLOAD);
        ASSERT_EQ(snap->payload_limit, (size_t)BREAK_NET_PREDICTION_SNAPSHOT_MAX_PAYLOAD);
        ASSERT_EQ(inputs->minimum_version, 1u);
        ASSERT_EQ(inputs->maximum_version, 1u);
        ASSERT_EQ(snap->minimum_version, 1u);
        ASSERT_EQ(snap->maximum_version, 1u);
        ASSERT_EQ(inputs->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(snap->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        /* batches overlap and resend by design; the inbox de-duplicates */
        ASSERT_EQ(inputs->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
        ASSERT_EQ(snap->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
        memset(body, 0, sizeof body);
        in_env.protocol_version = BREAK_NET_PROTOCOL_VERSION;
        in_env.message_id = BREAK_NET_MESSAGE_ID_PREDICTION_INPUT;
        in_env.sequence = 1u;
        in_env.payload = body;
        in_env.payload_size = BREAK_NET_PREDICTION_INPUT_MAX_PAYLOAD;
        ASSERT_EQ(break_net_envelope_encode(&in_env, big, sizeof big, &n),
                  BREAK_NET_ENVELOPE_OK);
        in_env.payload_size = BREAK_NET_PREDICTION_INPUT_MAX_PAYLOAD + 1u;
        ASSERT_EQ(break_net_envelope_encode(&in_env, big, sizeof big, &n),
                  BREAK_NET_ENVELOPE_OVER_LIMIT);
    }
    {
        const BreakNetMessageDefinition *voice = break_net_message_registry_lookup(
            registry, BREAK_NET_MESSAGE_ID_CORE_VOICE);
        ASSERT_EQ(BREAK_NET_MESSAGE_ID_CORE_VOICE, 0x4006u);
        ASSERT_NOT_NULL(voice);
        ASSERT_EQ(voice->minimum_version, 1u);
        ASSERT_EQ(voice->maximum_version, 1u);
        ASSERT_EQ(voice->payload_limit, (size_t)BREAK_NET_CORE_VOICE_MAX_PAYLOAD);
        ASSERT_EQ(BREAK_NET_CORE_VOICE_MAX_PAYLOAD, BREAK_VOICE_MAX_DATAGRAM_SIZE);
        ASSERT_EQ(voice->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(voice->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    }
    {
        const BreakNetMessageDefinition *relay = break_net_message_registry_lookup(
            registry, BREAK_NET_MESSAGE_ID_CORE_VOICE_RELAY);
        ASSERT_EQ(BREAK_NET_MESSAGE_ID_CORE_VOICE_RELAY, 0x4007u);
        ASSERT_NOT_NULL(relay);
        ASSERT_EQ(relay->minimum_version, 1u);
        ASSERT_EQ(relay->maximum_version, 1u);
        ASSERT_EQ(relay->payload_limit, (size_t)BREAK_NET_CORE_VOICE_RELAY_MAX_PAYLOAD);
        ASSERT_EQ(BREAK_NET_CORE_VOICE_RELAY_MAX_PAYLOAD,
                  16u + BREAK_NET_CORE_VOICE_MAX_PAYLOAD);
        ASSERT_EQ(relay->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(relay->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    }
    {
        const BreakNetMessageDefinition *mute = break_net_message_registry_lookup(
            registry, BREAK_NET_MESSAGE_ID_CORE_VOICE_MUTE);
        ASSERT_EQ(BREAK_NET_MESSAGE_ID_CORE_VOICE_MUTE, 0x4008u);
        ASSERT_NOT_NULL(mute);
        ASSERT_EQ(mute->minimum_version, 1u);
        ASSERT_EQ(mute->maximum_version, 1u);
        ASSERT_EQ(mute->payload_limit, (size_t)BREAK_NET_CORE_VOICE_MUTE_PAYLOAD);
        ASSERT_EQ(BREAK_NET_CORE_VOICE_MUTE_PAYLOAD, 16u);
        ASSERT_EQ(mute->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(mute->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    }
    {
        const BreakNetMessageDefinition *probe = break_net_message_registry_lookup(
            registry, BREAK_NET_MESSAGE_ID_CLOCK_PROBE);
        ASSERT_EQ(BREAK_NET_MESSAGE_ID_CLOCK_PROBE, 0x4004u);
        ASSERT_NOT_NULL(probe);
        ASSERT_EQ(probe->minimum_version, 1u);
        ASSERT_EQ(probe->maximum_version, 1u);
        ASSERT_EQ(probe->payload_limit, (size_t)BREAK_NET_CLOCK_PROBE_PAYLOAD);
        ASSERT_EQ(BREAK_NET_CLOCK_PROBE_PAYLOAD, 32u);
        ASSERT_EQ(probe->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(probe->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    }
    {
        const BreakNetMessageDefinition *welcome = break_net_message_registry_lookup(
            registry, BREAK_NET_MESSAGE_ID_SESSION_WELCOME);
        ASSERT_EQ(BREAK_NET_MESSAGE_ID_SESSION_WELCOME, 0x4005u);
        ASSERT_NOT_NULL(welcome);
        ASSERT_EQ(welcome->minimum_version, 1u);
        ASSERT_EQ(welcome->maximum_version, 1u);
        ASSERT_EQ(welcome->payload_limit, (size_t)BREAK_NET_SESSION_WELCOME_PAYLOAD);
        ASSERT_EQ(BREAK_NET_SESSION_WELCOME_PAYLOAD, 16u);
        ASSERT_EQ(welcome->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(welcome->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    }

    memset(payload, 0x5a, sizeof(payload));
    env.protocol_version = 1u;
    env.message_id = BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT;
    env.sequence = 1u;
    env.payload = payload;
    env.payload_size = PHYSICS_SYNC_REPORT_BYTES;
    ASSERT_EQ(break_net_envelope_encode(&env, wire, sizeof(wire), &wire_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(wire_size, (size_t)(BREAK_NET_ENVELOPE_HEADER_SIZE + PHYSICS_SYNC_REPORT_BYTES));
    ASSERT_EQ(break_net_envelope_decode(wire, wire_size, &decoded), BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(decoded.message_id, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT);
    ASSERT_EQ(decoded.payload_size, (size_t)PHYSICS_SYNC_REPORT_BYTES);

    env.payload_size = PHYSICS_SYNC_REPORT_BYTES + 1u;
    ASSERT_EQ(break_net_envelope_encode(&env, wire, sizeof(wire), &wire_size),
              BREAK_NET_ENVELOPE_OVER_LIMIT);
}

#ifdef BREAK_ENABLE_CRYPTO
static bool g_clock_fails;
static u64 g_clock_now_us;
static bool break_test_session_clock(void *user, u64 *now_us)
{
    (void)user;
    if (g_clock_fails) return false;
    *now_us = g_clock_now_us;
    return true;
}

static bool break_test_authenticate_v1(BreakSessionManager *manager,
                                       BreakConnectionKey key)
{
    BreakNetEvent opened = {0};
    BreakNetEvent auth = {0};
    const unsigned char payload = 0x5au;
    BreakNetMessageView view = {BREAK_NET_MESSAGE_ID_AUTH, 1u, 1u,
                                &payload, sizeof(payload), 0u};
    bool ok;
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = key;
    if (!break_session_manager_apply_adapter_event(manager, &opened) ||
        !break_session_manager_set_message_handler(
            manager, BREAK_NET_MESSAGE_ID_AUTH, break_test_auth_handler, NULL)) {
        return false;
    }
    g_handler_result = true;
    auth.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    auth.connection_key = key;
    if (break_net_message_copy(&auth.message, &view) != BREAK_NET_MESSAGE_OK) {
        return false;
    }
    ok = break_session_manager_apply_adapter_event(manager, &auth);
    break_net_event_release(&auth);
    return ok && break_session_manager_state(manager, key) ==
                     BREAK_SESSION_AUTHENTICATED;
}

TEST(break_session_max_age_fails_closed_when_the_clock_fails)
{
    /* A failed clock read must not keep a session alive past max_age: at
     * expiry time it closes every authenticated session instead of skipping
     * them. States are collected first and asserted after the process-wide
     * test clock is restored, so a failure does not leak into later tests. */
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    bool authed = false;
    BreakSessionState within = BREAK_SESSION_CLOSED;
    BreakSessionState failed = BREAK_SESSION_AUTHENTICATED;

    ASSERT_NOT_NULL(manager);
    break_session_set_clock_for_test(break_test_session_clock, NULL);
    g_clock_fails = false;
    g_clock_now_us = UINT64_C(5000000);
    break_session_set_max_age(manager, 10u);
    authed = break_test_authenticate_v1(manager, 0x731u);
    /* a working clock within max_age keeps the session */
    g_clock_now_us = UINT64_C(6000000);
    (void)break_session_manager_poll(manager, 1u);
    within = break_session_manager_state(manager, 0x731u);
    /* the clock fails at expiry time: close rather than keep */
    g_clock_fails = true;
    (void)break_session_manager_poll(manager, 1u);
    failed = break_session_manager_state(manager, 0x731u);
    g_clock_fails = false;
    break_session_set_clock_for_test(NULL, NULL);
    break_session_manager_destroy(manager);
    ASSERT_TRUE(authed);
    ASSERT_EQ(within, BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(failed, BREAK_SESSION_CLOSING);
}

TEST(break_session_max_age_closes_a_session_authenticated_without_a_clock)
{
    /* The clock failed when the session authenticated: it has no start
     * time, so the first expiry pass closes it even though the clock works
     * again (a 0 start would otherwise let it live to now + max_age). */
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    bool authed = false;
    BreakSessionState state = BREAK_SESSION_AUTHENTICATED;

    ASSERT_NOT_NULL(manager);
    break_session_set_clock_for_test(break_test_session_clock, NULL);
    g_clock_fails = true;
    break_session_set_max_age(manager, 10u);
    authed = break_test_authenticate_v1(manager, 0x732u);
    g_clock_fails = false;
    g_clock_now_us = UINT64_C(1000);
    (void)break_session_manager_poll(manager, 1u);
    state = break_session_manager_state(manager, 0x732u);
    break_session_set_clock_for_test(NULL, NULL);
    break_session_manager_destroy(manager);
    ASSERT_TRUE(authed);
    ASSERT_EQ(state, BREAK_SESSION_CLOSING);
}

TEST(break_session_max_age_counts_from_authentication)
{
    /* With the injected clock: still open at exactly max_age, closed one
     * microsecond later. */
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    bool authed = false;
    BreakSessionState at_limit = BREAK_SESSION_CLOSED;
    BreakSessionState after = BREAK_SESSION_AUTHENTICATED;

    ASSERT_NOT_NULL(manager);
    break_session_set_clock_for_test(break_test_session_clock, NULL);
    g_clock_fails = false;
    g_clock_now_us = UINT64_C(2000000);
    break_session_set_max_age(manager, 1u);
    authed = break_test_authenticate_v1(manager, 0x733u);
    g_clock_now_us = UINT64_C(3000000);
    (void)break_session_manager_poll(manager, 1u);
    at_limit = break_session_manager_state(manager, 0x733u);
    g_clock_now_us = UINT64_C(3000001);
    (void)break_session_manager_poll(manager, 1u);
    after = break_session_manager_state(manager, 0x733u);
    break_session_set_clock_for_test(NULL, NULL);
    break_session_manager_destroy(manager);
    ASSERT_TRUE(authed);
    ASSERT_EQ(at_limit, BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(after, BREAK_SESSION_CLOSING);
}

TEST(break_session_max_age_expires_at_poll)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent opened = {0};
    BreakNetEvent auth = {0};
    const unsigned char payload = 0x5au;
    BreakNetMessageView view = {BREAK_NET_MESSAGE_ID_AUTH, 1u, 1u,
                                &payload, sizeof(payload), 0u};
    uint64_t deadline;

    ASSERT_NOT_NULL(manager);
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x701u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_AUTH, break_test_auth_handler, NULL));
    g_handler_result = true;
    auth.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    auth.connection_key = 0x701u;
    ASSERT_EQ(break_net_message_copy(&auth.message, &view), BREAK_NET_MESSAGE_OK);
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &auth));
    break_net_event_release(&auth);
    break_session_set_max_age(manager, 1u);
    ASSERT_EQ(break_session_manager_poll(manager, 1u), 0u);
    ASSERT_EQ(break_session_manager_state(manager, 0x701u),
              BREAK_SESSION_AUTHENTICATED);

    deadline = break_session_monotonic_us() + UINT64_C(3000000);
    while (break_session_monotonic_us() < deadline &&
           break_session_manager_state(manager, 0x701u) ==
               BREAK_SESSION_AUTHENTICATED) {
        (void)break_session_manager_poll(manager, 1u);
        usleep(1000u);
    }
    ASSERT_EQ(break_session_manager_state(manager, 0x701u), BREAK_SESSION_CLOSING);
    ASSERT_EQ(break_session_manager_poll(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_state(manager, 0x701u), BREAK_SESSION_CLOSED);
    break_session_manager_destroy(manager);
}

static const uint8_t break_session_auth_key_id[8] = {
    't', 'e', 's', 't', '-', 'k', '0', '1'
};
static const uint8_t break_session_auth_psk[32] = {
    0x00u, 0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u,
    0x88u, 0x99u, 0xaau, 0xbbu, 0xccu, 0xddu, 0xeeu, 0xffu,
    0x10u, 0x21u, 0x32u, 0x43u, 0x54u, 0x65u, 0x76u, 0x87u,
    0x98u, 0xa9u, 0xbau, 0xcbu, 0xdcu, 0xedu, 0xfeu, 0x0fu
};

typedef struct BreakSessionAuthKeys {
    bool allow_default;
} BreakSessionAuthKeys;

static bool break_session_auth_key(void *user, const u8 key_id[8], u8 out_psk[32])
{
    BreakSessionAuthKeys *keys = (BreakSessionAuthKeys *)user;
    static const u8 zero_id[8] = {0u};
    if (keys == NULL || key_id == NULL || out_psk == NULL) return false;
    if (memcmp(key_id, break_session_auth_key_id, 8u) != 0 &&
        !(keys->allow_default && memcmp(key_id, zero_id, 8u) == 0)) {
        return false;
    }
    memcpy(out_psk, break_session_auth_psk, 32u);
    return true;
}

typedef struct BreakSessionAuthFixture {
    BreakNetReactor *reactor;
    BreakSessionManager *manager;
    SnowAcceptor *acceptor;
    int fd;
    uint64_t key;
    uint8_t server_nonce[16];
    /* reactor, manager and acceptor belong to another fixture */
    bool borrowed;
    /* this fixture turned on the plaintext ENROLL override (its reactor has
     * no TLS); closing it turns the override off again */
    bool plaintext_enroll;
} BreakSessionAuthFixture;

static SnowAcceptor *break_session_auth_acceptor(void)
{
    SnowEndpoint *endpoint = NULL;
    SnowAcceptor *acceptor = NULL;
    if (SnowEndpointCreate(&endpoint) != SNOW_OK ||
        SnowEndpointSetHost(endpoint, "127.0.0.1") != SNOW_OK ||
        SnowEndpointSetPort(endpoint, 0) != SNOW_OK ||
        SnowAcceptorCreate(endpoint, &acceptor) != SNOW_OK) {
        SnowEndpointDestroy(endpoint);
        return NULL;
    }
    SnowEndpointDestroy(endpoint);
    if (SnowAcceptorBind(acceptor, 1) != SNOW_OK) {
        SnowAcceptorDestroy(acceptor);
        return NULL;
    }
    return acceptor;
}

static int break_session_auth_connect(SnowAcceptor *acceptor)
{
    const SnowEndpoint *bound = SnowAcceptorEndpoint(acceptor);
    struct sockaddr_in address = {0};
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((uint16_t)SnowEndpointPort(bound));
    if (connect(fd, (const struct sockaddr *)&address, sizeof(address)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void break_session_auth_pump(BreakSessionAuthFixture *fixture)
{
    BreakNetEvent event = {0};
    (void)break_net_reactor_step(fixture->reactor, 1);
    while (break_net_reactor_poll_event(fixture->reactor, &event) == BREAK_NET_EVENT_OK) {
        if (event.type == BREAK_NET_EVENT_CONNECTION_OPENED && fixture->key == 0u) {
            fixture->key = event.connection_key;
        }
        (void)break_session_manager_apply_adapter_event(fixture->manager, &event);
        break_net_event_release(&event);
    }
}

static bool break_session_auth_read(BreakSessionAuthFixture *fixture,
                                    uint8_t *wire, size_t size, uint64_t deadline)
{
    size_t received = 0u;
    while (received < size && break_session_monotonic_us() < deadline) {
        struct pollfd descriptor = {fixture->fd, POLLIN, 0};
        break_session_auth_pump(fixture);
        if (poll(&descriptor, 1u, 0) > 0 &&
            (descriptor.revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
            ssize_t chunk = read(fixture->fd, wire + received, size - received);
            if (chunk <= 0) break;
            received += (size_t)chunk;
        }
    }
    return received == size;
}

static void break_session_auth_fixture_close(BreakSessionAuthFixture *fixture)
{
    if (fixture->fd >= 0) {
        close(fixture->fd);
        fixture->fd = -1;
    }
    if (fixture->borrowed) {
        memset(fixture, 0, sizeof(*fixture));
        fixture->fd = -1;
        return;
    }
    if (fixture->reactor != NULL && fixture->manager != NULL) {
        uint64_t deadline = break_session_monotonic_us() + UINT64_C(2000000);
        while (break_session_monotonic_us() < deadline &&
               break_net_reactor_connection_identity_count_for_test(
                   fixture->reactor) != 0u) {
            break_session_auth_pump(fixture);
        }
        (void)break_session_manager_poll(fixture->manager, 64u);
    }
    if (fixture->reactor != NULL) {
        (void)break_net_reactor_stop(fixture->reactor, 1000u);
    }
    break_session_manager_destroy(fixture->manager);
    break_net_reactor_destroy(fixture->reactor);
    if (fixture->acceptor != NULL) SnowAcceptorDestroy(fixture->acceptor);
    if (fixture->plaintext_enroll) break_session_enroll_allow_plaintext_for_test(false);
    memset(fixture, 0, sizeof(*fixture));
    fixture->fd = -1;
}

/* Applied to the manager before the connection opens (session settings are
 * frozen once a session is bound). NULL for none. */
static const BreakSessionIdentityRateConfig *g_fixture_identity_rate;
static BreakEnroll *g_fixture_enroll;
static BreakNetDriveMode g_fixture_drive_mode = BREAK_NET_DRIVE_STEP;

static bool break_session_auth_fixture_open(BreakSessionAuthFixture *fixture)
{
    BreakNetReactorConfig reactor_config = {g_fixture_drive_mode, 0, 4u,
                                             1000, 1000u, 1u, false};
    BreakSessionConfig session_config = {0};
    uint8_t challenge_wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 16u];
    BreakNetEnvelope challenge = {0};
    uint64_t deadline;
    bool ok = false;

    memset(fixture, 0, sizeof(*fixture));
    fixture->fd = -1;
    fixture->acceptor = break_session_auth_acceptor();
    if (fixture->acceptor == NULL) goto cleanup;
    fixture->fd = break_session_auth_connect(fixture->acceptor);
    if (fixture->fd < 0) goto cleanup;
    fixture->reactor = break_net_reactor_create(&reactor_config);
    fixture->manager = break_session_manager_create(&session_config);
    if (fixture->reactor == NULL || fixture->manager == NULL) goto cleanup;
    if (g_fixture_identity_rate != NULL &&
        !break_session_manager_set_identity_rate(fixture->manager,
                                                 g_fixture_identity_rate)) {
        goto cleanup;
    }
    if (g_fixture_enroll != NULL &&
        !break_session_manager_set_enroll(fixture->manager, g_fixture_enroll)) {
        goto cleanup;
    }
    if (g_fixture_enroll != NULL) {
        break_session_enroll_allow_plaintext_for_test(true);
        fixture->plaintext_enroll = true;
    }
    if (!break_session_manager_attach_reactor(fixture->manager, fixture->reactor) ||
        !break_net_reactor_set_acceptor(fixture->reactor, fixture->acceptor) ||
        !break_net_reactor_start(fixture->reactor)) goto cleanup;
    deadline = break_session_monotonic_us() + UINT64_C(5000000);
    while (fixture->key == 0u && break_session_monotonic_us() < deadline) {
        break_session_auth_pump(fixture);
    }
    if (fixture->key == 0u ||
        !break_session_auth_read(fixture, challenge_wire, sizeof(challenge_wire),
                                 deadline) ||
        break_net_envelope_decode(challenge_wire, sizeof(challenge_wire),
                                  &challenge) != BREAK_NET_ENVELOPE_OK ||
        challenge.message_id != BREAK_NET_MESSAGE_ID_CHALLENGE ||
        challenge.protocol_version != 1u || challenge.sequence != 1u ||
        challenge.payload_size != 16u) goto cleanup;
    memcpy(fixture->server_nonce, challenge.payload, 16u);
    if (break_session_manager_state(fixture->manager, fixture->key) !=
        BREAK_SESSION_NEW) goto cleanup;
    ok = true;
cleanup:
    if (!ok) break_session_auth_fixture_close(fixture);
    return ok;
}

static bool break_session_auth_make_v2_with(const BreakSessionAuthFixture *fixture,
                                            const uint8_t key_id[8],
                                            const uint8_t psk[32],
                                            const uint8_t client_nonce[16],
                                            uint8_t *wire, size_t *wire_size)
{
    uint8_t payload[56];
    uint8_t context[40];
    BreakNetEnvelope auth;
    memcpy(payload, key_id, 8u);
    memcpy(payload + 8u, client_nonce, 16u);
    memcpy(context, "BRKAUTH2", 8u);
    memcpy(context + 8u, fixture->server_nonce, 16u);
    memcpy(context + 24u, client_nonce, 16u);
    if (!break_crypto_hmac_sha256(psk, 32u, context, sizeof(context), payload + 24u)) {
        return false;
    }
    auth = break_test_envelope(2u, BREAK_NET_MESSAGE_ID_AUTH, 0u, 1u,
                               payload, sizeof(payload));
    return break_net_envelope_encode(&auth, wire,
                                     BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload),
                                     wire_size) == BREAK_NET_ENVELOPE_OK;
}

static bool break_session_auth_make_v2(const BreakSessionAuthFixture *fixture,
                                       const uint8_t key_id[8],
                                       const uint8_t client_nonce[16],
                                       uint8_t *wire, size_t *wire_size)
{
    return break_session_auth_make_v2_with(fixture, key_id, break_session_auth_psk,
                                           client_nonce, wire, wire_size);
}

/* Connects a second socket to first's acceptor; second shares first's
 * reactor and manager (borrowed, so closing second only closes its socket).
 * Pumps until the new connection's CONNECTION_OPENED and reads its CHALLENGE. */
static bool break_session_auth_fixture_open_second(BreakSessionAuthFixture *first,
                                                   BreakSessionAuthFixture *second)
{
    uint8_t challenge_wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 16u];
    BreakNetEnvelope challenge = {0};
    uint64_t deadline;
    bool ok = false;

    memset(second, 0, sizeof(*second));
    second->fd = -1;
    second->borrowed = true;
    if (first->reactor == NULL || first->manager == NULL) goto cleanup;
    second->reactor = first->reactor;
    second->manager = first->manager;
    second->acceptor = first->acceptor;
    second->fd = break_session_auth_connect(first->acceptor);
    if (second->fd < 0) goto cleanup;
    deadline = break_session_monotonic_us() + UINT64_C(5000000);
    while (second->key == 0u && break_session_monotonic_us() < deadline) {
        break_session_auth_pump(second);
    }
    if (second->key == 0u || second->key == first->key ||
        !break_session_auth_read(second, challenge_wire, sizeof(challenge_wire),
                                 deadline) ||
        break_net_envelope_decode(challenge_wire, sizeof(challenge_wire),
                                  &challenge) != BREAK_NET_ENVELOPE_OK ||
        challenge.message_id != BREAK_NET_MESSAGE_ID_CHALLENGE ||
        challenge.payload_size != 16u) goto cleanup;
    memcpy(second->server_nonce, challenge.payload, 16u);
    if (break_session_manager_state(second->manager, second->key) !=
        BREAK_SESSION_NEW) goto cleanup;
    ok = true;
cleanup:
    if (!ok) break_session_auth_fixture_close(second);
    return ok;
}

static bool break_session_auth_wait_terminal(BreakSessionAuthFixture *fixture)
{
    uint64_t deadline = break_session_monotonic_us() + UINT64_C(5000000);
    while (break_session_monotonic_us() < deadline) {
        BreakSessionState state = break_session_manager_state(fixture->manager,
                                                               fixture->key);
        if (state == BREAK_SESSION_AUTHENTICATED || state == BREAK_SESSION_CLOSING ||
            state == BREAK_SESSION_CLOSED) return true;
        break_session_auth_pump(fixture);
    }
    return false;
}

TEST(break_session_auth_v2_loopback_authenticates)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture fixture;
    uint8_t client_nonce[16];
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 56u];
    size_t wire_size = 0u;
    size_t i;

    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    ASSERT_TRUE(break_session_auth_fixture_open(&fixture));
    for (i = 0u; i < sizeof(client_nonce); ++i) client_nonce[i] = (uint8_t)(i + 1u);
    ASSERT_TRUE(break_session_auth_make_v2(&fixture, break_session_auth_key_id,
                                           client_nonce, wire, &wire_size));
    ASSERT_EQ(wire_size, sizeof(wire));
    ASSERT_EQ(break_session_wire_write_all(fixture.fd, wire, wire_size),
              (ssize_t)wire_size);
    ASSERT_TRUE(break_session_auth_wait_terminal(&fixture));
    ASSERT_EQ(break_session_manager_state(fixture.manager, fixture.key),
              BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(break_session_manager_auth_method(fixture.manager, fixture.key),
              BREAK_SESSION_AUTH_V2);
    break_session_auth_fixture_close(&fixture);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
}

TEST(break_session_auth_v2_tampered_tag_closes)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture fixture;
    uint8_t client_nonce[16] = {0x31u};
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 56u];
    size_t wire_size = 0u;

    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    ASSERT_TRUE(break_session_auth_fixture_open(&fixture));
    ASSERT_TRUE(break_session_auth_make_v2(&fixture, break_session_auth_key_id,
                                           client_nonce, wire, &wire_size));
    wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 24u] ^= 0x80u;
    ASSERT_EQ(break_session_wire_write_all(fixture.fd, wire, wire_size),
              (ssize_t)wire_size);
    ASSERT_TRUE(break_session_auth_wait_terminal(&fixture));
    ASSERT_EQ(break_session_manager_state(fixture.manager, fixture.key),
              BREAK_SESSION_CLOSING);
    ASSERT_EQ(break_session_manager_poll(fixture.manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_state(fixture.manager, fixture.key),
              BREAK_SESSION_CLOSED);
    break_session_auth_fixture_close(&fixture);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
}

TEST(break_session_auth_v2_unknown_key_closes)
{
    static const uint8_t unknown_id[8] = {'n', 'o', 's', 'u', 'c', 'h', 'k', 'e'};
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture fixture;
    uint8_t client_nonce[16] = {0x42u};
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 56u];
    size_t wire_size = 0u;

    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    ASSERT_TRUE(break_session_auth_fixture_open(&fixture));
    ASSERT_TRUE(break_session_auth_make_v2(&fixture, unknown_id, client_nonce,
                                           wire, &wire_size));
    ASSERT_EQ(break_session_wire_write_all(fixture.fd, wire, wire_size),
              (ssize_t)wire_size);
    ASSERT_TRUE(break_session_auth_wait_terminal(&fixture));
    ASSERT_EQ(break_session_manager_state(fixture.manager, fixture.key),
              BREAK_SESSION_CLOSING);
    break_session_auth_fixture_close(&fixture);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
}

TEST(break_session_auth_configured_rejects_v1)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture fixture;
    BreakNetEnvelope auth = break_test_envelope(1u, BREAK_NET_MESSAGE_ID_AUTH,
                                                0u, 1u, "plain", 5u);
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 5u];
    size_t wire_size = 0u;

    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    ASSERT_TRUE(break_session_auth_fixture_open(&fixture));
    g_handler_result = true;
    g_auth_dispatches = 0u;
    ASSERT_TRUE(break_session_manager_set_message_handler(
        fixture.manager, BREAK_NET_MESSAGE_ID_AUTH, break_test_auth_handler, NULL));
    ASSERT_EQ(break_net_envelope_encode(&auth, wire, sizeof(wire), &wire_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(break_session_wire_write_all(fixture.fd, wire, wire_size),
              (ssize_t)wire_size);
    ASSERT_TRUE(break_session_auth_wait_terminal(&fixture));
    ASSERT_EQ(break_session_manager_state(fixture.manager, fixture.key),
              BREAK_SESSION_CLOSING);
    ASSERT_EQ(g_auth_dispatches, 0u);
    break_session_auth_fixture_close(&fixture);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
}

TEST(break_session_auth_v2_replay_on_new_connection_closes)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture first;
    BreakSessionAuthFixture second;
    uint8_t client_nonce[16] = {0x73u};
    uint8_t first_nonce[16];
    uint8_t replay[BREAK_NET_ENVELOPE_HEADER_SIZE + 56u];
    size_t replay_size = 0u;

    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    ASSERT_TRUE(break_session_auth_fixture_open(&first));
    ASSERT_TRUE(break_session_auth_make_v2(&first, break_session_auth_key_id,
                                           client_nonce, replay, &replay_size));
    ASSERT_EQ(break_session_wire_write_all(first.fd, replay, replay_size),
              (ssize_t)replay_size);
    ASSERT_TRUE(break_session_auth_wait_terminal(&first));
    ASSERT_EQ(break_session_manager_state(first.manager, first.key),
              BREAK_SESSION_AUTHENTICATED);
    memcpy(first_nonce, first.server_nonce, sizeof(first_nonce));
    break_session_auth_fixture_close(&first);

    ASSERT_TRUE(break_session_auth_fixture_open(&second));
    ASSERT_TRUE(memcmp(first_nonce, second.server_nonce, 16u) != 0);
    ASSERT_EQ(break_session_wire_write_all(second.fd, replay, replay_size),
              (ssize_t)replay_size);
    ASSERT_TRUE(break_session_auth_wait_terminal(&second));
    ASSERT_EQ(break_session_manager_state(second.manager, second.key),
              BREAK_SESSION_CLOSING);
    break_session_auth_fixture_close(&second);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
}

/* Sends AUTH v2 for key_id on an open fixture and returns the state it
 * settles in (UNKNOWN if it never settles or the send fails). */
static BreakSessionState break_session_auth_send_v2(BreakSessionAuthFixture *fixture,
                                                    const uint8_t key_id[8],
                                                    uint8_t nonce_seed)
{
    uint8_t client_nonce[16];
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 56u];
    size_t wire_size = 0u;
    size_t i;
    for (i = 0u; i < sizeof(client_nonce); ++i) {
        client_nonce[i] = (uint8_t)(nonce_seed + i);
    }
    if (!break_session_auth_make_v2(fixture, key_id, client_nonce, wire,
                                    &wire_size) ||
        break_session_wire_write_all(fixture->fd, wire, wire_size) !=
            (ssize_t)wire_size ||
        !break_session_auth_wait_terminal(fixture)) {
        return BREAK_SESSION_UNKNOWN;
    }
    return break_session_manager_state(fixture->manager, fixture->key);
}

TEST(break_session_close_key_id_closes_only_that_identity)
{
    /* Two live identities on one manager: closing one key_id leaves the
     * other session alone, and a session already CLOSING is not counted. */
    BreakSessionAuthKeys keys = {true};
    BreakSessionAuthFixture a;
    BreakSessionAuthFixture b;
    static const uint8_t zero_key_id[8] = {0u};
    BreakSessionState a_auth = BREAK_SESSION_UNKNOWN;
    BreakSessionState b_auth = BREAK_SESSION_UNKNOWN;
    BreakSessionState a_after = BREAK_SESSION_UNKNOWN;
    BreakSessionState b_after = BREAK_SESSION_UNKNOWN;
    size_t first_call = 99u;
    size_t second_call = 99u;
    size_t null_manager = 99u;
    size_t null_id = 99u;
    size_t already_closing = 99u;
    bool auth_set;
    bool a_ok = false;
    bool b_ok = false;
    bool b_closed = false;

    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    a.fd = -1;
    b.fd = -1;
    auth_set = break_session_set_auth(break_session_auth_key, &keys);
    if (auth_set) {
        a_ok = break_session_auth_fixture_open(&a);
        if (a_ok) b_ok = break_session_auth_fixture_open_second(&a, &b);
        if (a_ok && b_ok) {
            a_auth = break_session_auth_send_v2(&a, break_session_auth_key_id, 0x10u);
            b_auth = break_session_auth_send_v2(&b, zero_key_id, 0x50u);
            first_call = break_session_manager_close_key_id(
                a.manager, break_session_auth_key_id);
            a_after = break_session_manager_state(a.manager, a.key);
            b_after = break_session_manager_state(a.manager, b.key);
            second_call = break_session_manager_close_key_id(
                a.manager, break_session_auth_key_id);
            null_manager = break_session_manager_close_key_id(
                NULL, break_session_auth_key_id);
            null_id = break_session_manager_close_key_id(a.manager, NULL);
            b_closed = break_session_manager_close(a.manager, b.key, 0u);
            already_closing = break_session_manager_close_key_id(a.manager,
                                                                 zero_key_id);
        }
        break_session_auth_fixture_close(&b);
        break_session_auth_fixture_close(&a);
        (void)break_session_set_auth(NULL, NULL);
    }
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(a_ok);
    ASSERT_TRUE(b_ok);
    ASSERT_EQ(a_auth, BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(b_auth, BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(first_call, 1u);
    ASSERT_EQ(a_after, BREAK_SESSION_CLOSING);
    ASSERT_EQ(b_after, BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(second_call, 0u);
    ASSERT_EQ(null_manager, 0u);
    ASSERT_EQ(null_id, 0u);
    ASSERT_TRUE(b_closed);
    ASSERT_EQ(already_closing, 0u);
}

TEST(break_session_close_key_id_skips_sessions_without_a_key_id)
{
    /* A v1-authenticated session has no AUTH v2 key_id; its zeroed key_id
     * bytes must not match a revoked all-zero id. */
    static const uint8_t zero_key_id[8] = {0u};
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    bool authed;
    size_t closed;
    BreakSessionState state;

    ASSERT_NOT_NULL(manager);
    authed = break_test_authenticate_v1(manager, 0x740u);
    closed = break_session_manager_close_key_id(manager, zero_key_id);
    state = break_session_manager_state(manager, 0x740u);
    break_session_manager_destroy(manager);
    ASSERT_TRUE(authed);
    ASSERT_EQ(closed, 0u);
    ASSERT_EQ(state, BREAK_SESSION_AUTHENTICATED);
}

static bool break_session_bytes_are(const uint8_t *bytes, uint8_t value, size_t n)
{
    size_t i;
    for (i = 0u; i < n; ++i) {
        if (bytes[i] != value) return false;
    }
    return true;
}

TEST(break_session_key_id_reports_the_authenticated_key)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture fixture;
    BreakSessionState auth_state = BREAK_SESSION_UNKNOWN;
    uint8_t out[8];
    uint8_t closed_out[8];
    bool auth_set;
    bool opened = false;
    bool reported = false;
    bool closed = false;
    bool reported_after_close = true;

    memset(&fixture, 0, sizeof(fixture));
    fixture.fd = -1;
    memset(out, 0xAA, sizeof(out));
    memset(closed_out, 0xAA, sizeof(closed_out));
    auth_set = break_session_set_auth(break_session_auth_key, &keys);
    if (auth_set) {
        opened = break_session_auth_fixture_open(&fixture);
        if (opened) {
            auth_state = break_session_auth_send_v2(&fixture, break_session_auth_key_id,
                                                    0x20u);
            reported = break_session_manager_key_id(fixture.manager, fixture.key, out);
            closed = break_session_manager_close(fixture.manager, fixture.key, 0u);
            reported_after_close = break_session_manager_key_id(fixture.manager,
                                                                fixture.key, closed_out);
        }
        break_session_auth_fixture_close(&fixture);
        (void)break_session_set_auth(NULL, NULL);
    }
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(opened);
    ASSERT_EQ(auth_state, BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(reported);
    ASSERT_TRUE(memcmp(out, break_session_auth_key_id, sizeof(out)) == 0);
    ASSERT_TRUE(closed);
    ASSERT_FALSE(reported_after_close);
    ASSERT_TRUE(break_session_bytes_are(closed_out, 0u, sizeof(closed_out)));
}

TEST(break_session_key_id_is_false_before_auth_and_for_unknown_connections)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent opened = {0};
    uint8_t new_out[8];
    uint8_t unknown_out[8];
    uint8_t null_manager_out[8];
    uint8_t v1_out[8];
    bool opened_ok = false;
    bool v1_authed = false;
    bool new_reported = true;
    bool unknown_reported = true;
    bool null_manager_reported = true;
    bool null_out_reported = true;
    bool v1_reported = true;
    BreakSessionState new_state = BREAK_SESSION_UNKNOWN;
    BreakSessionState v1_state = BREAK_SESSION_UNKNOWN;

    memset(new_out, 0xAA, sizeof(new_out));
    memset(unknown_out, 0xAA, sizeof(unknown_out));
    memset(null_manager_out, 0xAA, sizeof(null_manager_out));
    memset(v1_out, 0xAA, sizeof(v1_out));
    if (manager != NULL) {
        opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
        opened.connection_key = 0x750u;
        opened_ok = break_session_manager_apply_adapter_event(manager, &opened);
        new_state = break_session_manager_state(manager, 0x750u);
        new_reported = break_session_manager_key_id(manager, 0x750u, new_out);
        unknown_reported = break_session_manager_key_id(manager, 0x7ffu, unknown_out);
        null_out_reported = break_session_manager_key_id(manager, 0x750u, NULL);
        v1_authed = break_test_authenticate_v1(manager, 0x751u);
        v1_state = break_session_manager_state(manager, 0x751u);
        v1_reported = break_session_manager_key_id(manager, 0x751u, v1_out);
        break_session_manager_destroy(manager);
    }
    null_manager_reported = break_session_manager_key_id(NULL, 0x750u, null_manager_out);
    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(opened_ok);
    ASSERT_EQ(new_state, BREAK_SESSION_NEW);
    ASSERT_FALSE(new_reported);
    ASSERT_TRUE(break_session_bytes_are(new_out, 0u, sizeof(new_out)));
    ASSERT_FALSE(unknown_reported);
    ASSERT_TRUE(break_session_bytes_are(unknown_out, 0u, sizeof(unknown_out)));
    ASSERT_FALSE(null_out_reported);
    ASSERT_FALSE(null_manager_reported);
    ASSERT_TRUE(break_session_bytes_are(null_manager_out, 0u, sizeof(null_manager_out)));
    ASSERT_TRUE(v1_authed);
    ASSERT_EQ(v1_state, BREAK_SESSION_AUTHENTICATED);
    ASSERT_FALSE(v1_reported);
    ASSERT_TRUE(break_session_bytes_are(v1_out, 0u, sizeof(v1_out)));
}

TEST(break_session_key_id_is_false_after_revocation)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture fixture;
    BreakSessionState auth_state = BREAK_SESSION_UNKNOWN;
    BreakSessionState revoked_state = BREAK_SESSION_UNKNOWN;
    uint8_t before[8];
    uint8_t after[8];
    size_t revoked = 0u;
    bool auth_set;
    bool opened = false;
    bool reported_before = false;
    bool reported_after = true;

    memset(&fixture, 0, sizeof(fixture));
    fixture.fd = -1;
    memset(before, 0xAA, sizeof(before));
    memset(after, 0xAA, sizeof(after));
    auth_set = break_session_set_auth(break_session_auth_key, &keys);
    if (auth_set) {
        opened = break_session_auth_fixture_open(&fixture);
        if (opened) {
            auth_state = break_session_auth_send_v2(&fixture, break_session_auth_key_id,
                                                    0x30u);
            reported_before = break_session_manager_key_id(fixture.manager, fixture.key,
                                                           before);
            revoked = break_session_manager_close_key_id(fixture.manager,
                                                         break_session_auth_key_id);
            revoked_state = break_session_manager_state(fixture.manager, fixture.key);
            reported_after = break_session_manager_key_id(fixture.manager, fixture.key,
                                                          after);
        }
        break_session_auth_fixture_close(&fixture);
        (void)break_session_set_auth(NULL, NULL);
    }
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(opened);
    ASSERT_EQ(auth_state, BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(reported_before);
    ASSERT_TRUE(memcmp(before, break_session_auth_key_id, sizeof(before)) == 0);
    ASSERT_EQ(revoked, 1u);
    ASSERT_EQ(revoked_state, BREAK_SESSION_CLOSING);
    ASSERT_FALSE(reported_after);
    ASSERT_TRUE(break_session_bytes_are(after, 0u, sizeof(after)));
}

typedef struct BreakSessionRevokeLog {
    BreakSessionManager *manager;
    size_t calls;
    size_t closed;
} BreakSessionRevokeLog;

static void break_session_revoked_close(void *user, const u8 key_id[8])
{
    BreakSessionRevokeLog *log = (BreakSessionRevokeLog *)user;
    ++log->calls;
    log->closed += break_session_manager_close_key_id(log->manager, key_id);
}

static bool break_session_write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    size_t len = strlen(text);
    size_t n;
    if (f == NULL) return false;
    n = fwrite(text, 1u, len, f);
    return fclose(f) == 0 && n == len;
}

TEST(break_session_keyring_reload_revokes_live_sessions)
{
    /* A keyring reload that drops the test key closes the live session of
     * that key through the revoked callback, and the key no longer
     * authenticates a new connection. */
    static const char with_key[] =
        "746573742d6b3031 "
        "00112233445566778899aabbccddeeff102132435465768798a9bacbdcedfe0f\n";
    static const char without_key[] =
        "0102030405060708 "
        "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100\n";
    char path[256];
    BreakKeyring *ring = break_keyring_create(4u);
    BreakSessionAuthFixture first;
    BreakSessionAuthFixture second;
    BreakSessionRevokeLog log = {NULL, 0u, 0u};
    BreakKeyringLoadResult initial = BREAK_KEYRING_LOAD_UNREADABLE;
    BreakKeyringLoadResult reload = BREAK_KEYRING_LOAD_UNREADABLE;
    BreakSessionState first_auth = BREAK_SESSION_UNKNOWN;
    BreakSessionState first_after = BREAK_SESSION_UNKNOWN;
    BreakSessionState second_auth = BREAK_SESSION_UNKNOWN;
    bool written = false;
    bool rewritten = false;
    bool auth_set = false;
    bool auth_cleared = false;
    bool first_ok = false;
    bool second_ok = false;

    memset(&first, 0, sizeof(first));
    memset(&second, 0, sizeof(second));
    first.fd = -1;
    second.fd = -1;
    test_tmp(path, sizeof(path), "session_keyring_reload.txt");
    if (ring != NULL) {
        written = break_session_write_text(path, with_key);
        if (written) initial = break_keyring_load_file(ring, path, NULL, NULL);
    }
    if (initial == BREAK_KEYRING_LOAD_OK) {
        auth_set = break_session_set_auth(break_keyring_resolve, ring);
    }
    if (auth_set) {
        first_ok = break_session_auth_fixture_open(&first);
        if (first_ok) {
            log.manager = first.manager;
            first_auth = break_session_auth_send_v2(&first, break_session_auth_key_id,
                                                    0x20u);
            rewritten = break_session_write_text(path, without_key);
            if (rewritten) {
                reload = break_keyring_load_file(ring, path, break_session_revoked_close,
                                                 &log);
            }
            first_after = break_session_manager_state(first.manager, first.key);
            second_ok = break_session_auth_fixture_open_second(&first, &second);
            if (second_ok) {
                second_auth = break_session_auth_send_v2(
                    &second, break_session_auth_key_id, 0x60u);
            }
        }
        break_session_auth_fixture_close(&second);
        break_session_auth_fixture_close(&first);
        auth_cleared = break_session_set_auth(NULL, NULL);
    }
    remove(path);
    if (!auth_set || auth_cleared) {
        break_keyring_destroy(ring);
    }
    /* else the ring is still installed as the process-wide auth user, so it
     * is leaked on purpose: freeing it would leave later tests resolving
     * through freed memory. */
    ASSERT_NOT_NULL(ring);
    ASSERT_TRUE(written);
    ASSERT_EQ(initial, BREAK_KEYRING_LOAD_OK);
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(auth_cleared);
    ASSERT_TRUE(first_ok);
    ASSERT_EQ(first_auth, BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(rewritten);
    ASSERT_EQ(reload, BREAK_KEYRING_LOAD_OK);
    ASSERT_EQ(log.calls, 1u);
    ASSERT_EQ(log.closed, 1u);
    ASSERT_EQ(first_after, BREAK_SESSION_CLOSING);
    ASSERT_TRUE(second_ok);
    ASSERT_EQ(second_auth, BREAK_SESSION_CLOSING);
}

static const uint8_t break_session_enroll_code[16] = {
    0xc0u, 0xd1u, 0xe2u, 0xf3u, 0x04u, 0x15u, 0x26u, 0x37u,
    0x48u, 0x59u, 0x6au, 0x7bu, 0x8cu, 0x9du, 0xaeu, 0xbfu
};

static u64 break_session_enroll_clock(void *user)
{
    (void)user;
    return 1000u;
}

/* Writes one ENROLL envelope (sequence seq) on fixture's socket and pumps
 * until the manager has applied it; returns the manager's result for it
 * (UNKNOWN if it never arrived). */
static BreakSessionApplyResult break_session_enroll_write(BreakSessionAuthFixture *fixture,
                                                          const uint8_t code[16],
                                                          uint32_t seq)
{
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_NET_ENROLL_PAYLOAD];
    size_t wire_size = 0u;
    BreakNetEnvelope enroll = break_test_envelope(1u, BREAK_NET_MESSAGE_ID_ENROLL, 0u,
                                                  seq, code, BREAK_NET_ENROLL_PAYLOAD);
    BreakSessionApplyResult result = BREAK_SESSION_APPLY_UNKNOWN;
    bool applied = false;
    uint64_t deadline;
    if (break_net_envelope_encode(&enroll, wire, sizeof(wire), &wire_size) !=
            BREAK_NET_ENVELOPE_OK ||
        break_session_wire_write_all(fixture->fd, wire, wire_size) !=
            (ssize_t)wire_size) {
        return result;
    }
    deadline = break_session_monotonic_us() + UINT64_C(5000000);
    while (!applied && break_session_monotonic_us() < deadline) {
        BreakNetEvent event = {0};
        (void)break_net_reactor_step(fixture->reactor, 1);
        while (break_net_reactor_poll_event(fixture->reactor, &event) ==
               BREAK_NET_EVENT_OK) {
            bool is_enroll = event.type == BREAK_NET_EVENT_MESSAGE_RECEIVED &&
                             event.connection_key == fixture->key &&
                             event.message.message_id == BREAK_NET_MESSAGE_ID_ENROLL;
            (void)break_session_manager_apply_adapter_event(fixture->manager, &event);
            if (is_enroll && !applied) {
                result = break_session_manager_last_result(fixture->manager);
                applied = true;
            }
            break_net_event_release(&event);
        }
    }
    return result;
}

/* Pumps until the server closes fixture's socket (EOF); false on timeout
 * or if bytes arrive first. */
static bool break_session_enroll_wait_eof(BreakSessionAuthFixture *fixture)
{
    uint8_t scratch[16];
    uint64_t deadline = break_session_monotonic_us() + UINT64_C(5000000);
    while (break_session_monotonic_us() < deadline) {
        struct pollfd descriptor = {fixture->fd, POLLIN, 0};
        break_session_auth_pump(fixture);
        if (poll(&descriptor, 1u, 0) > 0 &&
            (descriptor.revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
            return read(fixture->fd, scratch, sizeof(scratch)) == 0;
        }
    }
    return false;
}

typedef struct BreakSessionEnrollReply {
    bool received;
    uint16_t message_id;
    uint16_t protocol_version;
    size_t size;
    uint8_t payload[BREAK_NET_ENROLL_RESULT_PAYLOAD];
} BreakSessionEnrollReply;

static void break_session_enroll_read_reply(BreakSessionAuthFixture *fixture,
                                            BreakSessionEnrollReply *reply)
{
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_NET_ENROLL_RESULT_PAYLOAD];
    BreakNetEnvelope envelope = {0};
    memset(reply, 0, sizeof(*reply));
    if (!break_session_auth_read(fixture, wire, sizeof(wire),
                                 break_session_monotonic_us() + UINT64_C(5000000)) ||
        break_net_envelope_decode(wire, sizeof(wire), &envelope) !=
            BREAK_NET_ENVELOPE_OK) {
        return;
    }
    reply->received = true;
    reply->message_id = envelope.message_id;
    reply->protocol_version = envelope.protocol_version;
    reply->size = envelope.payload_size;
    if (envelope.payload_size == sizeof(reply->payload)) {
        memcpy(reply->payload, envelope.payload, sizeof(reply->payload));
    }
}

/* Bytes the server sends on fixture's socket within window_us. */
static size_t break_session_enroll_unsolicited_bytes(BreakSessionAuthFixture *fixture,
                                                     uint64_t window_us)
{
    uint8_t scratch[128];
    size_t received = 0u;
    uint64_t deadline = break_session_monotonic_us() + window_us;
    while (break_session_monotonic_us() < deadline) {
        struct pollfd descriptor = {fixture->fd, POLLIN, 0};
        break_session_auth_pump(fixture);
        if (poll(&descriptor, 1u, 0) > 0 && (descriptor.revents & POLLIN) != 0) {
            ssize_t chunk = read(fixture->fd, scratch, sizeof(scratch));
            if (chunk <= 0) break;
            received += (size_t)chunk;
        }
    }
    return received;
}

static bool break_session_bytes_zero(const uint8_t *bytes, size_t size)
{
    uint8_t any = 0u;
    size_t i;
    for (i = 0u; i < size; ++i) any |= bytes[i];
    return any == 0u;
}

TEST(break_session_enroll_without_table_closes_without_reply)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture fixture;
    BreakSessionApplyResult result = BREAK_SESSION_APPLY_UNKNOWN;
    BreakSessionState state = BREAK_SESSION_UNKNOWN;
    size_t unsolicited = 99u;
    bool auth_set;
    bool opened = false;

    memset(&fixture, 0, sizeof(fixture));
    fixture.fd = -1;
    auth_set = break_session_set_auth(break_session_auth_key, &keys);
    if (auth_set) {
        opened = break_session_auth_fixture_open(&fixture);
        if (opened) {
            result = break_session_enroll_write(&fixture, break_session_enroll_code, 1u);
            state = break_session_manager_state(fixture.manager, fixture.key);
            unsolicited = break_session_enroll_unsolicited_bytes(&fixture,
                                                                 UINT64_C(200000));
        }
        break_session_auth_fixture_close(&fixture);
        (void)break_session_set_auth(NULL, NULL);
    }
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(opened);
    ASSERT_EQ(result, BREAK_SESSION_APPLY_INVALID);
    ASSERT_EQ(state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(unsolicited, 0u);
}

TEST(break_session_enroll_issues_a_key_that_authenticates_once)
{
    /* anchor stays NEW for the whole test so each later connection gets a
     * fresh key; a reused key is covered by
     * break_session_enroll_reply_never_reaches_a_connection_that_reused_the_key. */
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = ring != NULL
        ? break_enroll_create(ring, 4u, break_session_enroll_clock, NULL) : NULL;
    BreakSessionAuthFixture anchor;
    BreakSessionAuthFixture enrollee;
    BreakSessionAuthFixture device;
    BreakSessionAuthFixture again;
    BreakSessionEnrollReply issued;
    BreakSessionEnrollReply reused;
    BreakEnrollStats enroll_stats = {0};
    BreakSessionApplyResult issued_result = BREAK_SESSION_APPLY_UNKNOWN;
    BreakSessionApplyResult reused_result = BREAK_SESSION_APPLY_UNKNOWN;
    BreakSessionState enrollee_after = BREAK_SESSION_UNKNOWN;
    BreakSessionState device_auth = BREAK_SESSION_UNKNOWN;
    BreakSessionState again_after = BREAK_SESSION_UNKNOWN;
    BreakSessionState anchor_after = BREAK_SESSION_UNKNOWN;
    uint8_t ring_psk[32] = {0u};
    uint8_t client_nonce[16];
    uint8_t auth_wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 56u];
    size_t auth_size = 0u;
    u32 ring_count = 0u;
    bool code_added = false;
    bool auth_set = false;
    bool auth_cleared = false;
    bool anchor_ok = false;
    bool enrollee_ok = false;
    bool device_ok = false;
    bool again_ok = false;
    bool enrollee_eof = false;
    bool again_eof = false;
    bool resolved = false;
    size_t i;

    memset(&anchor, 0, sizeof(anchor));
    memset(&enrollee, 0, sizeof(enrollee));
    memset(&device, 0, sizeof(device));
    memset(&again, 0, sizeof(again));
    anchor.fd = -1;
    enrollee.fd = -1;
    device.fd = -1;
    again.fd = -1;
    memset(&issued, 0, sizeof(issued));
    memset(&reused, 0, sizeof(reused));
    for (i = 0u; i < sizeof(client_nonce); ++i) client_nonce[i] = (uint8_t)(0x70u + i);
    if (enroll != NULL) {
        code_added = break_enroll_add_code(enroll, break_session_enroll_code, 5000u);
    }
    if (code_added) auth_set = break_session_set_auth(break_keyring_resolve, ring);
    if (auth_set) {
        g_fixture_enroll = enroll;
        anchor_ok = break_session_auth_fixture_open(&anchor);
        g_fixture_enroll = NULL;
        if (anchor_ok) enrollee_ok = break_session_auth_fixture_open_second(&anchor, &enrollee);
        if (enrollee_ok) {
            issued_result = break_session_enroll_write(&enrollee,
                                                       break_session_enroll_code, 1u);
            enrollee_after = break_session_manager_state(enrollee.manager, enrollee.key);
            break_session_enroll_read_reply(&enrollee, &issued);
            enrollee_eof = break_session_enroll_wait_eof(&enrollee);
            (void)break_session_manager_poll(anchor.manager, 64u);
            resolved = break_keyring_resolve(ring, issued.payload + 1u, ring_psk);
            device_ok = break_session_auth_fixture_open_second(&anchor, &device);
        }
        if (device_ok &&
            break_session_auth_make_v2_with(&device, issued.payload + 1u,
                                            issued.payload + 9u, client_nonce,
                                            auth_wire, &auth_size) &&
            break_session_wire_write_all(device.fd, auth_wire, auth_size) ==
                (ssize_t)auth_size &&
            break_session_auth_wait_terminal(&device)) {
            device_auth = break_session_manager_state(device.manager, device.key);
        }
        if (device_ok) again_ok = break_session_auth_fixture_open_second(&anchor, &again);
        if (again_ok) {
            reused_result = break_session_enroll_write(&again, break_session_enroll_code, 1u);
            again_after = break_session_manager_state(again.manager, again.key);
            break_session_enroll_read_reply(&again, &reused);
            again_eof = break_session_enroll_wait_eof(&again);
        }
        if (anchor_ok) anchor_after = break_session_manager_state(anchor.manager, anchor.key);
        break_session_auth_fixture_close(&again);
        break_session_auth_fixture_close(&device);
        break_session_auth_fixture_close(&enrollee);
        break_session_auth_fixture_close(&anchor);
        auth_cleared = break_session_set_auth(NULL, NULL);
    }
    ring_count = break_keyring_count(ring);
    break_enroll_stats(enroll, &enroll_stats);
    break_enroll_destroy(enroll);
    if (!auth_set || auth_cleared) break_keyring_destroy(ring);
    ASSERT_NOT_NULL(ring);
    ASSERT_NOT_NULL(enroll);
    ASSERT_TRUE(code_added);
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(auth_cleared);
    ASSERT_TRUE(anchor_ok);
    ASSERT_TRUE(enrollee_ok);
    ASSERT_EQ(issued_result, BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(enrollee_after, BREAK_SESSION_CLOSING);
    ASSERT_TRUE(issued.received);
    ASSERT_EQ(issued.message_id, BREAK_NET_MESSAGE_ID_ENROLL_RESULT);
    ASSERT_EQ(issued.protocol_version, 1u);
    ASSERT_EQ(issued.size, (size_t)BREAK_NET_ENROLL_RESULT_PAYLOAD);
    ASSERT_EQ(issued.payload[0], 0u);
    ASSERT_FALSE(break_session_bytes_zero(issued.payload + 1u, 8u));
    ASSERT_FALSE(break_session_bytes_zero(issued.payload + 9u, 32u));
    ASSERT_TRUE(enrollee_eof);
    ASSERT_TRUE(resolved);
    ASSERT_TRUE(memcmp(ring_psk, issued.payload + 9u, 32u) == 0);
    ASSERT_TRUE(device_ok);
    ASSERT_EQ(device_auth, BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(again_ok);
    ASSERT_EQ(reused_result, BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(again_after, BREAK_SESSION_CLOSING);
    ASSERT_TRUE(reused.received);
    ASSERT_EQ(reused.message_id, BREAK_NET_MESSAGE_ID_ENROLL_RESULT);
    ASSERT_EQ(reused.size, (size_t)BREAK_NET_ENROLL_RESULT_PAYLOAD);
    ASSERT_EQ(reused.payload[0], 1u);
    ASSERT_TRUE(break_session_bytes_zero(reused.payload + 1u, 40u));
    ASSERT_TRUE(again_eof);
    ASSERT_EQ(anchor_after, BREAK_SESSION_NEW);
    ASSERT_EQ(ring_count, 1u);
    ASSERT_EQ(enroll_stats.redeemed, 1u);
    ASSERT_EQ(enroll_stats.reused, 1u);
}

typedef struct BreakSessionReuseOutcome {
    bool code_added, auth_set, auth_cleared, anchor_ok, a_ok, a_sent, b_connected;
    uint64_t key_a, key_b;
    size_t b_received;
    bool b_eof;
    u32 ring_count, codes_left;
    u64 redeemed;
} BreakSessionReuseOutcome;

/* A sends a valid ENROLL and drops off; before the session layer applies
 * that ENROLL the reactor has accepted B on A's recycled slot, so both
 * carry the same connection key. STEP: the reactor is stepped without
 * polling events. THREAD: the driver thread runs freely and B's CHALLENGE
 * is read before any event is applied, which proves B was accepted
 * first. */
static void break_session_enroll_reuse_run(BreakNetDriveMode mode,
                                           BreakSessionReuseOutcome *out)
{
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = ring != NULL
        ? break_enroll_create(ring, 4u, break_session_enroll_clock, NULL) : NULL;
    BreakSessionAuthFixture anchor;
    BreakSessionAuthFixture a;
    BreakEnrollStats enroll_stats = {0};
    uint8_t challenge_b[BREAK_NET_ENVELOPE_HEADER_SIZE + 16u];
    uint8_t enroll_wire[BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_NET_ENROLL_PAYLOAD];
    uint8_t b_bytes[256];
    size_t enroll_size = 0u;
    size_t b_received = 0u;
    uint64_t key_a = 0u;
    uint64_t key_b = 0u;
    u32 ring_count = 99u;
    u32 codes_left = 0u;
    int fd_b = -1;
    int i;
    bool code_added = false;
    bool auth_set = false;
    bool auth_cleared = false;
    bool anchor_ok = false;
    bool a_ok = false;
    bool a_sent = false;
    bool b_eof = false;
    bool b_connected = mode == BREAK_NET_DRIVE_STEP;
    BreakNetEnvelope envelope = break_test_envelope(1u, BREAK_NET_MESSAGE_ID_ENROLL, 0u,
                                                    1u, break_session_enroll_code,
                                                    BREAK_NET_ENROLL_PAYLOAD);

    memset(&anchor, 0, sizeof(anchor));
    memset(&a, 0, sizeof(a));
    anchor.fd = -1;
    a.fd = -1;
    if (enroll != NULL) {
        code_added = break_enroll_add_code(enroll, break_session_enroll_code, 5000u);
    }
    if (code_added) auth_set = break_session_set_auth(break_keyring_resolve, ring);
    if (auth_set) {
        g_fixture_enroll = enroll;
        g_fixture_drive_mode = mode;
        anchor_ok = break_session_auth_fixture_open(&anchor);
        g_fixture_drive_mode = BREAK_NET_DRIVE_STEP;
        g_fixture_enroll = NULL;
        if (anchor_ok) a_ok = break_session_auth_fixture_open_second(&anchor, &a);
        if (a_ok) {
            key_a = a.key;
            a_sent = break_net_envelope_encode(&envelope, enroll_wire, sizeof(enroll_wire),
                                               &enroll_size) == BREAK_NET_ENVELOPE_OK &&
                     break_session_wire_write_all(a.fd, enroll_wire, enroll_size) ==
                         (ssize_t)enroll_size;
            close(a.fd);
            a.fd = -1;
            if (mode == BREAK_NET_DRIVE_STEP) {
                for (i = 0; i < 50; ++i) (void)break_net_reactor_step(anchor.reactor, 2);
                fd_b = break_session_auth_connect(anchor.acceptor);
                for (i = 0; i < 50; ++i) (void)break_net_reactor_step(anchor.reactor, 2);
            } else {
                struct timespec pause = {0, 50000000L};
                nanosleep(&pause, NULL);
                fd_b = break_session_auth_connect(anchor.acceptor);
                b_connected = fd_b >= 0 &&
                              break_session_wire_read_all(fd_b, challenge_b,
                                                          sizeof(challenge_b)) ==
                                  (ssize_t)sizeof(challenge_b);
                if (b_connected) b_received = sizeof(challenge_b);
            }
            {
                BreakNetEvent event = {0};
                while (break_net_reactor_poll_event(anchor.reactor, &event) ==
                       BREAK_NET_EVENT_OK) {
                    if (event.type == BREAK_NET_EVENT_CONNECTION_OPENED) {
                        key_b = event.connection_key;
                    }
                    (void)break_session_manager_apply_adapter_event(anchor.manager, &event);
                    break_net_event_release(&event);
                }
            }
            if (fd_b >= 0) {
                uint64_t deadline = break_session_monotonic_us() + UINT64_C(1000000);
                while (break_session_monotonic_us() < deadline && !b_eof) {
                    struct pollfd descriptor = {fd_b, POLLIN, 0};
                    break_session_auth_pump(&anchor);
                    if (poll(&descriptor, 1u, 0) > 0 &&
                        (descriptor.revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
                        ssize_t chunk = read(fd_b, b_bytes + b_received,
                                             sizeof(b_bytes) - b_received);
                        if (chunk <= 0) {
                            b_eof = true;
                        } else {
                            b_received += (size_t)chunk;
                        }
                    }
                }
                close(fd_b);
            }
        }
        break_session_auth_fixture_close(&a);
        break_session_auth_fixture_close(&anchor);
        auth_cleared = break_session_set_auth(NULL, NULL);
    }
    ring_count = break_keyring_count(ring);
    codes_left = break_enroll_code_count(enroll);
    break_enroll_stats(enroll, &enroll_stats);
    break_enroll_destroy(enroll);
    if (!auth_set || auth_cleared) break_keyring_destroy(ring);
    out->code_added = code_added;
    out->auth_set = auth_set;
    out->auth_cleared = auth_cleared;
    out->anchor_ok = anchor_ok;
    out->a_ok = a_ok;
    out->a_sent = a_sent;
    out->b_connected = b_connected && fd_b >= 0;
    out->key_a = key_a;
    out->key_b = key_b;
    out->b_received = b_received;
    out->b_eof = b_eof;
    out->ring_count = ring_count;
    out->codes_left = codes_left;
    out->redeemed = enroll_stats.redeemed;
}

static void break_session_enroll_reuse_check(BreakNetDriveMode mode)
{
    BreakSessionReuseOutcome out;
    memset(&out, 0, sizeof(out));
    break_session_enroll_reuse_run(mode, &out);
    ASSERT_TRUE(out.code_added);
    ASSERT_TRUE(out.auth_set);
    ASSERT_TRUE(out.auth_cleared);
    ASSERT_TRUE(out.anchor_ok);
    ASSERT_TRUE(out.a_ok);
    ASSERT_TRUE(out.a_sent);
    ASSERT_TRUE(out.b_connected);
    ASSERT_TRUE(out.key_a != 0u);
    ASSERT_EQ(out.key_b, out.key_a);
    ASSERT_EQ(out.b_received, (size_t)(BREAK_NET_ENVELOPE_HEADER_SIZE + 16u));
    ASSERT_FALSE(out.b_eof);
    ASSERT_EQ(out.ring_count, 0u);
    ASSERT_EQ(out.codes_left, 1u);
    ASSERT_EQ(out.redeemed, 0u);
}

TEST(break_session_enroll_reply_never_reaches_a_connection_that_reused_the_key)
{
    break_session_enroll_reuse_check(BREAK_NET_DRIVE_STEP);
}

TEST(break_session_enroll_reply_never_reaches_a_key_reused_in_thread_mode)
{
    break_session_enroll_reuse_check(BREAK_NET_DRIVE_THREAD);
}

TEST(break_session_enroll_on_authenticated_session_is_rejected)
{
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = ring != NULL
        ? break_enroll_create(ring, 4u, break_session_enroll_clock, NULL) : NULL;
    BreakSessionAuthFixture fixture;
    BreakSessionApplyResult result = BREAK_SESSION_APPLY_UNKNOWN;
    BreakSessionState authed = BREAK_SESSION_UNKNOWN;
    BreakSessionState after = BREAK_SESSION_UNKNOWN;
    size_t unsolicited = 99u;
    u32 codes_left = 0u;
    u32 ring_count = 0u;
    bool ready = false;
    bool auth_set = false;
    bool auth_cleared = false;
    bool opened = false;

    memset(&fixture, 0, sizeof(fixture));
    fixture.fd = -1;
    ready = enroll != NULL &&
            break_keyring_add(ring, break_session_auth_key_id, break_session_auth_psk) &&
            break_enroll_add_code(enroll, break_session_enroll_code, 5000u);
    if (ready) auth_set = break_session_set_auth(break_keyring_resolve, ring);
    if (auth_set) {
        g_fixture_enroll = enroll;
        opened = break_session_auth_fixture_open(&fixture);
        g_fixture_enroll = NULL;
        if (opened) {
            authed = break_session_auth_send_v2(&fixture, break_session_auth_key_id,
                                                0x30u);
            result = break_session_enroll_write(&fixture, break_session_enroll_code, 2u);
            after = break_session_manager_state(fixture.manager, fixture.key);
            unsolicited = break_session_enroll_unsolicited_bytes(&fixture,
                                                                 UINT64_C(200000));
        }
        break_session_auth_fixture_close(&fixture);
        auth_cleared = break_session_set_auth(NULL, NULL);
    }
    codes_left = break_enroll_code_count(enroll);
    ring_count = break_keyring_count(ring);
    break_enroll_destroy(enroll);
    if (!auth_set || auth_cleared) break_keyring_destroy(ring);
    ASSERT_TRUE(ready);
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(auth_cleared);
    ASSERT_TRUE(opened);
    ASSERT_EQ(authed, BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(result, BREAK_SESSION_APPLY_PHASE_REJECTED);
    ASSERT_EQ(after, BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(unsolicited, 0u);
    ASSERT_EQ(codes_left, 1u);
    ASSERT_EQ(ring_count, 1u);
}

static BreakSessionState break_session_enroll_apply_raw(BreakSessionManager *manager,
                                                        BreakConnectionKey connection,
                                                        uint16_t version,
                                                        uint8_t *payload,
                                                        size_t size,
                                                        BreakSessionApplyResult *result)
{
    BreakNetEvent message = {0};
    if (!break_session_manager_bind(manager, connection)) return BREAK_SESSION_UNKNOWN;
    message.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    message.connection_key = connection;
    message.message.message_id = BREAK_NET_MESSAGE_ID_ENROLL;
    message.message.protocol_version = version;
    message.message.sequence = 1u;
    message.message.data = payload;
    message.message.size = size;
    (void)break_session_manager_apply_adapter_event(manager, &message);
    *result = break_session_manager_last_result(manager);
    return break_session_manager_state(manager, connection);
}

TEST(break_session_enroll_rejects_malformed_messages_and_late_setter)
{
    /* The manager has no reactor, so even a well-formed ENROLL cannot be
     * answered and must leave the code unused. */
    BreakKeyring *ring = break_keyring_create(4u);
    BreakEnroll *enroll = ring != NULL
        ? break_enroll_create(ring, 4u, break_session_enroll_clock, NULL) : NULL;
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    uint8_t payload[BREAK_NET_ENROLL_PAYLOAD + 1u];
    BreakSessionApplyResult over_result = BREAK_SESSION_APPLY_OK;
    BreakSessionApplyResult short_result = BREAK_SESSION_APPLY_OK;
    BreakSessionApplyResult version_result = BREAK_SESSION_APPLY_OK;
    BreakSessionApplyResult detached_result = BREAK_SESSION_APPLY_OK;
    BreakSessionState over_state = BREAK_SESSION_UNKNOWN;
    BreakSessionState short_state = BREAK_SESSION_UNKNOWN;
    BreakSessionState version_state = BREAK_SESSION_UNKNOWN;
    BreakSessionState detached_state = BREAK_SESSION_UNKNOWN;
    BreakEnrollStats enroll_stats = {0};
    bool null_manager = true;
    bool cleared = false;
    bool configured = false;
    bool late = true;
    u32 codes_left = 0u;

    memcpy(payload, break_session_enroll_code, sizeof(break_session_enroll_code));
    payload[BREAK_NET_ENROLL_PAYLOAD] = 0x5au;
    if (enroll != NULL && manager != NULL &&
        break_enroll_add_code(enroll, break_session_enroll_code, 5000u)) {
        null_manager = break_session_manager_set_enroll(NULL, enroll);
        cleared = break_session_manager_set_enroll(manager, NULL);
        configured = break_session_manager_set_enroll(manager, enroll);
        over_state = break_session_enroll_apply_raw(manager, 0x960u, 1u, payload,
                                                    BREAK_NET_ENROLL_PAYLOAD + 1u,
                                                    &over_result);
        late = break_session_manager_set_enroll(manager, enroll);
        short_state = break_session_enroll_apply_raw(manager, 0x961u, 1u, payload,
                                                     BREAK_NET_ENROLL_PAYLOAD - 1u,
                                                     &short_result);
        version_state = break_session_enroll_apply_raw(manager, 0x962u, 2u, payload,
                                                       BREAK_NET_ENROLL_PAYLOAD,
                                                       &version_result);
        detached_state = break_session_enroll_apply_raw(manager, 0x963u, 1u, payload,
                                                        BREAK_NET_ENROLL_PAYLOAD,
                                                        &detached_result);
    }
    codes_left = break_enroll_code_count(enroll);
    break_enroll_stats(enroll, &enroll_stats);
    break_session_manager_destroy(manager);
    break_enroll_destroy(enroll);
    break_keyring_destroy(ring);
    ASSERT_NOT_NULL(enroll);
    ASSERT_NOT_NULL(manager);
    ASSERT_FALSE(null_manager);
    ASSERT_TRUE(cleared);
    ASSERT_TRUE(configured);
    ASSERT_FALSE(late);
    ASSERT_EQ(over_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(over_result, BREAK_SESSION_APPLY_INVALID);
    ASSERT_EQ(short_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(short_result, BREAK_SESSION_APPLY_INVALID);
    ASSERT_EQ(version_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(version_result, BREAK_SESSION_APPLY_INVALID);
    ASSERT_EQ(detached_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(detached_result, BREAK_SESSION_APPLY_HANDLER_FAILED);
    ASSERT_EQ(codes_left, 1u);
    ASSERT_EQ(enroll_stats.redeemed + enroll_stats.unknown + enroll_stats.reused +
                  enroll_stats.expired + enroll_stats.ring_full,
              0u);
}

/* A started STEP reactor that is never stepped: identities added with
 * break_net_reactor_add_identity_for_test stay as set up, and every reply
 * stays in the outbound queue for inspection. Auth is configured, so an
 * injected OPENED records the live identity's nonce in the session, as a
 * real accept does. The reactor is plaintext, so these tests turn on the
 * plaintext override unless they test the production refusal. */
typedef struct BreakSessionEnrollDirect {
    BreakKeyring *ring;
    BreakEnroll *enroll;
    BreakNetReactor *reactor;
    SnowAcceptor *acceptor;
    BreakSessionManager *manager;
    bool auth_set;
    bool ready;
} BreakSessionEnrollDirect;

static const uint8_t break_session_enroll_nonce[16] = {
    0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u, 0x88u,
    0x99u, 0xaau, 0xbbu, 0xccu, 0xddu, 0xeeu, 0xffu, 0x01u
};
static const uint8_t break_session_enroll_other_nonce[16] = {
    0xf1u, 0xe2u, 0xd3u, 0xc4u, 0xb5u, 0xa6u, 0x97u, 0x88u,
    0x79u, 0x6au, 0x5bu, 0x4cu, 0x3du, 0x2eu, 0x1fu, 0x00u
};

static void break_session_enroll_direct_open(BreakSessionEnrollDirect *d,
                                             bool allow_plaintext)
{
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u,
                                             1000, 1000u, 1u, false};
    BreakSessionConfig session_config = {0};
    memset(d, 0, sizeof(*d));
    d->ring = break_keyring_create(4u);
    d->enroll = d->ring != NULL
        ? break_enroll_create(d->ring, 4u, break_session_enroll_clock, NULL) : NULL;
    d->reactor = break_net_reactor_create(&reactor_config);
    d->acceptor = break_session_auth_acceptor();
    d->manager = break_session_manager_create(&session_config);
    break_session_enroll_allow_plaintext_for_test(allow_plaintext);
    if (d->ring != NULL) d->auth_set = break_session_set_auth(break_keyring_resolve, d->ring);
    d->ready = d->auth_set && d->enroll != NULL && d->reactor != NULL &&
               d->acceptor != NULL && d->manager != NULL &&
               break_enroll_add_code(d->enroll, break_session_enroll_code, 5000u) &&
               break_session_manager_set_enroll(d->manager, d->enroll) &&
               break_session_manager_attach_reactor(d->manager, d->reactor) &&
               break_net_reactor_set_acceptor(d->reactor, d->acceptor) &&
               break_net_reactor_start(d->reactor);
}

/* Returns false when the process-wide auth could not be cleared; the ring
 * is then leaked on purpose (later tests would resolve through it). */
static bool break_session_enroll_direct_close(BreakSessionEnrollDirect *d)
{
    BreakNetOwnedMessage left = {0};
    uint64_t key = 0u;
    bool cleared = true;
    break_session_enroll_allow_plaintext_for_test(false);
    if (d->reactor != NULL) {
        while (break_net_reactor_poll_outbound_for_test(d->reactor, &key, &left) ==
               BREAK_NET_EVENT_OK) {
            break_net_message_release(&left);
        }
        (void)break_net_reactor_stop(d->reactor, 1000u);
    }
    break_session_manager_destroy(d->manager);
    break_net_reactor_destroy(d->reactor);
    if (d->acceptor != NULL) SnowAcceptorDestroy(d->acceptor);
    break_enroll_destroy(d->enroll);
    if (d->auth_set) cleared = break_session_set_auth(NULL, NULL);
    if (cleared) break_keyring_destroy(d->ring);
    memset(d, 0, sizeof(*d));
    return cleared;
}

/* Opens connection on the reactor with session_nonce and lets the manager
 * apply its OPENED, so the session records that nonce. */
static bool break_session_enroll_direct_connect(BreakSessionEnrollDirect *d,
                                                BreakConnectionKey connection,
                                                const uint8_t session_nonce[16])
{
    return break_net_reactor_add_identity_for_test(d->reactor, connection, session_nonce) &&
           break_net_reactor_enqueue_opened_for_test(d->reactor, connection) &&
           break_session_manager_poll_adapter(d->manager, 8u) == 1u &&
           break_session_manager_state(d->manager, connection) == BREAK_SESSION_NEW;
}

static BreakSessionApplyResult break_session_enroll_direct_send(
    BreakSessionEnrollDirect *d, BreakConnectionKey connection, uint64_t correlation_id,
    BreakSessionState *state)
{
    BreakNetEvent event = {0};
    uint8_t code[BREAK_NET_ENROLL_PAYLOAD];
    memcpy(code, break_session_enroll_code, sizeof(code));
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = connection;
    event.message.message_id = BREAK_NET_MESSAGE_ID_ENROLL;
    event.message.protocol_version = 1u;
    event.message.sequence = 1u;
    event.message.correlation_id = correlation_id;
    event.message.data = code;
    event.message.size = sizeof(code);
    (void)break_session_manager_apply_adapter_event(d->manager, &event);
    *state = break_session_manager_state(d->manager, connection);
    return break_session_manager_last_result(d->manager);
}

TEST(break_session_enroll_on_a_successor_identity_is_stale)
{
    /* The key now names a different connection (a new live nonce), or no
     * live connection at all: no redeem, no reply, no close request, and
     * the session ends as STALE. A session bound without an OPENED has no
     * nonce to compare and fails closed as HANDLER_FAILED. */
    BreakSessionEnrollDirect d;
    BreakSessionApplyResult reused_result = BREAK_SESSION_APPLY_OK;
    BreakSessionApplyResult gone_result = BREAK_SESSION_APPLY_OK;
    BreakSessionState reused_state = BREAK_SESSION_UNKNOWN;
    BreakSessionState gone_state = BREAK_SESSION_UNKNOWN;
    BreakSessionApplyResult unbound_result = BREAK_SESSION_APPLY_OK;
    BreakSessionState unbound_state = BREAK_SESSION_UNKNOWN;
    size_t outbound = 99u;
    u32 codes_left = 0u;
    u32 ring_count = 99u;
    bool successor_closed = true;
    bool connected = false;
    bool successor = false;
    bool cleared;

    break_session_enroll_direct_open(&d, true);
    if (d.ready) {
        connected = break_session_enroll_direct_connect(&d, 0x980u, break_session_enroll_nonce) &&
                    break_session_enroll_direct_connect(&d, 0x981u, break_session_enroll_nonce);
        break_net_reactor_retire_key_for_test(d.reactor, 0x980u);
        successor = break_net_reactor_add_identity_for_test(
            d.reactor, 0x980u, break_session_enroll_other_nonce);
        break_net_reactor_retire_key_for_test(d.reactor, 0x981u);
        reused_result = break_session_enroll_direct_send(&d, 0x980u, 0u, &reused_state);
        gone_result = break_session_enroll_direct_send(&d, 0x981u, 0u, &gone_state);
        if (break_net_reactor_add_identity_for_test(d.reactor, 0x988u,
                                                    break_session_enroll_nonce) &&
            break_session_manager_bind(d.manager, 0x988u)) {
            unbound_result = break_session_enroll_direct_send(&d, 0x988u, 0u,
                                                              &unbound_state);
        }
        break_net_reactor_retire_key_for_test(d.reactor, 0x988u);
        outbound = break_net_reactor_outbound_count(d.reactor);
        successor_closed = break_net_reactor_close_requested_for_test(d.reactor, 0x980u);
        codes_left = break_enroll_code_count(d.enroll);
        ring_count = break_keyring_count(d.ring);
        break_net_reactor_retire_key_for_test(d.reactor, 0x980u);
    }
    cleared = break_session_enroll_direct_close(&d);
    ASSERT_TRUE(cleared);
    ASSERT_TRUE(connected);
    ASSERT_TRUE(successor);
    ASSERT_EQ(reused_result, BREAK_SESSION_APPLY_STALE);
    ASSERT_EQ(reused_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(gone_result, BREAK_SESSION_APPLY_STALE);
    ASSERT_EQ(gone_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(unbound_result, BREAK_SESSION_APPLY_HANDLER_FAILED);
    ASSERT_EQ(unbound_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(outbound, 0u);
    ASSERT_FALSE(successor_closed);
    ASSERT_EQ(codes_left, 1u);
    ASSERT_EQ(ring_count, 0u);
}

TEST(break_session_reopen_reclaims_closing_entry_for_retired_identity)
{
    BreakSessionEnrollDirect d;
    BreakSessionId first_id = 0u, successor_id = 0u;
    BreakSessionApplyResult opened_result = BREAK_SESSION_APPLY_UNKNOWN;
    BreakSessionState state = BREAK_SESSION_UNKNOWN;
    bool connected = false, closed = false, successor = false, enqueued = false;
    bool close_requested = true, cleared;
    break_session_enroll_direct_open(&d, true);
    if (d.ready) {
        connected = break_session_enroll_direct_connect(&d, 0x989u,
                                                        break_session_enroll_nonce);
        first_id = break_session_manager_session_id(d.manager, 0x989u);
        closed = break_session_manager_close(d.manager, 0x989u, 0u);
        break_net_reactor_retire_key_for_test(d.reactor, 0x989u);
        successor = break_net_reactor_add_identity_for_test(
            d.reactor, 0x989u, break_session_enroll_other_nonce);
        enqueued = break_net_reactor_enqueue_opened_for_test(d.reactor, 0x989u);
        if (enqueued) (void)break_session_manager_poll_adapter(d.manager, 1u);
        opened_result = break_session_manager_last_result(d.manager);
        state = break_session_manager_state(d.manager, 0x989u);
        successor_id = break_session_manager_session_id(d.manager, 0x989u);
        close_requested = break_net_reactor_close_requested_for_test(d.reactor, 0x989u);
        break_net_reactor_retire_key_for_test(d.reactor, 0x989u);
    }
    cleared = break_session_enroll_direct_close(&d);
    ASSERT_TRUE(cleared);
    ASSERT_TRUE(connected);
    ASSERT_TRUE(closed);
    ASSERT_TRUE(successor);
    ASSERT_TRUE(enqueued);
    ASSERT_EQ(opened_result, BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(state, BREAK_SESSION_NEW);
    ASSERT_TRUE(first_id != 0u);
    ASSERT_TRUE(successor_id != first_id);
    ASSERT_FALSE(close_requested);
}

static void break_session_enroll_direct_reopen(BreakSessionEnrollDirect *d,
                                                BreakConnectionKey connection)
{
    BreakNetEvent event = {0};
    event.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    event.connection_key = connection;
    (void)break_session_manager_apply_adapter_event(d->manager, &event);
}

TEST(break_session_reopen_closing_requires_a_different_live_nonce)
{
    const BreakConnectionKey keys[] = {0x990u, 0x991u, 0x992u, 0x993u};
    BreakSessionEnrollDirect d;
    BreakSessionApplyResult results[4];
    BreakSessionState states[4];
    BreakSessionId original_ids[4] = {0}, after_ids[4] = {0};
    bool connected = false, bound = false, successor = false, cleared;
    break_session_enroll_direct_open(&d, true);
    for (size_t i = 0u; i < 4u; ++i) {
        results[i] = BREAK_SESSION_APPLY_UNKNOWN;
        states[i] = BREAK_SESSION_UNKNOWN;
    }
    if (d.ready) {
        connected = break_session_enroll_direct_connect(&d, keys[0], break_session_enroll_nonce) &&
                    break_session_enroll_direct_connect(&d, keys[1], break_session_enroll_nonce) &&
                    break_session_enroll_direct_connect(&d, keys[3], break_session_enroll_nonce);
        original_ids[0] = break_session_manager_session_id(d.manager, keys[0]);
        original_ids[1] = break_session_manager_session_id(d.manager, keys[1]);
        original_ids[3] = break_session_manager_session_id(d.manager, keys[3]);
        (void)break_session_manager_close(d.manager, keys[0], 0u);
        (void)break_session_manager_close(d.manager, keys[1], 0u);
        (void)break_session_manager_close(d.manager, keys[3], 0u);
        break_session_enroll_direct_reopen(&d, keys[0]);
        results[0] = break_session_manager_last_result(d.manager);
        states[0] = break_session_manager_state(d.manager, keys[0]);
        after_ids[0] = break_session_manager_session_id(d.manager, keys[0]);

        break_net_reactor_retire_key_for_test(d.reactor, keys[1]);
        break_session_enroll_direct_reopen(&d, keys[1]);
        results[1] = break_session_manager_last_result(d.manager);
        states[1] = break_session_manager_state(d.manager, keys[1]);
        after_ids[1] = break_session_manager_session_id(d.manager, keys[1]);

        if (break_net_reactor_add_identity_for_test(d.reactor, keys[2],
                                                    break_session_enroll_nonce)) {
            bound = break_session_manager_bind(d.manager, keys[2]);
            original_ids[2] = break_session_manager_session_id(d.manager, keys[2]);
            (void)break_session_manager_close(d.manager, keys[2], 0u);
            break_session_enroll_direct_reopen(&d, keys[2]);
            results[2] = break_session_manager_last_result(d.manager);
            states[2] = break_session_manager_state(d.manager, keys[2]);
            after_ids[2] = break_session_manager_session_id(d.manager, keys[2]);
        }

        break_net_reactor_retire_key_for_test(d.reactor, keys[3]);
        successor = break_net_reactor_add_identity_for_test(
            d.reactor, keys[3], break_session_enroll_other_nonce);
        break_session_enroll_direct_reopen(&d, keys[3]);
        results[3] = break_session_manager_last_result(d.manager);
        states[3] = break_session_manager_state(d.manager, keys[3]);
        after_ids[3] = break_session_manager_session_id(d.manager, keys[3]);
        for (size_t i = 0u; i < 4u; ++i) break_net_reactor_retire_key_for_test(d.reactor, keys[i]);
    }
    cleared = break_session_enroll_direct_close(&d);
    ASSERT_TRUE(cleared);
    ASSERT_TRUE(connected);
    ASSERT_TRUE(bound);
    ASSERT_TRUE(successor);
    for (size_t i = 0u; i < 3u; ++i) {
        ASSERT_EQ(results[i], BREAK_SESSION_APPLY_STALE);
        ASSERT_EQ(states[i], BREAK_SESSION_CLOSING);
        ASSERT_TRUE(original_ids[i] != 0u);
        ASSERT_EQ(after_ids[i], original_ids[i]);
    }
    ASSERT_EQ(results[3], BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(states[3], BREAK_SESSION_NEW);
    ASSERT_TRUE(after_ids[3] != original_ids[3]);
}

TEST(break_session_enroll_reply_echoes_the_correlation_id)
{
    BreakSessionEnrollDirect d;
    BreakNetOwnedMessage reply = {0};
    BreakSessionApplyResult result = BREAK_SESSION_APPLY_UNKNOWN;
    BreakSessionState state = BREAK_SESSION_UNKNOWN;
    uint64_t reply_key = 0u;
    uint64_t reply_correlation = 0u;
    uint16_t reply_id = 0u;
    size_t reply_size = 0u;
    uint8_t status = 0xffu;
    bool polled = false;
    bool connected = false;
    bool close_requested = false;
    bool cleared;

    break_session_enroll_direct_open(&d, true);
    if (d.ready) {
        connected = break_session_enroll_direct_connect(&d, 0x982u, break_session_enroll_nonce);
        result = break_session_enroll_direct_send(&d, 0x982u, UINT64_C(0x8000000000005151),
                                                  &state);
        close_requested = break_net_reactor_close_requested_for_test(d.reactor, 0x982u);
        polled = break_net_reactor_poll_outbound_for_test(d.reactor, &reply_key, &reply) ==
                 BREAK_NET_EVENT_OK;
        if (polled) {
            reply_id = reply.message_id;
            reply_correlation = reply.correlation_id;
            reply_size = reply.size;
            if (reply.size != 0u) status = ((const uint8_t *)reply.data)[0];
            break_net_message_release(&reply);
        }
        break_net_reactor_retire_key_for_test(d.reactor, 0x982u);
    }
    cleared = break_session_enroll_direct_close(&d);
    ASSERT_TRUE(cleared);
    ASSERT_TRUE(connected);
    ASSERT_EQ(result, BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(state, BREAK_SESSION_CLOSING);
    ASSERT_TRUE(close_requested);
    ASSERT_TRUE(polled);
    ASSERT_EQ(reply_key, 0x982u);
    ASSERT_EQ(reply_id, BREAK_NET_MESSAGE_ID_ENROLL_RESULT);
    ASSERT_EQ(reply_size, (size_t)BREAK_NET_ENROLL_RESULT_PAYLOAD);
    ASSERT_EQ(status, 0u);
    ASSERT_TRUE(reply_correlation == UINT64_C(0x8000000000005151));
}

TEST(break_session_enroll_unsent_reply_returns_the_code_and_key)
{
    /* OVERLOAD (a full outbound queue, HANDLER_FAILED) and CLOSED (a close
     * already requested, STALE) both leave the reply unqueued: the issued
     * key is removed from the ring and the code is redeemable again. */
    BreakSessionEnrollDirect d;
    BreakSessionApplyResult overload_result = BREAK_SESSION_APPLY_OK;
    BreakSessionApplyResult closed_result = BREAK_SESSION_APPLY_OK;
    BreakSessionApplyResult after_result = BREAK_SESSION_APPLY_UNKNOWN;
    BreakSessionState overload_state = BREAK_SESSION_UNKNOWN;
    BreakSessionState closed_state = BREAK_SESSION_UNKNOWN;
    BreakSessionState after_state = BREAK_SESSION_UNKNOWN;
    BreakEnrollStats stats = {0};
    unsigned char filler = 0x5au;
    u32 ring_after_overload = 99u;
    u32 codes_after_overload = 0u;
    u32 ring_after_closed = 99u;
    u32 codes_after_closed = 0u;
    u32 ring_final = 0u;
    bool connected = false;
    bool filled = true;
    bool drained = true;
    bool cleared;
    size_t i;

    break_session_enroll_direct_open(&d, true);
    if (d.ready) {
        connected = break_session_enroll_direct_connect(&d, 0x983u, break_session_enroll_nonce) &&
                    break_session_enroll_direct_connect(&d, 0x984u, break_session_enroll_nonce) &&
                    break_session_enroll_direct_connect(&d, 0x985u, break_session_enroll_nonce);
        for (i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
            filled = filled && break_net_reactor_send(d.reactor, 0x9ffu,
                                                      BREAK_NET_MESSAGE_ID_PING, 1u,
                                                      &filler, 1u) == BREAK_NET_SEND_OK;
        }
        overload_result = break_session_enroll_direct_send(&d, 0x983u, 0u, &overload_state);
        ring_after_overload = break_keyring_count(d.ring);
        codes_after_overload = break_enroll_code_count(d.enroll);
        {
            BreakNetOwnedMessage left = {0};
            uint64_t key = 0u;
            for (i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
                drained = drained && break_net_reactor_poll_outbound_for_test(
                                         d.reactor, &key, &left) == BREAK_NET_EVENT_OK;
                break_net_message_release(&left);
            }
        }
        (void)break_net_reactor_close(d.reactor, 0x984u);
        closed_result = break_session_enroll_direct_send(&d, 0x984u, 0u, &closed_state);
        ring_after_closed = break_keyring_count(d.ring);
        codes_after_closed = break_enroll_code_count(d.enroll);
        after_result = break_session_enroll_direct_send(&d, 0x985u, 0u, &after_state);
        ring_final = break_keyring_count(d.ring);
        break_enroll_stats(d.enroll, &stats);
        break_net_reactor_retire_key_for_test(d.reactor, 0x983u);
        break_net_reactor_retire_key_for_test(d.reactor, 0x984u);
        break_net_reactor_retire_key_for_test(d.reactor, 0x985u);
    }
    cleared = break_session_enroll_direct_close(&d);
    ASSERT_TRUE(cleared);
    ASSERT_TRUE(connected);
    ASSERT_TRUE(filled);
    ASSERT_TRUE(drained);
    ASSERT_EQ(overload_result, BREAK_SESSION_APPLY_HANDLER_FAILED);
    ASSERT_EQ(overload_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(ring_after_overload, 0u);
    ASSERT_EQ(codes_after_overload, 1u);
    ASSERT_EQ(closed_result, BREAK_SESSION_APPLY_STALE);
    ASSERT_EQ(closed_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(ring_after_closed, 0u);
    ASSERT_EQ(codes_after_closed, 1u);
    ASSERT_EQ(after_result, BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(after_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(ring_final, 1u);
    ASSERT_EQ(stats.redeemed, 3u);
}

TEST(break_session_enroll_refuses_a_plaintext_reactor_by_default)
{
    BreakSessionEnrollDirect d;
    BreakSessionApplyResult result = BREAK_SESSION_APPLY_OK;
    BreakSessionState state = BREAK_SESSION_UNKNOWN;
    BreakEnrollStats stats = {0};
    size_t outbound = 99u;
    u32 codes_left = 0u;
    bool connected = false;
    bool close_requested = true;
    bool cleared;

    break_session_enroll_direct_open(&d, false);
    if (d.ready) {
        connected = break_session_enroll_direct_connect(&d, 0x986u, break_session_enroll_nonce);
        result = break_session_enroll_direct_send(&d, 0x986u, 0u, &state);
        outbound = break_net_reactor_outbound_count(d.reactor);
        close_requested = break_net_reactor_close_requested_for_test(d.reactor, 0x986u);
        codes_left = break_enroll_code_count(d.enroll);
        break_enroll_stats(d.enroll, &stats);
        break_net_reactor_retire_key_for_test(d.reactor, 0x986u);
    }
    cleared = break_session_enroll_direct_close(&d);
    ASSERT_TRUE(cleared);
    ASSERT_TRUE(connected);
    ASSERT_EQ(result, BREAK_SESSION_APPLY_HANDLER_FAILED);
    ASSERT_EQ(state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(outbound, 0u);
    ASSERT_FALSE(close_requested);
    ASSERT_EQ(codes_left, 1u);
    ASSERT_EQ(stats.redeemed + stats.unknown + stats.reused + stats.expired +
                  stats.ring_full,
              0u);
}

TEST(break_session_enroll_while_authenticating_is_phase_rejected)
{
    BreakSessionEnrollDirect d;
    BreakSessionApplyResult result = BREAK_SESSION_APPLY_OK;
    BreakSessionState state = BREAK_SESSION_UNKNOWN;
    size_t outbound = 99u;
    u32 codes_left = 0u;
    bool connected = false;
    bool began = false;
    bool cleared;

    break_session_enroll_direct_open(&d, true);
    if (d.ready) {
        connected = break_session_enroll_direct_connect(&d, 0x987u, break_session_enroll_nonce);
        began = break_session_manager_begin_auth(d.manager, 0x987u);
        result = break_session_enroll_direct_send(&d, 0x987u, 0u, &state);
        outbound = break_net_reactor_outbound_count(d.reactor);
        codes_left = break_enroll_code_count(d.enroll);
        (void)break_session_manager_close(d.manager, 0x987u, 0u);
        (void)break_session_manager_poll(d.manager, 8u);
        break_net_reactor_retire_key_for_test(d.reactor, 0x987u);
    }
    cleared = break_session_enroll_direct_close(&d);
    ASSERT_TRUE(cleared);
    ASSERT_TRUE(connected);
    ASSERT_TRUE(began);
    ASSERT_EQ(result, BREAK_SESSION_APPLY_PHASE_REJECTED);
    ASSERT_EQ(state, BREAK_SESSION_AUTHENTICATING);
    ASSERT_EQ(outbound, 0u);
    ASSERT_EQ(codes_left, 1u);
}

TEST(break_session_enroll_test_helper_injects_the_code)
{
    /* The test-only helper is a plain key-addressed send with no TLS or
     * connection check; this pins only its message shape. */
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u,
                                             1000, 1000u, 1u, false};
    BreakNetReactor *reactor = break_net_reactor_create(&reactor_config);
    SnowAcceptor *acceptor = break_session_auth_acceptor();
    BreakNetOwnedMessage sent = {0};
    uint64_t outbound_connection = 0u;
    uint8_t got_code[16] = {0u};
    uint16_t got_id = 0u;
    uint16_t got_version = 0u;
    size_t got_size = 0u;
    bool before_start = true;
    bool null_code = true;
    bool queued = false;
    bool polled = false;

    if (reactor != NULL && acceptor != NULL) {
        before_start = break_session_enroll_client_send(reactor, 0x970u,
                                                        break_session_enroll_code);
        if (break_net_reactor_set_acceptor(reactor, acceptor) &&
            break_net_reactor_start(reactor)) {
            null_code = break_session_enroll_client_send(reactor, 0x970u, NULL);
            queued = break_session_enroll_client_send(reactor, 0x970u,
                                                      break_session_enroll_code);
            polled = break_net_reactor_poll_outbound_for_test(
                         reactor, &outbound_connection, &sent) == BREAK_NET_EVENT_OK;
            if (polled) {
                got_id = sent.message_id;
                got_version = sent.protocol_version;
                got_size = sent.size;
                if (sent.size == sizeof(got_code)) memcpy(got_code, sent.data, sent.size);
                break_net_message_release(&sent);
            }
            (void)break_net_reactor_stop(reactor, 1000u);
        }
    }
    break_net_reactor_destroy(reactor);
    if (acceptor != NULL) SnowAcceptorDestroy(acceptor);
    ASSERT_FALSE(before_start);
    ASSERT_FALSE(null_code);
    ASSERT_TRUE(queued);
    ASSERT_TRUE(polled);
    ASSERT_EQ(outbound_connection, 0x970u);
    ASSERT_EQ(got_id, BREAK_NET_MESSAGE_ID_ENROLL);
    ASSERT_EQ(got_version, 1u);
    ASSERT_EQ(got_size, (size_t)BREAK_NET_ENROLL_PAYLOAD);
    ASSERT_TRUE(memcmp(got_code, break_session_enroll_code, 16u) == 0);
}

/* Sends one PING (sequence seq) on an authenticated fixture and waits until
 * the manager has applied it; returns the manager's last result. */
static BreakSessionApplyResult break_session_identity_ping(
    BreakSessionAuthFixture *fixture, uint32_t seq)
{
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 1u];
    uint8_t body = 0u;
    size_t wire_size = 0u;
    BreakSessionApplyStats before = {0};
    BreakSessionApplyStats after = {0};
    BreakNetEnvelope ping = break_test_envelope(1u, BREAK_NET_MESSAGE_ID_PING,
                                                0u, seq, &body, 1u);
    uint64_t deadline;
    if (break_net_envelope_encode(&ping, wire, sizeof(wire), &wire_size) !=
            BREAK_NET_ENVELOPE_OK ||
        break_session_wire_write_all(fixture->fd, wire, wire_size) !=
            (ssize_t)wire_size) {
        return BREAK_SESSION_APPLY_INVALID;
    }
    break_session_manager_apply_stats(fixture->manager, &before);
    deadline = break_session_monotonic_us() + UINT64_C(5000000);
    while (break_session_monotonic_us() < deadline) {
        break_session_auth_pump(fixture);
        break_session_manager_apply_stats(fixture->manager, &after);
        if (after.applied + after.rate_limited >
            before.applied + before.rate_limited) {
            return break_session_manager_last_result(fixture->manager);
        }
    }
    return BREAK_SESSION_APPLY_INVALID;
}

static bool break_session_identity_authenticate_as(
    BreakSessionAuthFixture *fixture, const BreakSessionIdentityRateConfig *rate,
    const uint8_t key_id[8])
{
    uint8_t client_nonce[16] = {0x42u};
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 56u];
    size_t wire_size = 0u;
    bool opened;
    g_fixture_identity_rate = rate;
    opened = break_session_auth_fixture_open(fixture);
    g_fixture_identity_rate = NULL;
    if (!opened) return false;
    if (!break_session_manager_set_message_handler(
            fixture->manager, BREAK_NET_MESSAGE_ID_PING, break_test_auth_handler,
            NULL)) {
        return false;
    }
    if (!break_session_auth_make_v2(fixture, key_id, client_nonce, wire,
                                    &wire_size) ||
        break_session_wire_write_all(fixture->fd, wire, wire_size) !=
            (ssize_t)wire_size ||
        !break_session_auth_wait_terminal(fixture)) {
        return false;
    }
    return break_session_manager_state(fixture->manager, fixture->key) ==
           BREAK_SESSION_AUTHENTICATED;
}

static bool break_session_identity_authenticate(BreakSessionAuthFixture *fixture,
                                                const BreakSessionIdentityRateConfig *rate)
{
    return break_session_identity_authenticate_as(fixture, rate,
                                                  break_session_auth_key_id);
}

TEST(break_session_identity_rate_is_shared_across_reconnects)
{
    /* One table outlives both managers, as it would outlive connections in
     * a server: the second connection of the same key_id starts with the
     * bucket the first one drained, while per-connection limits would give
     * it a fresh one. Results are collected first and asserted after the
     * global auth callback and both fixtures are released, so a failure
     * does not leak state into later tests. */
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthFixture first;
    BreakSessionAuthFixture second;
    BreakIdentityRateConfig table_config = {1u, 2u, 1000u, 1000u, 8u, 60000u};
    BreakIdentityRate *table = break_identity_rate_create(&table_config);
    BreakSessionIdentityRateConfig rate = {table, break_test_rate_clock, NULL};
    BreakSessionApplyStats stats = {0};
    BreakSessionApplyResult r1[3] = {BREAK_SESSION_APPLY_INVALID,
                                     BREAK_SESSION_APPLY_INVALID,
                                     BREAK_SESSION_APPLY_INVALID};
    BreakSessionApplyResult r2[2] = {BREAK_SESSION_APPLY_INVALID,
                                     BREAK_SESSION_APPLY_INVALID};
    bool auth_set;
    bool first_ok = false;
    bool second_ok = false;
    size_t identities = 0u;

    memset(&first, 0, sizeof(first));
    memset(&second, 0, sizeof(second));
    first.fd = -1;
    second.fd = -1;
    ASSERT_NOT_NULL(table);
    g_rate_clock_ms = 1000u;
    auth_set = break_session_set_auth(break_session_auth_key, &keys);
    if (auth_set) {
        first_ok = break_session_identity_authenticate(&first, &rate);
        if (first_ok) {
            r1[0] = break_session_identity_ping(&first, 2u);
            r1[1] = break_session_identity_ping(&first, 3u);
            r1[2] = break_session_identity_ping(&first, 4u);
            break_session_manager_apply_stats(first.manager, &stats);
        }
        break_session_auth_fixture_close(&first);
        second_ok = break_session_identity_authenticate(&second, &rate);
        if (second_ok) {
            /* same key_id, same clock: still throttled after reconnecting */
            r2[0] = break_session_identity_ping(&second, 2u);
            /* one second refills one message token for that identity */
            g_rate_clock_ms = 2000u;
            r2[1] = break_session_identity_ping(&second, 3u);
        }
        break_session_auth_fixture_close(&second);
        identities = break_identity_rate_count(table);
        (void)break_session_set_auth(NULL, NULL);
    }
    break_identity_rate_destroy(table);
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(first_ok);
    ASSERT_EQ(r1[0], BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(r1[1], BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(r1[2], BREAK_SESSION_APPLY_RATE_LIMITED);
    ASSERT_EQ(stats.rate_limited, 1u);
    ASSERT_TRUE(second_ok);
    ASSERT_EQ(r2[0], BREAK_SESSION_APPLY_RATE_LIMITED);
    ASSERT_EQ(r2[1], BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(identities, 1u);
}

TEST(break_session_identity_rate_keys_by_the_authenticated_key_id)
{
    /* Two different key_ids each get their own budget: draining one does
     * not throttle the other. */
    BreakSessionAuthKeys keys = {true};
    BreakSessionAuthFixture a;
    BreakSessionAuthFixture b;
    BreakIdentityRateConfig table_config = {1u, 1u, 1000u, 1000u, 8u, 60000u};
    BreakIdentityRate *table = break_identity_rate_create(&table_config);
    BreakSessionIdentityRateConfig rate = {table, break_test_rate_clock, NULL};
    static const uint8_t zero_key_id[8] = {0u};
    BreakSessionApplyResult ra[2] = {BREAK_SESSION_APPLY_INVALID,
                                     BREAK_SESSION_APPLY_INVALID};
    BreakSessionApplyResult rb = BREAK_SESSION_APPLY_INVALID;
    bool auth_set;
    bool a_ok = false;
    bool b_ok = false;
    size_t identities = 0u;

    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    a.fd = -1;
    b.fd = -1;
    ASSERT_NOT_NULL(table);
    g_rate_clock_ms = 1000u;
    auth_set = break_session_set_auth(break_session_auth_key, &keys);
    if (auth_set) {
        a_ok = break_session_identity_authenticate_as(&a, &rate,
                                                      break_session_auth_key_id);
        if (a_ok) {
            ra[0] = break_session_identity_ping(&a, 2u);
            ra[1] = break_session_identity_ping(&a, 3u);
        }
        break_session_auth_fixture_close(&a);
        b_ok = break_session_identity_authenticate_as(&b, &rate, zero_key_id);
        if (b_ok) rb = break_session_identity_ping(&b, 2u);
        break_session_auth_fixture_close(&b);
        identities = break_identity_rate_count(table);
        (void)break_session_set_auth(NULL, NULL);
    }
    break_identity_rate_destroy(table);
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(a_ok);
    ASSERT_EQ(ra[0], BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(ra[1], BREAK_SESSION_APPLY_RATE_LIMITED);
    ASSERT_TRUE(b_ok);
    ASSERT_EQ(rb, BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(identities, 2u);
}

TEST(break_session_identity_rate_ignores_unauthenticated_traffic)
{
    /* Before authentication there is no identity: messages pass the
     * identity gate (the per-connection limit, if any, still applies). */
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakIdentityRateConfig table_config = {1u, 1u, 1000u, 1000u, 8u, 60000u};
    BreakIdentityRate *table = break_identity_rate_create(&table_config);
    BreakSessionIdentityRateConfig rate = {table, break_test_rate_clock, NULL};
    BreakSessionIdentityRateConfig bad = {table, NULL, NULL};
    BreakNetEvent opened = {0};

    ASSERT_NOT_NULL(manager);
    ASSERT_NOT_NULL(table);
    ASSERT_FALSE(break_session_manager_set_identity_rate(NULL, &rate));
    ASSERT_FALSE(break_session_manager_set_identity_rate(manager, &bad));
    bad.table = NULL;
    bad.clock = break_test_rate_clock;
    ASSERT_FALSE(break_session_manager_set_identity_rate(manager, &bad));
    ASSERT_TRUE(break_session_manager_set_identity_rate(manager, &rate));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_PING, break_test_auth_handler, NULL));
    g_rate_clock_ms = 1000u;
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x720u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    /* configuration is frozen once sessions exist */
    ASSERT_FALSE(break_session_manager_set_identity_rate(manager, NULL));
    ASSERT_TRUE(break_test_send_ping(manager, 0x720u, 1u, 1u));
    ASSERT_TRUE(break_test_send_ping(manager, 0x720u, 2u, 1u));
    ASSERT_TRUE(break_test_send_ping(manager, 0x720u, 3u, 1u));
    ASSERT_EQ(break_identity_rate_count(table), 0u);
    break_session_manager_destroy(manager);
    break_identity_rate_destroy(table);
}

TEST(break_session_challenge_client_helper_answers_auth_v2)
{
    BreakSessionAuthKeys keys = {true};
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u,
                                             1000, 1000u, 1u, false};
    BreakSessionConfig session_config = {0};
    BreakNetReactor *reactor = NULL;
    BreakSessionManager *manager = NULL;
    SnowAcceptor *acceptor = NULL;
    BreakNetOwnedMessage reply = {0};
    uint64_t connection = 0x909u;
    uint64_t outbound_connection = 0u;
    uint8_t server_nonce[16];
    uint8_t zero_id[8] = {0u};
    uint8_t context[40];
    uint8_t expected_tag[32];
    size_t i;

    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    acceptor = break_session_auth_acceptor();
    reactor = break_net_reactor_create(&reactor_config);
    manager = break_session_manager_create(&session_config);
    ASSERT_NOT_NULL(acceptor);
    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_attach_reactor(manager, reactor));
    ASSERT_TRUE(break_net_reactor_set_acceptor(reactor, acceptor));
    ASSERT_TRUE(break_net_reactor_start(reactor));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, connection));
    for (i = 0u; i < sizeof(server_nonce); ++i) server_nonce[i] = (uint8_t)(0xa0u + i);
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        reactor, connection, BREAK_NET_MESSAGE_ID_CHALLENGE, 1u,
        server_nonce, sizeof(server_nonce)));
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 8u), 2u);
    ASSERT_EQ(break_session_manager_state(manager, connection),
              BREAK_SESSION_AUTHENTICATING);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  reactor, &outbound_connection, &reply), BREAK_NET_EVENT_OK);
    ASSERT_EQ(outbound_connection, connection);
    ASSERT_EQ(reply.message_id, BREAK_NET_MESSAGE_ID_AUTH);
    ASSERT_EQ(reply.protocol_version, 2u);
    ASSERT_EQ(reply.size, 56u);
    ASSERT_TRUE(memcmp(reply.data, zero_id, sizeof(zero_id)) == 0);
    memcpy(context, "BRKAUTH2", 8u);
    memcpy(context + 8u, server_nonce, 16u);
    memcpy(context + 24u, (const uint8_t *)reply.data + 8u, 16u);
    ASSERT_TRUE(break_crypto_hmac_sha256(break_session_auth_psk, 32u,
                                         context, sizeof(context), expected_tag));
    ASSERT_TRUE(memcmp((const uint8_t *)reply.data + 24u, expected_tag, 32u) == 0);
    break_net_message_release(&reply);
    ASSERT_TRUE(break_net_reactor_stop(reactor, 1000u));
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
    SnowAcceptorDestroy(acceptor);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
}

TEST(break_session_challenge_client_helper_sends_the_configured_key_id)
{
    /* A client that was provisioned its own key: the helper's AUTH v2 reply
     * carries that key_id and a tag made with the key the callback returns
     * for it, so a server can tell devices apart. Results are collected and
     * asserted after cleanup. */
    BreakSessionAuthKeys keys = {false};
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u,
                                             1000, 1000u, 1u, false};
    BreakSessionConfig session_config = {0};
    BreakNetReactor *reactor = NULL;
    BreakSessionManager *manager = NULL;
    SnowAcceptor *acceptor = NULL;
    BreakNetOwnedMessage reply = {0};
    uint64_t connection = 0x90au;
    uint64_t outbound_connection = 0u;
    uint8_t server_nonce[16];
    uint8_t context[40];
    uint8_t expected_tag[32];
    uint8_t got_key_id[8] = {0u};
    uint8_t got_tag[32] = {0u};
    bool auth_set;
    bool configured = false;
    bool frozen_rejected = false;
    bool null_rejected = false;
    bool got_reply = false;
    BreakSessionState state = BREAK_SESSION_CLOSED;
    size_t i;

    auth_set = break_session_set_auth(break_session_auth_key, &keys);
    acceptor = break_session_auth_acceptor();
    reactor = break_net_reactor_create(&reactor_config);
    manager = break_session_manager_create(&session_config);
    if (auth_set && acceptor != NULL && reactor != NULL && manager != NULL) {
        null_rejected = !break_session_manager_set_client_key_id(manager, NULL) &&
                        !break_session_manager_set_client_key_id(
                            NULL, break_session_auth_key_id);
        configured = break_session_manager_set_client_key_id(
            manager, break_session_auth_key_id);
        if (configured && break_session_manager_attach_reactor(manager, reactor) &&
            break_net_reactor_set_acceptor(reactor, acceptor) &&
            break_net_reactor_start(reactor) &&
            break_net_reactor_enqueue_opened_for_test(reactor, connection)) {
            for (i = 0u; i < sizeof(server_nonce); ++i) {
                server_nonce[i] = (uint8_t)(0xb0u + i);
            }
            if (break_net_reactor_enqueue_message_for_test(
                    reactor, connection, BREAK_NET_MESSAGE_ID_CHALLENGE, 1u,
                    server_nonce, sizeof(server_nonce)) &&
                break_session_manager_poll_adapter(manager, 8u) == 2u) {
                state = break_session_manager_state(manager, connection);
                /* settings are frozen once a session exists */
                frozen_rejected = !break_session_manager_set_client_key_id(
                    manager, break_session_auth_key_id);
                if (break_net_reactor_poll_outbound_for_test(
                        reactor, &outbound_connection, &reply) ==
                        BREAK_NET_EVENT_OK &&
                    reply.message_id == BREAK_NET_MESSAGE_ID_AUTH &&
                    reply.size == 56u) {
                    memcpy(got_key_id, reply.data, 8u);
                    memcpy(got_tag, (const uint8_t *)reply.data + 24u, 32u);
                    memcpy(context, "BRKAUTH2", 8u);
                    memcpy(context + 8u, server_nonce, 16u);
                    memcpy(context + 24u, (const uint8_t *)reply.data + 8u, 16u);
                    got_reply = break_crypto_hmac_sha256(
                        break_session_auth_psk, 32u, context, sizeof(context),
                        expected_tag);
                }
                break_net_message_release(&reply);
            }
            (void)break_net_reactor_stop(reactor, 1000u);
        }
    }
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
    if (acceptor != NULL) SnowAcceptorDestroy(acceptor);
    (void)break_session_set_auth(NULL, NULL);
    ASSERT_TRUE(auth_set);
    ASSERT_TRUE(null_rejected);
    ASSERT_TRUE(configured);
    ASSERT_EQ(state, BREAK_SESSION_AUTHENTICATING);
    ASSERT_TRUE(frozen_rejected);
    ASSERT_TRUE(got_reply);
    ASSERT_EQ(outbound_connection, connection);
    ASSERT_TRUE(memcmp(got_key_id, break_session_auth_key_id, 8u) == 0);
    ASSERT_TRUE(memcmp(got_tag, expected_tag, 32u) == 0);
}

TEST(break_session_challenge_auth_reply_echoes_correlation_id)
{
    BreakSessionAuthKeys keys = {true};
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u,
                                             1000, 1000u, 1u, false};
    BreakSessionConfig session_config = {0};
    BreakNetReactor *reactor = NULL;
    BreakSessionManager *manager = NULL;
    SnowAcceptor *acceptor = NULL;
    BreakNetOwnedMessage reply = {0};
    uint64_t connection = 0x90au;
    uint64_t outbound_connection = 0u;
    uint8_t server_nonce[16] = {0u};

    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    acceptor = break_session_auth_acceptor();
    reactor = break_net_reactor_create(&reactor_config);
    manager = break_session_manager_create(&session_config);
    ASSERT_NOT_NULL(acceptor);
    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_attach_reactor(manager, reactor));
    ASSERT_TRUE(break_net_reactor_set_acceptor(reactor, acceptor));
    ASSERT_TRUE(break_net_reactor_start(reactor));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, connection));
    ASSERT_TRUE(break_net_reactor_enqueue_correlated_message_for_test(
        reactor, connection, BREAK_NET_MESSAGE_ID_CHALLENGE, 1u, 0x5151u,
        server_nonce, sizeof(server_nonce)));
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 8u), 2u);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  reactor, &outbound_connection, &reply), BREAK_NET_EVENT_OK);
    ASSERT_EQ(reply.message_id, BREAK_NET_MESSAGE_ID_AUTH);
    ASSERT_EQ(reply.correlation_id, 0x5151u);
    break_net_message_release(&reply);
    ASSERT_TRUE(break_net_reactor_stop(reactor, 1000u));
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
    SnowAcceptorDestroy(acceptor);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
}

TEST(break_session_auth_configuration_is_new_state_only)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);

    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_bind(manager, 0x910u));
    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    ASSERT_TRUE(break_session_manager_begin_auth(manager, 0x910u));
    ASSERT_FALSE(break_session_set_auth(NULL, NULL));
    ASSERT_TRUE(break_session_manager_close(manager, 0x910u, 0u));
    ASSERT_EQ(break_session_manager_poll(manager, 1u), 1u);
    break_session_manager_destroy(manager);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
}

TEST(break_session_max_age_not_deferred_by_close_budget)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent opened = {0};
    BreakNetEvent auth = {0};
    const unsigned char payload = 0x6bu;
    BreakNetMessageView view = {BREAK_NET_MESSAGE_ID_AUTH, 1u, 1u,
                                &payload, sizeof(payload), 0u};
    uint64_t authenticated_at;
    uint64_t deadline;
    bool aged = false;
    size_t first_closed;
    size_t second_closed;
    BreakSessionState first_state;
    BreakSessionState second_state;
    BreakSessionState second_final_state;

    ASSERT_NOT_NULL(manager);
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x920u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    opened.connection_key = 0x921u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_AUTH, break_test_auth_handler, NULL));
    g_handler_result = true;
    auth.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    auth.connection_key = 0x921u;
    ASSERT_EQ(break_net_message_copy(&auth.message, &view), BREAK_NET_MESSAGE_OK);
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &auth));
    break_net_event_release(&auth);
    break_session_set_max_age(manager, 1u);
    ASSERT_TRUE(break_session_manager_close(manager, 0x920u, 0u));

    authenticated_at = break_session_monotonic_us();
    deadline = authenticated_at + UINT64_C(3000000);
    while (break_session_monotonic_us() < deadline && !aged) {
        aged = break_session_monotonic_us() - authenticated_at > UINT64_C(1000000);
        if (!aged) usleep(1000u);
    }
    first_closed = break_session_manager_poll(manager, 1u);
    first_state = break_session_manager_state(manager, 0x920u);
    second_state = break_session_manager_state(manager, 0x921u);
    second_closed = break_session_manager_poll(manager, 1u);
    second_final_state = break_session_manager_state(manager, 0x921u);
    break_session_manager_destroy(manager);

    ASSERT_TRUE(aged);
    ASSERT_EQ(first_closed, 1u);
    ASSERT_EQ(first_state, BREAK_SESSION_CLOSED);
    ASSERT_EQ(second_state, BREAK_SESSION_CLOSING);
    ASSERT_EQ(second_closed, 1u);
    ASSERT_EQ(second_final_state, BREAK_SESSION_CLOSED);
}

typedef struct BreakSessionAuthInterleaving {
    BreakNetAuthKeyFn set_fn;
    void *set_user;
    bool called;
    bool setter_result;
} BreakSessionAuthInterleaving;

static void break_session_auth_interleave_setter(void *user)
{
    BreakSessionAuthInterleaving *interleaving = (BreakSessionAuthInterleaving *)user;
    interleaving->called = true;
    interleaving->setter_result = break_session_set_auth(
        interleaving->set_fn, interleaving->set_user);
}

TEST(break_session_auth_set_during_new_v1_snapshot_is_rejected)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthInterleaving interleaving = {
        break_session_auth_key, &keys, false, false
    };
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent opened = {0};
    BreakNetEvent auth = {0};
    const unsigned char payload = 0x7cu;
    BreakNetMessageView view = {BREAK_NET_MESSAGE_ID_AUTH, 1u, 1u,
                                &payload, sizeof(payload), 0u};
    bool handled;
    bool cleanup_set;
    BreakSessionState state_after;

    ASSERT_NOT_NULL(manager);
    opened.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    opened.connection_key = 0x930u;
    ASSERT_TRUE(break_session_manager_apply_adapter_event(manager, &opened));
    ASSERT_TRUE(break_session_manager_set_message_handler(
        manager, BREAK_NET_MESSAGE_ID_AUTH, break_test_auth_handler, NULL));
    g_handler_result = true;
    auth.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    auth.connection_key = 0x930u;
    ASSERT_EQ(break_net_message_copy(&auth.message, &view), BREAK_NET_MESSAGE_OK);
    break_session_auth_set_test_hook_for_test(
        break_session_auth_interleave_setter, &interleaving);
    handled = break_session_manager_apply_adapter_event(manager, &auth);
    state_after = break_session_manager_state(manager, 0x930u);
    break_net_event_release(&auth);
    break_session_auth_set_test_hook_for_test(NULL, NULL);
    (void)break_session_manager_close(manager, 0x930u, 0u);
    (void)break_session_manager_poll(manager, 1u);
    break_session_manager_destroy(manager);
    cleanup_set = break_session_set_auth(NULL, NULL);

    ASSERT_TRUE(interleaving.called);
    ASSERT_FALSE(interleaving.setter_result);
    ASSERT_TRUE(handled);
    ASSERT_EQ(state_after, BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(cleanup_set);
}

TEST(break_session_auth_clear_during_new_v2_snapshot_is_rejected)
{
    BreakSessionAuthKeys keys = {0};
    BreakSessionAuthInterleaving interleaving = {NULL, NULL, false, false};
    BreakSessionAuthFixture fixture;
    uint8_t client_nonce[16] = {0x8du};
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 56u];
    size_t wire_size = 0u;
    bool terminated;
    bool cleanup_set;
    BreakSessionState state_after;

    ASSERT_TRUE(break_session_set_auth(break_session_auth_key, &keys));
    ASSERT_TRUE(break_session_auth_fixture_open(&fixture));
    ASSERT_TRUE(break_session_auth_make_v2(&fixture, break_session_auth_key_id,
                                           client_nonce, wire, &wire_size));
    break_session_auth_set_test_hook_for_test(
        break_session_auth_interleave_setter, &interleaving);
    ASSERT_EQ(break_session_wire_write_all(fixture.fd, wire, wire_size),
              (ssize_t)wire_size);
    terminated = break_session_auth_wait_terminal(&fixture);
    state_after = break_session_manager_state(fixture.manager, fixture.key);
    break_session_auth_set_test_hook_for_test(NULL, NULL);
    break_session_auth_fixture_close(&fixture);
    cleanup_set = break_session_set_auth(NULL, NULL);

    ASSERT_TRUE(interleaving.called);
    ASSERT_FALSE(interleaving.setter_result);
    ASSERT_TRUE(terminated);
    ASSERT_EQ(state_after, BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(cleanup_set);
}
#endif

TEST(break_session_public_registry_version_rejection_closes)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent message = {0};
    unsigned char payload = 0x91u;
    BreakSessionApplyStats stats = {0};
    bool handled;
    BreakSessionState state_after;
    BreakSessionApplyResult result_after;

    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_bind(manager, 0x940u));
    message.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    message.connection_key = 0x940u;
    message.message.message_id = BREAK_NET_MESSAGE_ID_AUTH;
    message.message.protocol_version = 3u;
    message.message.sequence = 1u;
    message.message.data = &payload;
    message.message.size = 1u;
    handled = break_session_manager_apply_adapter_event(manager, &message);
    state_after = break_session_manager_state(manager, 0x940u);
    result_after = break_session_manager_last_result(manager);
    break_session_manager_apply_stats(manager, &stats);
    break_session_manager_destroy(manager);

    ASSERT_FALSE(handled);
    ASSERT_EQ(state_after, BREAK_SESSION_CLOSING);
    ASSERT_EQ(result_after, BREAK_SESSION_APPLY_INVALID);
    ASSERT_EQ(stats.invalid, 1u);
}

TEST(break_session_public_registry_over_limit_closes_authenticating)
{
    BreakSessionConfig config = {0};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetEvent message = {0};
    unsigned char payload = 0xa2u;
    BreakSessionApplyStats stats = {0};
    bool handled;
    BreakSessionState state_after;
    BreakSessionApplyResult result_after;

    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_session_manager_bind(manager, 0x950u));
    ASSERT_TRUE(break_session_manager_begin_auth(manager, 0x950u));
    message.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    message.connection_key = 0x950u;
    message.message.message_id = BREAK_NET_MESSAGE_ID_AUTH;
    message.message.protocol_version = 1u;
    message.message.sequence = 1u;
    message.message.data = &payload;
    message.message.size = BREAK_NET_MAX_PAYLOAD_SIZE + 1u;
    handled = break_session_manager_apply_adapter_event(manager, &message);
    state_after = break_session_manager_state(manager, 0x950u);
    result_after = break_session_manager_last_result(manager);
    break_session_manager_apply_stats(manager, &stats);
    break_session_manager_destroy(manager);

    ASSERT_FALSE(handled);
    ASSERT_EQ(state_after, BREAK_SESSION_CLOSING);
    ASSERT_EQ(result_after, BREAK_SESSION_APPLY_INVALID);
    ASSERT_EQ(stats.invalid, 1u);
}

TEST(break_session_reopen_on_closed_key_rebinds_with_fresh_id)
{
    /* snow recycles connection-list slots, so a later connection can carry
     * the key of a finished one: OPENED on a CLOSED entry is a new session
     * (fresh id, NEW), while OPENED on a CLOSING entry stays stale. */
    BreakSessionConfig config = {0};
    BreakNetReactorConfig reactor_config = {BREAK_NET_DRIVE_STEP, 0, 4u, 0, 0u, 0u, false};
    BreakSessionManager *manager = break_session_manager_create(&config);
    BreakNetReactor *reactor = break_net_reactor_create(&reactor_config);
    BreakSessionId first_id;

    ASSERT_NOT_NULL(manager);
    ASSERT_NOT_NULL(reactor);
    ASSERT_TRUE(break_session_manager_attach_reactor(manager, reactor));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 0x303u));
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 1u), 1u);
    first_id = break_session_manager_session_id(manager, 0x303u);
    ASSERT_TRUE(break_session_manager_close(manager, 0x303u, 0u));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 0x303u));
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_STALE);
    ASSERT_EQ(break_session_manager_state(manager, 0x303u), BREAK_SESSION_CLOSED);
    ASSERT_FALSE(break_session_manager_bind(manager, 0x303u));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 0x303u));
    ASSERT_EQ(break_session_manager_poll_adapter(manager, 1u), 1u);
    ASSERT_EQ(break_session_manager_last_result(manager), BREAK_SESSION_APPLY_OK);
    ASSERT_EQ(break_session_manager_state(manager, 0x303u), BREAK_SESSION_NEW);
    ASSERT_TRUE(break_session_manager_session_id(manager, 0x303u) != first_id);
    break_net_reactor_destroy(reactor);
    break_session_manager_destroy(manager);
}

TEST(break_online_session_adapter_accepts_only_authenticated_identity)
{
    BreakSessionConfig session_config = {0};
    BreakSessionManager *manager = break_session_manager_create(&session_config);
    BreakLobbyConfig lobby_config = {1u, 2u};
    BreakLobby *lobby = NULL;
    BreakLobbyAuth auth;
    BreakLobbyRoomDesc desc = {"authenticated", 1u, 1u, 2u, true};
    BreakOnlineHandle room = {99u, 99u};
    BreakOnlineMemberHandle member = {{99u, 99u}, {99u, 99u}};
    BreakLobbyRoomInfo info;
    BreakSessionId session_id;

    ASSERT_NOT_NULL(manager);
    ASSERT_EQ(break_lobby_create(&lobby_config, &lobby), BREAK_RUNTIME_OK);
    auth.session = 0x717u;
    auth.source = break_online_session_auth(manager);
    ASSERT_TRUE(break_session_manager_bind(manager, auth.session));
    ASSERT_EQ(break_lobby_room_create(lobby, &auth, &desc, &room, &member),
              BREAK_RUNTIME_REJECTED);
    ASSERT_TRUE(break_session_manager_begin_auth(manager, auth.session));
    ASSERT_EQ(break_lobby_room_create(lobby, &auth, &desc, &room, &member),
              BREAK_RUNTIME_REJECTED);
    ASSERT_TRUE(break_session_manager_auth_succeeded(manager, auth.session));
    session_id = break_session_manager_session_id(manager, auth.session);
    ASSERT_EQ(break_lobby_room_create(lobby, &auth, &desc, &room, &member),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_lobby_room_info(lobby, room, &info), BREAK_RUNTIME_OK);
    ASSERT_EQ(info.host.session_id, session_id);
    ASSERT_EQ(info.host.player_id, session_id);
    ASSERT_TRUE(break_session_manager_close(manager, auth.session, 0u));
    ASSERT_EQ(break_lobby_disconnect(lobby, auth.session), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_lobby_room_count(lobby), 0u);
    break_lobby_destroy(lobby);
    break_session_manager_destroy(manager);
}

TEST_MAIN_BEGIN()
    RUN_TEST(break_envelope_round_trip_preserves_fields);
    RUN_TEST(break_envelope_uses_little_endian_wire_order);
    RUN_TEST(break_envelope_accepts_minimum_zero_and_exact_max_payloads);
    RUN_TEST(break_envelope_rejects_over_limit_unknown_id_and_version);
    RUN_TEST(break_envelope_rejects_malformed_lengths_and_bad_sequence);
    RUN_TEST(break_envelope_correlation_id_round_trips_on_the_wire);
    RUN_TEST(break_envelope_uncorrelated_frames_keep_the_base_layout);
    RUN_TEST(break_envelope_correlation_rejects_malformed_extension);
    RUN_TEST(stale_message_cannot_auth_write_reply_or_close_successor);
    RUN_TEST(external_mtls_authenticates_without_auth_v2_key_id);
    RUN_TEST(old_close_cannot_clear_successor_session);
    RUN_TEST(break_session_legal_transitions_and_unknown_connection);
    RUN_TEST(break_session_rejects_backward_transition_and_duplicate_auth);
    RUN_TEST(break_session_rejects_stale_event_after_close);
    RUN_TEST(break_session_enforces_capacity_duplicate_bind_and_closed_rebind_policy);
    RUN_TEST(break_session_rejects_session_id_overflow);
    RUN_TEST(break_session_applies_adapter_lifecycle_without_taking_payload_ownership);
    RUN_TEST(break_session_polls_adapter_and_dispatches_auth_phase);
    RUN_TEST(break_session_stale_close_watermark_rejects_queued_message);
    RUN_TEST(break_session_reopen_on_closed_key_rebinds_with_fresh_id);
    RUN_TEST(break_session_auth_handler_failure_closes_without_authenticating);
    RUN_TEST(break_session_ping_duplicate_is_idempotent_and_observable);
    RUN_TEST(break_session_message_rate_limit_drops_excess_per_connection);
    RUN_TEST(break_session_message_rate_limit_resets_with_rebound_connection);
    RUN_TEST(break_session_uses_attached_registry_phase_and_duplicate_policy);
    RUN_TEST(break_session_default_registry_allows_auth_in_new_and_ping_pre_auth);
    RUN_TEST(break_session_rejects_public_registry_count_out_of_bounds);
    RUN_TEST(break_session_poll_is_low_level_close_finalization);
    RUN_TEST(break_session_wire_auth_reaches_handler_and_sends_response);
    RUN_TEST(break_session_registry_auth_versions_match_crypto_mode);
    RUN_TEST(break_session_registry_enroll_messages_match_crypto_mode);
    RUN_TEST(break_session_registry_has_physics_sync_messages);
#ifdef BREAK_ENABLE_CRYPTO
    RUN_TEST(successor_recycling_preserves_auth_configuration_accounting);
    RUN_TEST(break_session_max_age_expires_at_poll);
    RUN_TEST(break_session_max_age_fails_closed_when_the_clock_fails);
    RUN_TEST(break_session_max_age_closes_a_session_authenticated_without_a_clock);
    RUN_TEST(break_session_max_age_counts_from_authentication);
    RUN_TEST(break_session_auth_v2_loopback_authenticates);
    RUN_TEST(break_session_auth_v2_tampered_tag_closes);
    RUN_TEST(break_session_auth_v2_unknown_key_closes);
    RUN_TEST(break_session_auth_configured_rejects_v1);
    RUN_TEST(break_session_auth_v2_replay_on_new_connection_closes);
    RUN_TEST(break_session_close_key_id_closes_only_that_identity);
    RUN_TEST(break_session_close_key_id_skips_sessions_without_a_key_id);
    RUN_TEST(break_session_key_id_reports_the_authenticated_key);
    RUN_TEST(break_session_key_id_is_false_before_auth_and_for_unknown_connections);
    RUN_TEST(break_session_key_id_is_false_after_revocation);
    RUN_TEST(break_session_keyring_reload_revokes_live_sessions);
    RUN_TEST(break_session_enroll_without_table_closes_without_reply);
    RUN_TEST(break_session_enroll_issues_a_key_that_authenticates_once);
    RUN_TEST(break_session_enroll_reply_never_reaches_a_connection_that_reused_the_key);
    RUN_TEST(break_session_enroll_reply_never_reaches_a_key_reused_in_thread_mode);
    RUN_TEST(break_session_enroll_on_authenticated_session_is_rejected);
    RUN_TEST(break_session_enroll_rejects_malformed_messages_and_late_setter);
    RUN_TEST(break_session_enroll_on_a_successor_identity_is_stale);
    RUN_TEST(break_session_reopen_reclaims_closing_entry_for_retired_identity);
    RUN_TEST(break_session_reopen_closing_requires_a_different_live_nonce);
    RUN_TEST(break_session_enroll_reply_echoes_the_correlation_id);
    RUN_TEST(break_session_enroll_unsent_reply_returns_the_code_and_key);
    RUN_TEST(break_session_enroll_refuses_a_plaintext_reactor_by_default);
    RUN_TEST(break_session_enroll_while_authenticating_is_phase_rejected);
    RUN_TEST(break_session_enroll_test_helper_injects_the_code);
    RUN_TEST(break_session_identity_rate_is_shared_across_reconnects);
    RUN_TEST(break_session_identity_rate_keys_by_the_authenticated_key_id);
    RUN_TEST(break_session_identity_rate_ignores_unauthenticated_traffic);
    RUN_TEST(break_session_challenge_client_helper_answers_auth_v2);
    RUN_TEST(break_session_challenge_client_helper_sends_the_configured_key_id);
    RUN_TEST(break_session_challenge_auth_reply_echoes_correlation_id);
    RUN_TEST(break_session_auth_configuration_is_new_state_only);
    RUN_TEST(break_session_max_age_not_deferred_by_close_budget);
    RUN_TEST(break_session_auth_set_during_new_v1_snapshot_is_rejected);
    RUN_TEST(break_session_auth_clear_during_new_v2_snapshot_is_rejected);
#endif
    RUN_TEST(break_session_public_registry_version_rejection_closes);
    RUN_TEST(break_session_public_registry_over_limit_closes_authenticating);
    RUN_TEST(break_online_session_adapter_accepts_only_authenticated_identity);
TEST_MAIN_END()
