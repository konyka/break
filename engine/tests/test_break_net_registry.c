#if !defined(_WIN32) && !defined(ENGINE_PLATFORM_WINDOWS)
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 199309L
#endif
#endif

#include "test_framework.h"
#include <network/break_net_envelope.h>
#include <network/break_projectile_replica.h>
#include <network/break_prediction_wire.h>
#include <network/break_net_adapter.h>
#ifdef BREAK_ENABLE_CRYPTO
#include <network/break_identity_directory_wire.h>
#endif
#include <snow/acceptor.h>
#include <snow/endpoint.h>
#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define BREAK_NET_REGISTRY_TEST_MESSAGE_ID 0x7fffu
#define BREAK_NET_REGISTRY_TEST_PAYLOAD_SIZE 12u

static uint64_t break_net_registry_test_monotonic_us(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000) +
           (uint64_t)now.tv_nsec / UINT64_C(1000);
}

static SnowAcceptor *break_net_registry_test_acceptor(void)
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

static int break_net_registry_test_connect(SnowAcceptor *acceptor)
{
    const SnowEndpoint *endpoint = SnowAcceptorEndpoint(acceptor);
    struct sockaddr_in address = {0};
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((uint16_t)SnowEndpointPort(endpoint));
    if (connect(fd, (const struct sockaddr *)&address, sizeof(address)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool break_net_registry_test_send_all(int fd, const uint8_t *data, size_t size)
{
    size_t sent = 0u;
    while (sent < size) {
        ssize_t result = send(fd, data + sent, size - sent, 0);
        if (result <= 0) return false;
        sent += (size_t)result;
    }
    return true;
}

static uint64_t break_net_registry_test_wait_opened(BreakNetReactor *reactor)
{
    uint64_t deadline = break_net_registry_test_monotonic_us() + UINT64_C(2000000);
    while (break_net_registry_test_monotonic_us() < deadline) {
        BreakNetEvent event = {0};
        if (!break_net_reactor_step(reactor, 5)) return 0u;
        while (break_net_reactor_poll_event(reactor, &event) == BREAK_NET_EVENT_OK) {
            uint64_t key = event.type == BREAK_NET_EVENT_CONNECTION_OPENED
                               ? event.connection_key : 0u;
            break_net_event_release(&event);
            if (key != 0u) return key;
        }
    }
    return 0u;
}

static BreakNetPollResult break_net_registry_test_wait_message(
    BreakNetReactor *reactor, BreakNetEvent *message)
{
    uint64_t deadline = break_net_registry_test_monotonic_us() + UINT64_C(2000000);
    while (break_net_registry_test_monotonic_us() < deadline) {
        if (!break_net_reactor_step(reactor, 5)) return BREAK_NET_EVENT_EMPTY;
        while (break_net_reactor_poll_event(reactor, message) == BREAK_NET_EVENT_OK) {
            if (message->type == BREAK_NET_EVENT_MESSAGE_RECEIVED) {
                return BREAK_NET_EVENT_OK;
            }
            break_net_event_release(message);
        }
    }
    return BREAK_NET_EVENT_EMPTY;
}

static bool break_net_registry_test_receive(BreakNetReactor *reactor, int fd,
                                            uint8_t *buffer, size_t size)
{
    size_t received = 0u;
    uint64_t deadline = break_net_registry_test_monotonic_us() + UINT64_C(2000000);
    while (received < size && break_net_registry_test_monotonic_us() < deadline) {
        struct pollfd pfd = {fd, POLLIN, 0};
        if (!break_net_reactor_step(reactor, 5)) return false;
        if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN) != 0) {
            ssize_t result = recv(fd, buffer + received, size - received, 0);
            if (result <= 0) return false;
            received += (size_t)result;
        }
    }
    return received == size;
}

TEST(null_reactor_registry_selection_uses_default) {
    ASSERT_TRUE(break_net_reactor_selected_registry_for_test(NULL) ==
                break_net_message_registry_default());
}

TEST(custom_registry_does_not_change_default_codec) {
    BreakNetMessageRegistry registry;
    break_net_message_registry_init(&registry);
    const BreakNetMessageDefinition definition = {
        BREAK_NET_REGISTRY_TEST_MESSAGE_ID, 1u, 1u, 12u,
        BREAK_NET_MESSAGE_PHASE_AUTHENTICATED,
        BREAK_NET_DUPLICATE_IDEMPOTENT
    };
    ASSERT_TRUE(break_net_message_registry_register(&registry, &definition));
    const uint8_t payload[12] = {0};
    BreakNetEnvelope input = {1u, BREAK_NET_REGISTRY_TEST_MESSAGE_ID, 0u, 1u, 7u, payload, sizeof(payload)};
    uint8_t encoded[64];
    size_t encoded_size = 99u;
    size_t wire_size;
    BreakNetEnvelopeContext context = {0};
    BreakNetEnvelope decoded;
    ASSERT_EQ(break_net_envelope_encode(&input, encoded, sizeof(encoded), &encoded_size),
              BREAK_NET_ENVELOPE_UNKNOWN_MESSAGE);
    ASSERT_EQ(break_net_envelope_encode_with_registry(
                  &registry, &input, encoded, sizeof(encoded), &encoded_size),
              BREAK_NET_ENVELOPE_OK);
    wire_size = encoded_size;
    ASSERT_EQ(break_net_envelope_decode_with_registry(
                  &registry, encoded, encoded_size, &decoded),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(decoded.correlation_id, 7u);
    ASSERT_EQ(break_net_envelope_decode_with_context_and_registry(
                  &registry, &context, encoded, encoded_size, &decoded),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(context.last_sequence, 1u);
    ASSERT_EQ(break_net_envelope_decode_with_context_and_registry(
                  &registry, &context, encoded, encoded_size, &decoded),
              BREAK_NET_ENVELOPE_INVALID_SEQUENCE);
    ASSERT_EQ(decoded.message_id, 0u);
    ASSERT_TRUE(decoded.payload == NULL);
    memset(&decoded, 0x5a, sizeof(decoded));
    ASSERT_EQ(break_net_envelope_decode_with_registry(
                  NULL, encoded, wire_size, &decoded),
              BREAK_NET_ENVELOPE_INVALID_ARGUMENT);
    ASSERT_EQ(decoded.message_id, 0u);
    ASSERT_TRUE(decoded.payload == NULL);
    ASSERT_EQ(break_net_envelope_decode_with_context_and_registry(
                  NULL, NULL, encoded, wire_size, &decoded),
              BREAK_NET_ENVELOPE_INVALID_ARGUMENT);
    ASSERT_EQ(decoded.message_id, 0u);
    ASSERT_EQ(break_net_envelope_encode_with_registry(
                  NULL, &input, encoded, sizeof(encoded), &encoded_size),
              BREAK_NET_ENVELOPE_INVALID_ARGUMENT);
    ASSERT_EQ(encoded_size, 0u);
}

TEST(reactor_registry_is_created_only_and_borrowed) {
    BreakNetReactorConfig config = {0};
    config.drive_mode = BREAK_NET_DRIVE_STEP;
    config.max_connections = 2u;
    BreakNetReactor *reactor = break_net_reactor_create(&config);
    BreakNetMessageRegistry registry;
    break_net_message_registry_init(&registry);
    ASSERT_NOT_NULL(reactor);
    ASSERT_FALSE(break_net_reactor_set_registry(NULL, &registry));
    ASSERT_FALSE(break_net_reactor_set_registry(reactor, NULL));
    ASSERT_TRUE(break_net_reactor_set_registry(reactor, &registry));
    break_net_reactor_destroy(reactor);
}

TEST(reactor_uses_borrowed_registry_for_real_adapter_traffic) {
    const BreakNetMessageDefinition definition = {
        BREAK_NET_REGISTRY_TEST_MESSAGE_ID, 1u, 1u, 12u,
        BREAK_NET_MESSAGE_PHASE_AUTHENTICATED,
        BREAK_NET_DUPLICATE_IDEMPOTENT
    };
    BreakNetReactorConfig config = {0};
    BreakNetMessageRegistry registry;
    BreakNetReactor *reactor;
    SnowAcceptor *acceptor;
    uint8_t payload[BREAK_NET_REGISTRY_TEST_PAYLOAD_SIZE] = {0};
    BreakNetEnvelope incoming = {
        1u, BREAK_NET_REGISTRY_TEST_MESSAGE_ID, 0u, 7u, 0u,
        payload, sizeof(payload)
    };
    uint8_t incoming_wire[64];
    size_t incoming_size = 0u;
    uint8_t outgoing_wire[64];
    BreakNetEnvelope outgoing;
    BreakNetEvent event = {0};
    uint64_t connection_key;
    uint64_t deadline;
    bool saw_default = false;
    bool saw_close = false;
    int fd;

    config.drive_mode = BREAK_NET_DRIVE_STEP;
    config.max_connections = 2u;
    config.empty_connection_timeout_ms = 1000;
    config.watchdog_interval_ms = 1000u;
    break_net_message_registry_init(&registry);
    ASSERT_TRUE(break_net_message_registry_register(&registry, &definition));
    reactor = break_net_reactor_create(&config);
    acceptor = break_net_registry_test_acceptor();
    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(acceptor);
    ASSERT_TRUE(break_net_reactor_set_acceptor(reactor, acceptor));
    ASSERT_TRUE(break_net_reactor_set_registry(reactor, &registry));
    ASSERT_TRUE(break_net_reactor_start(reactor));
    ASSERT_FALSE(break_net_reactor_set_registry(reactor, &registry));
    fd = break_net_registry_test_connect(acceptor);
    ASSERT_TRUE(fd >= 0);
    connection_key = break_net_registry_test_wait_opened(reactor);
    ASSERT_TRUE(connection_key != 0u);

    ASSERT_EQ(break_net_envelope_encode_with_registry(
                  &registry, &incoming, incoming_wire, sizeof(incoming_wire),
                  &incoming_size), BREAK_NET_ENVELOPE_OK);
    ASSERT_TRUE(break_net_registry_test_send_all(fd, incoming_wire, incoming_size));
    ASSERT_EQ(break_net_registry_test_wait_message(reactor, &event), BREAK_NET_EVENT_OK);
    ASSERT_EQ(event.message.message_id, BREAK_NET_REGISTRY_TEST_MESSAGE_ID);
    ASSERT_EQ(event.message.sequence, 7u);
    ASSERT_EQ(event.message.size, sizeof(payload));
    ASSERT_TRUE(memcmp(event.message.data, payload, sizeof(payload)) == 0);
    break_net_event_release(&event);

    ASSERT_EQ(break_net_reactor_send(reactor, connection_key,
                                     BREAK_NET_REGISTRY_TEST_MESSAGE_ID, 1u,
                                     payload, sizeof(payload)), BREAK_NET_SEND_OK);
    ASSERT_TRUE(break_net_registry_test_receive(
        reactor, fd, outgoing_wire, BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload)));
    ASSERT_EQ(break_net_envelope_decode_with_registry(
                  &registry, outgoing_wire,
                  BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload), &outgoing),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(outgoing.message_id, BREAK_NET_REGISTRY_TEST_MESSAGE_ID);
    ASSERT_EQ(outgoing.payload_size, sizeof(payload));
    ASSERT_TRUE(memcmp(outgoing.payload, payload, sizeof(payload)) == 0);

    ASSERT_EQ(break_net_reactor_send(reactor, connection_key,
                                     BREAK_NET_MESSAGE_ID_PING, 1u,
                                     payload, sizeof(payload)), BREAK_NET_SEND_OK);
    ASSERT_TRUE(break_net_reactor_step(reactor, 0));
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 1u);

    incoming.message_id = BREAK_NET_MESSAGE_ID_PING;
    incoming.sequence = 8u;
    ASSERT_EQ(break_net_envelope_encode(&incoming, incoming_wire,
                                        sizeof(incoming_wire), &incoming_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_TRUE(break_net_registry_test_send_all(fd, incoming_wire, incoming_size));
    deadline = break_net_registry_test_monotonic_us() + UINT64_C(2000000);
    while (break_net_registry_test_monotonic_us() < deadline &&
           !saw_default && !saw_close) {
        ASSERT_TRUE(break_net_reactor_step(reactor, 5));
        while (break_net_reactor_poll_event(reactor, &event) == BREAK_NET_EVENT_OK) {
            if (event.type == BREAK_NET_EVENT_MESSAGE_RECEIVED &&
                event.message.message_id == BREAK_NET_MESSAGE_ID_PING) {
                saw_default = true;
            }
            if (event.connection_key == connection_key &&
                (event.type == BREAK_NET_EVENT_CONNECTION_CLOSED ||
                 event.type == BREAK_NET_EVENT_TRANSPORT_ERROR)) {
                saw_close = true;
            }
            break_net_event_release(&event);
        }
    }
    ASSERT_FALSE(saw_default);
    ASSERT_TRUE(saw_close);

    close(fd);
    ASSERT_TRUE(break_net_reactor_stop(reactor, 1000u));
    break_net_reactor_destroy(reactor);
    SnowAcceptorDestroy(acceptor);
}

TEST(default_registry_accepts_exact_combat_payload_limits) {
    const BreakNetMessageDefinition *fire = break_net_message_registry_lookup(
        break_net_message_registry_default(), BREAK_NET_MESSAGE_ID_COMBAT_FIRE);
    const BreakNetMessageDefinition *event = break_net_message_registry_lookup(
        break_net_message_registry_default(), BREAK_NET_MESSAGE_ID_COMBAT_EVENT);
    ASSERT_NOT_NULL(fire);
    ASSERT_NOT_NULL(event);
    ASSERT_EQ(fire->payload_limit, 64u);
    ASSERT_EQ(event->payload_limit, 80u);
    ASSERT_EQ(fire->minimum_version, 1u);
    ASSERT_EQ(fire->maximum_version, 1u);
    ASSERT_EQ(event->minimum_version, 1u);
    ASSERT_EQ(event->maximum_version, 1u);
    ASSERT_EQ(fire->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
    ASSERT_EQ(event->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
    ASSERT_EQ(fire->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    ASSERT_EQ(event->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);

    uint8_t payload[80] = {0};
    BreakNetEnvelope input = {1u, BREAK_NET_MESSAGE_ID_COMBAT_EVENT, 0u, 1u, 0u,
                              payload, sizeof(payload)};
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload)];
    size_t written = 0u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(written, sizeof(wire));
    input.message_id = BREAK_NET_MESSAGE_ID_COMBAT_FIRE;
    input.payload_size = 64u;
    written = 0u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(written, BREAK_NET_ENVELOPE_HEADER_SIZE + 64u);
}

TEST(default_registry_accepts_exact_prediction_context_payload_limit) {
    const BreakNetMessageDefinition *definition = break_net_message_registry_lookup(
        break_net_message_registry_default(), BREAK_NET_MESSAGE_ID_PREDICTION_CONTEXT);
    ASSERT_NOT_NULL(definition);
    ASSERT_EQ(definition->minimum_version, 1u);
    ASSERT_EQ(definition->maximum_version, 1u);
    ASSERT_EQ(definition->payload_limit, 5840u);
    ASSERT_EQ(definition->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
    ASSERT_EQ(definition->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
    uint8_t payload[5840] = {0};
    BreakNetEnvelope input = {1u, BREAK_NET_MESSAGE_ID_PREDICTION_CONTEXT, 0u, 1u, 0u,
                              payload, sizeof(payload)};
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload)];
    size_t written = 0u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(written, sizeof(wire));
}

TEST(default_registry_bounds_projectile_replica_to_canonical_size) {
    const BreakNetMessageDefinition *definition = break_net_message_registry_lookup(
        break_net_message_registry_default(), BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA);
    ASSERT_NOT_NULL(definition);
    ASSERT_EQ(definition->minimum_version, BREAK_PROJECTILE_WIRE_VERSION);
    ASSERT_EQ(definition->maximum_version, BREAK_PROJECTILE_WIRE_VERSION);
    ASSERT_EQ(definition->payload_limit, BREAK_PROJECTILE_WIRE_BYTES);
    ASSERT_EQ(definition->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
    ASSERT_EQ(definition->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);

    uint8_t payload[BREAK_PROJECTILE_WIRE_BYTES + 1u] = {0};
    BreakNetEnvelope input = {1u, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA, 0u,
                              BREAK_PROJECTILE_WIRE_VERSION, 0u, payload,
                              BREAK_PROJECTILE_WIRE_BYTES};
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload)];
    size_t written = 0u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(written, BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_PROJECTILE_WIRE_BYTES);
    input.payload_size = BREAK_PROJECTILE_WIRE_BYTES - 1u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(written, BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_PROJECTILE_WIRE_BYTES - 1u);
    input.payload_size = BREAK_PROJECTILE_WIRE_BYTES + 1u;
    ASSERT_NEQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
               BREAK_NET_ENVELOPE_OK);
    input.payload_size = BREAK_PROJECTILE_WIRE_BYTES;
    input.protocol_version = BREAK_PROJECTILE_WIRE_VERSION + 1u;
    ASSERT_NEQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
               BREAK_NET_ENVELOPE_OK);
}

TEST(default_registry_accepts_largest_stepped_prediction_snapshot) {
    static uint8_t payload[BREAK_PREDICTION_WIRE_STEPPED_SNAPSHOT_SIZE(
        BREAK_PREDICTION_MAX_STATE_BYTES) + 1u];
    static uint8_t state[BREAK_PREDICTION_MAX_STATE_BYTES];
    static uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload)];
    const BreakNetMessageDefinition *definition = break_net_message_registry_lookup(
        break_net_message_registry_default(), BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT);
    ASSERT_NOT_NULL(definition);
    size_t len = 0u;
    ASSERT_EQ(break_prediction_wire_encode_snapshot_steps(
                  7u, 9u, state, BREAK_PREDICTION_MAX_STATE_BYTES, payload, sizeof(payload),
                  &len),
              BREAK_PREDICTION_OK);
    ASSERT_EQ(len, (size_t)BREAK_PREDICTION_WIRE_STEPPED_SNAPSHOT_SIZE(
                       BREAK_PREDICTION_MAX_STATE_BYTES));
    ASSERT_EQ(definition->payload_limit, len);
    BreakNetEnvelope input = {1u, BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT, 0u,
                              BREAK_PREDICTION_WIRE_VERSION, 0u, payload, len};
    size_t written = 0u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(written, BREAK_NET_ENVELOPE_HEADER_SIZE + len);
    input.payload_size = len + 1u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OVER_LIMIT);
}

