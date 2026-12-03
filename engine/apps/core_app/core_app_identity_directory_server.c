#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "core_app_identity_directory_server.h"

#include "core_app_identity_directory_store.h"

#include <network/break_net_adapter.h>
#include <network/break_net_envelope.h>
#include <network/break_session.h>
#include <platform/platform_fs.h>
#include <snow/acceptor.h>
#include <snow/endpoint.h>

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DIRECTORY_CONNECTION_CAPACITY 64u
#define DIRECTORY_EVENT_BUDGET 64u
#define DIRECTORY_PATH_CAPACITY PLATFORM_FS_PATH_CAPACITY
#define DIRECTORY_FULL_INTERVAL_MS 1000u
#define DIRECTORY_STOP_TIMEOUT_MS 10u

typedef struct DirectoryConnectionState {
    u64 key;
    u64 epoch;
    u64 last_full_ms;
    bool used;
    bool outstanding;
    bool last_full_valid;
} DirectoryConnectionState;

struct CoreAppIdentityDirectoryServer {
    CoreAppIdentityDirectoryServerConfig config;
    char bind[128];
    char tls_cert[DIRECTORY_PATH_CAPACITY];
    char tls_key[DIRECTORY_PATH_CAPACITY];
    char tls_client_ca[DIRECTORY_PATH_CAPACITY];
    char storage[DIRECTORY_PATH_CAPACITY];
    char port_file[DIRECTORY_PATH_CAPACITY];
    BreakNetMessageRegistry registry;
    BreakNetReactor *reactor;
    BreakSessionManager *manager;
    CoreAppIdentityDirectoryStore *store;
    SnowAcceptor *acceptor;
    DirectoryConnectionState connections[DIRECTORY_CONNECTION_CAPACITY];
    const BreakNetEvent *current_event;
    CoreAppIdentityDirectoryServerStats stats;
    CoreAppIdentityDirectoryServerResult diagnostic_results[
        CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COUNT];
    bool diagnostic_valid[CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COUNT];
    bool started;
    atomic_bool stop_requested;
    bool fatal;
    bool port_file_written;
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    bool crash_after_commit;
    bool cleanup_failure_for_test;
    bool inject_port_commit;
    PlatformAtomicCommitResult injected_port_commit;
    char request_journal_path[DIRECTORY_PATH_CAPACITY];
    FILE *request_journal;
#endif
};

static bool directory_copy(char *out, usize capacity, const char *value, bool required)
{
    usize length;
    if (value == NULL) return !required;
    length = strlen(value);
    if ((required && length == 0u) || length >= capacity) return false;
    memcpy(out, value, length + 1u);
    return true;
}

static CoreAppIdentityDirectoryServerStageStats *directory_stage_stats(
    CoreAppIdentityDirectoryServer *server, CoreAppIdentityDirectoryServerStage stage)
{
    switch (stage) {
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION:
        return &server->stats.initialization;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_LOCK:
        return &server->stats.lock;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_READ:
        return &server->stats.read;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COMMIT:
        return &server->stats.commit;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RECOVERY:
        return &server->stats.recovery;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RESPONSE_SEND:
        return &server->stats.response_send;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_STOP:
        return &server->stats.stop;
    default:
        return NULL;
    }
}

static void directory_observe(CoreAppIdentityDirectoryServer *server,
                              CoreAppIdentityDirectoryServerStage stage,
                              CoreAppIdentityDirectoryServerResult result)
{
    CoreAppIdentityDirectoryServerStageStats *stats;
    const BreakIdentityDirectorySnapshot *snapshot;
    u64 revision = 0u;
    if (server == NULL || result == CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_NONE ||
        result >= CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_COUNT) {
        return;
    }
    stats = directory_stage_stats(server, stage);
    if (stats == NULL) return;
    switch (result) {
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK:
        ++stats->ok;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED:
        ++stats->failed;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_BUSY:
        ++stats->busy;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_CONFLICT:
        ++stats->conflict;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_RETRY_LATER:
        ++stats->retry_later;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_TIMEOUT:
        ++stats->timeout;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OVERLOADED:
        ++stats->overloaded;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_STALE:
        ++stats->stale;
        break;
    default:
        return;
    }
    if (server->diagnostic_valid[stage] && server->diagnostic_results[stage] == result) return;
    server->diagnostic_valid[stage] = true;
    server->diagnostic_results[stage] = result;
    if (server->config.diagnostic == NULL) return;
    if (server->store != NULL) {
        snapshot = core_app_identity_directory_store_snapshot(server->store);
        if (snapshot != NULL) revision = snapshot->revision;
    }
    server->config.diagnostic(server->config.diagnostic_user, stage, result, revision);
}