#ifdef BREAK_ENABLE_CRYPTO
TEST(combat_and_identity_directory_registries_can_be_combined) {
    BreakNetMessageRegistry registry;
    break_identity_directory_message_registry(&registry);
    const BreakNetMessageRegistry *defaults = break_net_message_registry_default();
    ASSERT_TRUE(break_net_message_registry_register(
        &registry, break_net_message_registry_lookup(defaults, BREAK_NET_MESSAGE_ID_COMBAT_FIRE)));
    ASSERT_TRUE(break_net_message_registry_register(
        &registry, break_net_message_registry_lookup(defaults, BREAK_NET_MESSAGE_ID_COMBAT_EVENT)));
    ASSERT_EQ(registry.count, 6u);
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(default_registry_accepts_exact_combat_payload_limits);
    RUN_TEST(default_registry_accepts_exact_prediction_context_payload_limit);
    RUN_TEST(default_registry_bounds_projectile_replica_to_canonical_size);
    RUN_TEST(default_registry_accepts_largest_stepped_prediction_snapshot);
#ifdef BREAK_ENABLE_CRYPTO
    RUN_TEST(combat_and_identity_directory_registries_can_be_combined);
#endif
    RUN_TEST(null_reactor_registry_selection_uses_default);
    RUN_TEST(custom_registry_does_not_change_default_codec);
    RUN_TEST(reactor_registry_is_created_only_and_borrowed);
    RUN_TEST(reactor_uses_borrowed_registry_for_real_adapter_traffic);
TEST_MAIN_END()