static CoreAppIdentityDirectoryServerResult directory_store_result(
    CoreAppIdentityDirectoryStoreResult result)
{
    switch (result) {
    case CORE_APP_IDENTITY_DIRECTORY_STORE_OK:
        return CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK;
    case CORE_APP_IDENTITY_DIRECTORY_STORE_BUSY:
        return CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_BUSY;
    case CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT:
        return CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_CONFLICT;
    case CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER:
    case CORE_APP_IDENTITY_DIRECTORY_STORE_CAPACITY_FULL:
        return CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_RETRY_LATER;
    default:
        return CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED;
    }
}

static void directory_observe_store(CoreAppIdentityDirectoryServer *server,
                                    CoreAppIdentityDirectoryStoreOutcome outcome)
{
    CoreAppIdentityDirectoryServerStage stage;
    if (outcome.stage == CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE && outcome.changed) {
        stage = CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COMMIT;
        directory_observe(server, stage, directory_store_result(outcome.result));
        return;
    }
    switch (outcome.stage) {
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK:
        stage = CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_LOCK;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ:
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE:
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_CLOSE:
        stage = CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_READ;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE:
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_COMMIT:
        stage = CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COMMIT;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER:
        stage = CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RECOVERY;
        break;
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_OPEN:
    case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RANDOM:
        stage = CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION;
        break;
    default:
        return;
    }
    directory_observe(server, stage, directory_store_result(outcome.result));
}

#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
static bool directory_journal_resolve_for_test(
    CoreAppIdentityDirectoryServer *server,
    const BreakIdentityDirectoryResolveRequest *request)
{
    static const char hex[] = "0123456789abcdef";
    char key_id[17];
    char line[32];
    int length;
    if (server == NULL || request == NULL) return false;
    if (server->request_journal == NULL) return true;
    for (u32 i = 0u; i < 8u; ++i) {
        key_id[i * 2u] = hex[request->key_id[i] >> 4u];
        key_id[i * 2u + 1u] = hex[request->key_id[i] & 0x0fu];
    }
    key_id[16] = '\0';
    length = snprintf(line, sizeof(line), "resolve %s %u\n", key_id,
                      (unsigned)request->candidate_slot);
    return length > 0 && (usize)length < sizeof(line) &&
           fwrite(line, 1u, (usize)length, server->request_journal) == (usize)length;
}
#endif

static bool directory_clock_ms(u64 *out_ms)
{
    struct timespec now;
    if (out_ms == NULL || clock_gettime(CLOCK_MONOTONIC, &now) != 0) return false;
    *out_ms = (u64)now.tv_sec * 1000u + (u64)now.tv_nsec / 1000000u;
    return true;
}

static u64 directory_rate_clock(void *user)
{
    CoreAppIdentityDirectoryServer *server = (CoreAppIdentityDirectoryServer *)user;
    u64 now = 0u;
    if (!directory_clock_ms(&now)) {
        server->fatal = true;
        server->stop_requested = true;
    }
    return now;
}

static bool directory_parse_bind(const char *text, char *host, usize host_capacity, int *out_port)
{
    const char *colon;
    const char *p;
    usize host_length;
    u32 port = 0u;
    u32 dots = 0u;
    u32 digits = 0u;
    u32 octet = 0u;
    usize i;
    if (text == NULL || host == NULL || out_port == NULL || host_capacity == 0u) return false;
    colon = strrchr(text, ':');
    if (colon == NULL || colon == text) return false;
    host_length = (usize)(colon - text);
    if (host_length >= host_capacity) return false;
    for (i = 0u; i < host_length; ++i) {
        char ch = text[i];
        if (ch == '.') {
            if (digits == 0u) return false;
            ++dots;
            digits = 0u;
            octet = 0u;
        } else if (ch >= '0' && ch <= '9') {
            octet = octet * 10u + (u32)(ch - '0');
            if (++digits > 3u || octet > 255u) return false;
        } else {
            return false;
        }
    }
    if (dots != 3u || digits == 0u) return false;
    p = colon + 1;
    if (*p == '\0') return false;
    while (*p != '\0') {
        if (*p < '0' || *p > '9') return false;
        port = port * 10u + (u32)(*p - '0');
        if (port > 65535u) return false;
        ++p;
    }
    memcpy(host, text, host_length);
    host[host_length] = '\0';
    *out_port = (int)port;
    return true;
}

static bool directory_write_port_file(CoreAppIdentityDirectoryServer *server)
{
    PlatformAtomicWriter *writer;
    PlatformAtomicCommitResult committed;
    const SnowEndpoint *endpoint;
    char text[16];
    int length;
    int port;
    if (server->port_file[0] == '\0') return true;
    endpoint = SnowAcceptorEndpoint(server->acceptor);
    if (endpoint == NULL) return false;
    port = SnowEndpointPort(endpoint);
    if (port < 0 || port > 65535) return false;
    length = snprintf(text, sizeof(text), "%u\n", (unsigned)port);
    writer = platform_atomic_writer_open(server->port_file);
    if (writer == NULL) return false;
    if (length <= 0 || !platform_atomic_writer_write(writer, text, (usize)length)) {
        platform_atomic_writer_abort(writer);
        return false;
    }
    committed = platform_atomic_writer_commit_status(writer);
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    if (server->inject_port_commit) committed = server->injected_port_commit;
#endif
    if (committed != PLATFORM_ATOMIC_SUCCESS_DURABLE) return false;
    server->port_file_written = true;
    return true;
}

static void directory_on_event(void *user, const BreakNetEventInfo *info)
{
    CoreAppIdentityDirectoryServer *server = (CoreAppIdentityDirectoryServer *)user;
    if (server != NULL && info != NULL && !info->queued) {
        server->fatal = true;
        server->stop_requested = true;
    }
}

static DirectoryConnectionState *directory_find_connection(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch)
{
    u32 i;
    for (i = 0u; i < DIRECTORY_CONNECTION_CAPACITY; ++i) {
        DirectoryConnectionState *connection = &server->connections[i];
        if (connection->used && connection->key == key && connection->epoch == epoch) {
            return connection;
        }
    }
    return NULL;
}

static bool directory_note_opened(CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch)
{
    DirectoryConnectionState *free_connection = NULL;
    u32 i;
    if (key == 0u || epoch == 0u) return false;
    for (i = 0u; i < DIRECTORY_CONNECTION_CAPACITY; ++i) {
        DirectoryConnectionState *connection = &server->connections[i];
        if (connection->used && connection->key == key) {
            if (connection->epoch == epoch) return true;
            memset(connection, 0, sizeof(*connection));
            connection->used = true;
            connection->key = key;
            connection->epoch = epoch;
            return true;
        }
        if (!connection->used && free_connection == NULL) free_connection = connection;
    }
    if (free_connection == NULL) return false;
    free_connection->used = true;
    free_connection->key = key;
    free_connection->epoch = epoch;
    return true;
}

static void directory_note_closed(CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch)
{
    DirectoryConnectionState *connection = directory_find_connection(server, key, epoch);
    if (connection != NULL) memset(connection, 0, sizeof(*connection));
}

static void directory_close_connection(CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch)
{
    if (break_net_reactor_close_if_epoch(server->reactor, key, epoch)) {
        (void)break_session_manager_close(server->manager, key, 0u);
    }
}

static DirectoryConnectionState *directory_message_connection(
    CoreAppIdentityDirectoryServer *server, u64 key)
{
    const BreakNetEvent *event = server->current_event;
    DirectoryConnectionState *connection;
    if (server->fatal || server->stop_requested) return NULL;
    if (event == NULL || event->type != BREAK_NET_EVENT_MESSAGE_RECEIVED ||
        event->connection_key != key || event->connection_epoch == 0u ||
        !break_net_reactor_connection_matches_epoch(server->reactor, key,
                                                    event->connection_epoch)) {
        ++server->stats.stale_dropped;
        return NULL;
    }
    connection = directory_find_connection(server, key, event->connection_epoch);
    if (connection == NULL) ++server->stats.stale_dropped;
    return connection;
}

static void directory_handle_send_result(CoreAppIdentityDirectoryServer *server,
                                         u64 key, u64 epoch, BreakNetSendResult sent)
{
    CoreAppIdentityDirectoryServerResult result = CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK;
    if (sent == BREAK_NET_SEND_OVERLOAD) {
        ++server->stats.overloaded;
        result = CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OVERLOADED;
    } else if (sent == BREAK_NET_SEND_STALE) {
        ++server->stats.stale_dropped;
        result = CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_STALE;
    } else if (sent != BREAK_NET_SEND_OK) {
        if (sent == BREAK_NET_SEND_INVALID) ++server->stats.protocol_errors;
        result = CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED;
    }
    directory_observe(server, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RESPONSE_SEND, result);
    if (sent == BREAK_NET_SEND_OK) return;
    directory_close_connection(server, key, epoch);
}

static BreakNetSendResult directory_send_resolve(CoreAppIdentityDirectoryServer *server,
                                                 u64 key, u64 epoch, u64 correlation,
                                                 const BreakIdentityDirectoryResolveResult *result,
                                                 bool close_after_send)
{
    u8 encoded[BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE];
    if (server->fatal || server->stop_requested) return BREAK_NET_SEND_CLOSED;
    if (!break_identity_directory_encode_resolve_result(result, encoded, sizeof(encoded))) {
        return BREAK_NET_SEND_INVALID;
    }
    if (close_after_send) {
        return break_net_reactor_send_and_close_if_epoch(
            server->reactor, key, epoch, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT,
            BREAK_NET_PROTOCOL_VERSION, correlation, encoded, sizeof(encoded));
    }
    return break_net_reactor_send_if_epoch(
        server->reactor, key, epoch, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT,
        BREAK_NET_PROTOCOL_VERSION, correlation, encoded, sizeof(encoded));
}

static BreakNetSendResult directory_send_snapshot(CoreAppIdentityDirectoryServer *server,
                                                  u64 key, u64 epoch, u64 correlation,
                                                  const BreakIdentityDirectorySnapshotResult *result,
                                                  bool close_after_send)
{
    u8 encoded[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE];
    usize encoded_size = 0u;
    if (server->fatal || server->stop_requested) return BREAK_NET_SEND_CLOSED;
    if (!break_identity_directory_encode_snapshot_result(result, encoded, sizeof(encoded),
                                                         &encoded_size)) {
        return BREAK_NET_SEND_INVALID;
    }
    if (close_after_send) {
        return break_net_reactor_send_and_close_if_epoch(
            server->reactor, key, epoch, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT,
            BREAK_NET_PROTOCOL_VERSION, correlation, encoded, encoded_size);
    }
    return break_net_reactor_send_if_epoch(
        server->reactor, key, epoch, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT,
        BREAK_NET_PROTOCOL_VERSION, correlation, encoded, encoded_size);
}

static void directory_resolve_invalid(CoreAppIdentityDirectoryServer *server,
                                      DirectoryConnectionState *connection, u64 correlation)
{
    const BreakIdentityDirectorySnapshot *confirmed =
        core_app_identity_directory_store_snapshot(server->store);
    BreakIdentityDirectoryResolveResult result;
    BreakNetSendResult sent;
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_INVALID;
    result.revision = confirmed->revision;
    result.epoch = confirmed->epoch;
    ++server->stats.protocol_errors;
    sent = directory_send_resolve(server, connection->key, connection->epoch, correlation,
                                  &result, true);
    directory_handle_send_result(server, connection->key, connection->epoch, sent);
}

static bool directory_on_resolve(BreakConnectionKey key, const BreakNetOwnedMessage *message,
                                 void *user_data)
{
    CoreAppIdentityDirectoryServer *server = (CoreAppIdentityDirectoryServer *)user_data;
    DirectoryConnectionState *connection = directory_message_connection(server, key);
    BreakIdentityDirectoryResolveRequest request;
    BreakIdentityDirectoryResolveResult result;
    BreakIdentityDirectoryRecord record;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    bool recovery_attempted = false;
    const BreakIdentityDirectorySnapshot *confirmed;
    BreakNetSendResult sent;
    if (connection == NULL) return true;
    if (connection->outstanding) {
        ++server->stats.protocol_errors;
        directory_close_connection(server, connection->key, connection->epoch);
        return true;
    }
    connection->outstanding = true;
    if (message->correlation_id == 0u ||
        !break_identity_directory_decode_resolve_request(message->data, message->size, &request)) {
        directory_resolve_invalid(server, connection, message->correlation_id);
        return true;
    }
    if (!break_net_reactor_connection_matches_epoch(server->reactor, key,
                                                    connection->epoch)) {
        ++server->stats.stale_dropped;
        return true;
    }
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    if (!directory_journal_resolve_for_test(server, &request)) {
        server->fatal = true;
        server->stop_requested = true;
        return true;
    }
#endif
    memset(&record, 0, sizeof(record));
    if (core_app_identity_directory_store_needs_recovery(server->store)) {
        CoreAppIdentityDirectoryStoreOutcome recovery =
            core_app_identity_directory_store_recover(server->store);
        recovery_attempted = true;
        directory_observe_store(server, recovery);
    }
    outcome = core_app_identity_directory_store_resolve(server->store, request.key_id,
                                                        request.candidate_slot, &record);
    if ((!recovery_attempted || outcome.stage != CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER) &&
        (outcome.changed || (outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK &&
                             outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_CAPACITY_FULL))) {
        directory_observe_store(server, outcome);
    }
    confirmed = core_app_identity_directory_store_snapshot(server->store);
    memset(&result, 0, sizeof(result));
    memcpy(result.key_id, request.key_id, 8u);
    result.revision = confirmed->revision;
    result.epoch = confirmed->epoch;
    if (outcome.result == CORE_APP_IDENTITY_DIRECTORY_STORE_OK) {
        result.status = BREAK_IDENTITY_DIRECTORY_OK;
        result.preferred_slot = record.preferred_slot;
        ++server->stats.resolve_ok;
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
        if (server->crash_after_commit && outcome.changed) _exit(70);
#endif
    } else if (outcome.result == CORE_APP_IDENTITY_DIRECTORY_STORE_CAPACITY_FULL) {
        result.status = BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL;
    } else {
        result.status = BREAK_IDENTITY_DIRECTORY_RETRY_LATER;
        ++server->stats.storage_retries;
    }
    sent = directory_send_resolve(server, connection->key, connection->epoch,
                                  message->correlation_id, &result, false);
    directory_handle_send_result(server, connection->key, connection->epoch, sent);
    return true;
}

static void directory_snapshot_invalid(CoreAppIdentityDirectoryServer *server,
                                       DirectoryConnectionState *connection, u64 correlation)
{
    const BreakIdentityDirectorySnapshot *confirmed =
        core_app_identity_directory_store_snapshot(server->store);
    BreakIdentityDirectorySnapshotResult result;
    BreakNetSendResult sent;
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_INVALID;
    result.snapshot.epoch = confirmed->epoch;
    result.snapshot.revision = confirmed->revision;
    result.snapshot.hash = confirmed->hash;
    ++server->stats.protocol_errors;
    sent = directory_send_snapshot(server, connection->key, connection->epoch, correlation,
                                   &result, true);
    directory_handle_send_result(server, connection->key, connection->epoch, sent);
}

static bool directory_on_snapshot(BreakConnectionKey key, const BreakNetOwnedMessage *message,
                                  void *user_data)
{
    CoreAppIdentityDirectoryServer *server = (CoreAppIdentityDirectoryServer *)user_data;
    DirectoryConnectionState *connection = directory_message_connection(server, key);
    BreakIdentityDirectorySnapshotRequest request;
    BreakIdentityDirectorySnapshotResult result;
    const BreakIdentityDirectorySnapshot *confirmed;
    BreakNetSendResult sent;
    bool full = false;
    u64 now_ms = 0u;
    if (connection == NULL) return true;
    if (connection->outstanding) {
        ++server->stats.protocol_errors;
        directory_close_connection(server, connection->key, connection->epoch);
        return true;
    }
    connection->outstanding = true;
    if (message->correlation_id == 0u ||
        !break_identity_directory_decode_snapshot_request(message->data, message->size, &request)) {
        directory_snapshot_invalid(server, connection, message->correlation_id);
        return true;
    }
    if (!break_net_reactor_connection_matches_epoch(server->reactor, key,
                                                    connection->epoch)) {
        ++server->stats.stale_dropped;
        return true;
    }
    confirmed = core_app_identity_directory_store_snapshot(server->store);
    memset(&result, 0, sizeof(result));
    result.snapshot.epoch = confirmed->epoch;
    result.snapshot.revision = confirmed->revision;
    result.snapshot.hash = confirmed->hash;
    if (!request.force_full && request.known_revision == confirmed->revision &&
        memcmp(request.epoch.bytes, confirmed->epoch.bytes, 16u) == 0 &&
        memcmp(request.known_hash.bytes, confirmed->hash.bytes, 32u) == 0) {
        result.status = BREAK_IDENTITY_DIRECTORY_UNCHANGED;
    } else {
        full = true;
        if (!directory_clock_ms(&now_ms)) {
            server->fatal = true;
            server->stop_requested = true;
            directory_close_connection(server, connection->key, connection->epoch);
            return true;
        }
        if (connection->last_full_valid &&
            now_ms - connection->last_full_ms < DIRECTORY_FULL_INTERVAL_MS) {
            result.status = BREAK_IDENTITY_DIRECTORY_RETRY_LATER;
            full = false;
        } else {
            result.status = BREAK_IDENTITY_DIRECTORY_OK;
            result.snapshot = *confirmed;
        }
    }
    ++server->stats.snapshots;
    sent = directory_send_snapshot(server, connection->key, connection->epoch,
                                   message->correlation_id, &result, false);
    if (sent == BREAK_NET_SEND_OK && full) {
        connection->last_full_ms = now_ms;
        connection->last_full_valid = true;
    }
    directory_handle_send_result(server, connection->key, connection->epoch, sent);
    return true;
}

static void directory_apply_event(CoreAppIdentityDirectoryServer *server,
                                  const BreakNetEvent *event)
{
    BreakSessionState state;
    bool authenticated;
    bool applied;
    if (server->fatal || server->stop_requested) return;
    switch (event->type) {
    case BREAK_NET_EVENT_CONNECTION_OPENED:
        if (!directory_note_opened(server, event->connection_key, event->connection_epoch) ||
            !break_session_manager_apply_adapter_event(server->manager, event)) {
            ++server->stats.overloaded;
            directory_close_connection(server, event->connection_key, event->connection_epoch);
        }
        return;
    case BREAK_NET_EVENT_SEND_DRAINED:
        {
            DirectoryConnectionState *connection = directory_find_connection(
                server, event->connection_key, event->connection_epoch);
            if (connection != NULL) connection->outstanding = false;
        }
        return;
    case BREAK_NET_EVENT_CONNECTION_CLOSED:
    case BREAK_NET_EVENT_TRANSPORT_ERROR:
        (void)break_session_manager_apply_adapter_event(server->manager, event);
        directory_note_closed(server, event->connection_key, event->connection_epoch);
        return;
    case BREAK_NET_EVENT_MESSAGE_RECEIVED:
        break;
    default:
        return;
    }

    state = break_session_manager_state(server->manager, event->connection_key);
    authenticated = state == BREAK_SESSION_AUTHENTICATED;
    if (state == BREAK_SESSION_NEW) {
        authenticated = event->connection_epoch != 0u &&
            break_net_reactor_connection_matches_epoch(
                server->reactor, event->connection_key, event->connection_epoch) &&
            break_session_manager_auth_succeeded_external(
                server->manager, event->connection_key, event->connection_epoch,
                BREAK_SESSION_AUTH_EXTERNAL_MTLS);
        if (!authenticated) {
            ++server->stats.stale_dropped;
            return;
        }
        ++server->stats.authenticated;
    }
    if (!authenticated) return;
    server->current_event = event;
    applied = break_session_manager_apply_adapter_event(server->manager, event);
    server->current_event = NULL;
    if (!applied) {
        BreakSessionApplyResult result = break_session_manager_last_result(server->manager);
        if (result == BREAK_SESSION_APPLY_RATE_LIMITED) {
            ++server->stats.overloaded;
        } else if (result == BREAK_SESSION_APPLY_STALE ||
                   result == BREAK_SESSION_APPLY_UNKNOWN) {
            ++server->stats.stale_dropped;
        }
    }
}

static void directory_process_events(CoreAppIdentityDirectoryServer *server)
{
    u32 processed = 0u;
    BreakNetEvent event;
    while (!server->fatal && !server->stop_requested && processed < DIRECTORY_EVENT_BUDGET &&
           break_net_reactor_poll_event(server->reactor, &event) == BREAK_NET_EVENT_OK) {
        directory_apply_event(server, &event);
        break_net_event_release(&event);
        ++processed;
    }
    if (break_net_reactor_event_queue_empty(server->reactor)) {
        (void)break_session_manager_poll(server->manager, DIRECTORY_EVENT_BUDGET);
    }
}

CoreAppIdentityDirectoryServer *core_app_identity_directory_server_create(
    const CoreAppIdentityDirectoryServerConfig *config)
{
    CoreAppIdentityDirectoryServer *server;
    CoreAppIdentityDirectoryStoreConfig store_config;
    CoreAppIdentityDirectoryStoreOutcome store_outcome;
    BreakNetReactorConfig reactor_config;
    BreakSessionConfig session_config;
    BreakSessionMessageRateConfig rate_config;
    if (config == NULL) return NULL;
    server = (CoreAppIdentityDirectoryServer *)calloc(1u, sizeof(*server));
    if (server == NULL) return NULL;
    atomic_init(&server->stop_requested, false);
    if (!directory_copy(server->bind, sizeof(server->bind), config->bind, true) ||
        !directory_copy(server->tls_cert, sizeof(server->tls_cert), config->tls_cert, true) ||
        !directory_copy(server->tls_key, sizeof(server->tls_key), config->tls_key, true) ||
        !directory_copy(server->tls_client_ca, sizeof(server->tls_client_ca),
                        config->tls_client_ca, true) ||
        !directory_copy(server->storage, sizeof(server->storage), config->storage, true) ||
        !directory_copy(server->port_file, sizeof(server->port_file), config->port_file, false)) {
        free(server);
        return NULL;
    }
    server->config.bind = server->bind;
    server->config.tls_cert = server->tls_cert;
    server->config.tls_key = server->tls_key;
    server->config.tls_client_ca = server->tls_client_ca;
    server->config.storage = server->storage;
    server->config.port_file = server->port_file[0] != '\0' ? server->port_file : NULL;
    server->config.initialize = config->initialize;
    server->config.diagnostic = config->diagnostic;
    server->config.diagnostic_user = config->diagnostic_user;

    memset(&store_config, 0, sizeof(store_config));
    store_config.path = server->storage;
    store_config.initialize = config->initialize;
    server->store = core_app_identity_directory_store_create(&store_config, &store_outcome);
    if (server->store == NULL ||
        store_outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) {
        directory_observe_store(server, store_outcome);
        directory_observe(server, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION,
                          CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED);
        free(server);
        return NULL;
    }
    directory_observe(server, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION,
                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK);
    break_identity_directory_message_registry(&server->registry);
    memset(&reactor_config, 0, sizeof(reactor_config));
    reactor_config.drive_mode = BREAK_NET_DRIVE_STEP;
    reactor_config.max_connections = DIRECTORY_CONNECTION_CAPACITY;
    reactor_config.empty_connection_timeout_ms = 1000;
    reactor_config.watchdog_interval_ms = 1000u;
    reactor_config.step_timeout_ms = 10u;
    reactor_config.fair_outbound_admission = true;
    server->reactor = break_net_reactor_create(&reactor_config);
    memset(&session_config, 0, sizeof(session_config));
    session_config.max_sessions = DIRECTORY_CONNECTION_CAPACITY;
    session_config.first_session_id = 1u;
    session_config.registry = &server->registry;
    server->manager = break_session_manager_create(&session_config);
    memset(&rate_config, 0, sizeof(rate_config));
    rate_config.msg_per_sec = 32u;
    rate_config.msg_burst = 64u;
    rate_config.byte_per_sec = 4096u;
    rate_config.byte_burst = 8192u;
    rate_config.clock = directory_rate_clock;
    rate_config.clock_user = server;
    if (server->reactor == NULL || server->manager == NULL ||
        !break_net_reactor_set_registry(server->reactor, &server->registry) ||
        !break_net_reactor_set_event_hook(server->reactor, directory_on_event, server) ||
        !break_session_manager_attach_reactor(server->manager, server->reactor) ||
        !break_session_manager_set_message_rate(server->manager, &rate_config) ||
        !break_session_manager_set_message_handler(
            server->manager, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
            directory_on_resolve, server) ||
        !break_session_manager_set_message_handler(
            server->manager, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT,
            directory_on_snapshot, server)) {
        directory_observe(server, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION,
                          CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED);
        break_session_manager_destroy(server->manager);
        break_net_reactor_destroy(server->reactor);
        (void)core_app_identity_directory_store_destroy(server->store);
        free(server);
        return NULL;
    }
    return server;
}

static bool directory_start_failed(CoreAppIdentityDirectoryServer *server)
{
    directory_observe(server, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION,
                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED);
    return false;
}

bool core_app_identity_directory_server_start(CoreAppIdentityDirectoryServer *server)
{
    SnowEndpoint *endpoint = NULL;
    SnowStatus status;
    BreakNetTlsConfig tls;
    BreakNetRateLimitConfig limits;
    char host[64];
    int port;
    if (server == NULL) return false;
    if (server->started || server->stop_requested || server->fatal ||
        !directory_parse_bind(server->bind, host, sizeof(host), &port)) {
        return directory_start_failed(server);
    }
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    if (server->request_journal_path[0] != '\0' && server->request_journal == NULL) {
        server->request_journal = fopen(server->request_journal_path, "wb");
        if (server->request_journal == NULL) return directory_start_failed(server);
        if (setvbuf(server->request_journal, NULL, _IONBF, 0) != 0) {
            (void)fclose(server->request_journal);
            server->request_journal = NULL;
            return directory_start_failed(server);
        }
    }
#endif
    status = SnowEndpointCreate(&endpoint);
    if (status == SNOW_OK) status = SnowEndpointSetHost(endpoint, host);
    if (status == SNOW_OK) status = SnowEndpointSetPort(endpoint, port);
    if (status == SNOW_OK) status = SnowAcceptorCreate(endpoint, &server->acceptor);
    SnowEndpointDestroy(endpoint);
    if (status != SNOW_OK || SnowAcceptorBind(server->acceptor, 64) != SNOW_OK) {
        return directory_start_failed(server);
    }

    memset(&tls, 0, sizeof(tls));
    tls.cert_file = server->tls_cert;
    tls.key_file = server->tls_key;
    tls.ca_file = server->tls_client_ca;
    tls.verify_peer = 1;
    tls.ciphers = "ECDHE+AESGCM";
    memset(&limits, 0, sizeof(limits));
    limits.global_accept_per_sec = 64u;
    limits.global_burst = 64u;
    limits.per_ip_per_minute = 64u;
    if (!break_net_reactor_set_tls(server->reactor, &tls) ||
        !break_net_reactor_set_rate_limits(server->reactor, &limits) ||
        !break_net_reactor_set_acceptor(server->reactor, server->acceptor) ||
        !break_net_reactor_start(server->reactor) ||
        !break_net_reactor_is_ready(server->reactor)) {
        return directory_start_failed(server);
    }
    if (!directory_write_port_file(server)) {
        if (server->port_file[0] != '\0') (void)remove(server->port_file);
        return directory_start_failed(server);
    }
    server->started = true;
    return true;
}

bool core_app_identity_directory_server_step(CoreAppIdentityDirectoryServer *server,
                                             int timeout_ms)
{
    if (server == NULL || !server->started || timeout_ms < 0 || server->fatal ||
        server->stop_requested) {
        return false;
    }
    if (!break_net_reactor_step(server->reactor, timeout_ms)) {
        server->fatal = true;
        server->stop_requested = true;
        return false;
    }
    directory_process_events(server);
    return !server->fatal;
}

void core_app_identity_directory_server_request_stop(CoreAppIdentityDirectoryServer *server)
{
    if (server != NULL) atomic_store_explicit(&server->stop_requested, true,
                                               memory_order_release);
}

CoreAppIdentityDirectoryServerStats core_app_identity_directory_server_stats(
    const CoreAppIdentityDirectoryServer *server)
{
    CoreAppIdentityDirectoryServerStats stats;
    memset(&stats, 0, sizeof(stats));
    if (server != NULL) stats = server->stats;
    return stats;
}

bool core_app_identity_directory_server_destroy(CoreAppIdentityDirectoryServer *server)
{
    bool ok = true;
    if (server == NULL) return false;
    core_app_identity_directory_server_request_stop(server);
    if (server->reactor != NULL &&
        !break_net_reactor_stop(server->reactor, DIRECTORY_STOP_TIMEOUT_MS)) {
        directory_observe(server, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_STOP,
                          CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_TIMEOUT);
        return false;
    }
    if (server->port_file_written) {
        if (remove(server->port_file) != 0 && errno != ENOENT) ok = false;
        server->port_file_written = false;
    }
    break_session_manager_destroy(server->manager);
    break_net_reactor_destroy(server->reactor);
    if (server->acceptor != NULL) SnowAcceptorDestroy(server->acceptor);
    if (server->store != NULL &&
        !core_app_identity_directory_store_destroy(server->store)) {
        ok = false;
    }
    server->store = NULL;
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    if (server->request_journal != NULL) {
        if (fclose(server->request_journal) != 0) ok = false;
        server->request_journal = NULL;
    }
    if (server->cleanup_failure_for_test) ok = false;
#endif
    directory_observe(server, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_STOP,
                      ok ? CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK
                         : CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED);
    free(server);
    return ok;
}

#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
BreakNetReactor *core_app_identity_directory_server_reactor_for_test(
    CoreAppIdentityDirectoryServer *server)
{
    return server != NULL ? server->reactor : NULL;
}

CoreAppIdentityDirectoryStore *core_app_identity_directory_server_store_for_test(
    CoreAppIdentityDirectoryServer *server)
{
    return server != NULL ? server->store : NULL;
}

void core_app_identity_directory_server_opened_for_test(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch)
{
    BreakNetEvent event;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_NET_EVENT_CONNECTION_OPENED;
    event.connection_key = key;
    event.connection_epoch = epoch;
    directory_apply_event(server, &event);
}

void core_app_identity_directory_server_drained_for_test(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch)
{
    BreakNetEvent event;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_NET_EVENT_SEND_DRAINED;
    event.connection_key = key;
    event.connection_epoch = epoch;
    directory_apply_event(server, &event);
}

void core_app_identity_directory_server_process_events_for_test(
    CoreAppIdentityDirectoryServer *server)
{
    if (server != NULL) directory_process_events(server);
}

bool core_app_identity_directory_server_message_for_test(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch, u16 message_id,
    u32 sequence, u64 correlation, const void *data, usize size)
{
    BreakNetEvent event;
    BreakNetMessageView view;
    bool copied;
    if (server == NULL ||
        break_net_message_view_init(&view, message_id, BREAK_NET_PROTOCOL_VERSION,
                                    sequence, data, size) != BREAK_NET_MESSAGE_OK) {
        return false;
    }
    view.correlation_id = correlation;
    memset(&event, 0, sizeof(event));
    copied = break_net_message_copy(&event.message, &view) == BREAK_NET_MESSAGE_OK;
    if (!copied) return false;
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = key;
    event.connection_epoch = epoch;
    directory_apply_event(server, &event);
    break_net_event_release(&event);
    return true;
}

BreakNetSendResult core_app_identity_directory_server_send_stale_resolve_for_test(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch, u64 correlation)
{
    BreakIdentityDirectoryResolveResult result;
    if (server == NULL) return BREAK_NET_SEND_INVALID;
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    memcpy(result.key_id, "device0a", 8u);
    result.epoch.bytes[0] = 1u;
    return directory_send_resolve(server, key, epoch, correlation, &result, false);
}

void core_app_identity_directory_server_set_crash_after_commit_for_test(
    CoreAppIdentityDirectoryServer *server, bool enabled)
{
    if (server != NULL) server->crash_after_commit = enabled;
}

void core_app_identity_directory_server_set_cleanup_failure_for_test(
    CoreAppIdentityDirectoryServer *server, bool enabled)
{
    if (server != NULL) server->cleanup_failure_for_test = enabled;
}

bool core_app_identity_directory_server_set_request_journal_for_test(
    CoreAppIdentityDirectoryServer *server, const char *path)
{
    return server != NULL && !server->started && server->request_journal == NULL &&
           directory_copy(server->request_journal_path,
                          sizeof(server->request_journal_path), path, true);
}

void core_app_identity_directory_server_inject_port_commit_for_test(
    CoreAppIdentityDirectoryServer *server, PlatformAtomicCommitResult result)
{
    if (server != NULL) {
        server->inject_port_commit = true;
        server->injected_port_commit = result;
    }
}
#endif
