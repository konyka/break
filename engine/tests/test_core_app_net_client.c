/* Loopback peer for test_core_app_network_loopback, _late_auth and _voice.
 *
 * Runs next to a real core_app started with --network. Every check here is
 * about the wire: TLS, AUTH-v2, which connections receive snapshots, and
 * which hostile inputs close a connection. Whether hostile input changed
 * the simulation is checked by the CMake driver, which compares the
 * networked trace with an offline run of the same scenario. "late-auth"
 * runs only the delayed-AUTH peer; "single" runs one connection only, so a
 * --trace document names exactly one session; "voice" runs only the voice
 * peer;
 * "voice-relay" runs the two relay peers; "voice-mute" runs the two mute
 * peers; "voice-flood" runs the two rate-limit peers; "aspect" exchanges
 * BRFG/BRA1 packets with the optional aspect transport; "combat-projectile" and
 * "combat-projectile-drop" check delayed point-projectile events;
 * "combat-projectile-lifecycle" also checks generation and reconnect ownership;
 * "combat-projectile-fire-only" fires once after the production receiver is ready,
 * without creating a receiver of its own; "combat-projectile-fire-only-reload"
 * completes one shot in each of two generations over the same connection;
 * "combat-projectile-fire-only-inflight" changes level with the first shot active;
 * "combat-projectile-fire-only-lethal" drives the production target through death;
 * fire-only modes use CORE_APP_TEST_REMOTE_COMBAT_TRACE as a bounded convergence barrier;
 * "combat" exchanges authenticated BRCF requests and BRCE/Aspect results with the combat server;
 * "combat-origin-tamper" sends one hitscan BRCF whose origin sits next to the Chaser and checks
 * that the SHOT hit distance is measured from the server's User eye;
 * "combat-projectile-origin-tamper" sends one projectile BRCF with the same tampered origin and
 * checks that the SPAWN starts at the server's User eye and points at the claimed hit point;
 * "world" exchanges
 * BRWD/BRWC packets with the optional World transport; "prediction" sends
 * prediction input batches and checks the server's snapshots; "world-reliable"
 * checks that a --world-reliable server sends every tick in order;
 * "world-prediction" checks that a --world-replication --prediction server
 * puts the peer's prediction body into its World slot entity;
 * "world-reliable-prediction" checks the same slot on the reliable path of a
 * --world-reliable --prediction server; "world-slot" holds one key's connection
 * until its rebuilt World slot reaches a requested index and a hold file appears;
 * EXPECTED_SLOT=8 waits for HOLD_FILE.slot to supply that index; a HOLD_FILE.progress
 * control enables World consumption and progress while held;
 * "world-prediction-interest" checks
 * that a --prediction-interest-radius server shows one device's slot to
 * another only within the radius; "world-reliable-prediction-interest" checks
 * the same on the reliable path of a --world-reliable server;
 * "world-identity" checks persistent ids, hide/rebind, per-client failure and
 * full recovery; "world-reliable-identity" also allows full resynchronization
 * after a slow reader is evicted; "prediction-context"
 * retains canonical BRCC contexts, applies them only at explicit input ticks and
 * rejects stale sessions; "enroll"
 * redeems a code and authenticates the issued key; "issued-auth" repeats that
 * authentication against a restarted server.
 *
 * Usage: test_core_app_net_client PORT_FILE REPORT_FILE
 *        [enroll|issued-auth|late-auth|voice|voice-relay|voice-mute|voice-flood|single|aspect|
 *         combat-projectile-lifecycle|world|prediction|world-reliable|world-identity|world-reliable-identity|world-prediction|world-reliable-prediction|
 *         world-prediction-interest|world-reliable-prediction-interest|prediction-context]
 *        [--trace PATH]
 *        test_core_app_net_client PORT_FILE REPORT_FILE world-slot EXPECTED_SLOT HOLD_FILE
 *        test_core_app_net_client PORT_FILE REPORT_FILE combat-projectile-fire-only
 *        SERVER_TRACE RECEIVER_SESSION [--trace PATH]
 *        test_core_app_net_client PORT_FILE REPORT_FILE combat-projectile-fire-only-reload
 *        SERVER_TRACE RECEIVER_SESSION [--trace PATH]
 *        test_core_app_net_client PORT_FILE REPORT_FILE combat-projectile-fire-only-inflight
 *        SERVER_TRACE RECEIVER_SESSION [--trace PATH]
 *        test_core_app_net_client PORT_FILE REPORT_FILE combat-projectile-fire-only-lethal
 *        SERVER_TRACE RECEIVER_SESSION [--trace PATH]
 *        test_core_app_net_client PORT_FILE REPORT_FILE directory-resolve
 *        EXPECTED_SLOT CANDIDATE_SLOT CA CERT KEY
 * directory-resolve performs a direct mTLS first-commit-wins check for an existing key.
 * The PSK is read from CORE_APP_TEST_PSK (64 hex digits). world-slot and
 * directory-resolve also read CORE_APP_TEST_KEY_ID (16 hex digits); other core modes
 * authenticate as coreapp1.
 * With --trace the
 * peer writes its own core_app-format trace: one
 * event=network_session_welcome line per accepted welcome, so trace_merge
 * can read the session from the peer's own document instead of being told
 * it (design 2026-11-20-peer-client-trace). */
#define _POSIX_C_SOURCE 200809L
#include "core_app_network.h"
#include "core_app_character_prediction.h"

#include <core/clock_offset.h>
#include <core/trace_core_app.h>
#include <crypto/break_crypto.h>
#include <ecs/world_session.h>
#include <kernel/break_kernel_combat.h>
#include <network/break_identity_directory_client.h>
#include <network/break_combat_wire.h>
#include <network/break_net_envelope.h>
#include <network/break_net_message_registry.h>
#include <network/break_online_aspect.h>
#include <network/break_online_voice.h>
#include <network/break_prediction_wire.h>
#include <network/break_projectile_session.h>
#include <network/break_replication_wire.h>
#include <physics/physics_replay_context.h>
#include <physics/physics_sync.h>
#include <snow/network_buffer.h>
#include <snow/openssl.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define NET_CLIENT_FRAME_CAPACITY (BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_NET_MAX_PAYLOAD_SIZE)

static const u8 k_key_id[8] = {'c', 'o', 'r', 'e', 'a', 'p', 'p', '1'};
static u8 g_psk[32];
static u16 g_port;
static FILE *g_report;
static int g_failures;
/* --trace: the peer's own core_app-format trace, written with the same
 * writer core_app uses so the ts_us stamping is identical. */
static FILE *g_trace;
static u32 g_trace_lines;

typedef struct NetClient {
    int fd;
    SnowSslCtx *ctx;
    SnowSsl *ssl;
    SnowNetworkBuffer *plain;
    u32 next_seq;
    u8 server_nonce[16];
    bool skip_server_probe;
    bool auth_sent;
    bool receive_failed;
    int receive_errno;
    u32 welcomes;
    u32 bad_welcomes;
    u32 messages_before_welcome;
    u64 session_id;
    struct WorldPeer *world_peer;
} NetClient;

typedef struct CharacterPredictionReport {
    u64 inputs;
    u64 corrections;
    u64 replayed;
    u64 protocol_errors;
    u64 stale_rejected;
    u64 session_changes;
    bool mispredicted;
    bool converged;
} CharacterPredictionReport;

typedef struct PredictionContextPeer {
    PhysicsReplayContextHistory *history;
    PhysicsReplayContextWorld *world;
    u64 session_id;
    u64 level_generation;
    u64 messages;
    u64 applied;
    u64 latest_revision;
    PhysicsReplayContextHeader latest;
    CharacterPredictionReport character;
    CoreAppCharacterPredictionStepContext step_context;
    BreakPrediction *predictor;
    u64 latest_snapshot_tick;
    u8 latest_snapshot_state[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    u64 pending_session;
    u64 pending_level;
    u64 pending_tick;
    u8 pending_state[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    bool pending_valid;
    bool slot_valid;
    u32 slot;
    CoreAppCharacterPredictionState presented;
    bool presented_valid;
} PredictionContextPeer;

static PredictionContextPeer *g_prediction_context;
static void prediction_context_observe_snapshot(PredictionContextPeer *peer,
                                                const NetClient *client,
                                                const CoreAppSnapshot *snapshot);
static void prediction_context_envelope(PredictionContextPeer *peer, const NetClient *client,
                                        const BreakNetEnvelope *env);
static void character_prediction_envelope(PredictionContextPeer *peer, const NetClient *client,
                                          const BreakNetEnvelope *env);
static bool character_prediction_flush(PredictionContextPeer *peer);

static u64 now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000u + (u64)ts.tv_nsec / 1000000u;
}

static void check(bool ok, const char *what) {
    fprintf(g_report, "check %s %s\n", ok ? "pass" : "FAIL", what);
    fflush(g_report);
    if (!ok) g_failures++;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool decode_hex(const char *text, u8 *out, usize bytes) {
    if (!text || strlen(text) != bytes * 2u) return false;
    for (usize i = 0u; i < bytes; ++i) {
        int hi = hex_digit(text[2u * i]);
        int lo = hex_digit(text[2u * i + 1u]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (u8)((hi << 4) | lo);
    }
    return true;
}

static bool parse_nonzero_u64(const char *text, u64 *out) {
    if (!text || !*text || !out) return false;
    u64 value = 0u;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        u32 digit = (u32)(*p - '0');
        if (value > (UINT64_MAX - digit) / 10u) return false;
        value = value * 10u + digit;
    }
    if (value == 0u) return false;
    *out = value;
    return true;
}

static bool read_psk(void) {
    return decode_hex(getenv("CORE_APP_TEST_PSK"), g_psk, sizeof(g_psk));
}

static bool wait_port(const char *path) {
    u64 deadline = now_ms() + 30000u;
    while (now_ms() < deadline) {
        FILE *file = fopen(path, "rb");
        if (file) {
            unsigned value = 0u;
            int got = fscanf(file, "%u", &value);
            fclose(file);
            if (got == 1 && value > 0u && value <= 65535u) {
                g_port = (u16)value;
                return true;
            }
        }
        struct timespec pause = {0, 20000000L};
        nanosleep(&pause, NULL);
    }
    return false;
}

static bool wait_receiver_clock_offset(const char *path, u64 session) {
    char expected[96];
    snprintf(expected, sizeof(expected), "event=network_clock_offset session=%llu ",
             (unsigned long long)session);
    u64 deadline = now_ms() + 30000u;
    FILE *file = NULL;
    char line[1024];
    size_t used = 0u;
    bool found = false;
    while (!found && now_ms() < deadline) {
        if (!file) file = fopen(path, "rb");
        if (file) {
            while (!found) {
                char *got = fgets(line + used, (int)(sizeof(line) - used), file);
                if (!got) {
                    clearerr(file);
                    break;
                }
                used += strlen(line + used);
                bool complete = used > 0u && line[used - 1u] == '\n';
                if (!complete && used < sizeof(line) - 1u) continue;
                char *samples = strstr(line, " samples=4");
                if (strstr(line, expected) && samples &&
                    (samples[10] == '\n' || samples[10] == '\r' || samples[10] == '\0')) {
                    found = true;
                }
                used = 0u;
            }
        }
        if (!found) {
            struct timespec pause = {0, 1000000L};
            nanosleep(&pause, NULL);
        }
    }
    if (file) fclose(file);
    return found;
}

static bool wait_remote_aspect_converged(const char *path, u64 expected_level) {
    char expected[128];
    const char *suffix = " converged=1\n";
    size_t suffix_size = strlen(suffix);
    u64 deadline;
    FILE *file = NULL;
    char line[2048];
    size_t used = 0u;
    bool found = false;
    if (!path || path[0] == '\0' || expected_level == 0u) return false;
    snprintf(expected, sizeof(expected),
             "event=network_client_combat_convergence level=%llu ",
             (unsigned long long)expected_level);
    deadline = now_ms() + 30000u;
    while (!found && now_ms() < deadline) {
        if (!file) file = fopen(path, "rb");
        if (file) {
            while (!found) {
                char *got = fgets(line + used, (int)(sizeof(line) - used), file);
                if (!got) {
                    clearerr(file);
                    break;
                }
                used += strlen(line + used);
                if (used == 0u || line[used - 1u] != '\n') {
                    if (used < sizeof(line) - 1u) continue;
                    used = 0u;
                    continue;
                }
                if (strstr(line, expected) && used >= suffix_size &&
                    strcmp(line + used - suffix_size, suffix) == 0) {
                    found = true;
                }
                used = 0u;
            }
        }
        if (!found) {
            struct timespec pause = {0, 1000000L};
            nanosleep(&pause, NULL);
        }
    }
    if (file) fclose(file);
    return found;
}

static bool wait_remote_lethal_converged(const char *path, u64 expected_level) {
    u64 deadline;
    FILE *file = NULL;
    char line[2048];
    size_t used = 0u;
    bool damage_seen = false;
    bool death_seen = false;
    bool retire_seen = false;
    bool aspect_seen = false;
    bool aspect_converged = false;
    bool found = false;
    u64 lethal_aspect_sequence = 0u;
    if (!path || path[0] == '\0' || expected_level != 1u) return false;
    deadline = now_ms() + 30000u;
    while (!found && now_ms() < deadline) {
        if (!file) file = fopen(path, "rb");
        if (file) {
            while (!found && now_ms() < deadline) {
                char *got = fgets(line + used, (int)(sizeof(line) - used), file);
                if (!got) {
                    clearerr(file);
                    break;
                }
                used += strlen(line + used);
                if (used == 0u || line[used - 1u] != '\n') {
                    if (used < sizeof(line) - 1u) continue;
                    used = 0u;
                    continue;
                }
                if (!damage_seen &&
                    strstr(line,
                           "event=network_client_combat kind=damage event_id=59 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=0 valid=1\n")) {
                    damage_seen = true;
                }
                if (damage_seen && !death_seen &&
                    strstr(line,
                           "event=network_client_combat kind=death event_id=60 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=1 valid=1\n")) {
                    death_seen = true;
                }
                if (death_seen && !retire_seen &&
                    strstr(line,
                           "event=network_client_projectile kind=retire event_id=61 projectile=15 level=1 active=0\n")) {
                    retire_seen = true;
                }
                if (death_seen && !aspect_seen &&
                    strstr(line, "event=network_client_aspect target=4294967298 epoch=") &&
                    strstr(line, " health=-5 flags=1 valid=1 converged=1\n")) {
                    const char *field = strstr(line, " sequence=");
                    unsigned long long sequence = 0u;
                    if (field && sscanf(field, " sequence=%llu", &sequence) == 1) {
                        aspect_seen = true;
                        lethal_aspect_sequence = (u64)sequence;
                    }
                }
                if (aspect_seen &&
                    strstr(line,
                           "event=network_client_combat_convergence level=1 combat_health=-5 combat_sequence=") &&
                    strstr(line, " aspect_health=-5 aspect_sequence=") &&
                    strstr(line, " converged=1\n")) {
                    const char *combat_field = strstr(line, " combat_sequence=");
                    const char *aspect_field = strstr(line, " aspect_sequence=");
                    unsigned long long combat_sequence = 0u;
                    unsigned long long aspect_sequence = 0u;
                    if (combat_field && aspect_field &&
                        sscanf(combat_field, " combat_sequence=%llu", &combat_sequence) == 1 &&
                        sscanf(aspect_field, " aspect_sequence=%llu", &aspect_sequence) == 1 &&
                        (u64)aspect_sequence == lethal_aspect_sequence &&
                        (u64)aspect_sequence > (u64)combat_sequence) {
                        aspect_converged = true;
                    }
                }
                found = retire_seen && aspect_converged;
                used = 0u;
            }
        }
        if (!found) {
            struct timespec pause = {0, 1000000L};
            nanosleep(&pause, NULL);
        }
    }
    if (file) fclose(file);
    return found;
}

static bool wait_server_frame(const char *path, u64 target) {
    char expected[96];
    snprintf(expected, sizeof(expected), " event=frame frame=%llu generation=1\n",
             (unsigned long long)target);
    u64 deadline = now_ms() + 30000u;
    while (now_ms() < deadline) {
        FILE *file = fopen(path, "rb");
        if (file) {
            char line[1024];
            while (fgets(line, sizeof(line), file)) {
                if (strstr(line, " event=runtime_stopped")) {
                    fclose(file);
                    return false;
                }
                if (strstr(line, expected)) {
                    fclose(file);
                    return true;
                }
            }
            fclose(file);
        }
        struct timespec pause = {0, 1000000L};
        nanosleep(&pause, NULL);
    }
    return false;
}

static bool wait_server_runtime_stopped(const char *path) {
    u64 deadline = now_ms() + 30000u;
    while (now_ms() < deadline) {
        FILE *file = fopen(path, "rb");
        if (file) {
            char line[1024];
            bool found = false;
            while (fgets(line, sizeof(line), file)) {
                if (strstr(line, "event=runtime_stopped")) {
                    found = true;
                    break;
                }
            }
            fclose(file);
            if (found) return true;
        }
        struct timespec pause = {0, 20000000L};
        nanosleep(&pause, NULL);
    }
    return false;
}

static bool wait_launcher_eof(void) {
    u64 deadline = now_ms() + 30000u;
    u8 buffer[1024];
    while (now_ms() < deadline) {
        struct pollfd pfd = {STDIN_FILENO, POLLIN, 0};
        int ready = poll(&pfd, 1, 50);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (ready == 0) continue;
        ssize_t got = read(STDIN_FILENO, buffer, sizeof(buffer));
        if (got == 0) return true;
        if (got < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return false;
        }
    }
    return false;
}

static bool client_flush(NetClient *c, SnowNetworkBuffer *out) {
    size_t size = SnowNetworkBufferLength(out);
    size_t copied = 0u, off = 0u;
    if (size == 0u) return true;
    u8 *flat = (u8 *)malloc(size);
    if (!flat || SnowNetworkBufferCopyTo(out, flat, size, &copied) != SNOW_OK ||
        copied != size) {
        free(flat);
        return false;
    }
    SnowNetworkBufferClear(out);
    while (off < size) {
        ssize_t n = write(c->fd, flat + off, size - off);
        if (n <= 0) {
            free(flat);
            return false;
        }
        off += (size_t)n;
    }
    free(flat);
    return true;
}

/* 1 = bytes consumed, 0 = nothing within 5 ms, -1 = EOF or receive failure. */
static int client_read_burst(NetClient *c, SnowNetworkBuffer *out, bool handshake) {
    u8 buf[4096];
    struct pollfd pfd = {c->fd, POLLIN, 0};
    int ready = poll(&pfd, 1, 5);
    if (ready < 0) {
        c->receive_errno = errno;
        c->receive_failed = true;
        return -1;
    }
    if (ready == 0) return 0;
    ssize_t got = read(c->fd, buf, sizeof(buf));
    if (got == 0) return -1;
    if (got < 0) {
        c->receive_errno = errno;
        c->receive_failed = true;
        return -1;
    }
    int result = handshake ? SnowSslDoHandshake(c->ssl, out, buf, (size_t)got)
                           : SnowSslRead(c->ssl, buf, (size_t)got, c->plain);
    if (result != 0) c->receive_failed = true;
    return result == 0 ? 1 : -1;
}

static bool client_send_wire(NetClient *c, const u8 *wire, size_t size) {
    SnowNetworkBuffer *out = NULL;
    if (SnowNetworkBufferCreate(&out) != SNOW_OK) return false;
    bool ok = SnowSslWrite(c->ssl, (const char *)wire, size, out) == 0 && client_flush(c, out);
    SnowNetworkBufferDestroy(out);
    return ok;
}

static bool client_send(NetClient *c, u16 id, u16 version, const u8 *payload, size_t size) {
    BreakNetEnvelope env;
    u8 wire[NET_CLIENT_FRAME_CAPACITY];
    size_t wire_size = 0u;
    memset(&env, 0, sizeof(env));
    env.protocol_version = version;
    env.message_id = id;
    env.sequence = c->next_seq++;
    env.payload = payload;
    env.payload_size = size;
    if (break_net_envelope_encode(&env, wire, sizeof(wire), &wire_size) !=
        BREAK_NET_ENVELOPE_OK) {
        return false;
    }
    return client_send_wire(c, wire, wire_size);
}

/* The envelope encoder refuses ids outside the registry, so an unknown id
 * is framed by hand with the documented 18-byte little-endian header. */
static bool client_send_raw_id(NetClient *c, u16 id) {
    u8 wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 4u];
    u32 magic = BREAK_NET_ENVELOPE_MAGIC, seq = c->next_seq++, size = 4u;
    memset(wire, 0, sizeof(wire));
    for (u32 i = 0u; i < 4u; ++i) wire[i] = (u8)(magic >> (8u * i));
    wire[4] = 1u;
    wire[6] = (u8)id;
    wire[7] = (u8)(id >> 8u);
    for (u32 i = 0u; i < 4u; ++i) wire[10u + i] = (u8)(seq >> (8u * i));
    for (u32 i = 0u; i < 4u; ++i) wire[14u + i] = (u8)(size >> (8u * i));
    return client_send_wire(c, wire, sizeof(wire));
}

static u64 now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000000u + (u64)ts.tv_nsec / 1000u;
}

static u32 g_server_probes_answered;

static bool client_send_clock_reply(NetClient *c, const CoreAppClockProbe *request, u64 t1) {
    CoreAppClockProbe reply;
    u8 wire[CORE_APP_CLOCK_PROBE_BYTES];
    size_t size = 0u;
    return core_app_clock_probe_answer(request, t1, now_us(), &reply) == CORE_APP_SNAPSHOT_OK &&
           core_app_clock_probe_encode(&reply, wire, sizeof(wire), &size) ==
               CORE_APP_SNAPSHOT_OK &&
           client_send(c, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u, wire, size);
}

/* Answers a server request with t1 taken at receipt and t2 just before the
 * send. The first request also gets a reply with a far-future t0 before
 * the real one and a duplicate after it; the server must count both as
 * unmatched and never turn them into samples. */
static bool client_answer_server_probe(NetClient *c, const CoreAppClockProbe *request, u64 t1) {
    /* One request is left unanswered on purpose: the server must time it
     * out and keep probing this peer. */
    if (c->skip_server_probe) {
        c->skip_server_probe = false;
        return true;
    }
    if (g_server_probes_answered == 0u) {
        CoreAppClockProbe wrong = *request;
        wrong.t0 += 1000000000000ull;
        if (!client_send_clock_reply(c, &wrong, t1)) return false;
    }
    if (!client_send_clock_reply(c, request, t1)) return false;
    if (g_server_probes_answered == 0u && !client_send_clock_reply(c, request, t1)) return false;
    g_server_probes_answered++;
    return true;
}

/* Reads one envelope into a static frame. Returns 1 on a frame, 0 on
 * timeout, -1 on EOF or receive failure. */
static int client_recv(NetClient *c, BreakNetEnvelope *env, u32 timeout_ms) {
    static u8 frame[NET_CLIENT_FRAME_CAPACITY];
    u64 deadline = now_ms() + timeout_ms;
    c->receive_failed = false;
    c->receive_errno = 0;
    while (now_ms() < deadline) {
        size_t have = SnowNetworkBufferLength(c->plain);
        if (have >= BREAK_NET_ENVELOPE_HEADER_SIZE) {
            size_t n = 0u;
            if (SnowNetworkBufferGetHeader(c->plain, BREAK_NET_ENVELOPE_HEADER_SIZE, frame,
                                           sizeof(frame), &n) != SNOW_OK) {
                c->receive_failed = true;
                return -1;
            }
            u32 payload = (u32)frame[14] | ((u32)frame[15] << 8u) | ((u32)frame[16] << 16u) |
                          ((u32)frame[17] << 24u);
            size_t need = BREAK_NET_ENVELOPE_HEADER_SIZE + (size_t)payload;
            if (need > sizeof(frame)) {
                c->receive_failed = true;
                return -1;
            }
            if (have >= need) {
                if (SnowNetworkBufferGetHeader(c->plain, need, frame, sizeof(frame), &n) !=
                        SNOW_OK ||
                    n != need || SnowNetworkBufferMoveHeader(c->plain, need) != SNOW_OK) {
                    c->receive_failed = true;
                    return -1;
                }
                u64 t1 = now_us();
                if (break_net_envelope_decode(frame, need, env) != BREAK_NET_ENVELOPE_OK) {
                    c->receive_failed = true;
                    return -1;
                }
                /* The session welcome is consumed here, whatever the caller
                 * waits for, and must precede every other application
                 * message after AUTH. */
                if (env->message_id == CORE_APP_SESSION_WELCOME_MESSAGE_ID) {
                    u64 id = 0u;
                    if (env->protocol_version != 1u ||
                        core_app_session_welcome_decode((const u8 *)env->payload,
                                                        env->payload_size, &id) !=
                            CORE_APP_SNAPSHOT_OK) {
                        c->bad_welcomes++;
                    } else {
                        if (c->welcomes == 0u) c->session_id = id;
                        c->welcomes++;
                        if (g_trace) {
                            /* names the session trace_merge needs; a
                             * rejected welcome has none to name */
                            if (break_trace_core_app_fprintf(
                                    g_trace,
                                    "COREAPPTRACE version=1"
                                    " event=network_session_welcome session=%llu\n",
                                    (unsigned long long)id) > 0) {
                                g_trace_lines++;
                            }
                            fflush(g_trace);
                        }
                    }
                    continue;
                }
                if (c->auth_sent && c->welcomes == 0u) c->messages_before_welcome++;
                /* Server clock requests are answered here, whatever the
                 * caller waits for, so none is dropped by a helper that
                 * skips other ids. */
                CoreAppClockProbe request;
                if (env->message_id == CORE_APP_CLOCK_PROBE_MESSAGE_ID &&
                    core_app_clock_probe_decode((const u8 *)env->payload, env->payload_size,
                                                &request) == CORE_APP_SNAPSHOT_OK &&
                    request.kind == CORE_APP_CLOCK_PROBE_REQUEST) {
                    if (!client_answer_server_probe(c, &request, t1)) {
                        c->receive_failed = true;
                        return -1;
                    }
                    continue;
                }
                if (g_prediction_context &&
                    env->message_id == BREAK_NET_MESSAGE_ID_PREDICTION_CONTEXT) {
                    prediction_context_envelope(g_prediction_context, c, env);
                    (void)character_prediction_flush(g_prediction_context);
                }
                if (g_prediction_context &&
                    env->message_id == BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT) {
                    character_prediction_envelope(g_prediction_context, c, env);
                }
                return 1;
            }
        }
        if (client_read_burst(c, NULL, false) < 0) return -1;
    }
    return 0;
}

static void client_close(NetClient *c) {
    if (c->plain) SnowNetworkBufferDestroy(c->plain);
    if (c->ssl) SnowSslFree(c->ssl);
    if (c->ctx) SnowSslCtxFree(c->ctx);
    if (c->fd >= 0) close(c->fd);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

/* TCP connect, TLS handshake, then the server CHALLENGE (nonce kept). */
static bool client_open(NetClient *c) {
    struct sockaddr_in address;
    SnowSslCtxOpts opts;
    SnowNetworkBuffer *out = NULL;
    BreakNetEnvelope challenge;
    bool ok = false;
    memset(c, 0, sizeof(*c));
    c->next_seq = 1u;
    c->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (c->fd < 0) return false;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(g_port);
    if (connect(c->fd, (const struct sockaddr *)&address, sizeof(address)) != 0) return false;
    memset(&opts, 0, sizeof(opts));
    c->ctx = SnowSslCtxNew(&opts, NULL);
    c->ssl = c->ctx ? SnowSslNew(c->ctx) : NULL;
    if (!c->ssl || SnowSslInit(c->ssl, false) != SNOW_OK ||
        SnowNetworkBufferCreate(&c->plain) != SNOW_OK ||
        SnowNetworkBufferCreate(&out) != SNOW_OK) {
        goto done;
    }
    if (SnowSslDoHandshake(c->ssl, out, NULL, 0u) != 0 || !client_flush(c, out)) goto done;
    u64 deadline = now_ms() + 10000u;
    while (!SnowSslIsHandshaked(c->ssl) && now_ms() < deadline) {
        if (client_read_burst(c, out, true) < 0 || !client_flush(c, out)) goto done;
    }
    if (!SnowSslIsHandshaked(c->ssl) || client_recv(c, &challenge, 10000u) != 1 ||
        challenge.message_id != BREAK_NET_MESSAGE_ID_CHALLENGE ||
        challenge.protocol_version != 1u || challenge.payload_size != 16u) {
        goto done;
    }
    memcpy(c->server_nonce, challenge.payload, 16u);
    ok = true;
done:
    if (out) SnowNetworkBufferDestroy(out);
    return ok;
}

static bool client_auth_with_key(NetClient *c, const u8 key_id[8], const u8 psk[32]) {
    u8 payload[56];
    u8 context[40];
    memcpy(payload, key_id, 8u);
    for (u32 i = 0u; i < 16u; ++i) payload[8u + i] = (u8)(0x3cu + i);
    memcpy(context, "BRKAUTH2", 8u);
    memcpy(context + 8u, c->server_nonce, 16u);
    memcpy(context + 24u, payload + 8u, 16u);
    if (!break_crypto_hmac_sha256(psk, 32u, context, sizeof(context), payload + 24u)) {
        return false;
    }
    c->auth_sent = true;
    return client_send(c, BREAK_NET_MESSAGE_ID_AUTH, 2u, payload, sizeof(payload));
}

static bool client_auth(NetClient *c, const u8 psk[32]) {
    return client_auth_with_key(c, k_key_id, psk);
}

/* Exactly one well-formed welcome, before any other message after AUTH. */
static void check_welcome(const NetClient *c, const char *peer) {
    char what[64];
    snprintf(what, sizeof(what), "%s_session_welcome_first", peer);
    check(c->welcomes == 1u && c->bad_welcomes == 0u && c->messages_before_welcome == 0u &&
              c->session_id != 0u,
          what);
    fprintf(g_report, "session_welcome peer=%s session=%llu welcomes=%u\n", peer,
            (unsigned long long)c->session_id, c->welcomes);
}

static bool character_prediction_present(PredictionContextPeer *peer) {
    peer->presented_valid = core_app_character_prediction_decode(
        break_prediction_predicted_state(peer->predictor),
        CORE_APP_CHARACTER_PREDICTION_STATE_BYTES, &peer->presented);
    return peer->presented_valid;
}

static bool character_prediction_create(PredictionContextPeer *peer, u64 tick,
                                        const u8 state[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES]) {
    BreakPredictionConfig config;
    memset(&config, 0, sizeof(config));
    config.state_size = CORE_APP_CHARACTER_PREDICTION_STATE_BYTES;
    config.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    config.capacity = 64u;
    config.step_tick = core_app_character_prediction_step_tick;
    config.user = &peer->step_context;
    config.initial_tick = tick;
    config.initial_state = state;
    BreakPredictionResult result = break_prediction_create(&config, &peer->predictor);
    if (result != BREAK_PREDICTION_OK) {
        peer->character.protocol_errors++;
        return false;
    }
    peer->character.converged = true;
    return character_prediction_present(peer);
}

static bool character_prediction_flush(PredictionContextPeer *peer) {
    PhysicsReplayContextView view;
    BreakPredictionReconcile report;
    if (!peer->pending_valid || !peer->slot_valid) return true;
    if (peer->pending_session != peer->session_id ||
        peer->pending_level != peer->level_generation) {
        peer->character.stale_rejected++;
        peer->pending_valid = false;
        return true;
    }
    if (peer->pending_tick == UINT64_MAX) {
        peer->character.protocol_errors++;
        peer->pending_valid = false;
        return false;
    }
    u64 context_tick = peer->pending_tick == 0u ? 1u : peer->pending_tick + 1u;
    PhysicsReplayContextResult selected = physics_replay_context_history_select(
        peer->history, peer->pending_level, context_tick, &view);
    if (selected == PHYSICS_REPLAY_CONTEXT_STALE) return true;
    if (selected != PHYSICS_REPLAY_CONTEXT_OK) {
        peer->character.protocol_errors++;
        peer->pending_valid = false;
        return false;
    }
    CoreAppCharacterPredictionState authoritative;
    if (!core_app_character_prediction_decode(peer->pending_state, sizeof(peer->pending_state),
                                              &authoritative)) {
        peer->character.protocol_errors++;
        peer->pending_valid = false;
        return false;
    }
    if (authoritative.collision_context_fingerprint != view.header.content_fingerprint) {
        if (peer->latest.effective_input_tick < context_tick) return true;
        if (peer->predictor &&
            peer->pending_tick == break_prediction_confirmed_tick(peer->predictor)) {
            return true;
        }
        peer->character.protocol_errors++;
        peer->pending_valid = false;
        return false;
    }
    if (!peer->predictor) {
        if (!character_prediction_create(peer, peer->pending_tick, peer->pending_state)) {
            peer->pending_valid = false;
            return false;
        }
    } else {
        BreakPredictionResult result = break_prediction_reconcile(
            peer->predictor, peer->pending_tick, peer->pending_state, &report);
        if (result == BREAK_PREDICTION_STALE) {
            peer->character.stale_rejected++;
            peer->pending_valid = false;
            return true;
        }
        if (result != BREAK_PREDICTION_OK) {
            peer->character.protocol_errors++;
            peer->pending_valid = false;
            return false;
        }
        peer->character.corrections += report.mispredicted ? 1u : 0u;
        peer->character.replayed += report.replayed;
        peer->character.mispredicted = peer->character.mispredicted || report.mispredicted;
        peer->character.converged = !report.mispredicted ||
                                    break_prediction_pending_count(peer->predictor) == 0u;
        if (!character_prediction_present(peer)) {
            peer->character.protocol_errors++;
            peer->pending_valid = false;
            return false;
        }
    }
    if (physics_replay_context_history_discard_before(
            peer->history, peer->level_generation,
            break_prediction_confirmed_tick(peer->predictor)) != PHYSICS_REPLAY_CONTEXT_OK) {
        peer->character.protocol_errors++;
        peer->pending_valid = false;
        return false;
    }
    peer->latest_snapshot_tick = peer->pending_tick;
    memcpy(peer->latest_snapshot_state, peer->pending_state,
           sizeof(peer->latest_snapshot_state));
    peer->pending_valid = false;
    return true;
}

static void character_prediction_envelope(PredictionContextPeer *peer, const NetClient *client,
                                          const BreakNetEnvelope *env) {
    BreakPredictionSnapshot snapshot;
    if (!peer || !client || !env) return;
    if (env->protocol_version != BREAK_PREDICTION_WIRE_VERSION ||
        break_prediction_wire_decode_snapshot(env->payload, env->payload_size,
                                              CORE_APP_CHARACTER_PREDICTION_STATE_BYTES,
                                              &snapshot) != BREAK_PREDICTION_OK) {
        peer->character.protocol_errors++;
        return;
    }
    if (client->session_id == 0u || peer->session_id != client->session_id ||
        peer->level_generation == 0u) {
        peer->character.stale_rejected++;
        return;
    }
    if (peer->predictor && snapshot.tick < break_prediction_confirmed_tick(peer->predictor)) {
        peer->character.stale_rejected++;
        return;
    }
    if (peer->pending_valid && snapshot.tick < peer->pending_tick) {
        peer->character.stale_rejected++;
        return;
    }
    peer->pending_session = client->session_id;
    peer->pending_level = peer->level_generation;
    peer->pending_tick = snapshot.tick;
    memcpy(peer->pending_state, snapshot.state, sizeof(peer->pending_state));
    peer->pending_valid = true;
    (void)character_prediction_flush(peer);
}

static bool character_prediction_begin(PredictionContextPeer *peer, u32 slot,
                                       bool local_initial_assumption) {
    if (slot >= CORE_APP_LEVEL_USERS_MAX ||
        (peer->slot_valid && peer->slot != slot)) {
        peer->character.protocol_errors++;
        return false;
    }
    peer->slot = slot;
    peer->slot_valid = true;
    if (!local_initial_assumption) return character_prediction_flush(peer);
    PhysicsReplayContextView view;
    if (physics_replay_context_history_select(peer->history, peer->level_generation, 1u, &view) !=
        PHYSICS_REPLAY_CONTEXT_OK) {
        return false;
    }
    CoreAppCharacterPredictionState initial;
    memset(&initial, 0, sizeof(initial));
    initial.character = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    initial.collision_context_fingerprint = view.header.content_fingerprint;
    u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    return core_app_character_prediction_encode(&initial, encoded, sizeof(encoded)) &&
           character_prediction_create(peer, 0u, encoded);
}

static bool character_prediction_apply(PredictionContextPeer *peer, u64 tick,
                                       const u8 input[CORE_APP_PREDICTION_INPUT_BYTES]) {
    BreakPredictionResult result = peer->predictor ?
        break_prediction_apply_input(peer->predictor, tick, input) : BREAK_PREDICTION_INVALID;
    if (result != BREAK_PREDICTION_OK) {
        peer->character.protocol_errors++;
        return false;
    }
    peer->character.inputs++;
    if (!character_prediction_present(peer)) {
        peer->character.protocol_errors++;
        return false;
    }
    peer->character.converged = false;
    return true;
}

static bool character_prediction_wait_snapshot(PredictionContextPeer *peer, NetClient *client,
                                               u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        if (peer->predictor && !peer->pending_valid) return true;
        if (peer->character.protocol_errors != 0u) return false;
        BreakNetEnvelope env;
        int got = client_recv(client, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) return false;
    }
    return false;
}

static bool character_prediction_wait_converged(PredictionContextPeer *peer, NetClient *client,
                                                u64 confirmed_tick, u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        if (peer->latest_snapshot_tick >= confirmed_tick && peer->character.converged &&
            peer->presented_valid && !peer->pending_valid &&
            break_prediction_pending_count(peer->predictor) == 0u) {
            u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
            if (core_app_character_prediction_encode(&peer->presented, encoded, sizeof(encoded)) &&
                memcmp(encoded, peer->latest_snapshot_state, sizeof(encoded)) == 0) {
                return true;
            }
        }
        if (peer->character.protocol_errors != 0u) return false;
        BreakNetEnvelope env;
        int got = client_recv(client, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) return false;
    }
    return false;
}

static bool prediction_context_peer_init(PredictionContextPeer *peer) {
    memset(peer, 0, sizeof(*peer));
    peer->history = physics_replay_context_history_create(64u);
    peer->world = physics_replay_context_world_create(PHYSICS_REPLAY_CONTEXT_MAX_BODIES);
    if (!peer->history || !peer->world) {
        physics_replay_context_history_destroy(peer->history);
        physics_replay_context_world_destroy(peer->world);
        memset(peer, 0, sizeof(*peer));
        return false;
    }
    peer->step_context.history = peer->history;
    peer->step_context.world = peer->world;
    g_prediction_context = peer;
    return true;
}

static void prediction_context_peer_dispose(PredictionContextPeer *peer) {
    if (g_prediction_context == peer) g_prediction_context = NULL;
    physics_replay_context_history_destroy(peer->history);
    physics_replay_context_world_destroy(peer->world);
    break_prediction_destroy(peer->predictor);
    memset(peer, 0, sizeof(*peer));
}

static void prediction_context_observe_snapshot(PredictionContextPeer *peer,
                                                const NetClient *client,
                                                const CoreAppSnapshot *snapshot) {
    if (!peer || !client || !snapshot) return;
    bool new_session = peer->session_id != client->session_id;
    bool new_level = peer->level_generation != snapshot->level_generation;
    if (!new_session && !new_level) return;
    if (peer->session_id != 0u && new_session) peer->character.session_changes++;
    peer->session_id = client->session_id;
    peer->level_generation = snapshot->level_generation;
    peer->step_context.level_generation = peer->level_generation;
    break_prediction_destroy(peer->predictor);
    peer->predictor = NULL;
    peer->pending_valid = false;
    peer->slot_valid = false;
    peer->presented_valid = false;
    peer->latest_snapshot_tick = 0u;
    peer->character.converged = false;
    peer->latest_revision = 0u;
    memset(&peer->latest, 0, sizeof(peer->latest));
    physics_replay_context_history_reset(peer->history, peer->level_generation);
    if (physics_replay_context_world_reset(peer->world, peer->level_generation) !=
        PHYSICS_REPLAY_CONTEXT_OK) {
        peer->character.protocol_errors++;
    }
}

static void prediction_context_accept(PredictionContextPeer *peer, u64 session_id,
                                      u16 version, const u8 *data, usize size) {
    PhysicsReplayContextFrame frame;
    if (version != PHYSICS_REPLAY_CONTEXT_VERSION ||
        !physics_replay_context_decode(data, size, &frame)) {
        peer->character.protocol_errors++;
        return;
    }
    if (session_id == 0u || session_id != peer->session_id ||
        frame.header.level_generation != peer->level_generation) {
        peer->character.stale_rejected++;
        return;
    }
    PhysicsReplayContextResult result =
        physics_replay_context_history_append(peer->history, data, size);
    if (result == PHYSICS_REPLAY_CONTEXT_STALE) {
        peer->character.stale_rejected++;
        return;
    }
    if (result != PHYSICS_REPLAY_CONTEXT_OK) {
        peer->character.protocol_errors++;
        return;
    }
    peer->messages++;
    peer->latest = frame.header;
    peer->latest_revision = frame.header.revision;
}

static void prediction_context_envelope(PredictionContextPeer *peer, const NetClient *client,
                                        const BreakNetEnvelope *env) {
    prediction_context_accept(peer, client->session_id, env->protocol_version,
                              (const u8 *)env->payload, env->payload_size);
}

static PhysicsReplayContextResult prediction_context_apply_view(
    PredictionContextPeer *peer, const PhysicsReplayContextView *view) {
    PhysicsReplayContextResult result = physics_replay_context_world_apply(peer->world, view);
    if (result == PHYSICS_REPLAY_CONTEXT_OK) {
        peer->applied++;
    } else if (result == PHYSICS_REPLAY_CONTEXT_STALE) {
        peer->character.stale_rejected++;
    } else {
        peer->character.protocol_errors++;
    }
    return result;
}

static PhysicsReplayContextResult prediction_context_apply_tick(PredictionContextPeer *peer,
                                                                u64 input_tick) {
    PhysicsReplayContextView view;
    PhysicsReplayContextResult result = physics_replay_context_history_select(
        peer->history, peer->level_generation, input_tick, &view);
    if (result == PHYSICS_REPLAY_CONTEXT_STALE) {
        peer->character.stale_rejected++;
        return result;
    }
    if (result != PHYSICS_REPLAY_CONTEXT_OK) {
        peer->character.protocol_errors++;
        return result;
    }
    return prediction_context_apply_view(peer, &view);
}

static bool prediction_context_wait_for(PredictionContextPeer *peer, NetClient *client,
                                        u64 messages, u64 revision, u64 input_tick) {
    u64 deadline = now_ms() + 15000u;
    while (now_ms() < deadline) {
        if (peer->messages >= messages && peer->latest_revision >= revision &&
            peer->latest.effective_input_tick >= input_tick) {
            return true;
        }
        BreakNetEnvelope env;
        int got = client_recv(client, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0 || peer->character.protocol_errors != 0u) return false;
    }
    return false;
}

static bool prediction_context_select_frame(PredictionContextPeer *peer, u64 input_tick,
                                            PhysicsReplayContextView *view,
                                            PhysicsReplayContextFrame *frame) {
    return physics_replay_context_history_select(peer->history, peer->level_generation,
                                                 input_tick, view) == PHYSICS_REPLAY_CONTEXT_OK &&
           physics_replay_context_decode(view->encoded, view->encoded_size, frame);
}

static bool prediction_context_world_matches(PredictionContextPeer *peer,
                                             const PhysicsReplayContextFrame *frame) {
    const PhysicsWorld *world = physics_replay_context_world_active(peer->world);
    if (!world || world->count != frame->header.body_count) return false;
    for (u32 i = 0u; i < frame->header.body_count; ++i) {
        if (memcmp(&world->bodies[i], &frame->bodies[i], sizeof(frame->bodies[i])) != 0) {
            return false;
        }
    }
    return true;
}

/* Waits for the next snapshot; other envelope ids are skipped. */
static int client_next_snapshot(NetClient *c, CoreAppSnapshot *out, u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got != 1) return got;
        if (env.message_id != CORE_APP_SNAPSHOT_MESSAGE_ID) continue;
        if (env.protocol_version != CORE_APP_SNAPSHOT_PROTOCOL_VERSION) return -1;
        if (core_app_snapshot_decode((const u8 *)env.payload, env.payload_size, out) !=
            CORE_APP_SNAPSHOT_OK) {
            return -1;
        }
        if (g_prediction_context) {
            prediction_context_observe_snapshot(g_prediction_context, c, out);
            (void)character_prediction_flush(g_prediction_context);
        }
        return 1;
    }
    return 0;
}

/* Waits until the server closes the connection. Fails if a snapshot or a
 * session welcome arrives first, because a rejected peer must never receive
 * one. */
static bool client_closed_without_snapshot(NetClient *c, u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (c->welcomes != 0u || c->bad_welcomes != 0u) return false;
        if (got < 0) return true;
        if (got == 1 && (env.message_id == CORE_APP_SNAPSHOT_MESSAGE_ID ||
                         env.message_id == BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT)) {
            return false;
        }
    }
    return false;
}

/* Physics report layout, decoded by hand so the test does not trust
 * physics_sync.c: magic "PSYN" u32, tick u32, hash u64, little-endian. */
#define NET_CLIENT_PHYSICS_REPORT_BYTES 16u
#define NET_CLIENT_PHYSICS_REPORT_MAGIC 0x4e595350u

static u32 le32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8u) | ((u32)p[2] << 16u) | ((u32)p[3] << 24u);
}

static u64 le64(const u8 *p) {
    return (u64)le32(p) | ((u64)le32(p + 4u) << 32u);
}

/* Waits for the next physics report and copies its raw bytes. */
static int client_next_physics_report(NetClient *c, u8 out[NET_CLIENT_PHYSICS_REPORT_BYTES],
                                      u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got != 1) return got;
        if (env.message_id != BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT) continue;
        if (env.protocol_version != 1u || env.payload_size != NET_CLIENT_PHYSICS_REPORT_BYTES ||
            le32((const u8 *)env.payload) != NET_CLIENT_PHYSICS_REPORT_MAGIC) {
            return -1;
        }
        memcpy(out, env.payload, NET_CLIENT_PHYSICS_REPORT_BYTES);
        return 1;
    }
    return 0;
}

/* Correction layout, checked by hand: magic "PSNP" u32, tick u32, payload
 * bytes u32, FNV-1a 32 of the payload u32, then the payload. */
#define NET_CLIENT_PHYSICS_CORRECTION_MAGIC 0x504e5350u
#define NET_CLIENT_PHYSICS_CORRECTION_HEADER 16u
/* Delta layout: magic "PSND" u32, tick u32, baseline tick u32, then the
 * rest of a 28-byte header and the runs; physics_sync checks the body. */
#define NET_CLIENT_PHYSICS_DELTA_MAGIC 0x444e5350u
#define NET_CLIENT_PHYSICS_DELTA_HEADER 28u

/* Latest report seen while waiting for a correction, and the correction
 * bytes, kept so the client can restore them into its own world. */
static bool g_report_seen;
static u32 g_report_tick;
static u64 g_report_hash;
static u8 g_correction[BREAK_NET_MAX_PAYLOAD_SIZE];

static int client_next_physics_correction(NetClient *c, u32 *out_tick, size_t *out_bytes,
                                          u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got != 1) return got;
        if (env.message_id == BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT &&
            env.payload_size == NET_CLIENT_PHYSICS_REPORT_BYTES) {
            const u8 *r = (const u8 *)env.payload;
            g_report_seen = true;
            g_report_tick = le32(r + 4u);
            g_report_hash = (u64)le32(r + 8u) | ((u64)le32(r + 12u) << 32u);
            continue;
        }
        if (env.message_id != BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_CORRECTION) continue;
        const u8 *p = (const u8 *)env.payload;
        if (env.protocol_version == 1u && env.payload_size >= NET_CLIENT_PHYSICS_DELTA_HEADER &&
            le32(p) == NET_CLIENT_PHYSICS_DELTA_MAGIC) {
            if (env.payload_size > sizeof(g_correction)) return -1;
            memcpy(g_correction, p, env.payload_size);
            *out_tick = le32(p + 4u);
            *out_bytes = env.payload_size;
            return 1;
        }
        if (env.protocol_version != 1u || env.payload_size <= NET_CLIENT_PHYSICS_CORRECTION_HEADER ||
            le32(p) != NET_CLIENT_PHYSICS_CORRECTION_MAGIC ||
            (size_t)le32(p + 8u) != env.payload_size - NET_CLIENT_PHYSICS_CORRECTION_HEADER) {
            return -1;
        }
        u32 h = 2166136261u;
        for (size_t i = NET_CLIENT_PHYSICS_CORRECTION_HEADER; i < env.payload_size; ++i) {
            h ^= p[i];
            h *= 16777619u;
        }
        if (h != le32(p + 12u) || env.payload_size > sizeof(g_correction)) return -1;
        memcpy(g_correction, p, env.payload_size);
        *out_tick = le32(p + 4u);
        *out_bytes = env.payload_size;
        return 1;
    }
    return 0;
}

/* The server sends a correction for tick N right after the report for
 * tick N, so a peer that reads up to a report newer than N has seen every
 * correction it could get. True when a correction arrives first or the
 * connection fails, both wrong for a peer that never desynced. */
/* The client's own world and the snapshot it last restored, which is the
 * baseline a later delta correction is decoded against. */
static PhysicsWorld *g_client_world;
static PhysicsSyncTracker g_client_tracker;
static PhysicsSyncBaseline g_client_held;

/* Restores the received correction (full or delta) into a world of
 * core_app's capacity and checks it reproduces the hash the authority
 * reported for that tick. */
static bool client_apply_correction(const char *label, u32 correction_tick,
                                    size_t correction_bytes) {
    if (!g_client_world) {
        g_client_world = physics_world_create(32u);
        physics_sync_init(&g_client_tracker);
        physics_sync_baseline_init(&g_client_held);
    }
    u32 applied_tick = 0u;
    bool applied = g_client_world && correction_bytes > 0u &&
                   physics_sync_apply_received(&g_client_tracker, g_client_world, &g_client_held,
                                               g_correction, correction_bytes, &applied_tick) &&
                   applied_tick == correction_tick;
    bool converged = applied && g_report_seen && g_report_tick == correction_tick &&
                     physics_state_hash(g_client_world) == g_report_hash;
    fprintf(g_report, "%s_applied tick=%u converged=%d\n", label, applied_tick,
            converged ? 1 : 0);
    return applied;
}

static void client_release_world(void) {
    if (g_client_world) physics_world_destroy(g_client_world);
    g_client_world = NULL;
    physics_sync_baseline_release(&g_client_held);
}

/* Confirms the snapshot this client last restored by reporting its own
 * hash at that tick (which matches the authority), then reports a desync.
 * The repeated desync sent before the first correction can reach the server
 * after it and produce one more full correction, which would move the
 * server's baseline past the tick being confirmed; settling first applies
 * such corrections. The exchange is still retried a bounded number of times.
 * The delta must be smaller than the first full correction and decode
 * against the held snapshot. */
/* Reads until a physics report several ticks newer than the held snapshot
 * arrives with no correction before it. The server sends a correction right
 * after the report for its tick, so by then every correction that earlier
 * desync reports caused has been read and applied, and the held tick is the
 * server's latest baseline for this peer. */
static bool client_settle_corrections(NetClient *c, u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) return false;
        if (got != 1) continue;
        if (env.message_id == BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT &&
            env.payload_size == NET_CLIENT_PHYSICS_REPORT_BYTES) {
            const u8 *r = (const u8 *)env.payload;
            g_report_seen = true;
            g_report_tick = le32(r + 4u);
            g_report_hash = (u64)le32(r + 8u) | ((u64)le32(r + 12u) << 32u);
            if (g_report_tick >= g_client_held.tick + 4u) return true;
            continue;
        }
        if (env.message_id != BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_CORRECTION ||
            env.payload_size > sizeof(g_correction)) {
            continue;
        }
        memcpy(g_correction, env.payload, env.payload_size);
        u32 tick = le32(g_correction + 4u);
        if (!client_apply_correction("physics_extra_correction", tick, env.payload_size)) {
            return false;
        }
    }
    return false;
}

static void client_delta_correction_exchange(NetClient *c, size_t full_bytes) {
    bool is_delta = false;
    u32 attempts = 0u;
    while (!is_delta && attempts < 3u && g_client_world && g_client_held.bytes) {
        ++attempts;
        if (!client_settle_corrections(c, 10000u)) break;
        u8 report[NET_CLIENT_PHYSICS_REPORT_BYTES];
        u32 held_tick = g_client_held.tick;
        if (!physics_sync_encode_report(held_tick, physics_state_hash(g_client_world), report,
                                        sizeof(report)) ||
            !client_send(c, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, 1u, report,
                         sizeof(report))) {
            break;
        }
        report[8] ^= 0xffu;
        if (!client_send(c, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, 1u, report,
                         sizeof(report))) {
            break;
        }
        u32 tick = 0u;
        size_t bytes = 0u;
        if (client_next_physics_correction(c, &tick, &bytes, 10000u) != 1) break;
        is_delta = bytes >= NET_CLIENT_PHYSICS_DELTA_HEADER &&
                   le32(g_correction) == NET_CLIENT_PHYSICS_DELTA_MAGIC;
        if (is_delta) {
            fprintf(g_report,
                    "physics_delta_correction tick=%u bytes=%zu full_bytes=%zu baseline=%u"
                    " held=%u attempts=%u\n",
                    tick, bytes, full_bytes, le32(g_correction + 8u), held_tick, attempts);
            check(client_apply_correction("physics_delta_correction", tick, bytes),
                  "a_applied_physics_delta_correction");
        } else if (!client_apply_correction("physics_extra_correction", tick, bytes)) {
            break;
        }
    }
    check(is_delta, "a_received_delta_physics_correction");
}

static bool client_receives_correction_before(NetClient *c, u32 after_tick, u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) return true;
        if (got != 1) continue;
        if (env.message_id == BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_CORRECTION) return true;
        if (env.message_id == BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT &&
            env.payload_size == NET_CLIENT_PHYSICS_REPORT_BYTES &&
            le32((const u8 *)env.payload + 4u) > after_tick) {
            return false;
        }
    }
    return true;
}

static bool send_snapshot(NetClient *c, const CoreAppSnapshot *snapshot, size_t trailing) {
    u8 wire[CORE_APP_SNAPSHOT_MAX_BYTES + 64u];
    size_t size = 0u;
    if (core_app_snapshot_encode(snapshot, wire, sizeof(wire), &size) != CORE_APP_SNAPSHOT_OK) {
        return false;
    }
    memset(wire + size, 0xa5, trailing);
    return client_send(c, CORE_APP_SNAPSHOT_MESSAGE_ID, CORE_APP_SNAPSHOT_PROTOCOL_VERSION, wire,
                       size + trailing);
}
/* Waits for a clock probe reply that echoes t0. Returns 1 with the reply,
 * 0 on timeout, -1 on a close or a malformed probe. */
static int client_next_clock_reply(NetClient *c, u64 t0, CoreAppClockProbe *out, u64 *t3,
                                   u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got != 1) return got;
        if (env.message_id != CORE_APP_CLOCK_PROBE_MESSAGE_ID) continue;
        *t3 = now_us();
        if (env.protocol_version != 1u ||
            core_app_clock_probe_decode((const u8 *)env.payload, env.payload_size, out) !=
                CORE_APP_SNAPSHOT_OK) {
            return -1;
        }
        if (out->kind != CORE_APP_CLOCK_PROBE_REPLY) return -1;
        /* t0 values 11..13 belong to malformed probes, which must never be
         * answered. */
        if (out->t0 >= 11u && out->t0 <= 13u) return -1;
        if (out->t0 == t0) return 1;
    }
    return 0;
}

/* Keeps reading (client_recv answers server requests) until the request
 * marked to be skipped has been dropped, `more` requests after it have been
 * answered, and at least `total` have been answered overall. Earlier phases
 * answer probes too, and how many depends on timing, so the skipped request
 * can come after `total` is already reached. */
static bool client_answer_server_probes(NetClient *c, u32 more, u32 total, u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    u32 target = 0u;
    bool skipped = false;
    while (now_ms() < deadline) {
        if (!skipped && !c->skip_server_probe) {
            skipped = true;
            target = g_server_probes_answered + more;
            if (target < total) target = total;
        }
        if (skipped && g_server_probes_answered >= target) return true;
        BreakNetEnvelope env;
        if (client_recv(c, &env, (u32)(deadline - now_ms()) + 1u) < 0) return false;
    }
    return false;
}

static bool send_clock_probe(NetClient *c, const CoreAppClockProbe *probe, size_t size) {
    u8 wire[CORE_APP_CLOCK_PROBE_BYTES];
    size_t encoded = 0u;
    CoreAppClockProbe request = *probe;
    u64 t1 = request.t1;
    request.t1 = 0u;
    if (core_app_clock_probe_encode(&request, wire, sizeof(wire), &encoded) !=
        CORE_APP_SNAPSHOT_OK) {
        return false;
    }
    for (u32 i = 0u; i < 8u; ++i) wire[16u + i] = (u8)(t1 >> (8u * i));
    return client_send(c, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u, wire, size);
}

/* Malformed probes first (no reply allowed), then four real exchanges fed
 * to the offset estimator. Both ends read CLOCK_MONOTONIC on one machine,
 * so the true offset is 0 and must lie inside the reported error bound. */
static void client_clock_probe_exchange(NetClient *c) {
    CoreAppClockProbe probe = {CORE_APP_CLOCK_PROBE_REQUEST, 0u, 0u, 0u};
    CoreAppClockProbe reply;
    ClockOffsetEstimator estimator;
    u64 t3 = 0u;
    clock_offset_init(&estimator);
    probe.t0 = 11u;
    check(send_clock_probe(c, &probe, CORE_APP_CLOCK_PROBE_BYTES - 1u), "a_sent_short_clock_probe");
    probe.t0 = 12u;
    probe.t1 = 5u;
    check(send_clock_probe(c, &probe, CORE_APP_CLOCK_PROBE_BYTES),
          "a_sent_clock_probe_request_with_t1");
    probe.t1 = 0u;
    CoreAppClockProbe forged_reply = {CORE_APP_CLOCK_PROBE_REPLY, 13u, 20u, 30u};
    u8 forged_wire[CORE_APP_CLOCK_PROBE_BYTES];
    size_t forged_size = 0u;
    check(core_app_clock_probe_encode(&forged_reply, forged_wire, sizeof(forged_wire),
                                      &forged_size) == CORE_APP_SNAPSHOT_OK &&
              client_send(c, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u, forged_wire, forged_size),
          "a_sent_clock_probe_reply_to_server");
    bool replies_ok = true;
    for (u32 i = 0u; i < 4u; ++i) {
        probe.t0 = now_us();
        if (!send_clock_probe(c, &probe, CORE_APP_CLOCK_PROBE_BYTES) ||
            client_next_clock_reply(c, probe.t0, &reply, &t3, 10000u) != 1 ||
            reply.t2 < reply.t1) {
            replies_ok = false;
            break;
        }
        ClockOffsetSample sample = {reply.t0, reply.t1, reply.t2, t3};
        replies_ok = replies_ok && clock_offset_add(&estimator, &sample) == CLOCK_OFFSET_OK;
    }
    check(replies_ok, "a_received_clock_probe_replies");
    ClockOffsetEstimate estimate;
    bool estimated = clock_offset_estimate(&estimator, &estimate) == CLOCK_OFFSET_OK;
    check(estimated && estimate.samples == 4u && estimator.rejected == 0u,
          "a_clock_offset_estimated");
    if (estimated) {
        u64 magnitude = estimate.offset_us < 0 ? (u64)(-estimate.offset_us)
                                               : (u64)estimate.offset_us;
        check(magnitude <= estimate.error_us, "a_clock_offset_within_error");
        fprintf(g_report, "clock_offset offset_us=%lld error_us=%llu samples=%u\n",
                (long long)estimate.offset_us, (unsigned long long)estimate.error_us,
                estimate.samples);
    }
    c->skip_server_probe = true;
    check(client_answer_server_probes(c, 2u, 6u, 15000u), "a_answered_server_clock_probes");
    fprintf(g_report, "server_clock_probes_answered=%u\n", g_server_probes_answered);
}

static bool snapshot_shape_ok(const CoreAppSnapshot *s) {
    return s->schema_hash == core_app_snapshot_schema_hash() && s->frame_id > 0u &&
           s->level_generation > 0u && s->entity_count == 2u && s->entities[0].flags == 1u &&
           s->entities[1].flags == 2u && s->entities[0].generation > 0u &&
           s->entities[1].generation > 0u &&
           (s->entities[0].index != s->entities[1].index ||
            s->entities[0].generation != s->entities[1].generation);
}

#define NET_CLIENT_ASPECT_PACKET_BYTES 2048u
#define NET_CLIENT_ASPECT_FRAGMENT_BYTES 17u

typedef struct AspectPeer {
    BreakAspectStore *store;
    BreakReplicationReassemblyPool *pool;
    BreakOnlineHandle handles[2];
    u64 schema_hash;
    u32 applied;
    bool persistent_identity;
} AspectPeer;

static void aspect_peer_dispose(AspectPeer *peer) {
    break_replication_reassembly_pool_destroy(peer->pool);
    break_aspect_store_destroy(peer->store);
    memset(peer, 0, sizeof(*peer));
}

static bool aspect_peer_init_config(AspectPeer *peer, bool combat,
                                    bool persistent_identity) {
    static const BreakAspectSchema schemas[] = {
        {1u, 1u, BREAK_ASPECT_U32, 4u},
        {2u, 1u, BREAK_ASPECT_U32, 4u},
        {3u, 1u, BREAK_ASPECT_F32, 4u},
        {4u, 1u, BREAK_ASPECT_F32, 4u},
        {5u, 1u, BREAK_ASPECT_F32, 4u},
        {6u, 1u, BREAK_ASPECT_U32, 4u},
    };
    BreakAspectStoreConfig config = {
        3u, 16u, NET_CLIENT_ASPECT_PACKET_BYTES, persistent_identity};
    memset(peer, 0, sizeof(*peer));
    peer->persistent_identity = persistent_identity;
    peer->handles[0] = (BreakOnlineHandle){1u, 1u};
    peer->handles[1] = (BreakOnlineHandle){2u, 1u};
    if (break_aspect_store_create(&config, &peer->store) != BREAK_RUNTIME_OK) return false;
    for (u32 i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        if (break_aspect_schema_register(peer->store, &schemas[i]) != BREAK_RUNTIME_OK) {
            aspect_peer_dispose(peer);
            return false;
        }
    }
    if (combat) {
        const BreakAspectSchema health = {7u, 1u, BREAK_ASPECT_I32, 4u};
        const BreakAspectSchema flags = {8u, 1u, BREAK_ASPECT_U32, 4u};
        if (break_aspect_schema_register(peer->store, &health) != BREAK_RUNTIME_OK ||
            break_aspect_schema_register(peer->store, &flags) != BREAK_RUNTIME_OK) {
            aspect_peer_dispose(peer);
            return false;
        }
    }
    if (break_aspect_object_adopt(peer->store, peer->handles[0]) != BREAK_RUNTIME_OK ||
        break_aspect_object_adopt(peer->store, peer->handles[1]) != BREAK_RUNTIME_OK) {
        aspect_peer_dispose(peer);
        return false;
    }
    peer->schema_hash = break_aspect_schema_hash(peer->store);
    peer->pool = break_replication_reassembly_pool_create(peer->schema_hash, 8u, 8192u);
    if (!peer->schema_hash || !peer->pool) {
        aspect_peer_dispose(peer);
        return false;
    }
    return true;
}

static bool aspect_peer_init_mode(AspectPeer *peer, bool combat) {
    return aspect_peer_init_config(peer, combat, false);
}

static bool aspect_peer_accept(AspectPeer *peer, const BreakNetEnvelope *env) {
    BreakReplicationFragment fragment;
    BreakReplicationReassemblyResult result;
    u64 completed_delta = 0u;
    u8 *payload = NULL;
    size_t payload_size = 0u;
    bool applied = false;
    const char *magic = peer->persistent_identity ? "BRA2" : "BRA1";
    if (env->protocol_version != BREAK_REPLICATION_WIRE_VERSION ||
        break_replication_wire_decode(env->payload, env->payload_size, &fragment) !=
            BREAK_REPLICATION_FRAGMENT_OK ||
        fragment.base_id != peer->schema_hash) {
        return false;
    }
    result = break_replication_reassembly_pool_push_at(
        peer->pool, &fragment, now_ms(), &completed_delta, &payload, &payload_size);
    if (result == BREAK_REPLICATION_REASSEMBLY_INCOMPLETE ||
        result == BREAK_REPLICATION_REASSEMBLY_DUPLICATE) {
        return true;
    }
    if (result != BREAK_REPLICATION_REASSEMBLY_COMPLETE) return false;
    applied = payload && payload_size >= 12u && memcmp(payload, magic, 4u) == 0 &&
              le64(payload + 4u) == peer->schema_hash &&
              break_aspect_apply(peer->store, payload, payload_size) == BREAK_RUNTIME_OK;
    break_replication_reassembly_free(payload);
    if (applied) peer->applied++;
    return applied;
}

static bool aspect_peer_values_match(const AspectPeer *peer, const CoreAppSnapshot *snapshot) {
    if (!snapshot_shape_ok(snapshot) || peer->handles[0].index != 1u ||
        peer->handles[0].generation != 1u || peer->handles[1].index != 2u ||
        peer->handles[1].generation != 1u) {
        return false;
    }
    for (u32 i = 0u; i < 2u; ++i) {
        const CoreAppSnapshotEntity *entity = &snapshot->entities[i];
        u32 unsigned_value = 0u;
        f32 float_value = 0.0f;
        if (break_aspect_get_u32(peer->store, peer->handles[i], 1u, &unsigned_value) !=
                BREAK_RUNTIME_OK ||
            unsigned_value != entity->index ||
            break_aspect_get_u32(peer->store, peer->handles[i], 2u, &unsigned_value) !=
                BREAK_RUNTIME_OK ||
            unsigned_value != entity->generation ||
            break_aspect_get_f32(peer->store, peer->handles[i], 3u, &float_value) !=
                BREAK_RUNTIME_OK ||
            float_value != entity->x ||
            break_aspect_get_f32(peer->store, peer->handles[i], 4u, &float_value) !=
                BREAK_RUNTIME_OK ||
            float_value != entity->y ||
            break_aspect_get_f32(peer->store, peer->handles[i], 5u, &float_value) !=
                BREAK_RUNTIME_OK ||
            float_value != entity->z ||
            break_aspect_get_u32(peer->store, peer->handles[i], 6u, &unsigned_value) !=
                BREAK_RUNTIME_OK ||
            unsigned_value != entity->flags) {
            return false;
        }
    }
    if (peer->persistent_identity) {
        for (u32 i = 0u; i < 2u; ++i) {
            BreakOnlineHandle found = {0u, 0u};
            if (break_aspect_object_identity(peer->store, peer->handles[i]) != i + 1u ||
                break_aspect_object_find_identity(peer->store, i + 1u, &found) !=
                    BREAK_RUNTIME_OK ||
                found.index != peer->handles[i].index ||
                found.generation != peer->handles[i].generation) {
                return false;
            }
        }
    }
    return true;
}

static bool aspect_peer_send_packet(NetClient *c, AspectPeer *peer, u64 delta_id, u64 epoch,
                                    bool mismatch, u32 *sent_fragments, u32 *duplicates) {
    u8 packet[NET_CLIENT_ASPECT_PACKET_BYTES];
    size_t packet_size = 0u;
    BreakReplicationFragment *fragments = NULL;
    size_t fragment_count = 0u;
    bool sent = true;
    if (break_aspect_encode_with_epoch(
            peer->store, peer->handles[0],
            break_aspect_active_mask(peer->store, peer->handles[0]), BREAK_ASPECT_BASELINE,
            epoch, packet, sizeof(packet), &packet_size) != BREAK_RUNTIME_OK) {
        return false;
    }
    if (mismatch && packet_size >= 12u) packet[4] ^= 1u;
    if (break_replication_fragment_payload(
            delta_id, peer->schema_hash, packet, packet_size, NET_CLIENT_ASPECT_FRAGMENT_BYTES,
            &fragments, &fragment_count) != BREAK_REPLICATION_FRAGMENT_OK) {
        return false;
    }
    for (size_t i = fragment_count; i-- > 0u && sent;) {
        u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + NET_CLIENT_ASPECT_FRAGMENT_BYTES];
        size_t wire_size = 0u;
        sent = break_replication_wire_encode(&fragments[i], wire, sizeof(wire), &wire_size) ==
                   BREAK_REPLICATION_FRAGMENT_OK &&
               client_send(c, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
                           BREAK_REPLICATION_WIRE_VERSION, wire, wire_size);
        if (sent) (*sent_fragments)++;
        if (sent && !mismatch && i == 1u) {
            wire_size = 0u;
            sent = break_replication_wire_encode(&fragments[i], wire, sizeof(wire),
                                                 &wire_size) ==
                       BREAK_REPLICATION_FRAGMENT_OK &&
                   client_send(c, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
                               BREAK_REPLICATION_WIRE_VERSION, wire, wire_size);
            if (sent) (*duplicates)++;
        }
    }
    break_replication_fragments_free(fragments, fragment_count);
    return sent;
}

static void scenario_aspect_mode(bool persistent_identity) {
    NetClient a;
    AspectPeer peer;
    CoreAppSnapshot snapshot;
    bool values_match = false;
    bool decode_ok = true;
    u32 valid_fragments = 0u;
    u32 mismatch_fragments = 0u;
    u32 duplicates = 0u;
    memset(&peer, 0, sizeof(peer));
    check(aspect_peer_init_config(&peer, false, persistent_identity),
          "aspect_local_store_and_reassembler");
    check(client_open(&a), "aspect_tls_challenge");
    check(client_auth(&a, g_psk), "aspect_auth_sent");
    if (peer.store && peer.pool) {
        u64 deadline = now_ms() + 15000u;
        while (peer.applied < 2u || !values_match) {
            BreakNetEnvelope env;
            int got;
            if (now_ms() >= deadline) break;
            got = client_recv(&a, &env, (u32)(deadline - now_ms()) + 1u);
            if (got < 0) {
                decode_ok = false;
                break;
            }
            if (got == 0) continue;
            if (env.message_id == BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT) {
                if (!aspect_peer_accept(&peer, &env)) {
                    decode_ok = false;
                    break;
                }
            } else if (env.message_id == CORE_APP_SNAPSHOT_MESSAGE_ID && peer.applied >= 2u &&
                       env.protocol_version == CORE_APP_SNAPSHOT_PROTOCOL_VERSION &&
                       core_app_snapshot_decode((const u8 *)env.payload, env.payload_size,
                                                &snapshot) == CORE_APP_SNAPSHOT_OK) {
                values_match = aspect_peer_values_match(&peer, &snapshot);
            }
        }
    }
    check(decode_ok, "aspect_brfg_wire_and_bra1_schema");
    check(peer.applied == 2u, "aspect_received_and_applied_fixed_handles");
    check(values_match, "aspect_applied_values_match_snapshot");
    check_welcome(&a, "aspect");
    if (peer.applied == 2u && values_match) {
        CoreAppClockProbe probe = {CORE_APP_CLOCK_PROBE_REQUEST, 0u, 0u, 0u};
        CoreAppClockProbe reply;
        u64 t3 = 0u;
        check(break_aspect_set_f32(peer.store, peer.handles[0], 3u, 123.5f) == BREAK_RUNTIME_OK,
              "aspect_prepared_inbound_baseline");
        check(aspect_peer_send_packet(&a, &peer, 100u, 2u, false, &valid_fragments,
                                      &duplicates),
              "aspect_sent_out_of_order_and_duplicate_fragments");
        check(aspect_peer_send_packet(&a, &peer, 101u, 3u, true, &mismatch_fragments,
                                      &duplicates),
              "aspect_sent_schema_mismatch_packet");
        probe.t0 = now_us();
        check(send_clock_probe(&a, &probe, CORE_APP_CLOCK_PROBE_BYTES) &&
                  client_next_clock_reply(&a, probe.t0, &reply, &t3, 10000u) == 1,
              "aspect_server_drained_before_close");
    }
    if (persistent_identity) {
        fprintf(g_report,
                "aspect_identity applied=%u values=%d source_identity=%llu target_identity=%llu"
                " valid_fragments=%u duplicates=%u mismatch_fragments=%u\n",
                peer.applied, values_match ? 1 : 0,
                (unsigned long long)break_aspect_object_identity(peer.store, peer.handles[0]),
                (unsigned long long)break_aspect_object_identity(peer.store, peer.handles[1]),
                valid_fragments, duplicates, mismatch_fragments);
    } else {
        fprintf(g_report,
                "aspect applied=%u values=%d valid_fragments=%u duplicates=%u"
                " mismatch_fragments=%u\n",
                peer.applied, values_match ? 1 : 0, valid_fragments, duplicates,
                mismatch_fragments);
    }
    client_close(&a);
    aspect_peer_dispose(&peer);
}

static void scenario_aspect(void) {
    scenario_aspect_mode(false);
}

static void scenario_aspect_identity(void) {
    scenario_aspect_mode(true);
}

#define CORE_APP_COMBAT_USER_HISTORY 64u

typedef struct CombatClient {
    AspectPeer peer;
    NetClient connection;
    CoreAppSnapshot snapshot;
    bool has_snapshot;
    bool health_valid;
    i32 health;
    u32 dead;
    u32 shots;
    u32 damage_events;
    u32 death_events;
    u32 revive_events;
    u64 revive_transaction;
    u32 duplicates_sent;
    u32 unauthenticated_sent;
    u32 protocol_errors;
    u64 last_event_id;
    u64 damage_level;
    u64 last_damage_transaction;
    u64 death_transaction;
    u64 death_level;
    u64 last_shot_event_id;
    u64 last_shot_transaction;
    u16 last_shot_flags;
    f32 last_shot_hit_distance;
    Vec3 last_shot_hit_point;
    u32 delayed_hits;
    bool record_user_history;
    u32 user_history_count;
    u64 user_history_frame[CORE_APP_COMBAT_USER_HISTORY];
    u64 user_history_level[CORE_APP_COMBAT_USER_HISTORY];
    Vec3 user_history[CORE_APP_COMBAT_USER_HISTORY];
    BreakSessionManager *replica_manager;
    BreakProjectileSession *replica_session;
    bool expect_replicas;
    BreakCombatFireRequest last_request;
    u64 last_request_frame;
    bool has_last_request;
    u64 last_spawn_event_id;
    u64 last_spawn_projectile_id;
    bool has_last_spawn;
    BreakCombatFireRequest spawn_request;
    u64 spawn_request_frame;
    Vec3 last_spawn_position;
    Vec3 last_spawn_direction;
    Vec3 last_spawn_inherited;
    u32 inherited_checked;
    u32 inherited_zero_checked;
    bool spawn_verified;
    /* > 0 when the server applies weapon spread: the SPAWN direction may
     * leave the eye-to-claim line by up to this many degrees */
    f32 spawn_spread_bound_deg;
    /* the shooter speed projectile_inherited_verify measured for the last
     * verified SPAWN, or -1 */
    f32 spawn_measured_speed;
    u64 spawn_matched_frame;
    Vec3 spawn_matched_eye;
    f32 spawn_eye_error;
    f32 spawn_direction_dot;
    u64 replica_spawned_base;
    u64 replica_retired_base;
    u64 replica_rebaselines;
    u64 replica_initializations;
    u64 expected_lethal_transaction;
    u64 allowed_post_death_transaction;
} CombatClient;

static void combat_read_health(CombatClient *client) {
    i32 health = 0;
    u32 flags = 0u;
    if (break_aspect_get_i32(client->peer.store, client->peer.handles[1], 7u, &health) ==
            BREAK_RUNTIME_OK &&
        break_aspect_get_u32(client->peer.store, client->peer.handles[1], 8u, &flags) ==
            BREAK_RUNTIME_OK) {
        client->health = health;
        client->dead = flags;
        client->health_valid = true;
        if ((flags & ~1u) != 0u) client->protocol_errors++;
    }
}

static bool projectile_receiver_init(CombatClient *client) {
    if (!client->has_snapshot || client->connection.session_id == 0u || client->expect_replicas) {
        return false;
    }
    BreakProjectileSessionConfig receiver_config = {
        BREAK_PROJECTILE_REPLICA_MAX_CAPACITY, client->snapshot.level_generation
    };
    client->replica_session = break_projectile_session_create(&receiver_config);
    BreakSessionConfig manager_config = {0};
    client->replica_manager = break_session_manager_create(&manager_config);
    BreakConnectionKey key = client->connection.session_id;
    bool ready = client->replica_session && client->replica_manager &&
                 break_projectile_session_attach(client->replica_session,
                                                 client->replica_manager) &&
                 break_session_manager_bind(client->replica_manager, key) &&
                 break_session_manager_begin_auth(client->replica_manager, key) &&
                 break_session_manager_auth_succeeded(client->replica_manager, key) &&
                 break_projectile_session_open(client->replica_session, key);
    if (!ready) return false;
    client->expect_replicas = true;
    client->has_last_spawn = false;
    client->has_last_request = false;
    client->replica_initializations++;
    return true;
}

static bool projectile_receiver_destroy(CombatClient *client) {
    break_session_manager_destroy(client->replica_manager);
    client->replica_manager = NULL;
    bool destroyed = true;
    if (client->replica_session) {
        destroyed = break_projectile_session_destroy(client->replica_session) ==
                    BREAK_PROJECTILE_REPLICA_OK;
        if (!destroyed) client->protocol_errors++;
        client->replica_session = NULL;
    }
    client->expect_replicas = false;
    return destroyed;
}

static bool projectile_receiver_disconnect(CombatClient *client) {
    if (!client->replica_session) return true;
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(client->replica_session, &stats);
    client->replica_spawned_base += stats.spawned;
    client->replica_retired_base += stats.retired;
    client->has_last_spawn = false;
    client->has_last_request = false;
    return projectile_receiver_destroy(client);
}

/* The server launches from the User eye of the frame that processes the request and aims at
 * the point the client claimed: request origin + normalize(direction) * max_distance.
 * Pairing assumes one projectile in flight at a time: a SPAWN is matched against the last
 * sent request. The launch-frame CSNP must reach the client before RETIRE: the server defers
 * snapshots while reactor events are queued and drops frames when its 8-slot outbox
 * overflows, and either case makes the check fail falsely at RETIRE. */
/* core_app_network_loopback.scenario runs at fixed-dt-ns 16666667. */
#define COMBAT_CLIENT_FRAME_SECONDS (16666667.0f / 1.0e9f)

/* The server inherits only the shooter velocity along the firing direction,
 * v * max(0, dot(normalize(v), dir)), and nothing below 0.1 m/s. The
 * shooter velocity is measured independently from the matched User
 * snapshot and the nearest earlier one, and the SPAWN value must equal the
 * rule applied to it within 0.1% of the measured speed. */
static bool projectile_inherited_verify(CombatClient *client, u64 frame, u64 level) {
    u32 recorded = client->user_history_count < CORE_APP_COMBAT_USER_HISTORY
                       ? client->user_history_count : CORE_APP_COMBAT_USER_HISTORY;
    const Vec3 *at = NULL;
    const Vec3 *before = NULL;
    u64 before_frame = 0u;
    for (u32 i = 0u; i < recorded; ++i) {
        if (client->user_history_level[i] != level) continue;
        if (client->user_history_frame[i] == frame) at = &client->user_history[i];
        if (client->user_history_frame[i] < frame &&
            client->user_history_frame[i] > before_frame) {
            before_frame = client->user_history_frame[i];
            before = &client->user_history[i];
        }
    }
    Vec3 inherited = client->last_spawn_inherited;
    if (!isfinite(vec3_len(inherited))) return false;
    if (!at || !before) {
        /* no earlier frame in this level: the server has no previous
         * position either and inherits nothing */
        return vec3_len(inherited) == 0.0f;
    }
    Vec3 measured = vec3_scale(vec3_sub(*at, *before),
                               1.0f / ((f32)(frame - before_frame) *
                                       COMBAT_CLIENT_FRAME_SECONDS));
    f32 measured_speed = vec3_len(measured);
    client->spawn_measured_speed = measured_speed;
    Vec3 expected = vec3(0.0f, 0.0f, 0.0f);
    if (measured_speed * measured_speed > 0.01f) {
        f32 along = vec3_dot(vec3_scale(measured, 1.0f / measured_speed),
                             client->last_spawn_direction);
        if (along > 0.0f) expected = vec3_scale(measured, along);
    }
    f32 tolerance = 1e-3f * measured_speed + 1e-5f;
    if (!(vec3_distance(inherited, expected) <= tolerance)) return false;
    if (vec3_len(inherited) > 0.0f) client->inherited_checked++;
    else client->inherited_zero_checked++;
    return true;
}

static bool projectile_spawn_verify(CombatClient *client) {
    if (client->spawn_verified) return true;
    if (!client->has_last_spawn) return false;
    const BreakCombatFireRequest *request = &client->spawn_request;
    Vec3 claimed = vec3_add(request->origin, vec3_scale(vec3_normalize(request->direction),
                                                        request->max_distance));
    u32 recorded = client->user_history_count < CORE_APP_COMBAT_USER_HISTORY
                       ? client->user_history_count : CORE_APP_COMBAT_USER_HISTORY;
    f32 best_error = INFINITY;
    u64 best_frame = 0u;
    Vec3 best_eye = vec3(0.0f, 0.0f, 0.0f);
    for (u32 i = 0u; i < recorded; ++i) {
        if (client->user_history_level[i] != request->level_generation ||
            client->user_history_frame[i] < client->spawn_request_frame) continue;
        Vec3 eye = client->user_history[i];
        eye.e[1] += 0.25f;
        f32 error = vec3_distance(eye, client->last_spawn_position);
        if (error < best_error) {
            best_error = error;
            best_frame = client->user_history_frame[i];
            best_eye = eye;
        }
    }
    if (!(best_error <= 0.01f)) return false;
    Vec3 toward = vec3_sub(claimed, best_eye);
    f32 toward_length = vec3_len(toward);
    if (!(toward_length > 0.0f)) return false;
    f32 dot = vec3_dot(client->last_spawn_direction, vec3_scale(toward, 1.0f / toward_length));
    f32 direction_length = vec3_len(client->last_spawn_direction);
    f32 min_dot = client->spawn_spread_bound_deg > 0.0f
                      ? cosf(client->spawn_spread_bound_deg * (3.14159265f / 180.0f))
                      : 1.0f - 1e-4f;
    if (!(fabsf(direction_length - 1.0f) <= 1e-4f && dot >= min_dot)) return false;
    if (!projectile_inherited_verify(client, best_frame, request->level_generation)) return false;
    client->spawn_matched_frame = best_frame;
    client->spawn_matched_eye = best_eye;
    client->spawn_eye_error = best_error;
    client->spawn_direction_dot = dot;
    client->spawn_verified = true;
    return true;
}

static void projectile_process(CombatClient *client, const BreakNetEnvelope *env) {
    if (!client->expect_replicas || !client->replica_manager) {
        client->protocol_errors++;
        return;
    }
    BreakProjectileReplicaEvent event;
    if (env->protocol_version != BREAK_PROJECTILE_WIRE_VERSION ||
        break_projectile_replica_decode((const u8 *)env->payload,
                                        env->payload_size, &event) != BREAK_PROJECTILE_WIRE_OK) {
        client->protocol_errors++;
        return;
    }
    BreakNetEvent inbound;
    memset(&inbound, 0, sizeof(inbound));
    inbound.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    inbound.connection_key = client->connection.session_id;
    inbound.message.message_id = env->message_id;
    inbound.message.protocol_version = env->protocol_version;
    inbound.message.sequence = env->sequence;
    inbound.message.data = (void *)env->payload;
    inbound.message.size = env->payload_size;
    if (!break_session_manager_apply_adapter_event(client->replica_manager, &inbound) ||
        break_projectile_session_last_result(client->replica_session) !=
            BREAK_PROJECTILE_REPLICA_OK) {
        client->protocol_errors++;
        return;
    }
    if (client->last_event_id != 0u && event.event_id <= client->last_event_id) {
        client->protocol_errors++;
        return;
    }
    client->last_event_id = event.event_id;
    if (event.kind == BREAK_PROJECTILE_REPLICA_SPAWN) {
        if (!client->has_snapshot || !client->has_last_request ||
            event.owner_id != break_aspect_aoi_id(client->peer.handles[0]) ||
            event.host_id != 0u || event.weapon_id != 1u ||
            event.level_generation != client->snapshot.level_generation ||
            event.projectile_id == 0u || event.event_id == 0u) {
            client->protocol_errors++;
            return;
        }
        client->last_spawn_projectile_id = event.projectile_id;
        client->last_spawn_event_id = event.event_id;
        client->has_last_spawn = true;
        client->spawn_request = client->last_request;
        client->spawn_request_frame = client->last_request_frame;
        client->last_spawn_position = event.initial_position;
        client->last_spawn_inherited = event.inherited_velocity;
        client->last_spawn_direction = event.initial_direction;
        client->spawn_verified = false;
        (void)projectile_spawn_verify(client);
    } else if (event.kind == BREAK_PROJECTILE_REPLICA_RETIRE) {
        bool matches_spawn = client->has_last_spawn &&
                             event.projectile_id == client->last_spawn_projectile_id &&
                             projectile_spawn_verify(client);
        bool post_death = matches_spawn &&
                          client->last_spawn_projectile_id == client->allowed_post_death_transaction;
        bool predecessors_ok;
        if (post_death) {
            predecessors_ok =
                client->last_damage_transaction == client->expected_lethal_transaction &&
                client->death_transaction == client->expected_lethal_transaction &&
                client->death_events == 1u;
        } else {
            predecessors_ok = matches_spawn &&
                client->last_damage_transaction == client->last_spawn_projectile_id;
            if (matches_spawn &&
                client->last_spawn_projectile_id == client->expected_lethal_transaction) {
                predecessors_ok = predecessors_ok &&
                    client->death_transaction == client->last_spawn_projectile_id &&
                    client->has_snapshot &&
                    client->death_level == client->snapshot.level_generation;
            }
        }
        if (!matches_spawn || event.retirement != BREAK_PROJECTILE_RETIRE_IMPACT ||
            !predecessors_ok) {
            client->protocol_errors++;
        }
        client->has_last_spawn = false;
    } else {
        client->protocol_errors++;
    }
}

static void combat_process(CombatClient *client, const BreakNetEnvelope *env) {
    if (env->message_id == CORE_APP_SNAPSHOT_MESSAGE_ID) {
        CoreAppSnapshot next;
        if (env->protocol_version != CORE_APP_SNAPSHOT_PROTOCOL_VERSION ||
            core_app_snapshot_decode((const u8 *)env->payload, env->payload_size, &next) !=
                CORE_APP_SNAPSHOT_OK || !snapshot_shape_ok(&next)) {
            client->protocol_errors++;
            return;
        }
        if (client->expect_replicas && client->replica_session &&
            next.level_generation != client->snapshot.level_generation) {
            if (!break_projectile_session_rebaseline(
                    client->replica_session, next.level_generation)) {
                client->protocol_errors++;
                return;
            }
            client->replica_rebaselines++;
            client->has_last_spawn = false;
            client->has_last_request = false;
        }
        if (!client->has_snapshot) {
            fprintf(g_report,
                    "combat_snapshot level=%llu frame=%llu user=%g,%g,%g target=%g,%g,%g\n",
                    (unsigned long long)next.level_generation,
                    (unsigned long long)next.frame_id,
                    next.entities[0].x, next.entities[0].y, next.entities[0].z,
                    next.entities[1].x, next.entities[1].y, next.entities[1].z);
        }
        client->snapshot = next;
        client->has_snapshot = true;
        if (client->record_user_history || client->expect_replicas) {
            u32 slot = client->user_history_count % CORE_APP_COMBAT_USER_HISTORY;
            client->user_history_frame[slot] = next.frame_id;
            client->user_history_level[slot] = next.level_generation;
            client->user_history[slot] =
                vec3(next.entities[0].x, next.entities[0].y, next.entities[0].z);
            client->user_history_count++;
        }
        if (client->has_last_spawn && !client->spawn_verified) (void)projectile_spawn_verify(client);
        return;
    }
    if (env->message_id == BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT) {
        if (!aspect_peer_accept(&client->peer, env)) client->protocol_errors++;
        combat_read_health(client);
        return;
    }
    if (env->message_id == BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA) {
        projectile_process(client, env);
        return;
    }
    if (env->message_id != BREAK_NET_MESSAGE_ID_COMBAT_EVENT) return;
    BreakCombatEvent event;
    if (env->protocol_version != BREAK_COMBAT_WIRE_VERSION ||
        break_combat_event_decode((const u8 *)env->payload, env->payload_size, &event) !=
            BREAK_COMBAT_WIRE_OK) {
        client->protocol_errors++;
        return;
    }
    if (event.source != break_aspect_aoi_id(client->peer.handles[0]) ||
        (client->has_snapshot && event.level_generation != client->snapshot.level_generation) ||
        (client->last_event_id != 0u && event.event_id <= client->last_event_id)) {
        client->protocol_errors++;
    }
    client->last_event_id = event.event_id;
    if (event.kind == BREAK_COMBAT_EVENT_SHOT) {
        client->shots++;
        if (client->expect_replicas &&
            (!client->has_last_spawn ||
             client->last_spawn_projectile_id != event.transaction ||
             client->last_spawn_event_id >= event.event_id)) {
            client->protocol_errors++;
        }
        client->last_shot_event_id = event.event_id;
        client->last_shot_transaction = event.transaction;
        client->last_shot_flags = event.flags;
        client->last_shot_hit_distance = event.hit_distance;
        client->last_shot_hit_point = event.hit_point;
    } else if (event.kind == BREAK_COMBAT_EVENT_DAMAGE) {
        client->damage_events++;
        if (client->last_shot_transaction == event.transaction &&
            client->last_shot_event_id < event.event_id) {
            client->delayed_hits++;
        }
        client->last_shot_transaction = 0u;
        if (client->damage_level != event.level_generation) {
            client->damage_level = event.level_generation;
            client->last_damage_transaction = 0u;
        }
        if (event.target != break_aspect_aoi_id(client->peer.handles[1]) ||
            event.health >= BREAK_KERNEL_DEFAULT_HEALTH ||
            client->death_level == event.level_generation ||
            (client->last_damage_transaction != 0u &&
             event.transaction != client->last_damage_transaction + 1u)) {
            client->protocol_errors++;
        }
        client->last_damage_transaction = event.transaction;
    } else if (event.kind == BREAK_COMBAT_EVENT_DEATH) {
        client->death_events++;
        client->death_transaction = event.transaction;
        client->death_level = event.level_generation;
        if (event.target != break_aspect_aoi_id(client->peer.handles[1]) || event.health > 0 ||
            event.transaction != client->last_damage_transaction) {
            client->protocol_errors++;
        }
    } else if (event.kind == BREAK_COMBAT_EVENT_REVIVE) {
        client->revive_events++;
        client->revive_transaction = event.transaction;
        /* the server revives a dead target to full health on the next
         * combat transaction; the target lives again on this level */
        if (event.target != break_aspect_aoi_id(client->peer.handles[1]) ||
            event.health != BREAK_KERNEL_DEFAULT_HEALTH || event.weapon_id != 0u ||
            client->death_level != event.level_generation ||
            event.transaction != client->death_transaction + 1u) {
            client->protocol_errors++;
        }
        client->death_level = 0u;
        client->last_damage_transaction = event.transaction;
    } else {
        client->protocol_errors++;
    }
}

static bool projectile_replicas_done(const CombatClient *client, u32 shots) {
    if (!client->expect_replicas) return true;
    if (!client->replica_session) return false;
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(client->replica_session, &stats);
    u32 active = UINT32_MAX;
    if (break_projectile_replica_active_count(
            break_projectile_session_store(client->replica_session), &active) !=
        BREAK_PROJECTILE_REPLICA_OK) return false;
    u64 total_spawned = client->replica_spawned_base + stats.spawned;
    u64 total_retired = client->replica_retired_base + stats.retired;
    return total_spawned == shots && total_retired == shots &&
           stats.stale == 0u && stats.rejected == 0u && stats.overloaded == 0u &&
           active == 0u;
}

static bool combat_done(const CombatClient *client, i32 health, u32 damage, u32 shots,
                        u32 deaths) {
    bool replicas_done = projectile_replicas_done(client, shots);
    if (client->protocol_errors != 0u || client->damage_events > damage ||
        client->shots > shots || client->death_events > deaths) return replicas_done;
    return client->has_snapshot && client->health_valid && client->health == health &&
           client->damage_events == damage && client->shots == shots &&
           client->death_events == deaths && replicas_done;
}

static bool combat_expect(CombatClient *client, i32 health, u32 damage, u32 shots,
                          u32 deaths) {
    u64 deadline = now_ms() + 10000u;
    while (!combat_done(client, health, damage, shots, deaths) &&
           client->protocol_errors == 0u && client->damage_events <= damage &&
           client->shots <= shots && client->death_events <= deaths && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            client->protocol_errors++;
            break;
        }
        if (got == 1) combat_process(client, &env);
    }
    return combat_done(client, health, damage, shots, deaths) &&
           projectile_replicas_done(client, shots) &&
           client->protocol_errors == 0u && client->health_valid &&
           client->health == health && client->damage_events == damage &&
           client->shots == shots && client->death_events == deaths;
}

static bool combat_wait_fixture_frames(CombatClient *client, u32 frames) {
    if (!client->has_snapshot) return false;
    u64 first_frame = client->snapshot.frame_id;
    u64 level = client->snapshot.level_generation;
    u64 deadline = now_ms() + 10000u;
    while (client->snapshot.level_generation == level &&
           client->snapshot.frame_id - first_frame < frames && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) return false;
        if (got == 1) combat_process(client, &env);
    }
    return client->has_snapshot && client->snapshot.level_generation == level &&
           client->snapshot.frame_id - first_frame >= frames && client->protocol_errors == 0u;
}

static bool combat_wait_level(CombatClient *client, u64 target_level) {
    u64 deadline = now_ms() + 30000u;
    while ((!client->has_snapshot || client->snapshot.level_generation != target_level) &&
           client->protocol_errors == 0u && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) return false;
        if (got == 1) combat_process(client, &env);
    }
    return client->has_snapshot && client->snapshot.level_generation == target_level &&
           client->protocol_errors == 0u;
}

static bool combat_wait_shot(CombatClient *client, u32 shots) {
    u64 deadline = now_ms() + 10000u;
    while (client->shots < shots && client->protocol_errors == 0u && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) return false;
        if (got == 1) combat_process(client, &env);
    }
    bool replica_ready = true;
    if (client->expect_replicas) {
        if (!client->replica_session) return false;
        BreakProjectileSessionStats stats;
        break_projectile_session_stats(client->replica_session, &stats);
        replica_ready = client->replica_spawned_base + stats.spawned == shots &&
                        client->has_last_spawn;
    }
    return client->shots == shots && client->protocol_errors == 0u && replica_ready;
}

static bool combat_aim(const CombatClient *client, BreakCombatFireRequest *request,
                       u64 sequence) {
    if (!client->has_snapshot) return false;
    Vec3 origin = vec3(client->snapshot.entities[0].x, client->snapshot.entities[0].y,
                       client->snapshot.entities[0].z);
    Vec3 target = vec3(client->snapshot.entities[1].x, client->snapshot.entities[1].y,
                       client->snapshot.entities[1].z);
    origin.e[1] += 0.25f;
    target.e[1] += 0.25f;
    Vec3 delta = vec3_sub(target, origin);
    Vec3 direction = vec3_normalize(delta);
    if (direction.e[0] == 0.0f && direction.e[1] == 0.0f && direction.e[2] == 0.0f) return false;
    memset(request, 0, sizeof(*request));
    request->sequence = sequence;
    request->level_generation = client->snapshot.level_generation;
    request->view_tick = client->snapshot.frame_id;
    request->origin = origin;
    request->direction = direction;
    request->max_distance = vec3_len(delta) + 1.0f;
    return true;
}

static bool combat_send(CombatClient *client, u64 sequence, bool duplicate) {
    BreakCombatFireRequest request;
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    if (!combat_aim(client, &request, sequence)) {
        fprintf(g_report, "combat_send sequence=%llu stage=aim\n", (unsigned long long)sequence);
        return false;
    }
    if (break_combat_fire_encode(&request, bytes, sizeof(bytes)) != BREAK_COMBAT_WIRE_OK) {
        fprintf(g_report, "combat_send sequence=%llu stage=encode distance=%g\n",
                (unsigned long long)sequence, request.max_distance);
        return false;
    }
    client->last_request = request;
    client->last_request_frame = client->snapshot.frame_id;
    client->has_last_request = true;
    if (!client_send(&client->connection, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                     BREAK_COMBAT_WIRE_VERSION, bytes, sizeof(bytes))) {
        fprintf(g_report, "combat_send sequence=%llu stage=wire\n", (unsigned long long)sequence);
        return false;
    }
    if (duplicate) {
        if (!client_send(&client->connection, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                         BREAK_COMBAT_WIRE_VERSION, bytes, sizeof(bytes))) return false;
        client->duplicates_sent++;
    }
    return true;
}

static void combat_fire_only_process(CombatClient *client, const BreakNetEnvelope *env) {
    if (env->message_id != CORE_APP_SNAPSHOT_MESSAGE_ID) return;
    CoreAppSnapshot next;
    if (env->protocol_version != CORE_APP_SNAPSHOT_PROTOCOL_VERSION ||
        core_app_snapshot_decode((const u8 *)env->payload, env->payload_size, &next) !=
            CORE_APP_SNAPSHOT_OK || !snapshot_shape_ok(&next)) {
        client->protocol_errors++;
        return;
    }
    client->snapshot = next;
    client->has_snapshot = true;
}

typedef enum CombatFireOnlyMode {
    COMBAT_FIRE_ONLY_ONCE,
    COMBAT_FIRE_ONLY_RELOAD,
    COMBAT_FIRE_ONLY_INFLIGHT,
    COMBAT_FIRE_ONLY_LETHAL
} CombatFireOnlyMode;

static bool combat_fire_only_wait_frame(CombatClient *client, u64 level,
                                        u64 target_frame, bool *closed) {
    u64 deadline = now_ms() + 30000u;
    while (client->protocol_errors == 0u && now_ms() < deadline) {
        if (client->has_snapshot && client->snapshot.level_generation == level &&
            client->snapshot.frame_id >= target_frame) {
            return true;
        }
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            if (client->connection.receive_failed) client->protocol_errors++;
            else *closed = true;
            return false;
        }
        if (got == 1) combat_fire_only_process(client, &env);
        if (client->has_snapshot && client->snapshot.level_generation != level) {
            client->protocol_errors++;
            return false;
        }
    }
    if (client->protocol_errors == 0u) client->protocol_errors++;
    return false;
}

static bool combat_fire_only_wait_first_spawn(CombatClient *client, bool *closed) {
    u64 deadline = now_ms() + 30000u;
    while (client->protocol_errors == 0u && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            if (client->connection.receive_failed) client->protocol_errors++;
            else *closed = true;
            return false;
        }
        if (got == 0) continue;
        if (env.message_id == CORE_APP_SNAPSHOT_MESSAGE_ID) {
            combat_fire_only_process(client, &env);
            if (client->has_snapshot && client->snapshot.level_generation != 1u) {
                client->protocol_errors++;
                return false;
            }
            continue;
        }
        if (env.message_id != BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA) continue;
        BreakProjectileReplicaEvent event;
        if (break_projectile_replica_decode((const u8 *)env.payload,
                                            env.payload_size, &event) != BREAK_PROJECTILE_WIRE_OK) {
            client->protocol_errors++;
            return false;
        }
        if (event.kind == BREAK_PROJECTILE_REPLICA_RETIRE) {
            client->protocol_errors++;
            return false;
        }
        if (event.kind == BREAK_PROJECTILE_REPLICA_SPAWN && event.event_id == 1u &&
            event.projectile_id == 1u && event.level_generation == 1u) {
            return true;
        }
    }
    if (client->protocol_errors == 0u) client->protocol_errors++;
    return false;
}

static bool combat_fire_only_wait_second_level(CombatClient *client, bool *closed) {
    u64 deadline = now_ms() + 30000u;
    while (client->protocol_errors == 0u && now_ms() < deadline) {
        if (client->has_snapshot && client->snapshot.level_generation == 2u) return true;
        if (client->has_snapshot && client->snapshot.level_generation > 2u) {
            client->protocol_errors++;
            return false;
        }
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            if (client->connection.receive_failed) client->protocol_errors++;
            else *closed = true;
            return false;
        }
        if (got == 0) continue;
        if (env.message_id == CORE_APP_SNAPSHOT_MESSAGE_ID) {
            combat_fire_only_process(client, &env);
            continue;
        }
        if (env.message_id != BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA) continue;
        BreakProjectileReplicaEvent event;
        if (break_projectile_replica_decode((const u8 *)env.payload,
                                            env.payload_size, &event) != BREAK_PROJECTILE_WIRE_OK) {
            client->protocol_errors++;
            return false;
        }
        if (event.kind == BREAK_PROJECTILE_REPLICA_RETIRE && event.level_generation == 1u) {
            client->protocol_errors++;
            return false;
        }
    }
    if (client->protocol_errors == 0u) client->protocol_errors++;
    return false;
}

static bool combat_fire_only_wait_retire_id(CombatClient *client, u64 level,
                                            u64 projectile_id, bool *closed) {
    u64 deadline = now_ms() + 30000u;
    while (client->protocol_errors == 0u && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            if (client->connection.receive_failed) client->protocol_errors++;
            else *closed = true;
            return false;
        }
        if (got == 0) continue;
        if (env.message_id == CORE_APP_SNAPSHOT_MESSAGE_ID) {
            combat_fire_only_process(client, &env);
            if (client->has_snapshot && client->snapshot.level_generation != level) {
                client->protocol_errors++;
                return false;
            }
            continue;
        }
        if (env.message_id != BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA) continue;
        BreakProjectileReplicaEvent event;
        if (break_projectile_replica_decode((const u8 *)env.payload,
                                            env.payload_size, &event) != BREAK_PROJECTILE_WIRE_OK) {
            client->protocol_errors++;
            return false;
        }
        if (event.kind == BREAK_PROJECTILE_REPLICA_RETIRE &&
            event.retirement == BREAK_PROJECTILE_RETIRE_IMPACT &&
            event.projectile_id == projectile_id && event.level_generation == level) {
            return true;
        }
    }
    if (client->protocol_errors == 0u) client->protocol_errors++;
    return false;
}

static bool combat_fire_only_frame_ready(u64 first_frame, u64 frame_id) {
    return frame_id >= first_frame && frame_id - first_frame >= 25u;
}

static bool combat_fire_only_shot_geometry(const CombatClient *client, u64 level) {
    if (!client->has_snapshot || client->snapshot.level_generation != level) return false;
    return fabsf(client->snapshot.entities[0].y) <= 0.001f &&
           client->snapshot.entities[0].z >= 2.4f && client->snapshot.entities[0].z <= 2.6f &&
           client->snapshot.entities[1].z > 2.0f;
}

static bool combat_fire_only_wait_shot_geometry(CombatClient *client, u64 level,
                                                 bool *closed) {
    u64 deadline = now_ms() + 30000u;
    while (client->protocol_errors == 0u && now_ms() < deadline) {
        if (combat_fire_only_shot_geometry(client, level)) return true;
        if (client->has_snapshot && client->snapshot.level_generation != level) {
            client->protocol_errors++;
            return false;
        }
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            if (client->connection.receive_failed) client->protocol_errors++;
            else *closed = true;
            return false;
        }
        if (got == 1) combat_fire_only_process(client, &env);
    }
    if (client->protocol_errors == 0u) client->protocol_errors++;
    return false;
}

static bool combat_fire_only_ready(CombatClient *client, bool *closed) {
    u64 deadline = now_ms() + 30000u;
    u64 first_frame = 0u;
    u64 level = 0u;
    while (client->protocol_errors == 0u && now_ms() < deadline) {
        if (client->has_snapshot) {
            if (first_frame == 0u) {
                first_frame = client->snapshot.frame_id;
                level = client->snapshot.level_generation;
            } else if (client->snapshot.level_generation != level) {
                client->protocol_errors++;
                return false;
            }
            if (first_frame != 0u &&
                combat_fire_only_frame_ready(first_frame, client->snapshot.frame_id)) {
                return true;
            }
        }
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            *closed = true;
            client->protocol_errors++;
            return false;
        }
        if (got == 1) combat_fire_only_process(client, &env);
    }
    client->protocol_errors++;
    return false;
}

static bool combat_fire_only_shutdown_complete(const NetClient *client, bool server_stopped) {
    if (!client) return false;
    if (!client->receive_failed) return true;
    return server_stopped && client->receive_errno == ECONNRESET;
}

static bool fire_only_abortive_close(int server, const struct linger *config) {
    bool configured = setsockopt(server, SOL_SOCKET, SO_LINGER, config,
                                sizeof(*config)) == 0;
    int closed = close(server);
    return configured && closed == 0;
}

static void check_fire_only_receive_failure(void) {
    NetClient client;
    memset(&client, 0, sizeof(client));
    client.fd = dup(STDIN_FILENO);
    bool created = client.fd >= 0 && SnowNetworkBufferCreate(&client.plain) == SNOW_OK;
    if (client.fd >= 0) {
        int closed = close(client.fd);
        if (created) created = closed == 0;
    }
    check(created, "fire_only_non_eof_fixture");
    if (created) {
        BreakNetEnvelope env;
        int got = client_recv(&client, &env, 50u);
        check(got < 0 && client.receive_failed, "fire_only_non_eof_receive_failure");
        check(client.receive_errno == EBADF &&
                  !combat_fire_only_shutdown_complete(&client, false) &&
                  !combat_fire_only_shutdown_complete(&client, true),
              "fire_only_non_eof_is_never_expected_shutdown");
    }
    client.fd = -1;
    client_close(&client);

    int listener = socket(AF_INET, SOCK_STREAM, 0);
    int server = -1;
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t address_size = sizeof(address);
    memset(&client, 0, sizeof(client));
    client.fd = socket(AF_INET, SOCK_STREAM, 0);
    created = listener >= 0 && client.fd >= 0 &&
              bind(listener, (const struct sockaddr *)&address, sizeof(address)) == 0 &&
              listen(listener, 1) == 0 &&
              getsockname(listener, (struct sockaddr *)&address, &address_size) == 0 &&
              connect(client.fd, (const struct sockaddr *)&address, sizeof(address)) == 0;
    if (created) server = accept(listener, NULL, NULL);
    created = created && server >= 0;
    if (listener >= 0) close(listener);
    if (created) created = SnowNetworkBufferCreate(&client.plain) == SNOW_OK;
    if (created) {
        struct linger abortive = {1, 0};
        bool sent = write(client.fd, "x", 1u) == 1;
        created = fire_only_abortive_close(server, &abortive) && sent;
        server = -1;
    }
    check(created, "fire_only_reset_fixture");
    if (created) {
        BreakNetEnvelope env;
        int got = client_recv(&client, &env, 50u);
        check(got < 0 && client.receive_failed && client.receive_errno == ECONNRESET,
              "fire_only_reset_observed");
        check(!combat_fire_only_shutdown_complete(&client, false) &&
                  combat_fire_only_shutdown_complete(&client, true),
              "fire_only_reset_requires_stopped_server");
    }
    if (server >= 0) close(server);
    client_close(&client);

    int close_probe = socket(AF_INET, SOCK_STREAM, 0);
    check(close_probe >= 0, "fire_only_close_probe");
    if (close_probe >= 0) {
        const struct linger *invalid_config = NULL;
        bool configured = fire_only_abortive_close(close_probe, invalid_config);
        int close_again = close(close_probe);
        check(!configured && close_again < 0 && errno == EBADF,
              "fire_only_failed_setup_still_closes_socket");
    }
}

static void scenario_combat_projectile_fire_only_mode(const char *server_trace,
                                                       u64 receiver_session,
                                                       CombatFireOnlyMode mode) {
    CombatClient client;
    memset(&client, 0, sizeof(client));
    client.connection.fd = -1;
    u32 expected_fires = mode == COMBAT_FIRE_ONLY_LETHAL ? 16u :
                         mode == COMBAT_FIRE_ONLY_ONCE ? 1u : 2u;
    u32 fire_sent = 0u;
    bool closed = false;
    bool launcher_eof = false;
    bool reset_after_stop = false;
    const char *remote_trace = getenv("CORE_APP_TEST_REMOTE_COMBAT_TRACE");
    check(remote_trace && remote_trace[0] != '\0', "fire_only_remote_trace_config");
    if (!remote_trace || remote_trace[0] == '\0') goto report;
    check(!combat_fire_only_frame_ready(100u, 99u), "fire_only_frame_regression_rejected");
    check(combat_fire_only_frame_ready(100u, 125u), "fire_only_frame_boundary_accepted");
    check_fire_only_receive_failure();
    bool ready = wait_receiver_clock_offset(server_trace, receiver_session);
    check(ready, "fire_only_receiver_clock_offset");
    if (!ready) goto report;
    ready = client_open(&client.connection);
    check(ready, "fire_only_tls_challenge");
    if (!ready) goto report;
    ready = client_auth(&client.connection, g_psk);
    check(ready, "fire_only_auth_sent");
    if (!ready) goto report;
    ready = combat_fire_only_ready(&client, &closed);
    check(ready, "fire_only_snapshot_and_fixture_frames");
    if (!ready) goto report;
    check_welcome(&client.connection, "fire-only");
    if (mode == COMBAT_FIRE_ONLY_LETHAL) {
        for (u64 sequence = 1u; sequence <= 16u; ++sequence) {
            if (combat_send(&client, sequence, false)) fire_sent++;
            check(fire_sent == sequence, "fire_only_lethal_request");
            if (fire_sent != sequence) goto report;
            ready = combat_fire_only_wait_retire_id(&client, 1u, sequence, &closed);
            check(ready, "fire_only_lethal_matching_retire");
            if (!ready) goto report;
            if (sequence == 15u) {
                ready = wait_remote_lethal_converged(remote_trace, 1u);
                check(ready, "fire_only_lethal_remote_death_converged");
                if (!ready) goto report;
            }
        }
    } else {
        if (mode != COMBAT_FIRE_ONLY_ONCE) {
            ready = client.has_snapshot && client.snapshot.level_generation == 1u;
            check(ready, mode == COMBAT_FIRE_ONLY_INFLIGHT ? "fire_only_inflight_initial_level"
                                                           : "fire_only_reload_initial_level");
            if (!ready) goto report;
        }
        if (mode == COMBAT_FIRE_ONLY_RELOAD) {
            ready = combat_fire_only_wait_shot_geometry(&client, 1u, &closed);
            check(ready, "fire_only_first_shot_geometry");
            if (!ready) goto report;
        }
        if (mode == COMBAT_FIRE_ONLY_INFLIGHT) {
            ready = combat_fire_only_wait_frame(&client, 1u, 450u, &closed);
            check(ready, "fire_only_inflight_frame_450");
            if (!ready) goto report;
        }
        if (combat_send(&client, 1u, false)) fire_sent = 1u;
        check(fire_sent == 1u, "fire_only_single_request");
        if (mode == COMBAT_FIRE_ONLY_INFLIGHT && fire_sent == 1u) {
            ready = combat_fire_only_wait_first_spawn(&client, &closed);
            check(ready, "fire_only_inflight_first_spawn");
            if (!ready) goto report;
            ready = combat_fire_only_wait_second_level(&client, &closed);
            check(ready, "fire_only_inflight_second_level_without_first_retire");
            if (!ready) goto report;
            ready = combat_fire_only_ready(&client, &closed);
            check(ready, "fire_only_inflight_second_snapshot_and_fixture_frames");
            if (!ready) goto report;
            if (combat_send(&client, 2u, false)) fire_sent = 2u;
            check(fire_sent == 2u, "fire_only_inflight_two_requests");
            if (fire_sent == 2u) {
                ready = combat_fire_only_wait_retire_id(&client, 2u, 1u, &closed);
                check(ready, "fire_only_inflight_second_retire");
                if (!ready) goto report;
            }
        } else if (mode == COMBAT_FIRE_ONLY_RELOAD && fire_sent == 1u) {
            ready = combat_fire_only_wait_retire_id(&client, 1u, 1u, &closed);
            check(ready, "fire_only_first_retire");
            if (!ready) goto report;

            u64 deadline = now_ms() + 30000u;
            ready = false;
            while (client.protocol_errors == 0u && now_ms() < deadline) {
                if (client.has_snapshot && client.snapshot.level_generation == 2u) {
                    ready = true;
                    break;
                }
                if (client.has_snapshot && client.snapshot.level_generation > 2u) {
                    client.protocol_errors++;
                    break;
                }
                BreakNetEnvelope env;
                int got = client_recv(&client.connection, &env, 50u);
                if (got < 0) {
                    if (client.connection.receive_failed) client.protocol_errors++;
                    else closed = true;
                    break;
                }
                if (got == 1 && env.message_id == CORE_APP_SNAPSHOT_MESSAGE_ID) {
                    combat_fire_only_process(&client, &env);
                }
            }
            if (!ready && !closed && client.protocol_errors == 0u) client.protocol_errors++;
            check(ready, "fire_only_second_level");
            if (!ready) goto report;
            ready = combat_fire_only_ready(&client, &closed);
            check(ready, "fire_only_second_snapshot_and_fixture_frames");
            if (!ready) goto report;
            ready = combat_fire_only_wait_shot_geometry(&client, 2u, &closed);
            check(ready, "fire_only_second_shot_geometry");
            if (!ready) goto report;
            if (combat_send(&client, 2u, false)) fire_sent = 2u;
            check(fire_sent == 2u, "fire_only_two_requests");
            if (fire_sent == 2u) {
                ready = combat_fire_only_wait_retire_id(&client, 2u, 1u, &closed);
                check(ready, "fire_only_second_retire");
                if (!ready) goto report;
            }
        }
        if (mode == COMBAT_FIRE_ONLY_ONCE && fire_sent == 1u) {
            ready = combat_fire_only_wait_retire_id(&client, 1u, 1u, &closed);
            check(ready, "fire_only_single_retire");
            if (!ready) goto report;
        }
    }
    if (fire_sent == expected_fires) {
        ready = wait_remote_aspect_converged(
            remote_trace,
            mode == COMBAT_FIRE_ONLY_ONCE || mode == COMBAT_FIRE_ONLY_LETHAL ? 1u : 2u);
        check(ready, "fire_only_remote_aspect_converged");
        if (!ready) goto report;
    }
    if (fire_sent == expected_fires) {
        u64 deadline = now_ms() + 60000u;
        while (!closed && client.protocol_errors == 0u && now_ms() < deadline) {
            BreakNetEnvelope env;
            int got = client_recv(&client.connection, &env, 50u);
            if (got < 0) {
                bool server_stopped = client.connection.receive_errno == ECONNRESET &&
                                      wait_server_runtime_stopped(server_trace);
                if (combat_fire_only_shutdown_complete(&client.connection, server_stopped)) {
                    closed = true;
                    reset_after_stop = client.connection.receive_failed &&
                                       client.connection.receive_errno == ECONNRESET;
                } else {
                    client.protocol_errors++;
                }
                break;
            }
            if (got == 1) combat_fire_only_process(&client, &env);
        }
        if (!closed && client.protocol_errors == 0u) client.protocol_errors++;
    }
report:
    if (closed) {
        bool server_stopped = wait_server_runtime_stopped(server_trace);
        check(server_stopped, "fire_only_server_stopped");
        if (server_stopped) launcher_eof = wait_launcher_eof();
    }
    if (closed && fire_sent != expected_fires && client.protocol_errors == 0u) {
        client.protocol_errors++;
    }
    fprintf(g_report,
            "fire_only session=%llu fire_sent=%u closed=%u protocol_errors=%u launcher_eof=%u\n",
            (unsigned long long)client.connection.session_id, fire_sent, closed ? 1u : 0u,
            client.protocol_errors, launcher_eof ? 1u : 0u);
    if (reset_after_stop) {
        fprintf(g_report, "fire_only_close result=reset_after_runtime_stopped\n");
    }
    check(closed && fire_sent == expected_fires, "fire_only_normal_close_after_fire");
    check(!closed || launcher_eof, "fire_only_launcher_eof");
    check(client.protocol_errors == 0u, "fire_only_protocol_clean");
    client_close(&client.connection);
}

static void scenario_combat_projectile_fire_only(const char *server_trace,
                                                 u64 receiver_session) {
    scenario_combat_projectile_fire_only_mode(server_trace, receiver_session,
                                               COMBAT_FIRE_ONLY_ONCE);
}

static void scenario_combat_projectile_fire_only_reload(const char *server_trace,
                                                        u64 receiver_session) {
    scenario_combat_projectile_fire_only_mode(server_trace, receiver_session,
                                               COMBAT_FIRE_ONLY_RELOAD);
}

static void scenario_combat_projectile_fire_only_inflight(const char *server_trace,
                                                          u64 receiver_session) {
    scenario_combat_projectile_fire_only_mode(server_trace, receiver_session,
                                               COMBAT_FIRE_ONLY_INFLIGHT);
}

static void scenario_combat_projectile_fire_only_lethal(const char *server_trace,
                                                        u64 receiver_session) {
    scenario_combat_projectile_fire_only_mode(server_trace, receiver_session,
                                               COMBAT_FIRE_ONLY_LETHAL);
}

static void scenario_combat(void) {
    CombatClient client;
    NetClient unauthenticated;
    memset(&client, 0, sizeof(client));
    memset(&unauthenticated, 0, sizeof(unauthenticated));
    unauthenticated.fd = -1;
    bool started = aspect_peer_init_mode(&client.peer, true);
    check(started, "combat_aspect_schema");
    if (!started) goto done;
    check(client_open(&client.connection), "combat_tls_challenge");
    check(client_auth(&client.connection, g_psk), "combat_auth_sent");
    bool ready = combat_expect(&client, BREAK_KERNEL_DEFAULT_HEALTH, 0u, 0u, 0u);
    check(ready, "combat_initial_health");
    check(client.has_snapshot && client.protocol_errors == 0u, "combat_snapshot_received");
    check_welcome(&client.connection, "combat");
    if (!client.has_snapshot) goto done;
    check(combat_wait_fixture_frames(&client, 25u), "combat_initial_fixture_frames");
    check(combat_send(&client, 1u, false), "combat_first_request");
    check(combat_expect(&client, 93, 1u, 1u, 0u), "combat_first_hit_health_93");
    check(combat_send(&client, 1u, false), "combat_duplicate_after_first_commit");
    client.duplicates_sent++;
    check(combat_send(&client, 2u, false), "combat_second_request");
    check(combat_expect(&client, 86, 2u, 2u, 0u), "combat_two_hits_health_86");
    check(client.last_damage_transaction == 2u, "combat_two_damage_transactions");
    bool progression = true;
    for (u64 sequence = 3u; sequence <= 15u; ++sequence) {
        i32 expected = BREAK_KERNEL_DEFAULT_HEALTH - 7 * (i32)sequence;
        if (!combat_send(&client, sequence, false) ||
            !combat_expect(&client, expected, (u32)sequence, (u32)sequence,
                           sequence == 15u ? 1u : 0u)) {
            progression = false;
            break;
        }
    }
    check(progression, "combat_fifteen_damage_progression");
    check(combat_expect(&client, -5, 15u, 15u, 1u), "combat_exactly_one_death");
    check(client.last_damage_transaction == 15u && client.death_transaction == 15u,
          "combat_death_transaction");
    check(combat_send(&client, 16u, false), "combat_post_death_request");
    check(combat_expect(&client, -5, 15u, 16u, 1u), "combat_dead_target_no_new_damage");

    BreakCombatFireRequest unauthenticated_request;
    bool have_unauthenticated_request = combat_aim(&client, &unauthenticated_request, 100u);
    check(have_unauthenticated_request, "combat_unauthenticated_aim");
    check(client_open(&unauthenticated), "combat_unauthenticated_tls");
    u8 unauthenticated_bytes[BREAK_COMBAT_FIRE_BYTES];
    bool unauthenticated_encoded = have_unauthenticated_request &&
        break_combat_fire_encode(&unauthenticated_request, unauthenticated_bytes,
                                 sizeof(unauthenticated_bytes)) == BREAK_COMBAT_WIRE_OK;
    check(unauthenticated_encoded, "combat_unauthenticated_encode");
    if (unauthenticated.fd >= 0 && unauthenticated_encoded &&
        client_send(&unauthenticated, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                    BREAK_COMBAT_WIRE_VERSION, unauthenticated_bytes,
                    sizeof(unauthenticated_bytes))) {
        client.unauthenticated_sent++;
    }
    check(client.unauthenticated_sent == 1u, "combat_unauthenticated_request_sent");
    u64 before = client.snapshot.frame_id;
    u64 deadline = now_ms() + 3000u;
    while (client.snapshot.frame_id <= before && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client.connection, &env, 50u);
        if (got < 0) {
            client.protocol_errors++;
            break;
        }
        if (got == 1) combat_process(&client, &env);
    }
    check(client.snapshot.frame_id > before && client.health == -5 && client.dead == 1u &&
              client.damage_events == 15u && client.death_events == 1u &&
              client.protocol_errors == 0u,
          "combat_unauthenticated_request_does_not_change_state");

    u64 old_level = client.snapshot.level_generation;
    u64 old_frame = client.snapshot.frame_id;
    u64 reload_deadline = now_ms() + 30000u;
    while ((client.snapshot.level_generation == old_level || !client.health_valid ||
            client.health != BREAK_KERNEL_DEFAULT_HEALTH || client.dead != 0u) &&
           now_ms() < reload_deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client.connection, &env, 50u);
        if (got < 0) {
            client.protocol_errors++;
            break;
        }
        if (got == 1) combat_process(&client, &env);
    }
    check(client.snapshot.level_generation == old_level + 1u && client.health_valid &&
              client.health == BREAK_KERNEL_DEFAULT_HEALTH && client.dead == 0u &&
              client.protocol_errors == 0u,
          "combat_level_rebound");
    BreakCombatFireRequest stale;
    u8 stale_bytes[BREAK_COMBAT_FIRE_BYTES];
    bool stale_sent = combat_aim(&client, &stale, 1000u);
    if (stale_sent) {
        stale.level_generation = old_level;
        stale.view_tick = old_frame;
        stale_sent = break_combat_fire_encode(&stale, stale_bytes, sizeof(stale_bytes)) ==
                         BREAK_COMBAT_WIRE_OK &&
                     client_send(&client.connection, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                                 BREAK_COMBAT_WIRE_VERSION, stale_bytes, sizeof(stale_bytes));
    }
    check(stale_sent, "combat_stale_level_request_sent");
    u64 stale_frame = client.snapshot.frame_id;
    while (client.snapshot.frame_id == stale_frame && now_ms() < reload_deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client.connection, &env, 50u);
        if (got < 0) {
            client.protocol_errors++;
            break;
        }
        if (got == 1) combat_process(&client, &env);
    }
    bool stale_inert = client.snapshot.frame_id > stale_frame && client.health == 100 &&
                       client.damage_events == 15u && client.shots == 16u &&
                       client.death_events == 1u && client.protocol_errors == 0u;
    check(stale_inert, "combat_stale_level_request_is_inert");
    check(combat_wait_fixture_frames(&client, 25u), "combat_reloaded_fixture_frames");
    check(combat_send(&client, 1u, false), "combat_new_level_request");
    check(combat_expect(&client, 93, 16u, 17u, 1u), "combat_new_level_authorized_hit");
    check(client.last_damage_transaction == 1u && client.death_transaction == 15u,
          "combat_new_level_transaction_scope");
    fprintf(g_report,
            "combat accepted=%u duplicates=%u damage_events=%u death_events=%u health=%d"
            " dead=%u last_event_id=%llu damage_transaction=%llu death_transaction=%llu"
            " aspect_packets=%u protocol_errors=%u unauthenticated_sent=%u"
            " reloaded_level=%llu stale_level_inert=%d\n",
            client.shots, client.duplicates_sent, client.damage_events, client.death_events,
            client.health, client.dead, (unsigned long long)client.last_event_id,
            (unsigned long long)client.last_damage_transaction,
            (unsigned long long)client.death_transaction, client.peer.applied,
            client.protocol_errors, client.unauthenticated_sent,
            (unsigned long long)client.snapshot.level_generation, stale_inert ? 1 : 0);
done:
    client_close(&unauthenticated);
    client_close(&client.connection);
    aspect_peer_dispose(&client.peer);
}

static void scenario_combat_origin_tamper(void) {
    CombatClient client;
    memset(&client, 0, sizeof(client));
    bool started = aspect_peer_init_mode(&client.peer, true);
    check(started, "combat_origin_aspect_schema");
    if (!started) goto done;
    check(client_open(&client.connection), "combat_origin_tls_challenge");
    check(client_auth(&client.connection, g_psk), "combat_origin_auth_sent");
    check(combat_expect(&client, BREAK_KERNEL_DEFAULT_HEALTH, 0u, 0u, 0u),
          "combat_origin_initial_health");
    check_welcome(&client.connection, "combat-origin-tamper");
    if (!client.has_snapshot) goto done;
    check(combat_wait_fixture_frames(&client, 25u), "combat_origin_fixture_frames");
    BreakCombatFireRequest honest;
    bool aimed = combat_aim(&client, &honest, 1u);
    check(aimed, "combat_origin_aim");
    if (!aimed) goto done;
    Vec3 user_eye = honest.origin;
    Vec3 chaser_eye = vec3_add(honest.origin,
                               vec3_scale(honest.direction, honest.max_distance - 1.0f));
    BreakCombatFireRequest tampered = honest;
    tampered.origin = vec3_sub(chaser_eye, honest.direction);
    tampered.max_distance = 2.0f;
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    u64 send_frame = client.snapshot.frame_id;
    client.user_history_count = 0u;
    client.record_user_history = true;
    bool sent = break_combat_fire_encode(&tampered, bytes, sizeof(bytes)) ==
                    BREAK_COMBAT_WIRE_OK &&
                client_send(&client.connection, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                            BREAK_COMBAT_WIRE_VERSION, bytes, sizeof(bytes));
    check(sent, "combat_origin_tampered_request_sent");
    check(combat_expect(&client, 93, 1u, 1u, 0u), "combat_origin_hit_health_93");
    check(combat_wait_fixture_frames(&client, 4u), "combat_origin_post_shot_frames");
    client.record_user_history = false;
    bool hit = (client.last_shot_flags & BREAK_COMBAT_EVENT_FLAG_HIT) != 0u;
    f32 aim_eye_to_point = vec3_distance(client.last_shot_hit_point, user_eye);
    f32 tampered_to_point = vec3_distance(client.last_shot_hit_point, tampered.origin);
    u32 recorded = client.user_history_count < CORE_APP_COMBAT_USER_HISTORY
                       ? client.user_history_count : CORE_APP_COMBAT_USER_HISTORY;
    Vec3 claimed = vec3_add(tampered.origin,
                            vec3_scale(tampered.direction, tampered.max_distance));
    bool matched = false;
    u64 matched_frame = 0u;
    Vec3 matched_eye = vec3(0.0f, 0.0f, 0.0f);
    f32 matched_eye_to_point = 0.0f;
    f32 best_error = INFINITY;
    for (u32 i = 0u; i < recorded; ++i) {
        if (client.user_history_frame[i] < send_frame) continue;
        Vec3 eye = client.user_history[i];
        eye.e[1] += 0.25f;
        f32 distance = vec3_distance(client.last_shot_hit_point, eye);
        f32 error = fabsf(client.last_shot_hit_distance - distance);
        if (error < best_error) {
            best_error = error;
            matched_frame = client.user_history_frame[i];
            matched_eye = eye;
            matched_eye_to_point = distance;
        }
    }
    matched = best_error <= 0.01f;
    Vec3 segment = vec3_sub(claimed, matched_eye);
    f32 segment_length_sq = vec3_dot(segment, segment);
    f32 along = segment_length_sq > 0.0f
                    ? vec3_dot(vec3_sub(client.last_shot_hit_point, matched_eye), segment) /
                          segment_length_sq
                    : -1.0f;
    f32 off_segment = vec3_distance(client.last_shot_hit_point,
                                    vec3_add(matched_eye, vec3_scale(segment, along)));
    bool collinear = matched && along > 0.0f && along <= 1.0f && off_segment <= 0.01f;
    fprintf(g_report,
            "combat_origin aim_frame=%llu user_eye=%g,%g,%g chaser_eye=%g,%g,%g"
            " tampered_origin=%g,%g,%g tampered_max=%g hit=%d hit_distance=%g"
            " hit_point=%g,%g,%g aim_eye_to_point=%g tampered_to_point=%g"
            " server_frame=%llu server_eye_to_point=%g error=%g frames=%u"
            " claimed=%g,%g,%g along=%g off_segment=%g\n",
            (unsigned long long)send_frame, user_eye.e[0], user_eye.e[1], user_eye.e[2],
            chaser_eye.e[0], chaser_eye.e[1], chaser_eye.e[2],
            tampered.origin.e[0], tampered.origin.e[1], tampered.origin.e[2],
            tampered.max_distance, hit ? 1 : 0, client.last_shot_hit_distance,
            client.last_shot_hit_point.e[0], client.last_shot_hit_point.e[1],
            client.last_shot_hit_point.e[2], aim_eye_to_point, tampered_to_point,
            (unsigned long long)matched_frame, matched_eye_to_point, best_error, recorded,
            claimed.e[0], claimed.e[1], claimed.e[2], along, off_segment);
    check(hit, "combat_origin_shot_reports_hit");
    check(matched, "combat_origin_hit_distance_from_server_eye");
    check(collinear, "combat_origin_hit_point_on_server_eye_to_claim_segment");
    check(client.last_shot_hit_distance > tampered.max_distance,
          "combat_origin_hit_distance_beyond_client_ray");
    fprintf(g_report,
            "combat-origin-tamper accepted=%u damage_events=%u death_events=%u health=%d"
            " protocol_errors=%u\n",
            client.shots, client.damage_events, client.death_events, client.health,
            client.protocol_errors);
done:
    client_close(&client.connection);
    aspect_peer_dispose(&client.peer);
}

/* "combat-spread": the server runs --combat-weapon-spread with seed 394.
 * Two hitscan requests aim exactly at the Chaser centre from the User eye;
 * the server fires from its own eye along a spread direction. The spread is
 * min (1.5) plus speed_m (1.5) times the User speed, which the client
 * measures from the matched snapshot and the one before it; the second shot
 * also carries the first shot's attack (0.8). Each Euler offset is at most
 * half the spread, which bounds the deviation from the claimed line. */
static void scenario_combat_spread(void) {
    CombatClient client;
    memset(&client, 0, sizeof(client));
    bool started = aspect_peer_init_mode(&client.peer, true);
    check(started, "combat_spread_aspect_schema");
    if (!started) goto done;
    check(client_open(&client.connection), "combat_spread_tls_challenge");
    check(client_auth(&client.connection, g_psk), "combat_spread_auth_sent");
    check(combat_expect(&client, BREAK_KERNEL_DEFAULT_HEALTH, 0u, 0u, 0u),
          "combat_spread_initial_health");
    check_welcome(&client.connection, "combat-spread");
    if (!client.has_snapshot) goto done;
    check(combat_wait_fixture_frames(&client, 25u), "combat_spread_fixture_frames");
    f32 deviation[2] = {0.0f, 0.0f};
    f32 bound[2] = {0.0f, 0.0f};
    u32 hits = 0u;
    bool first_hit = false;
    f32 user_speed[2] = {0.0f, 0.0f};
    for (u64 sequence = 1u; sequence <= 2u; ++sequence) {
        BreakCombatFireRequest aim;
        bool aimed = combat_aim(&client, &aim, sequence);
        check(aimed, "combat_spread_aim");
        if (!aimed) goto done;
        u64 send_frame = client.snapshot.frame_id;
        /* keep the send-frame snapshot as the first entry so a shot settled
         * on the very next frame still has a predecessor for the speed */
        client.user_history_frame[0] = client.snapshot.frame_id;
        client.user_history_level[0] = client.snapshot.level_generation;
        client.user_history[0] = vec3(client.snapshot.entities[0].x,
                                      client.snapshot.entities[0].y,
                                      client.snapshot.entities[0].z);
        client.user_history_count = 1u;
        client.record_user_history = true;
        u8 bytes[BREAK_COMBAT_FIRE_BYTES];
        bool sent = break_combat_fire_encode(&aim, bytes, sizeof(bytes)) ==
                        BREAK_COMBAT_WIRE_OK &&
                    client_send(&client.connection, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                                BREAK_COMBAT_WIRE_VERSION, bytes, sizeof(bytes));
        check(sent, "combat_spread_request_sent");
        u64 deadline = now_ms() + 10000u;
        while (client.shots < (u32)sequence && client.protocol_errors == 0u &&
               now_ms() < deadline) {
            BreakNetEnvelope env;
            int got = client_recv(&client.connection, &env, 50u);
            if (got < 0) {
                client.protocol_errors++;
                break;
            }
            if (got == 1) combat_process(&client, &env);
        }
        check(client.shots == (u32)sequence, "combat_spread_shot_event");
        check(combat_wait_fixture_frames(&client, 4u), "combat_spread_post_shot_frames");
        client.record_user_history = false;
        if (client.shots != (u32)sequence) goto done;
        bool hit = (client.last_shot_flags & BREAK_COMBAT_EVENT_FLAG_HIT) != 0u;
        if (!hit) continue;
        hits++;
        if (sequence == 1u) first_hit = true;
        Vec3 claimed = vec3_add(aim.origin, vec3_scale(aim.direction, aim.max_distance));
        u32 recorded = client.user_history_count < CORE_APP_COMBAT_USER_HISTORY
                           ? client.user_history_count : CORE_APP_COMBAT_USER_HISTORY;
        f32 best_error = INFINITY;
        Vec3 eye = vec3(0.0f, 0.0f, 0.0f);
        u32 matched = UINT32_MAX;
        for (u32 i = 0u; i < recorded; ++i) {
            if (client.user_history_frame[i] < send_frame) continue;
            Vec3 candidate = client.user_history[i];
            candidate.e[1] += 0.25f;
            f32 error = fabsf(client.last_shot_hit_distance -
                              vec3_distance(client.last_shot_hit_point, candidate));
            if (error < best_error) {
                best_error = error;
                eye = candidate;
                matched = i;
            }
        }
        f32 speed = -1.0f;
        for (u32 i = 0u; matched != UINT32_MAX && i < recorded; ++i) {
            if (client.user_history_frame[i] + 1u == client.user_history_frame[matched]) {
                speed = vec3_distance(client.user_history[matched], client.user_history[i]) /
                        COMBAT_CLIENT_FRAME_SECONDS;
            }
        }
        check(speed >= 0.0f, "combat_spread_user_speed_measured");
        user_speed[sequence - 1u] = speed;
        check(best_error <= 0.01f, "combat_spread_hit_distance_from_server_eye");
        Vec3 toward_claim = vec3_normalize(vec3_sub(claimed, eye));
        Vec3 toward_hit = vec3_normalize(vec3_sub(client.last_shot_hit_point, eye));
        f32 dot = vec3_dot(toward_claim, toward_hit);
        if (dot > 1.0f) dot = 1.0f;
        deviation[sequence - 1u] = acosf(dot) * (180.0f / 3.14159265f);
        f32 spread = 1.5f + (sequence == 2u ? 0.8f : 0.0f) + 1.5f * speed;
        f32 half = spread * 0.5f * (3.14159265f / 180.0f);
        bound[sequence - 1u] = acosf(cosf(half) * cosf(half)) * (180.0f / 3.14159265f);
    }
    fprintf(g_report, "combat_spread hits=%u deviation=%g,%g bound=%g,%g speed=%g,%g\n", hits,
            deviation[0], deviation[1], bound[0], bound[1], user_speed[0], user_speed[1]);
    check(hits == 2u && first_hit, "combat_spread_both_shots_hit");
    check(deviation[0] > 0.05f || deviation[1] > 0.05f, "combat_spread_direction_deviates");
    /* seed 394 gives the first offsets rx=0.118484, rz=0.040987; with the
     * measured speed the first shot's spread is 1.5 + 1.5*speed, and without
     * the speed term it would leave the aim line by only 0.188 deg.
     * acos(cos ax * cos az) is exact for a level aim and within 0.003 deg up
     * to 12 deg of pitch, far inside the 0.02 deg tolerance. */
    f32 first_spread = 1.5f + 1.5f * user_speed[0];
    f32 ax = 0.118484f * first_spread * (3.14159265f / 180.0f);
    f32 az = 0.040987f * first_spread * (3.14159265f / 180.0f);
    f32 expected_first = acosf(cosf(ax) * cosf(az)) * (180.0f / 3.14159265f);
    fprintf(g_report, "combat_spread expected_first=%g\n", expected_first);
    check(first_hit && user_speed[0] > 1.0f && fabsf(deviation[0] - expected_first) <= 0.02f,
          "combat_spread_first_shot_matches_seed_and_speed");
    check(deviation[0] <= bound[0] + 0.01f && deviation[1] <= bound[1] + 0.01f,
          "combat_spread_deviation_within_reference_bound");
    fprintf(g_report, "combat-spread shots=%u hits=%u protocol_errors=%u\n", client.shots, hits,
            client.protocol_errors);
done:
    client_close(&client.connection);
    aspect_peer_dispose(&client.peer);
}

static bool projectile_report_stats(CombatClient *client,
                                    BreakProjectileSessionStats *stats, u32 *active) {
    memset(stats, 0xff, sizeof(*stats));
    *active = UINT32_MAX;
    if (!client->replica_session) {
        client->protocol_errors++;
        return false;
    }
    break_projectile_session_stats(client->replica_session, stats);
    if (break_projectile_replica_active_count(
            break_projectile_session_store(client->replica_session), active) !=
        BREAK_PROJECTILE_REPLICA_OK) {
        client->protocol_errors++;
        return false;
    }
    return true;
}

static void scenario_combat_projectile_mode(u32 damage, u64 lethal_sequence,
                                            const char *report_mode, bool lifecycle) {
    CombatClient client;
    memset(&client, 0, sizeof(client));
    client.expected_lethal_transaction = lethal_sequence;
    client.allowed_post_death_transaction = lethal_sequence + 1u;
    bool started = aspect_peer_init_mode(&client.peer, true);
    check(started, "projectile_aspect_schema");
    if (!started) goto done;
    check(client_open(&client.connection), "projectile_tls_challenge");
    check(client_auth(&client.connection, g_psk), "projectile_auth_sent");
    check(combat_expect(&client, BREAK_KERNEL_DEFAULT_HEALTH, 0u, 0u, 0u),
          "projectile_initial_health");
    check_welcome(&client.connection, report_mode);
    if (!client.has_snapshot) goto done;
    if (!projectile_receiver_init(&client)) {
        check(false, "projectile_receiver_init");
        goto done;
    }
    check(combat_wait_fixture_frames(&client, 25u), "projectile_initial_fixture_frames");
    check(combat_send(&client, 1u, false), "projectile_first_request");
    check(combat_wait_shot(&client, 1u), "projectile_first_shot");
    u32 quiet_frames = 0u;
    if (combat_wait_fixture_frames(&client, 1u) && client.health == 100 &&
        client.damage_events == 0u && client.shots == 1u) {
        quiet_frames = 1u;
    }
    check(quiet_frames == 1u, "projectile_no_damage_on_launch_frame");
    i32 first_health = BREAK_KERNEL_DEFAULT_HEALTH - (i32)damage;
    check(combat_expect(&client, first_health, 1u, 1u, 0u),
          "projectile_first_delayed_hit");
    check(client.delayed_hits == 1u, "projectile_damage_follows_matching_shot");
    check(combat_send(&client, 1u, false), "projectile_duplicate_request");
    client.duplicates_sent++;
    check(combat_wait_fixture_frames(&client, 1u), "projectile_duplicate_frame");
    check(combat_done(&client, first_health, 1u, 1u, 0u),
          "projectile_duplicate_does_not_fire_or_damage");
    bool progression = true;
    for (u64 sequence = 2u; sequence <= lethal_sequence; ++sequence) {
        i32 expected = BREAK_KERNEL_DEFAULT_HEALTH - (i32)(damage * (u32)sequence);
        if (!combat_send(&client, sequence, false) ||
            !combat_expect(&client, expected, (u32)sequence, (u32)sequence,
                           sequence == lethal_sequence ? 1u : 0u)) {
            progression = false;
            break;
        }
    }
    check(progression, "projectile_delayed_damage_progression");
    i32 dead_health = BREAK_KERNEL_DEFAULT_HEALTH - (i32)(damage * (u32)lethal_sequence);
    check(combat_expect(&client, dead_health, (u32)lethal_sequence,
                        (u32)lethal_sequence, 1u), "projectile_exactly_one_death");
    check(client.last_damage_transaction == lethal_sequence &&
          client.death_transaction == lethal_sequence, "projectile_death_transaction");
    check(combat_send(&client, lethal_sequence + 1u, false), "projectile_post_death_request");
    check(combat_expect(&client, dead_health, (u32)lethal_sequence,
                        (u32)(lethal_sequence + 1u), 1u),
          "projectile_dead_target_no_new_damage");
    if (lifecycle) {
        check(client.replica_initializations == 1u,
              "projectile_lifecycle_initial_receiver_initialized");
        check(projectile_replicas_done(&client, (u32)(lethal_sequence + 1u)),
              "projectile_lifecycle_original_sequence_quiescent");
        check(combat_wait_level(&client, 2u), "projectile_lifecycle_level_rebound");
        check(combat_wait_fixture_frames(&client, 25u),
              "projectile_lifecycle_reloaded_fixture_frames");
        check(client.replica_rebaselines == 1u, "projectile_lifecycle_receiver_rebaselined");
        check(combat_send(&client, lethal_sequence + 2u, false),
              "projectile_lifecycle_new_generation_request");
        check(combat_expect(&client, first_health, (u32)lethal_sequence + 1u,
                            (u32)(lethal_sequence + 2u), 1u),
              "projectile_lifecycle_new_generation_hit");
        check(client.last_spawn_projectile_id == 1u && client.last_damage_transaction == 1u &&
                  client.last_request.sequence == lethal_sequence + 2u &&
                  client.death_transaction == lethal_sequence && client.dead == 0u,
              "projectile_lifecycle_new_generation_transaction_scope");
        check(projectile_replicas_done(&client, (u32)(lethal_sequence + 2u)),
              "projectile_lifecycle_new_generation_quiescent");

        u64 old_session = client.connection.session_id;
        u64 old_event_id = client.last_event_id;
        client_close(&client.connection);
        check(projectile_receiver_disconnect(&client), "projectile_lifecycle_disconnect_receiver");
        check(client.replica_spawned_base == lethal_sequence + 2u &&
                  client.replica_retired_base == lethal_sequence + 2u &&
                  !client.replica_manager && !client.replica_session && !client.expect_replicas,
              "projectile_lifecycle_disconnect_accumulates_and_destroys_once");
        client.has_snapshot = false;
        client.health_valid = false;

        bool reopened = client_open(&client.connection);
        check(reopened, "projectile_lifecycle_reconnect_tls_challenge");
        if (reopened) reopened = client_auth(&client.connection, g_psk);
        check(reopened, "projectile_lifecycle_reconnect_auth_sent");
        if (reopened) {
            reopened = combat_expect(&client, first_health, (u32)lethal_sequence + 1u,
                                     (u32)(lethal_sequence + 2u), 1u);
        }
        check(reopened, "projectile_lifecycle_reconnect_initial_state");
        if (reopened) check_welcome(&client.connection, report_mode);
        bool new_session = reopened && client.connection.session_id != 0u &&
                           client.connection.session_id != old_session;
        check(new_session, "projectile_lifecycle_reconnect_new_welcome_session");
        bool receiver_ready = new_session && projectile_receiver_init(&client);
        check(receiver_ready, "projectile_lifecycle_reconnect_receiver_init");
        bool fresh_empty = false;
        if (receiver_ready) {
            BreakProjectileSessionStats fresh_stats;
            u32 fresh_active = UINT32_MAX;
            bool fresh_stats_valid = projectile_report_stats(&client, &fresh_stats, &fresh_active);
            fresh_empty = fresh_stats_valid && fresh_active == 0u && fresh_stats.spawned == 0u &&
                          fresh_stats.retired == 0u && fresh_stats.stale == 0u &&
                          fresh_stats.rejected == 0u && fresh_stats.overloaded == 0u;
        }
        check(fresh_empty && client.replica_initializations == 2u &&
                  client.last_event_id == old_event_id,
              "projectile_lifecycle_reconnect_fresh_receiver");
        check(receiver_ready && projectile_replicas_done(&client, (u32)(lethal_sequence + 2u)),
              "projectile_lifecycle_reconnect_preserves_stats_base");

        bool final_sent = receiver_ready && combat_send(&client, lethal_sequence + 3u, false);
        check(final_sent, "projectile_lifecycle_reconnect_request");
        check(final_sent && combat_expect(&client, first_health - (i32)damage,
                                         (u32)(lethal_sequence + 2u),
                                         (u32)(lethal_sequence + 3u), 1u),
              "projectile_lifecycle_reconnect_hit");
        check(client.last_spawn_projectile_id == 2u && client.last_damage_transaction == 2u &&
                  client.last_request.sequence == lethal_sequence + 3u &&
                  client.death_transaction == lethal_sequence && client.dead == 0u,
              "projectile_lifecycle_reconnect_transaction_scope");
        check(projectile_replicas_done(&client, (u32)(lethal_sequence + 3u)) &&
                  client.replica_spawned_base == lethal_sequence + 2u &&
                  client.replica_retired_base == lethal_sequence + 2u &&
                  client.replica_rebaselines == 1u && client.replica_initializations == 2u,
              "projectile_lifecycle_final_quiescent");
    }
    BreakProjectileSessionStats projectile_stats;
    u32 projectile_active;
    bool projectile_stats_valid = projectile_report_stats(&client, &projectile_stats,
                                                          &projectile_active);
    u64 reported_spawned = client.replica_spawned_base;
    u64 reported_retired = client.replica_retired_base;
    if (projectile_stats_valid) {
        reported_spawned += projectile_stats.spawned;
        reported_retired += projectile_stats.retired;
    }
    fprintf(g_report,
            "%s accepted=%u duplicates=%u damage_events=%u death_events=%u"
            " health=%d dead=%u delayed_hits=%u quiet_frames=%u protocol_errors=%u"
            " projectile_spawned=%llu projectile_retired=%llu projectile_stale=%llu"
            " projectile_rejected=%llu projectile_overloaded=%llu projectile_active=%u",
            report_mode, client.shots, client.duplicates_sent, client.damage_events,
            client.death_events, client.health, client.dead, client.delayed_hits,
            quiet_frames, client.protocol_errors,
            (unsigned long long)reported_spawned,
            (unsigned long long)reported_retired,
            (unsigned long long)projectile_stats.stale,
            (unsigned long long)projectile_stats.rejected,
            (unsigned long long)projectile_stats.overloaded, projectile_active);
    if (lifecycle) {
        fprintf(g_report, " projectile_rebaselines=%llu projectile_initializations=%llu",
                (unsigned long long)client.replica_rebaselines,
                (unsigned long long)client.replica_initializations);
    }
    fputc('\n', g_report);
    fprintf(g_report, "projectile_inherited checked=%u zero_checked=%u\n",
            client.inherited_checked, client.inherited_zero_checked);
done:
    client_close(&client.connection);
    check(projectile_receiver_destroy(&client), "projectile_receiver_destroy");
    aspect_peer_dispose(&client.peer);
}

static void scenario_combat_projectile(void) {
    scenario_combat_projectile_mode(7u, 15u, "combat-projectile", false);
}

static void scenario_combat_projectile_drop(void) {
    scenario_combat_projectile_mode(5u, 20u, "combat-projectile-drop", false);
}

static void scenario_combat_projectile_lifecycle(void) {
    scenario_combat_projectile_mode(7u, 15u, "combat-projectile-lifecycle", true);
}

/* "combat-revive": the server runs --combat --combat-auto-revive. Fifteen
 * hits kill the Chaser; the server revives it more than 2.5 s later without
 * a level change, so the client sees one REVIVE on the same level, the
 * Aspect returns to full health with flags 0, and a further hit lands. */
static void scenario_combat_revive(void) {
    CombatClient client;
    memset(&client, 0, sizeof(client));
    bool started = aspect_peer_init_mode(&client.peer, true);
    check(started, "revive_aspect_schema");
    if (!started) goto done;
    check(client_open(&client.connection), "revive_tls_challenge");
    check(client_auth(&client.connection, g_psk), "revive_auth_sent");
    check(combat_expect(&client, BREAK_KERNEL_DEFAULT_HEALTH, 0u, 0u, 0u),
          "revive_initial_health");
    check_welcome(&client.connection, "combat-revive");
    if (!client.has_snapshot) goto done;
    check(combat_wait_fixture_frames(&client, 25u), "revive_fixture_frames");
    bool progression = true;
    for (u64 sequence = 1u; sequence <= 15u; ++sequence) {
        i32 expected = BREAK_KERNEL_DEFAULT_HEALTH - 7 * (i32)sequence;
        if (!combat_send(&client, sequence, false) ||
            !combat_expect(&client, expected, (u32)sequence, (u32)sequence,
                           sequence == 15u ? 1u : 0u)) {
            progression = false;
            break;
        }
    }
    check(progression, "revive_fifteen_hits_kill");
    u64 death_level = client.snapshot.level_generation;
    u64 death_frame = client.snapshot.frame_id;
    u64 deadline = now_ms() + 15000u;
    while ((client.revive_events == 0u || client.health != BREAK_KERNEL_DEFAULT_HEALTH ||
            client.dead != 0u) && client.protocol_errors == 0u && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client.connection, &env, 50u);
        if (got < 0) {
            client.protocol_errors++;
            break;
        }
        if (got == 1) combat_process(&client, &env);
    }
    u64 frames_dead = client.snapshot.frame_id - death_frame;
    fprintf(g_report, "combat-revive revive_events=%u revive_transaction=%llu frames_dead=%llu"
            " health=%d dead=%u level_same=%u protocol_errors=%u\n",
            client.revive_events, (unsigned long long)client.revive_transaction,
            (unsigned long long)frames_dead, client.health, client.dead,
            client.snapshot.level_generation == death_level ? 1u : 0u, client.protocol_errors);
    check(client.revive_events == 1u && client.revive_transaction == 16u,
          "revive_one_revive_event");
    check(client.health == BREAK_KERNEL_DEFAULT_HEALTH && client.dead == 0u,
          "revive_aspect_full_health");
    check(client.snapshot.level_generation == death_level, "revive_same_level");
    check(frames_dead >= 150u, "revive_after_two_and_a_half_seconds");
    /* after 2.5 s the User has walked on and the sight wall may stand
     * between them, so the next shot is only required to be accepted on the
     * revived target's level: a hit takes the full 100 to 93, a miss keeps
     * 100, and neither may count as a second death */
    check(combat_send(&client, 16u, false), "revive_post_revive_request");
    u64 shot_deadline = now_ms() + 10000u;
    while (client.shots < 16u && client.protocol_errors == 0u && now_ms() < shot_deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client.connection, &env, 50u);
        if (got < 0) {
            client.protocol_errors++;
            break;
        }
        if (got == 1) combat_process(&client, &env);
    }
    bool hit = (client.last_shot_flags & BREAK_COMBAT_EVENT_FLAG_HIT) != 0u;
    if (hit) (void)combat_expect(&client, 93, 16u, 16u, 1u);
    fprintf(g_report, "combat-revive post_shot=%u hit=%u health=%d deaths=%u\n", client.shots,
            hit ? 1u : 0u, client.health, client.death_events);
    check(client.shots == 16u && client.death_events == 1u &&
              client.health == (hit ? 93 : BREAK_KERNEL_DEFAULT_HEALTH),
          "revive_post_revive_shot");
    check(client.protocol_errors == 0u, "revive_no_protocol_errors");
done:
    client_close(&client.connection);
    aspect_peer_dispose(&client.peer);
}

/* "combat-projectile-spread": the server runs --combat-projectile with
 * --combat-weapon-spread seed 394. One projectile request aims at the Chaser
 * centre; the SPAWN direction leaves the server-eye-to-claim line by the
 * spread rotation of the seed's first offsets (rx 0.118484, rz 0.040987) at
 * min 1.5 plus speed_m 1.5 times the User speed, which the client measures
 * from the matched snapshot and the one before it. The inherited velocity
 * is checked along the spread direction and the projectile still hits. */
static void scenario_combat_projectile_spread(void) {
    CombatClient client;
    memset(&client, 0, sizeof(client));
    /* min 1.5 + speed_m 1.5 * 5.1 m/s = 9.15 deg total spread; with each
     * Euler offset at most half of it the deviation is at most
     * acos(cos^2(4.575 deg)) = 6.47 deg, so 7 deg only admits real spread */
    client.spawn_spread_bound_deg = 7.0f;
    client.spawn_measured_speed = -1.0f;
    bool started = aspect_peer_init_mode(&client.peer, true);
    check(started, "projectile_spread_aspect_schema");
    if (!started) goto done;
    check(client_open(&client.connection), "projectile_spread_tls_challenge");
    check(client_auth(&client.connection, g_psk), "projectile_spread_auth_sent");
    check(combat_expect(&client, BREAK_KERNEL_DEFAULT_HEALTH, 0u, 0u, 0u),
          "projectile_spread_initial_health");
    check_welcome(&client.connection, "combat-projectile-spread");
    if (!client.has_snapshot) goto done;
    if (!projectile_receiver_init(&client)) {
        check(false, "projectile_spread_receiver_init");
        goto done;
    }
    check(combat_wait_fixture_frames(&client, 25u), "projectile_spread_fixture_frames");
    check(combat_send(&client, 1u, false), "projectile_spread_request_sent");
    check(combat_expect(&client, 93, 1u, 1u, 0u), "projectile_spread_hit_and_retire");
    check(client.spawn_verified, "projectile_spread_spawn_verified");
    f32 speed = client.spawn_verified ? client.spawn_measured_speed : -1.0f;
    f32 dot = client.spawn_direction_dot > 1.0f ? 1.0f : client.spawn_direction_dot;
    f32 deviation = acosf(dot) * (180.0f / 3.14159265f);
    f32 spread = 1.5f + 1.5f * speed;
    f32 ax = 0.118484f * spread * (3.14159265f / 180.0f);
    f32 az = 0.040987f * spread * (3.14159265f / 180.0f);
    f32 expected = acosf(cosf(ax) * cosf(az)) * (180.0f / 3.14159265f);
    fprintf(g_report,
            "projectile_spread speed=%g deviation=%g expected=%g inherited_checked=%u"
            " zero_checked=%u\n",
            speed, deviation, expected, client.inherited_checked,
            client.inherited_zero_checked);
    check(speed > 1.0f, "projectile_spread_user_speed_measured");
    check(fabsf(deviation - expected) <= 0.02f, "projectile_spread_spawn_matches_seed_and_speed");
    check(client.inherited_checked == 1u, "projectile_spread_inherited_along_spread_direction");
    BreakProjectileSessionStats projectile_stats;
    u32 projectile_active;
    bool projectile_stats_valid = projectile_report_stats(&client, &projectile_stats,
                                                          &projectile_active);
    check(projectile_stats_valid, "projectile_spread_receiver_stats");
    fprintf(g_report,
            "combat-projectile-spread accepted=%u damage_events=%u health=%d protocol_errors=%u"
            " projectile_spawned=%llu projectile_retired=%llu projectile_active=%u\n",
            client.shots, client.damage_events, client.health, client.protocol_errors,
            (unsigned long long)projectile_stats.spawned,
            (unsigned long long)projectile_stats.retired, projectile_active);
done:
    client_close(&client.connection);
    check(projectile_receiver_destroy(&client), "projectile_spread_receiver_destroy");
    aspect_peer_dispose(&client.peer);
}

/* "combat-projectile-spread-tamper": as combat-projectile-spread, but the
 * BRCF origin is moved 2 m sideways and its direction re-aimed so the
 * claimed point is still the Chaser centre. The client direction then
 * differs from the server eye-to-claim direction by several degrees, so a
 * spread rotation of the client direction would not reproduce the seeded
 * deviation from the server line. */
static void scenario_combat_projectile_spread_tamper(void) {
    CombatClient client;
    memset(&client, 0, sizeof(client));
    client.spawn_spread_bound_deg = 7.0f;
    client.spawn_measured_speed = -1.0f;
    bool started = aspect_peer_init_mode(&client.peer, true);
    check(started, "projectile_spread_tamper_aspect_schema");
    if (!started) goto done;
    check(client_open(&client.connection), "projectile_spread_tamper_tls_challenge");
    check(client_auth(&client.connection, g_psk), "projectile_spread_tamper_auth_sent");
    check(combat_expect(&client, BREAK_KERNEL_DEFAULT_HEALTH, 0u, 0u, 0u),
          "projectile_spread_tamper_initial_health");
    check_welcome(&client.connection, "combat-projectile-spread-tamper");
    if (!client.has_snapshot) goto done;
    if (!projectile_receiver_init(&client)) {
        check(false, "projectile_spread_tamper_receiver_init");
        goto done;
    }
    check(combat_wait_fixture_frames(&client, 25u), "projectile_spread_tamper_fixture_frames");
    BreakCombatFireRequest honest;
    bool aimed = combat_aim(&client, &honest, 1u);
    check(aimed, "projectile_spread_tamper_aim");
    if (!aimed) goto done;
    Vec3 claimed = vec3_add(honest.origin, vec3_scale(honest.direction, honest.max_distance));
    Vec3 side = vec3_normalize(vec3(-honest.direction.e[2], 0.0f, honest.direction.e[0]));
    BreakCombatFireRequest tampered = honest;
    tampered.origin = vec3_add(honest.origin, vec3_scale(side, 2.0f));
    Vec3 to_claim = vec3_sub(claimed, tampered.origin);
    tampered.max_distance = vec3_len(to_claim);
    tampered.direction = vec3_scale(to_claim, 1.0f / tampered.max_distance);
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    client.last_request = tampered;
    client.last_request_frame = client.snapshot.frame_id;
    client.has_last_request = true;
    bool sent = break_combat_fire_encode(&tampered, bytes, sizeof(bytes)) ==
                    BREAK_COMBAT_WIRE_OK &&
                client_send(&client.connection, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                            BREAK_COMBAT_WIRE_VERSION, bytes, sizeof(bytes));
    check(sent, "projectile_spread_tamper_request_sent");
    check(combat_expect(&client, 93, 1u, 1u, 0u), "projectile_spread_tamper_hit_and_retire");
    check(client.spawn_verified, "projectile_spread_tamper_spawn_verified");
    f32 speed = client.spawn_verified ? client.spawn_measured_speed : -1.0f;
    Vec3 server_line = vec3_normalize(vec3_sub(claimed, client.spawn_matched_eye));
    f32 server_dot = vec3_dot(client.last_spawn_direction, server_line);
    f32 client_dot = vec3_dot(client.last_spawn_direction, tampered.direction);
    f32 lines_dot = vec3_dot(server_line, tampered.direction);
    if (server_dot > 1.0f) server_dot = 1.0f;
    if (client_dot > 1.0f) client_dot = 1.0f;
    if (lines_dot > 1.0f) lines_dot = 1.0f;
    f32 to_deg = 180.0f / 3.14159265f;
    f32 server_deviation = acosf(server_dot) * to_deg;
    f32 client_deviation = acosf(client_dot) * to_deg;
    f32 lines_angle = acosf(lines_dot) * to_deg;
    f32 spread = 1.5f + 1.5f * speed;
    f32 ax = 0.118484f * spread / to_deg;
    f32 az = 0.040987f * spread / to_deg;
    f32 expected = acosf(cosf(ax) * cosf(az)) * to_deg;
    fprintf(g_report,
            "projectile_spread_tamper speed=%g lines_angle=%g server_deviation=%g"
            " client_deviation=%g expected=%g\n",
            speed, lines_angle, server_deviation, client_deviation, expected);
    check(lines_angle > 5.0f, "projectile_spread_tamper_client_direction_differs");
    check(fabsf(server_deviation - expected) <= 0.02f,
          "projectile_spread_tamper_spread_from_server_direction");
    check(fabsf(client_deviation - expected) > 1.0f,
          "projectile_spread_tamper_not_spread_from_client_direction");
    fprintf(g_report,
            "combat-projectile-spread-tamper accepted=%u damage_events=%u health=%d"
            " protocol_errors=%u\n",
            client.shots, client.damage_events, client.health, client.protocol_errors);
done:
    client_close(&client.connection);
    check(projectile_receiver_destroy(&client), "projectile_spread_tamper_receiver_destroy");
    aspect_peer_dispose(&client.peer);
}

static void scenario_combat_projectile_origin_tamper(void) {
    CombatClient client;
    memset(&client, 0, sizeof(client));
    bool started = aspect_peer_init_mode(&client.peer, true);
    check(started, "projectile_origin_aspect_schema");
    if (!started) goto done;
    check(client_open(&client.connection), "projectile_origin_tls_challenge");
    check(client_auth(&client.connection, g_psk), "projectile_origin_auth_sent");
    check(combat_expect(&client, BREAK_KERNEL_DEFAULT_HEALTH, 0u, 0u, 0u),
          "projectile_origin_initial_health");
    check_welcome(&client.connection, "combat-projectile-origin-tamper");
    if (!client.has_snapshot) goto done;
    if (!projectile_receiver_init(&client)) {
        check(false, "projectile_origin_receiver_init");
        goto done;
    }
    check(combat_wait_fixture_frames(&client, 25u), "projectile_origin_fixture_frames");
    BreakCombatFireRequest honest;
    bool aimed = combat_aim(&client, &honest, 1u);
    check(aimed, "projectile_origin_aim");
    if (!aimed) goto done;
    Vec3 user_eye = honest.origin;
    Vec3 chaser_eye = vec3_add(honest.origin,
                               vec3_scale(honest.direction, honest.max_distance - 1.0f));
    BreakCombatFireRequest tampered = honest;
    tampered.origin = vec3_sub(chaser_eye, honest.direction);
    tampered.max_distance = 2.0f;
    Vec3 claimed = vec3_add(tampered.origin,
                            vec3_scale(tampered.direction, tampered.max_distance));
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    client.last_request = tampered;
    client.last_request_frame = client.snapshot.frame_id;
    client.has_last_request = true;
    bool sent = break_combat_fire_encode(&tampered, bytes, sizeof(bytes)) ==
                    BREAK_COMBAT_WIRE_OK &&
                client_send(&client.connection, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                            BREAK_COMBAT_WIRE_VERSION, bytes, sizeof(bytes));
    check(sent, "projectile_origin_tampered_request_sent");
    check(combat_expect(&client, 93, 1u, 1u, 0u), "projectile_origin_hit_and_retire");
    Vec3 spawn = client.last_spawn_position;
    f32 spawn_to_tampered = vec3_distance(spawn, tampered.origin);
    f32 spawn_to_aim_eye = vec3_distance(spawn, user_eye);
    Vec3 toward = vec3_sub(claimed, spawn);
    f32 toward_length = vec3_len(toward);
    f32 claim_dot = toward_length > 0.0f
                        ? vec3_dot(client.last_spawn_direction,
                                   vec3_scale(toward, 1.0f / toward_length))
                        : -1.0f;
    f32 tampered_dot = vec3_dot(client.last_spawn_direction, tampered.direction);
    fprintf(g_report,
            "projectile_origin aim_frame=%llu user_eye=%g,%g,%g chaser_eye=%g,%g,%g"
            " tampered_origin=%g,%g,%g tampered_max=%g claimed=%g,%g,%g"
            " spawn=%g,%g,%g spawn_direction=%g,%g,%g server_frame=%llu eye_error=%g"
            " direction_dot=%g claim_dot=%g tampered_dot=%g spawn_to_tampered=%g"
            " spawn_to_aim_eye=%g\n",
            (unsigned long long)client.last_request_frame, user_eye.e[0], user_eye.e[1],
            user_eye.e[2], chaser_eye.e[0], chaser_eye.e[1], chaser_eye.e[2],
            tampered.origin.e[0], tampered.origin.e[1], tampered.origin.e[2],
            tampered.max_distance, claimed.e[0], claimed.e[1], claimed.e[2],
            spawn.e[0], spawn.e[1], spawn.e[2], client.last_spawn_direction.e[0],
            client.last_spawn_direction.e[1], client.last_spawn_direction.e[2],
            (unsigned long long)client.spawn_matched_frame, client.spawn_eye_error,
            client.spawn_direction_dot, claim_dot, tampered_dot, spawn_to_tampered,
            spawn_to_aim_eye);
    check(client.spawn_verified, "projectile_origin_spawn_from_server_eye_toward_claim");
    check(spawn_to_tampered > 1.0f, "projectile_origin_spawn_far_from_client_origin");
    check(claim_dot >= 1.0f - 1e-4f, "projectile_origin_spawn_direction_toward_claim");
    BreakProjectileSessionStats projectile_stats;
    u32 projectile_active;
    bool projectile_stats_valid = projectile_report_stats(&client, &projectile_stats,
                                                          &projectile_active);
    check(projectile_stats_valid, "projectile_origin_receiver_stats");
    fprintf(g_report,
            "combat-projectile-origin-tamper accepted=%u damage_events=%u death_events=%u"
            " health=%d delayed_hits=%u protocol_errors=%u projectile_spawned=%llu"
            " projectile_retired=%llu projectile_active=%u spawn_verified=%u\n",
            client.shots, client.damage_events, client.death_events, client.health,
            client.delayed_hits, client.protocol_errors,
            (unsigned long long)projectile_stats.spawned,
            (unsigned long long)projectile_stats.retired, projectile_active,
            client.spawn_verified ? 1u : 0u);
done:
    client_close(&client.connection);
    check(projectile_receiver_destroy(&client), "projectile_origin_receiver_destroy");
    aspect_peer_dispose(&client.peer);
}

#define NET_CLIENT_WORLD_PACKET_BYTES 16384u
#define NET_CLIENT_WORLD_FRAGMENT_BYTES 23u
#define NET_CLIENT_WORLD_MAX_FRAGMENTS 64u
#define NET_CLIENT_WORLD_SERVER_WIRE_BYTES (BREAK_REPLICATION_WIRE_HEADER_SIZE + 64u)
#define NET_CLIENT_WORLD_CONNECTION 1u
#define NET_CLIENT_WORLD_SERVER_CONTROLS 3u

typedef struct WorldAttempt {
    u64 delta_id;
    u64 base_snapshot_id;
    u64 target_snapshot_id;
    u64 target_tick;
    BreakWorldDeltaWireKind kind;
    u64 identity_hash;
    u32 identity_record_count;
    BreakWorldDeltaWireIdentityRecord identity_records[16];
    usize fragment_count;
    usize wire_sizes[NET_CLIENT_WORLD_MAX_FRAGMENTS];
    u8 wires[NET_CLIENT_WORLD_MAX_FRAGMENTS][NET_CLIENT_WORLD_SERVER_WIRE_BYTES];
} WorldAttempt;

typedef struct WorldPeer {
    BreakComponentSchemaRegistry *schemas;
    World *world;
    BreakWorldSession *session;
    u64 level_generation;
    u64 epoch;
    u64 attempts;
    u64 full_attempts;
    u64 delta_attempts;
    u64 target_matches;
    u64 pre_drain_unchanged;
    u64 reversed_fragments;
    u64 duplicate_fragments;
    u64 outbound_full;
    u64 outbound_delta;
    u64 outbound_fragments;
    u64 outbound_duplicates;
    u64 need_full;
    u64 recovered;
    BreakWorldSessionControl server_controls[NET_CLIENT_WORLD_SERVER_CONTROLS];
    u64 server_correlations[NET_CLIENT_WORLD_SERVER_CONTROLS];
    u32 server_control_count;
    u32 correlated_control_count;
    u32 client_control_count;
    BreakReplicationReassembler *inspector;
    u64 inspected_id;
    void (*attempt_applied)(struct WorldPeer *peer, void *user);
    void *attempt_user;
    WorldAttempt last_attempt;
} WorldPeer;

static u64 world_clock(void *user) {
    (void)user;
    return now_ms();
}

static void world_peer_dispose(WorldPeer *peer) {
    break_replication_reassembler_destroy(peer->inspector);
    break_world_session_destroy(peer->session);
    world_destroy(peer->world);
    break_schema_registry_destroy(peer->schemas);
    peer->session = NULL;
    peer->world = NULL;
    peer->schemas = NULL;
}

/* With prediction_slots the peer also registers components 7..12, as a
 * --world-replication --prediction server does; otherwise the schema hash
 * would not match that server's stream. */
static bool world_peer_init_ex(WorldPeer *peer, u64 level_generation, bool prediction_slots,
                               bool level_users, bool anonymous);
/* --world-client-view servers add components 19 and 20 to every prediction
 * slot. */
static bool g_world_client_view;
static bool g_world_identity;
static bool world_peer_init(WorldPeer *peer, u64 level_generation, bool prediction_slots) {
    return world_peer_init_ex(peer, level_generation, prediction_slots, false, false);
}

static bool world_peer_init_ex(WorldPeer *peer, u64 level_generation, bool prediction_slots,
                               bool level_users, bool anonymous) {
    static const BreakComponentSchema level_user_schemas[] = {
        {13u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {14u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {15u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {16u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
    };
    static const BreakComponentSchema prediction_schemas[] = {
        {7u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {8u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {9u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {10u, 1u, sizeof(u64), _Alignof(u64),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {11u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {12u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {17u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {18u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
    };
    static const BreakComponentSchema schemas[] = {
        {1u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {2u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {3u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {4u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {5u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {6u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
    };
    BreakWorldSessionConfig config;
    memset(peer, 0, sizeof(*peer));
    peer->level_generation = level_generation;
    peer->schemas = break_schema_registry_create();
    peer->world = world_create();
    if (!peer->schemas || !peer->world) {
        world_peer_dispose(peer);
        return false;
    }
    for (u32 i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        if (break_schema_register(peer->schemas, &schemas[i]) != BREAK_SCHEMA_OK) {
            world_peer_dispose(peer);
            return false;
        }
        world_register_component(peer->world, schemas[i].component_id, (u32)schemas[i].size);
    }
    for (u32 i = 0u;
         prediction_slots && i < sizeof(prediction_schemas) / sizeof(prediction_schemas[0]);
         ++i) {
        /* --prediction-anonymous: the server does not publish component 10 */
        if (anonymous && prediction_schemas[i].component_id == 10u) continue;
        if (break_schema_register(peer->schemas, &prediction_schemas[i]) != BREAK_SCHEMA_OK) {
            world_peer_dispose(peer);
            return false;
        }
        world_register_component(peer->world, prediction_schemas[i].component_id,
                                 (u32)prediction_schemas[i].size);
    }
    if (prediction_slots && g_world_client_view) {
        /* 19 = u32 view yaw, 20 = i32 view pitch */
        static const BreakComponentSchema client_view[] = {
            {19u, 1u, sizeof(u32), _Alignof(u32),
             BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
            {20u, 1u, sizeof(i32), _Alignof(i32),
             BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        };
        for (u32 i = 0u; i < 2u; ++i) {
            if (break_schema_register(peer->schemas, &client_view[i]) != BREAK_SCHEMA_OK) {
                world_peer_dispose(peer);
                return false;
            }
            world_register_component(peer->world, client_view[i].component_id,
                                     (u32)client_view[i].size);
        }
    }
    for (u32 i = 0u; level_users && i < sizeof(level_user_schemas) / sizeof(level_user_schemas[0]);
         ++i) {
        if (break_schema_register(peer->schemas, &level_user_schemas[i]) != BREAK_SCHEMA_OK) {
            world_peer_dispose(peer);
            return false;
        }
        world_register_component(peer->world, level_user_schemas[i].component_id,
                                 (u32)level_user_schemas[i].size);
    }
    memset(&config, 0, sizeof(config));
    config.schemas = peer->schemas;
    config.protocol_version = 1u;
    config.level_generation = level_generation;
    config.bridge.max_connections = 1u;
    config.bridge.stream_capacity = 16u;
    config.bridge.max_pending_bytes_per_connection = NET_CLIENT_WORLD_PACKET_BYTES;
    config.bridge.max_total_pending_bytes = NET_CLIENT_WORLD_PACKET_BYTES;
    config.bridge.max_metadata_bytes_per_connection = NET_CLIENT_WORLD_PACKET_BYTES;
    config.bridge.max_total_metadata_bytes = NET_CLIENT_WORLD_PACKET_BYTES;
    config.bridge.max_fragment_bytes = 64u;
    config.bridge.max_fragment_count = NET_CLIENT_WORLD_MAX_FRAGMENTS;
    config.bridge.completion_capacity = 64u;
    config.bridge.max_completion_packet_bytes = NET_CLIENT_WORLD_PACKET_BYTES;
    config.bridge.max_completion_queue_bytes = 64u * NET_CLIENT_WORLD_PACKET_BYTES;
    config.bridge.clock = world_clock;
    config.packet_byte_limit = NET_CLIENT_WORLD_PACKET_BYTES;
    config.need_full_tick_interval = 1u;
    if (g_world_identity) {
        config.identity_capacity = 10u;
        config.identity_first_id = 1u;
        config.identity_world_key = 1u;
    }
    peer->session = break_world_session_create(&config);
    peer->epoch = break_world_session_stream_epoch(1u, break_schema_hash(peer->schemas),
                                                   level_generation);
    if (!peer->session || !peer->epoch ||
        !break_world_session_open(peer->session, NET_CLIENT_WORLD_CONNECTION)) {
        world_peer_dispose(peer);
        return false;
    }
    return true;
}

static void world_put16(u8 *out, u16 value) {
    out[0] = (u8)value;
    out[1] = (u8)(value >> 8u);
}

static void world_put64(u8 *out, u64 value) {
    for (u32 i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (8u * i));
}

static bool world_send_control(NetClient *c, WorldPeer *peer, BreakWorldSessionControlKind kind,
                               const WorldAttempt *attempt) {
    u8 payload[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2];
    bool sent;
    memset(payload, 0, sizeof(payload));
    memcpy(payload, "BRWC", 4u);
    world_put16(payload + 4u, 2u);
    world_put16(payload + 6u, (u16)kind);
    if (kind == BREAK_WORLD_SESSION_CONTROL_ACK) world_put64(payload + 8u, attempt->delta_id);
    world_put64(payload + 16u, attempt->target_snapshot_id);
    world_put64(payload + 24u, attempt->target_tick);
    world_put64(payload + 32u, peer->level_generation);
    sent = client_send(c, BREAK_NET_MESSAGE_ID_WORLD_CONTROL, 2u, payload, sizeof(payload));
    if (sent) peer->client_control_count++;
    return sent;
}

static bool world_decode_control(const BreakNetEnvelope *env, BreakWorldSessionControl *control) {
    const u8 *payload;
    if (env->message_id != BREAK_NET_MESSAGE_ID_WORLD_CONTROL || env->protocol_version != 2u ||
        env->payload_size != BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2) {
        return false;
    }
    payload = (const u8 *)env->payload;
    if (memcmp(payload, "BRWC", 4u) != 0 || payload[4] != 2u || payload[5] != 0u) return false;
    memset(control, 0, sizeof(*control));
    control->kind = (BreakWorldSessionControlKind)((u16)payload[6] | ((u16)payload[7] << 8u));
    control->delta_id = le64(payload + 8u);
    control->target_snapshot_id = le64(payload + 16u);
    control->target_tick = le64(payload + 24u);
    control->level_generation = le64(payload + 32u);
    if (control->kind == BREAK_WORLD_SESSION_CONTROL_NEED_FULL) return control->delta_id == 0u;
    return control->kind == BREAK_WORLD_SESSION_CONTROL_ACK && control->delta_id != 0u &&
           control->target_snapshot_id != 0u;
}

static bool world_control_is_new(const WorldPeer *peer, const BreakWorldSessionControl *control,
                                 u64 correlation_id) {
    for (u32 i = 0u; i < peer->server_control_count; ++i) {
        const BreakWorldSessionControl *seen = &peer->server_controls[i];
        if (peer->server_correlations[i] == correlation_id ||
            (seen->kind == control->kind && seen->delta_id == control->delta_id &&
             seen->target_snapshot_id == control->target_snapshot_id &&
             seen->target_tick == control->target_tick &&
             seen->level_generation == control->level_generation)) {
            return false;
        }
    }
    return true;
}

static bool world_wait_control(NetClient *c, WorldPeer *peer, BreakWorldSessionControlKind kind,
                               u64 delta_id, u64 target_snapshot_id, u64 target_tick) {
    u64 deadline = now_ms() + 10000u;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        BreakWorldSessionControl control;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) return false;
        if (got == 0 || env.message_id != BREAK_NET_MESSAGE_ID_WORLD_CONTROL) continue;
        if (!world_decode_control(&env, &control)) return false;
        check(env.correlation_id != 0u, "world_server_control_correlation_nonzero");
        check(world_control_is_new(peer, &control, env.correlation_id),
              "world_server_control_and_correlation_unique");
        check(control.kind == kind && control.delta_id == delta_id &&
                  control.target_snapshot_id == target_snapshot_id &&
                  control.target_tick == target_tick &&
                  control.level_generation == peer->level_generation,
              "world_server_control_payload_target_and_level_preserved");
        if (env.correlation_id == 0u ||
            !world_control_is_new(peer, &control, env.correlation_id) ||
            control.kind != kind || control.delta_id != delta_id ||
            control.target_snapshot_id != target_snapshot_id || control.target_tick != target_tick ||
            control.level_generation != peer->level_generation ||
            peer->server_control_count >= NET_CLIENT_WORLD_SERVER_CONTROLS) {
            return false;
        }
        peer->server_controls[peer->server_control_count] = control;
        peer->server_correlations[peer->server_control_count] = env.correlation_id;
        peer->server_control_count++;
        peer->correlated_control_count++;
        return true;
    }
    return false;
}

static bool world_controls_finished(NetClient *c, WorldPeer *peer) {
    CoreAppClockProbe probe = {CORE_APP_CLOCK_PROBE_REQUEST, 0u, 0u, 0u};
    u64 deadline;
    probe.t0 = now_us();
    if (!send_clock_probe(c, &probe, CORE_APP_CLOCK_PROBE_BYTES)) return false;
    deadline = now_ms() + 10000u;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) return false;
        if (got == 0) continue;
        if (env.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL) {
            check(false, "world_no_duplicate_control_after_final_ack");
            return false;
        }
        if (env.message_id == CORE_APP_CLOCK_PROBE_MESSAGE_ID) {
            CoreAppClockProbe reply;
            if (env.protocol_version != 1u ||
                core_app_clock_probe_decode((const u8 *)env.payload, env.payload_size, &reply) !=
                    CORE_APP_SNAPSHOT_OK) {
                return false;
            }
            if (reply.kind == CORE_APP_CLOCK_PROBE_REPLY && reply.t0 == probe.t0) {
                check(peer->server_control_count == NET_CLIENT_WORLD_SERVER_CONTROLS &&
                          peer->correlated_control_count == NET_CLIENT_WORLD_SERVER_CONTROLS &&
                          peer->client_control_count == 1u,
                      "world_exactly_three_correlated_server_controls");
                return peer->server_control_count == NET_CLIENT_WORLD_SERVER_CONTROLS &&
                       peer->correlated_control_count == NET_CLIENT_WORLD_SERVER_CONTROLS &&
                       peer->client_control_count == 1u;
            }
        }
    }
    return false;
}

static bool world_accept_wire(WorldPeer *peer, const u8 *wire, usize wire_size) {
    BreakNetOwnedMessage message;
    memset(&message, 0, sizeof(message));
    message.message_id = BREAK_NET_MESSAGE_ID_WORLD_DELTA;
    message.protocol_version = BREAK_REPLICATION_WIRE_VERSION;
    message.sequence = 1u;
    message.data = (void *)wire;
    message.size = wire_size;
    return break_replication_session_handle_message(
        NET_CLIENT_WORLD_CONNECTION, &message, break_world_session_bridge(peer->session));
}

static bool world_attempt_capture(WorldAttempt *attempt, const BreakWorldDeltaWire *message) {
    if (message->identity_record_count > sizeof(attempt->identity_records) /
                                              sizeof(attempt->identity_records[0])) {
        return false;
    }
    attempt->kind = message->kind;
    attempt->base_snapshot_id = message->base_snapshot_id;
    attempt->target_snapshot_id = message->target_snapshot_id;
    attempt->target_tick = message->target_tick;
    attempt->identity_hash = message->identity_hash;
    attempt->identity_record_count = message->identity_record_count;
    if (message->identity_record_count != 0u) {
        memcpy(attempt->identity_records, message->identity_records,
               message->identity_record_count * sizeof(attempt->identity_records[0]));
    }
    return true;
}

/* Reads one whole World packet and decodes its header; the World is not
 * touched until world_apply_attempt. */
static bool world_read_attempt(NetClient *c, WorldPeer *peer, WorldAttempt *attempt) {
    BreakReplicationReassembler *inspector = NULL;
    bool seen[NET_CLIENT_WORLD_MAX_FRAGMENTS] = {false};
    u8 *payload = NULL;
    usize payload_size = 0u;
    usize seen_count = 0u;
    bool complete = false;
    bool ok = true;
    memset(attempt, 0, sizeof(*attempt));
    inspector = break_replication_reassembler_create(peer->epoch);
    ok = inspector != NULL;
    u64 deadline = now_ms() + 15000u;
    while (ok && !complete && now_ms() < deadline) {
        BreakNetEnvelope env;
        BreakReplicationFragment fragment;
        BreakReplicationReassemblyResult result;
        memset(&env, 0, sizeof(env));
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) {
            ok = false;
            break;
        }
        if (got == 0) continue;
        if (env.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL) {
            check(false, "world_inbound_control_never_causes_server_control_reply");
            ok = false;
            break;
        }
        if (env.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA) continue;
        memset(&fragment, 0, sizeof(fragment));
        if (env.protocol_version != BREAK_REPLICATION_WIRE_VERSION ||
            break_replication_wire_decode(env.payload, env.payload_size, &fragment) !=
                BREAK_REPLICATION_FRAGMENT_OK) {
            ok = false;
            break;
        }
        if (fragment.base_id != peer->epoch || fragment.fragment_count == 0u ||
            fragment.fragment_count > NET_CLIENT_WORLD_MAX_FRAGMENTS ||
            fragment.fragment_index >= fragment.fragment_count ||
            env.payload_size > NET_CLIENT_WORLD_SERVER_WIRE_BYTES ||
            (attempt->fragment_count != 0u &&
             (attempt->delta_id != fragment.delta_id ||
              attempt->fragment_count != fragment.fragment_count)) ||
            seen[fragment.fragment_index]) {
            ok = false;
            break;
        }
        attempt->delta_id = fragment.delta_id;
        attempt->fragment_count = fragment.fragment_count;
        attempt->wire_sizes[fragment.fragment_index] = env.payload_size;
        memcpy(attempt->wires[fragment.fragment_index], env.payload, env.payload_size);
        seen[fragment.fragment_index] = true;
        seen_count++;
        result = break_replication_reassembler_push(inspector, &fragment, &payload, &payload_size);
        if (result == BREAK_REPLICATION_REASSEMBLY_COMPLETE) {
            complete = seen_count == attempt->fragment_count;
            if (!complete) ok = false;
        } else if (result != BREAK_REPLICATION_REASSEMBLY_INCOMPLETE) {
            ok = false;
        }
    }
    if (ok && complete) {
        BreakWorldDeltaWire message;
        ok = break_world_delta_wire_decode(payload, payload_size, &message) ==
             BREAK_WORLD_DELTA_WIRE_OK;
        if (ok) {
            ok = world_attempt_capture(attempt, &message);
            break_world_delta_wire_clear(&message);
        }
    } else {
        ok = false;
    }
    break_replication_reassembly_free(payload);
    break_replication_reassembler_destroy(inspector);
    check(ok, "world_brwd_reassembly");
    return ok;
}

static bool world_attempt_corrupt_identity(WorldPeer *peer, WorldAttempt *attempt) {
    BreakReplicationReassembler *reassembler = NULL;
    BreakReplicationFragment *fragments = NULL;
    u8 *payload = NULL;
    usize payload_size = 0u;
    usize fragment_count = 0u;
    bool ok = false;
    if (attempt->identity_hash == 0u) return false;
    reassembler = break_replication_reassembler_create(peer->epoch);
    if (!reassembler) return false;
    for (usize i = 0u; i < attempt->fragment_count; ++i) {
        BreakReplicationFragment fragment;
        BreakReplicationReassemblyResult result;
        if (break_replication_wire_decode(attempt->wires[i], attempt->wire_sizes[i], &fragment) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
            goto done;
        }
        result = break_replication_reassembler_push(reassembler, &fragment, &payload, &payload_size);
        if (i + 1u == attempt->fragment_count) {
            if (result != BREAK_REPLICATION_REASSEMBLY_COMPLETE) goto done;
        } else if (result != BREAK_REPLICATION_REASSEMBLY_INCOMPLETE) {
            goto done;
        }
    }
    if (payload_size < BREAK_WORLD_DELTA_WIRE_HEADER_SIZE_V2) goto done;
    payload[60] ^= 1u;
    if (break_replication_fragment_payload(attempt->delta_id, peer->epoch, payload, payload_size,
                                           64u, &fragments, &fragment_count) !=
            BREAK_REPLICATION_FRAGMENT_OK ||
        fragment_count > NET_CLIENT_WORLD_MAX_FRAGMENTS) {
        goto done;
    }
    memset(attempt->wire_sizes, 0, sizeof(attempt->wire_sizes));
    attempt->fragment_count = fragment_count;
    for (usize i = 0u; i < fragment_count; ++i) {
        if (break_replication_wire_encode(&fragments[i], attempt->wires[i],
                                          sizeof(attempt->wires[i]),
                                          &attempt->wire_sizes[i]) != BREAK_REPLICATION_FRAGMENT_OK) {
            goto done;
        }
    }
    attempt->identity_hash ^= 1u;
    ok = true;

done:
    break_replication_fragments_free(fragments, fragment_count);
    break_replication_reassembly_free(payload);
    break_replication_reassembler_destroy(reassembler);
    return ok;
}

static bool world_reject_identity_attempt(NetClient *c, WorldPeer *peer, WorldAttempt *attempt) {
    BreakWorldSnapshot *before = NULL;
    BreakWorldSnapshot *after = NULL;
    BreakWorldSessionStats stats_before;
    BreakWorldSessionStats stats_after;
    BreakWorldSessionControl control;
    WorldAttempt need_full;
    u64 baseline_id = 0u;
    u64 baseline_tick = 0u;
    bool ok = false;
    break_world_session_stats(peer->session, &stats_before);
    if (!break_world_session_baseline(peer->session, NET_CLIENT_WORLD_CONNECTION, &baseline_id,
                                      &baseline_tick) ||
        !world_attempt_corrupt_identity(peer, attempt)) {
        return false;
    }
    before = break_world_snapshot_build(peer->world, peer->schemas, baseline_tick);
    if (!before) return false;
    for (usize i = attempt->fragment_count; i-- > 0u;) {
        if (!world_accept_wire(peer, attempt->wires[i], attempt->wire_sizes[i])) goto done;
        if (i == attempt->fragment_count - 1u &&
            !world_accept_wire(peer, attempt->wires[i], attempt->wire_sizes[i])) {
            goto done;
        }
    }
    if (break_world_session_drain(peer->session, NET_CLIENT_WORLD_CONNECTION, peer->world, 1u) !=
        1u) {
        goto done;
    }
    after = break_world_snapshot_build(peer->world, peer->schemas, baseline_tick);
    break_world_session_stats(peer->session, &stats_after);
    ok = after && break_world_snapshot_id(after) == break_world_snapshot_id(before) &&
         stats_after.applied_packets == stats_before.applied_packets &&
         stats_after.rejected_packets == stats_before.rejected_packets + 1u &&
         stats_after.need_full_packets == stats_before.need_full_packets + 1u &&
         break_world_session_poll_control(peer->session, NET_CLIENT_WORLD_CONNECTION, &control) &&
         control.kind == BREAK_WORLD_SESSION_CONTROL_NEED_FULL &&
         control.target_snapshot_id == baseline_id && control.target_tick == baseline_tick;
    check(ok, "world_identity_bad_hash_preserves_world_and_requests_full");
    if (!ok) goto done;
    need_full = *attempt;
    need_full.target_snapshot_id = baseline_id;
    need_full.target_tick = baseline_tick;
    ok = world_send_control(c, peer, BREAK_WORLD_SESSION_CONTROL_NEED_FULL, &need_full);
    if (ok) peer->need_full++;

done:
    break_world_snapshot_release(after);
    break_world_snapshot_release(before);
    return ok;
}

static bool world_apply_identity_attempt(WorldPeer *peer, const WorldAttempt *attempt) {
    BreakWorldSessionStats before;
    BreakWorldSessionStats after;
    u64 baseline_id = 0u;
    u64 baseline_tick = 0u;
    break_world_session_stats(peer->session, &before);
    for (usize i = attempt->fragment_count; i-- > 0u;) {
        if (!world_accept_wire(peer, attempt->wires[i], attempt->wire_sizes[i])) return false;
        if (i == attempt->fragment_count - 1u &&
            !world_accept_wire(peer, attempt->wires[i], attempt->wire_sizes[i])) {
            return false;
        }
    }
    if (break_world_session_drain(peer->session, NET_CLIENT_WORLD_CONNECTION, peer->world, 1u) !=
        1u) {
        return false;
    }
    break_world_session_stats(peer->session, &after);
    if (!break_world_session_baseline(peer->session, NET_CLIENT_WORLD_CONNECTION, &baseline_id,
                                      &baseline_tick) ||
        baseline_id != attempt->target_snapshot_id || baseline_tick != attempt->target_tick ||
        after.applied_packets != before.applied_packets + 1u) {
        return false;
    }
    peer->attempts++;
    peer->target_matches++;
    if (attempt->kind == BREAK_WORLD_DELTA_WIRE_FULL) peer->full_attempts++;
    if (attempt->kind == BREAK_WORLD_DELTA_WIRE_DELTA) peer->delta_attempts++;
    return true;
}

static bool world_discard_rejected_attempt(NetClient *c, WorldPeer *peer, WorldAttempt *attempt) {
    BreakWorldSnapshot *before = NULL;
    BreakWorldSnapshot *after = NULL;
    BreakWorldSessionStats stats_before;
    BreakWorldSessionStats stats_after;
    BreakWorldSessionControl control;
    WorldAttempt need_full;
    u64 baseline_id = 0u;
    u64 baseline_tick = 0u;
    bool ok = false;
    break_world_session_stats(peer->session, &stats_before);
    if (!break_world_session_baseline(peer->session, NET_CLIENT_WORLD_CONNECTION, &baseline_id,
                                      &baseline_tick)) {
        return false;
    }
    before = break_world_snapshot_build(peer->world, peer->schemas, baseline_tick);
    if (!before) return false;
    for (usize i = attempt->fragment_count; i-- > 0u;) {
        if (!world_accept_wire(peer, attempt->wires[i], attempt->wire_sizes[i])) goto done;
        if (i == attempt->fragment_count - 1u &&
            !world_accept_wire(peer, attempt->wires[i], attempt->wire_sizes[i])) {
            goto done;
        }
    }
    if (break_world_session_drain(peer->session, NET_CLIENT_WORLD_CONNECTION, peer->world, 1u) !=
        1u) {
        goto done;
    }
    after = break_world_snapshot_build(peer->world, peer->schemas, baseline_tick);
    break_world_session_stats(peer->session, &stats_after);
    ok = after && break_world_snapshot_id(after) == break_world_snapshot_id(before) &&
         stats_after.applied_packets == stats_before.applied_packets &&
         stats_after.rejected_packets == stats_before.rejected_packets + 1u;
    if (ok && break_world_session_poll_control(peer->session, NET_CLIENT_WORLD_CONNECTION,
                                               &control)) {
        need_full = *attempt;
        need_full.target_snapshot_id = baseline_id;
        need_full.target_tick = baseline_tick;
        ok = control.kind == BREAK_WORLD_SESSION_CONTROL_NEED_FULL &&
             control.target_snapshot_id == baseline_id && control.target_tick == baseline_tick &&
             world_send_control(c, peer, BREAK_WORLD_SESSION_CONTROL_NEED_FULL, &need_full);
        if (ok) peer->need_full++;
    }
    check(ok, "world_identity_stale_delta_rejected_until_full");

done:
    break_world_snapshot_release(after);
    break_world_snapshot_release(before);
    return ok;
}

/* Hands a read packet's fragments to the peer's World session in reverse
 * order with the last one duplicated, checks the World is unchanged before
 * the drain, then drains and checks the rebuilt snapshot is the server's
 * target. */
static bool world_apply_attempt(WorldPeer *peer, const WorldAttempt *attempt) {
    BreakWorldSnapshot *before = NULL;
    BreakWorldSnapshot *queued = NULL;
    BreakWorldSnapshot *rebuilt = NULL;
    BreakWorldSessionStats stats_before;
    BreakWorldSessionStats stats_after;
    u64 baseline_id = 0u;
    u64 baseline_tick = 0u;
    bool ok;
    break_world_session_stats(peer->session, &stats_before);
    ok = break_world_session_baseline(peer->session, NET_CLIENT_WORLD_CONNECTION, &baseline_id,
                                      &baseline_tick);
    before = break_world_snapshot_build(peer->world, peer->schemas, baseline_tick);
    ok = ok && before != NULL;
    for (usize i = attempt->fragment_count; i-- > 0u && ok;) {
        ok = world_accept_wire(peer, attempt->wires[i], attempt->wire_sizes[i]);
        if (ok && i == attempt->fragment_count - 1u) {
            ok = world_accept_wire(peer, attempt->wires[i], attempt->wire_sizes[i]);
        }
    }
    peer->reversed_fragments += attempt->fragment_count;
    break_world_session_stats(peer->session, &stats_after);
    queued = break_world_snapshot_build(peer->world, peer->schemas, baseline_tick);
    {
        u64 queued_baseline_id = 0u;
        u64 queued_baseline_tick = 0u;
        bool unchanged = ok && queued &&
                         break_world_session_baseline(peer->session, NET_CLIENT_WORLD_CONNECTION,
                                                      &queued_baseline_id,
                                                      &queued_baseline_tick) &&
                         queued_baseline_id == baseline_id && queued_baseline_tick == baseline_tick &&
                         break_world_snapshot_id(queued) == break_world_snapshot_id(before) &&
                         stats_after.applied_packets == stats_before.applied_packets &&
                         stats_after.bridge.completion_count == stats_before.bridge.completion_count + 1u &&
                         stats_after.bridge.duplicate_fragments ==
                             stats_before.bridge.duplicate_fragments + 1u;
        check(unchanged, "world_completion_waits_for_drain_without_mutating_world");
        if (unchanged) peer->pre_drain_unchanged++;
        ok = unchanged;
    }
    if (ok) {
        usize drained = break_world_session_drain(peer->session, NET_CLIENT_WORLD_CONNECTION,
                                                  peer->world, 1u);
        u64 drained_id = 0u;
        u64 drained_tick = 0u;
        rebuilt = break_world_snapshot_build(peer->world, peer->schemas, attempt->target_tick);
        break_world_session_stats(peer->session, &stats_after);
        ok = drained == 1u && rebuilt &&
             break_world_session_baseline(peer->session, NET_CLIENT_WORLD_CONNECTION, &drained_id,
                                          &drained_tick) &&
             drained_id == attempt->target_snapshot_id && drained_tick == attempt->target_tick &&
             break_world_snapshot_id(rebuilt) == attempt->target_snapshot_id &&
             stats_after.applied_packets == stats_before.applied_packets + 1u;
    }
    check(ok, "world_drain_rebuilds_server_target_snapshot");
    if (ok) {
        peer->attempts++;
        peer->target_matches++;
        if (attempt->kind == BREAK_WORLD_DELTA_WIRE_FULL) peer->full_attempts++;
        if (attempt->kind == BREAK_WORLD_DELTA_WIRE_DELTA) peer->delta_attempts++;
    }
    peer->duplicate_fragments = stats_after.bridge.duplicate_fragments;
    break_world_snapshot_release(rebuilt);
    break_world_snapshot_release(queued);
    break_world_snapshot_release(before);
    return ok;
}

static bool world_receive_attempt(NetClient *c, WorldPeer *peer, WorldAttempt *attempt) {
    return world_read_attempt(c, peer, attempt) && world_apply_attempt(peer, attempt);
}

static bool world_peer_accept_envelope(NetClient *c, WorldPeer *peer,
                                       const BreakNetEnvelope *env) {
    BreakReplicationFragment fragment;
    BreakReplicationReassemblyResult result;
    BreakWorldDeltaWire message;
    u8 *payload = NULL;
    usize payload_size = 0u;
    bool ok = true;
    if (break_replication_wire_decode(env->payload, env->payload_size, &fragment) !=
        BREAK_REPLICATION_FRAGMENT_OK) {
        return false;
    }
    if (!peer->inspector || fragment.delta_id != peer->inspected_id) {
        break_replication_reassembler_destroy(peer->inspector);
        peer->inspector = break_replication_reassembler_create(peer->epoch);
        peer->inspected_id = fragment.delta_id;
        memset(&peer->last_attempt, 0, sizeof(peer->last_attempt));
        if (!peer->inspector) return false;
    }
    if (fragment.base_id != peer->epoch || fragment.fragment_count == 0u ||
        fragment.fragment_count > NET_CLIENT_WORLD_MAX_FRAGMENTS ||
        fragment.fragment_index >= fragment.fragment_count ||
        env->payload_size > NET_CLIENT_WORLD_SERVER_WIRE_BYTES ||
        peer->last_attempt.wire_sizes[fragment.fragment_index] != 0u) {
        return false;
    }
    peer->last_attempt.delta_id = fragment.delta_id;
    peer->last_attempt.fragment_count = fragment.fragment_count;
    peer->last_attempt.wire_sizes[fragment.fragment_index] = env->payload_size;
    memcpy(peer->last_attempt.wires[fragment.fragment_index], env->payload, env->payload_size);
    result = break_replication_reassembler_push(peer->inspector, &fragment, &payload, &payload_size);
    if (result == BREAK_REPLICATION_REASSEMBLY_INCOMPLETE) return true;
    if (result != BREAK_REPLICATION_REASSEMBLY_COMPLETE) return false;
    memset(&message, 0, sizeof(message));
    ok = break_world_delta_wire_decode(payload, payload_size, &message) ==
         BREAK_WORLD_DELTA_WIRE_OK;
    if (ok) {
        ok = world_attempt_capture(&peer->last_attempt, &message);
    }
    break_world_delta_wire_clear(&message);
    break_replication_reassembly_free(payload);
    ok = ok && world_apply_attempt(peer, &peer->last_attempt);
    if (ok && peer->attempt_applied) peer->attempt_applied(peer, peer->attempt_user);
    return ok && world_send_control(c, peer, BREAK_WORLD_SESSION_CONTROL_ACK, &peer->last_attempt);
}

static bool world_encode_message(BreakWorldDeltaWire *message, u8 **out_wire, usize *out_size) {
    usize size = 0u;
    u8 *wire;
    bool ok;
    if (break_world_delta_wire_encoded_size(message, &size) != BREAK_WORLD_DELTA_WIRE_OK) {
        free(message->records);
        return false;
    }
    wire = (u8 *)malloc(size);
    if (!wire) {
        free(message->records);
        return false;
    }
    ok = break_world_delta_wire_encode(message, wire, size, &size) == BREAK_WORLD_DELTA_WIRE_OK;
    free(message->records);
    if (!ok) {
        free(wire);
        return false;
    }
    *out_wire = wire;
    *out_size = size;
    return true;
}

static bool world_encode_full(const WorldPeer *peer, const BreakWorldSnapshot *snapshot,
                              u8 **out_wire, usize *out_size) {
    return break_world_delta_wire_encode_full_snapshot(snapshot, peer->level_generation,
                                                       out_wire, out_size) ==
           BREAK_WORLD_DELTA_WIRE_OK;
}

static bool world_encode_delta(const WorldPeer *peer, const BreakWorldSnapshot *base,
                               const BreakWorldSnapshot *target, u8 **out_wire, usize *out_size) {
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    BreakWorldDeltaWire message;
    usize count;
    bool ok;
    if (!delta) return false;
    count = break_world_delta_record_count(delta);
    if (count > UINT32_MAX) {
        break_world_delta_release(delta);
        return false;
    }
    memset(&message, 0, sizeof(message));
    message.kind = BREAK_WORLD_DELTA_WIRE_DELTA;
    message.schema_hash = break_world_delta_target_schema_hash(delta);
    message.level_generation = peer->level_generation;
    message.base_snapshot_id = break_world_delta_base_id(delta);
    message.target_snapshot_id = break_world_delta_target_id(delta);
    message.base_tick = break_world_delta_base_tick(delta);
    message.target_tick = break_world_delta_target_tick(delta);
    message.record_count = (u32)count;
    message.records = (BreakWorldDeltaRecord *)calloc(count, sizeof(*message.records));
    if (count != 0u && !message.records) {
        break_world_delta_release(delta);
        return false;
    }
    for (usize i = 0u; i < count; ++i) {
        if (!break_world_delta_record_at(delta, i, &message.records[i])) {
            free(message.records);
            break_world_delta_release(delta);
            return false;
        }
    }
    ok = world_encode_message(&message, out_wire, out_size);
    break_world_delta_release(delta);
    return ok;
}

static bool world_send_packet_sized(NetClient *c, WorldPeer *peer, u64 delta_id,
                                    const u8 *payload, usize payload_size, bool duplicate,
                                    usize fragment_bytes);
static bool world_send_packet(NetClient *c, WorldPeer *peer, u64 delta_id,
                              const u8 *payload, usize payload_size, bool duplicate) {
    return world_send_packet_sized(c, peer, delta_id, payload, payload_size, duplicate,
                                   NET_CLIENT_WORLD_FRAGMENT_BYTES);
}

/* fragment_bytes up to the server's 64 (CORE_APP_WORLD_FRAGMENT_BYTES). */
static bool world_send_packet_sized(NetClient *c, WorldPeer *peer, u64 delta_id,
                                    const u8 *payload, usize payload_size, bool duplicate,
                                    usize fragment_bytes) {
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    bool sent = true;
    if (fragment_bytes == 0u || fragment_bytes > 64u) return false;
    if (break_replication_fragment_payload(delta_id, peer->epoch, payload, payload_size,
                                           fragment_bytes, &fragments,
                                           &fragment_count) != BREAK_REPLICATION_FRAGMENT_OK ||
        fragment_count < 2u || fragment_count > NET_CLIENT_WORLD_MAX_FRAGMENTS) {
        break_replication_fragments_free(fragments, fragment_count);
        return false;
    }
    for (usize i = fragment_count; i-- > 0u && sent;) {
        u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + 64u];
        usize wire_size = 0u;
        sent = break_replication_wire_encode(&fragments[i], wire, sizeof(wire), &wire_size) ==
                   BREAK_REPLICATION_FRAGMENT_OK &&
               client_send(c, BREAK_NET_MESSAGE_ID_WORLD_DELTA, BREAK_REPLICATION_WIRE_VERSION,
                           wire, wire_size);
        if (sent) peer->outbound_fragments++;
        if (sent && duplicate && i == fragment_count - 1u) {
            wire_size = 0u;
            sent = break_replication_wire_encode(&fragments[i], wire, sizeof(wire), &wire_size) ==
                       BREAK_REPLICATION_FRAGMENT_OK &&
                   client_send(c, BREAK_NET_MESSAGE_ID_WORLD_DELTA,
                               BREAK_REPLICATION_WIRE_VERSION, wire, wire_size);
            if (sent) peer->outbound_duplicates++;
        }
    }
    break_replication_fragments_free(fragments, fragment_count);
    return sent;
}

static void scenario_world(void) {
    NetClient a;
    WorldPeer peer;
    CoreAppSnapshot snapshot;
    WorldAttempt full;
    WorldAttempt delta;
    BreakWorldSnapshot *base = NULL;
    BreakWorldSnapshot *target = NULL;
    u8 *wire = NULL;
    usize wire_size = 0u;
    bool connected;
    bool authenticated = false;
    bool initialized = false;
    bool got_full = false;
    bool got_delta = false;
    int got = -1;
    memset(&a, 0, sizeof(a));
    memset(&peer, 0, sizeof(peer));
    a.fd = -1;
    connected = client_open(&a);
    check(connected, "world_tls_challenge");
    if (connected) authenticated = client_auth(&a, g_psk);
    check(authenticated, "world_auth_sent");
    if (authenticated) got = client_next_snapshot(&a, &snapshot, 15000u);
    check(got == 1, "world_received_snapshot");
    if (got == 1) {
        check(snapshot_shape_ok(&snapshot), "world_snapshot_fields");
        check_welcome(&a, "world");
        initialized = world_peer_init(&peer, snapshot.level_generation, false);
    }
    check(initialized, "world_local_session_and_diagnostic_world");
    if (initialized && g_failures == 0) {
        got_full = world_receive_attempt(&a, &peer, &full);
        check(got_full && full.kind == BREAK_WORLD_DELTA_WIRE_FULL,
              "world_received_server_full");
        if (got_full) {
            check(world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &full),
                  "world_acknowledged_server_full_uncorrelated_v2");
            got_delta = world_receive_attempt(&a, &peer, &delta);
            check(got_delta && delta.kind == BREAK_WORLD_DELTA_WIRE_DELTA &&
                      delta.base_snapshot_id == full.target_snapshot_id,
                  "world_tick_published_delta_from_acknowledged_baseline");
        }
    }
    if (got_delta && g_failures == 0) {
        bool sent;
        base = break_world_snapshot_build(peer.world, peer.schemas, delta.target_tick + 10u);
        check(base != NULL, "world_prepared_inbound_full_target");
        sent = base && world_encode_full(&peer, base, &wire, &wire_size);
        check(sent, "world_encoded_inbound_full");
        if (sent) {
            sent = world_send_packet(&a, &peer, 100u, wire, wire_size, true);
            if (sent) peer.outbound_full++;
        }
        check(sent, "world_sent_reversed_duplicate_inbound_full");
        free(wire);
        wire = NULL;
        if (sent) {
            sent = world_wait_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, 100u,
                                      break_world_snapshot_id(base),
                                      break_world_snapshot_tick(base));
            check(sent, "world_server_drained_inbound_full_to_diagnostic_target");
        }
        if (!sent) goto report;
    }
    if (got_delta && g_failures == 0) {
        u32 *index = (u32 *)world_get_component(peer.world, (Entity){1u, 1u}, 1u);
        bool sent;
        check(index != NULL, "world_prepared_changed_diagnostic_target");
        if (!index) goto report;
        *index += 1000u;
        target = break_world_snapshot_build(peer.world, peer.schemas,
                                            break_world_snapshot_tick(base) + 10u);
        check(target != NULL, "world_built_changed_target");
        sent = target && world_encode_delta(&peer, base, target, &wire, &wire_size);
        if (sent && wire_size > 24u) wire[24] ^= 1u;
        check(sent && wire_size > 24u, "world_encoded_base_mismatch_delta");
        if (sent) {
            sent = world_send_packet(&a, &peer, 101u, wire, wire_size, false);
            if (sent) peer.outbound_delta++;
        }
        check(sent, "world_sent_base_mismatch_delta");
        free(wire);
        wire = NULL;
        if (sent) {
            sent = world_wait_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_NEED_FULL, 0u,
                                      break_world_snapshot_id(base),
                                      break_world_snapshot_tick(base));
            check(sent, "world_base_mismatch_requested_full_with_last_good_baseline");
            if (sent) peer.need_full++;
        }
        if (!sent) goto report;
        sent = world_encode_full(&peer, target, &wire, &wire_size);
        check(sent, "world_encoded_recovery_full");
        if (sent) {
            sent = world_send_packet(&a, &peer, 102u, wire, wire_size, false);
            if (sent) peer.outbound_full++;
        }
        check(sent, "world_sent_recovery_full");
        free(wire);
        wire = NULL;
        if (sent) {
            sent = world_wait_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, 102u,
                                      break_world_snapshot_id(target),
                                      break_world_snapshot_tick(target));
            check(sent, "world_recovery_full_rebuilt_diagnostic_target");
            if (sent) peer.recovered++;
        }
        if (sent) {
            sent = world_controls_finished(&a, &peer);
            check(sent, "world_server_controls_quiesced_without_duplicates");
        }
    }

report:
    free(wire);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    fprintf(g_report,
            "world_receiver attempts=%llu full=%llu delta=%llu target_matches=%llu pre_drain=%llu"
            " duplicates=%llu reversed=%llu\n",
            (unsigned long long)peer.attempts, (unsigned long long)peer.full_attempts,
            (unsigned long long)peer.delta_attempts, (unsigned long long)peer.target_matches,
            (unsigned long long)peer.pre_drain_unchanged,
            (unsigned long long)peer.duplicate_fragments,
            (unsigned long long)peer.reversed_fragments);
    fprintf(g_report,
            "world_sender full=%llu delta=%llu fragments=%llu duplicates=%llu need_full=%llu"
            " recovered=%llu\n",
            (unsigned long long)peer.outbound_full, (unsigned long long)peer.outbound_delta,
            (unsigned long long)peer.outbound_fragments,
            (unsigned long long)peer.outbound_duplicates, (unsigned long long)peer.need_full,
            (unsigned long long)peer.recovered);
    fprintf(g_report, "world_controls server=%u correlated=%u client_uncorrelated=%u\n",
            peer.server_control_count, peer.correlated_control_count, peer.client_control_count);
    client_close(&a);
    world_peer_dispose(&peer);
}

/* A: authenticated peer. Receives snapshots, then sends hostile snapshots
 * that must only change counters and must not close the session. */
/* Prediction peer (MODE=prediction). Ticks 1..40 carry accelerations from
 * a fixed pattern; the peer predicts with core_app_prediction_step and sends
 * every pending input in each batch, so batches overlap. Before the real
 * batches it sends one that does not decode and two whose only input is out
 * of range, the first on x and the second on y alone; afterwards it resends
 * an old batch whole. Each server snapshot
 * (0x400d) must equal the peer's own predicted state for its tick. */
#define NET_CLIENT_PREDICTION_TICKS 40u

static i32 prediction_accel(u32 tick) {
    return (i32)(tick % 7u) - 3;
}

static bool prediction_send_batch(NetClient *c, BreakPrediction *p) {
    u8 wire[BREAK_PREDICTION_WIRE_INPUT_SIZE(BREAK_PREDICTION_WIRE_MAX_BATCH,
                                             CORE_APP_PREDICTION_INPUT_BYTES)];
    usize len = 0u;
    if (break_prediction_wire_encode_inputs(p, wire, sizeof(wire), &len) != BREAK_PREDICTION_OK)
        return false;
    if (len == 0u) return true;
    return client_send(c, BREAK_NET_MESSAGE_ID_PREDICTION_INPUT, BREAK_PREDICTION_WIRE_VERSION,
                       wire, len);
}

/* Reads snapshots until one for `want_tick` arrives; every snapshot read is
 * reconciled and compared with the peer's own history. */
static bool prediction_wait_tick(NetClient *c, BreakPrediction *p,
                                 const u8 history[][CORE_APP_PREDICTION_STATE_BYTES],
                                 u64 want_tick, u32 *snapshots, u32 *matched,
                                 u32 *mispredicted, u64 *last_tick, u32 timeout_ms) {
    u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        BreakPredictionSnapshot snap;
        BreakPredictionReconcile rep;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) return false;
        if (got == 0) continue;
        if (env.message_id == BREAK_NET_MESSAGE_ID_WORLD_DELTA && c->world_peer) {
            if (!world_peer_accept_envelope(c, c->world_peer, &env)) return false;
            continue;
        }
        if (env.message_id != BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT) continue;
        if (env.protocol_version != BREAK_PREDICTION_WIRE_VERSION ||
            break_prediction_wire_decode_snapshot((const u8 *)env.payload, env.payload_size,
                                                  CORE_APP_PREDICTION_STATE_BYTES,
                                                  &snap) != BREAK_PREDICTION_OK ||
            snap.tick > NET_CLIENT_PREDICTION_TICKS) {
            return false;
        }
        (*snapshots)++;
        if (memcmp(snap.state, history[snap.tick], CORE_APP_PREDICTION_STATE_BYTES) == 0)
            (*matched)++;
        if (snap.tick > *last_tick) *last_tick = snap.tick;
        if (break_prediction_reconcile(p, snap.tick, snap.state, &rep) == BREAK_PREDICTION_OK &&
            rep.mispredicted) {
            (*mispredicted)++;
        }
        if (snap.tick >= want_tick) return true;
    }
    return false;
}

static void scenario_prediction(void) {
    NetClient a;
    BreakPrediction *p = NULL;
    BreakPredictionConfig cfg;
    static const u8 zero[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    u8 history[NET_CLIENT_PREDICTION_TICKS + 1u][CORE_APP_PREDICTION_STATE_BYTES];
    u8 resend[BREAK_PREDICTION_WIRE_INPUT_SIZE(BREAK_PREDICTION_WIRE_MAX_BATCH,
                                               CORE_APP_PREDICTION_INPUT_BYTES)];
    usize resend_len = 0u;
    u32 inputs = 0u;
    u32 snapshots = 0u;
    u32 matched = 0u;
    u32 mispredicted = 0u;
    u64 last_tick = 0u;
    bool ok;
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = CORE_APP_PREDICTION_STATE_BYTES;
    cfg.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    cfg.capacity = 64u;
    cfg.step = core_app_prediction_step;
    cfg.initial_tick = 0u;
    cfg.initial_state = zero;
    memcpy(history[0], zero, sizeof(zero));
    check(break_prediction_create(&cfg, &p) == BREAK_PREDICTION_OK, "prediction_local_predictor");
    check(client_open(&a), "prediction_tls_challenge");
    check(client_auth(&a, g_psk), "prediction_auth_sent");
    ok = p != NULL && g_failures == 0;
    if (ok) {
        CoreAppSnapshot snapshot;
        ok = client_next_snapshot(&a, &snapshot, 15000u) == 1;
        check(ok, "prediction_authenticated_snapshot");
    }
    if (ok) {
        /* hostile batches first: none may advance the server's body */
        static const u8 garbage[8] = {'B', 'R', 'P', 'I', 9u, 1u, 4u, 0u};
        u8 bad[BREAK_PREDICTION_WIRE_INPUT_SIZE(1u, CORE_APP_PREDICTION_INPUT_BYTES)];
        u8 bad_y[sizeof(bad)];
        u32 hostile = (u32)(CORE_APP_PREDICTION_MAX_ACCEL + 1);
        memcpy(bad, "BRPI", 4u);
        bad[4] = BREAK_PREDICTION_WIRE_VERSION;
        bad[5] = 1u;
        bad[6] = (u8)CORE_APP_PREDICTION_INPUT_BYTES;
        bad[7] = 0u;
        for (u32 i = 0u; i < 8u; ++i) bad[8u + i] = (u8)(i == 0u ? 1u : 0u);
        memset(bad + 16u, 0, CORE_APP_PREDICTION_INPUT_BYTES);
        memcpy(bad_y, bad, 16u);
        for (u32 i = 0u; i < 4u; ++i) bad[16u + i] = (u8)(hostile >> (8u * i));
        memset(bad_y + 16u, 0, CORE_APP_PREDICTION_INPUT_BYTES);
        for (u32 i = 0u; i < 4u; ++i) bad_y[20u + i] = (u8)(hostile >> (8u * i));
        ok = client_send(&a, BREAK_NET_MESSAGE_ID_PREDICTION_INPUT, BREAK_PREDICTION_WIRE_VERSION,
                         garbage, sizeof(garbage)) &&
             client_send(&a, BREAK_NET_MESSAGE_ID_PREDICTION_INPUT, BREAK_PREDICTION_WIRE_VERSION,
                         bad, sizeof(bad)) &&
             client_send(&a, BREAK_NET_MESSAGE_ID_PREDICTION_INPUT, BREAK_PREDICTION_WIRE_VERSION,
                         bad_y, sizeof(bad_y));
        check(ok, "prediction_sent_hostile_batches");
    }
    for (u32 tick = 1u; ok && tick <= NET_CLIENT_PREDICTION_TICKS; ++tick) {
        u8 in[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
        u32 accel = (u32)prediction_accel(tick);
        for (u32 i = 0u; i < 4u; ++i) in[i] = (u8)(accel >> (8u * i));
        ok = break_prediction_apply_input(p, tick, in) == BREAK_PREDICTION_OK;
        if (ok) {
            memcpy(history[tick], break_prediction_predicted_state(p),
                   CORE_APP_PREDICTION_STATE_BYTES);
            inputs++;
            if (tick % 4u == 0u) ok = prediction_send_batch(&a, p);
            if (ok && tick == 8u &&
                break_prediction_wire_encode_inputs(p, resend, sizeof(resend), &resend_len) !=
                    BREAK_PREDICTION_OK) {
                ok = false;
            }
            if (ok && tick % 8u == 0u) {
                ok = prediction_wait_tick(&a, p, (const u8(*)[CORE_APP_PREDICTION_STATE_BYTES])history,
                                          tick, &snapshots, &matched, &mispredicted, &last_tick,
                                          10000u);
            }
        }
    }
    check(ok, "prediction_inputs_acknowledged_in_order");
    if (ok && resend_len > 0u) {
        /* a whole old batch again: duplicates only, the body must not move */
        ok = client_send(&a, BREAK_NET_MESSAGE_ID_PREDICTION_INPUT, BREAK_PREDICTION_WIRE_VERSION,
                         resend, resend_len);
        if (ok) {
            CoreAppClockProbe probe = {CORE_APP_CLOCK_PROBE_REQUEST, 0u, 0u, 0u};
            CoreAppClockProbe reply;
            u64 t3 = 0u;
            probe.t0 = now_us();
            ok = send_clock_probe(&a, &probe, CORE_APP_CLOCK_PROBE_BYTES) &&
                 client_next_clock_reply(&a, probe.t0, &reply, &t3, 10000u) == 1;
        }
        check(ok, "prediction_resent_batch_handled_before_close");
    }
    check(break_prediction_pending_count(p) == 0u, "prediction_every_input_confirmed");
    check_welcome(&a, "prediction");
    fprintf(g_report, "prediction inputs=%u snapshots=%u matched=%u mispredicted=%u last_tick=%llu\n",
            inputs, snapshots, matched, mispredicted, (unsigned long long)last_tick);
    client_close(&a);
    break_prediction_destroy(p);
}

/* World prediction peer (MODE=world_prediction, server --world-replication
 * --prediction). The peer receives the first World full and holds its ACK, so
 * the server sends no further World packet; it then sends the inputs below in
 * one batch and waits for the server's prediction snapshot of the last tick.
 * Only then does it ACK the full, and it keeps ACKing and rebuilding World
 * packets until its own slot entity (components 7, 8, 9, 11 and 12) shows the
 * state that core_app_prediction_step computes locally from those inputs, on
 * both axes. Component 10 of that slot must be the peer's own key_id, its 8
 * bytes little-endian. */
#define NET_CLIENT_WORLD_PREDICTION_INPUTS 3u
#define NET_CLIENT_WORLD_PREDICTION_PACKETS 8u
#define NET_CLIENT_WORLD_PREDICTION_SLOTS 8u

/* The state those inputs reach from rest: velocity 2, 4, 3; position 2, 6, 9.
 * On y (world_prediction only): velocity -3, -2, -6; position -3, -5, -11. */
#define NET_CLIENT_WORLD_PREDICTION_POSITION 9
#define NET_CLIENT_WORLD_PREDICTION_VELOCITY 3
#define NET_CLIENT_WORLD_PREDICTION_Y (-11)
#define NET_CLIENT_WORLD_PREDICTION_VY (-6)

static const i32 k_world_prediction_accels[NET_CLIENT_WORLD_PREDICTION_INPUTS] = {2, 2, -1};
static const i32 k_world_prediction_accels_y[NET_CLIENT_WORLD_PREDICTION_INPUTS] = {-3, 1, -4};
static const i32 k_world_prediction_accels_z[NET_CLIENT_WORLD_PREDICTION_INPUTS] = {1, -2, 3};

typedef struct WorldPredictionSlots {
    u32 occupied;
    u32 occupied_slot;
    i32 position;
    i32 velocity;
    i32 y;
    i32 vy;
    i32 z;
    i32 vz;
    u64 identity;
    bool complete;
} WorldPredictionSlots;

/* One input: [0] ax, [4] ay, [8] az, little-endian. */
static void world_prediction_input_z(u8 in[CORE_APP_PREDICTION_INPUT_BYTES], i32 accel_x,
                                     i32 accel_y, i32 accel_z) {
    const u32 bits_x = (u32)accel_x;
    const u32 bits_y = (u32)accel_y;
    const u32 bits_z = (u32)accel_z;
    for (u32 i = 0u; i < 4u; ++i) in[i] = (u8)(bits_x >> (8u * i));
    for (u32 i = 0u; i < 4u; ++i) in[4u + i] = (u8)(bits_y >> (8u * i));
    for (u32 i = 0u; i < 4u; ++i) in[8u + i] = (u8)(bits_z >> (8u * i));
}

static void world_prediction_input(u8 in[CORE_APP_PREDICTION_INPUT_BYTES], i32 accel_x,
                                   i32 accel_y) {
    world_prediction_input_z(in, accel_x, accel_y, 0);
}

static void world_prediction_read_slots_ex(const WorldPeer *peer, WorldPredictionSlots *out,
                                           bool anonymous) {
    memset(out, 0, sizeof(*out));
    out->complete = true;
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const Entity slot = {3u + i, 1u};
        const i32 *position = (const i32 *)world_get_component(peer->world, slot, 7u);
        const i32 *velocity = (const i32 *)world_get_component(peer->world, slot, 8u);
        const u32 *flags = (const u32 *)world_get_component(peer->world, slot, 9u);
        const void *identity = world_get_component(peer->world, slot, 10u);
        const i32 *y = (const i32 *)world_get_component(peer->world, slot, 11u);
        const i32 *vy = (const i32 *)world_get_component(peer->world, slot, 12u);
        const i32 *z = (const i32 *)world_get_component(peer->world, slot, 17u);
        const i32 *vz = (const i32 *)world_get_component(peer->world, slot, 18u);
        if (!position || !velocity || !flags || (!identity && !anonymous) || !y || !vy || !z ||
            !vz) {
            out->complete = false;
            continue;
        }
        if ((*flags & 1u) != 0u) {
            out->occupied++;
            out->occupied_slot = i;
            out->position = *position;
            out->velocity = *velocity;
            out->y = *y;
            out->vy = *vy;
            out->z = *z;
            out->vz = *vz;
            if (identity) memcpy(&out->identity, identity, sizeof(out->identity));
        }
    }
}

static usize world_attempt_payload_bytes(const WorldAttempt *attempt) {
    usize bytes = 0u;
    for (usize i = 0u; i < attempt->fragment_count; ++i) {
        bytes += attempt->wire_sizes[i] - BREAK_REPLICATION_WIRE_HEADER_SIZE;
    }
    return bytes;
}

static void world_prediction_read_slots(const WorldPeer *peer, WorldPredictionSlots *out) {
    world_prediction_read_slots_ex(peer, out, false);
}

static void scenario_world_prediction_impl(bool anonymous) {
    NetClient a;
    WorldPeer peer;
    CoreAppSnapshot snapshot;
    WorldAttempt full;
    WorldAttempt last;
    WorldPredictionSlots slots;
    BreakPrediction *p = NULL;
    BreakPredictionConfig cfg;
    static const u8 zero[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    u8 history[NET_CLIENT_PREDICTION_TICKS + 1u][CORE_APP_PREDICTION_STATE_BYTES];
    u8 expected_state[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    i32 expected_position = 0;
    i32 expected_velocity = 0;
    i32 expected_y = 0;
    i32 expected_vy = 0;
    i32 expected_z = 0;
    i32 expected_vz = 0;
    u32 snapshots = 0u;
    u32 matched = 0u;
    u32 mispredicted = 0u;
    u64 last_tick = 0u;
    u32 packets = 0u;
    bool converged = false;
    bool ok;
    memset(&a, 0, sizeof(a));
    memset(&peer, 0, sizeof(peer));
    memset(&full, 0, sizeof(full));
    memset(&slots, 0, sizeof(slots));
    a.fd = -1;
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = CORE_APP_PREDICTION_STATE_BYTES;
    cfg.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    cfg.capacity = 64u;
    cfg.step = core_app_prediction_step;
    cfg.initial_tick = 0u;
    cfg.initial_state = zero;
    memset(history, 0, sizeof(history));
    ok = break_prediction_create(&cfg, &p) == BREAK_PREDICTION_OK;
    for (u32 i = 0u; ok && i < NET_CLIENT_WORLD_PREDICTION_INPUTS; ++i) {
        u8 in[CORE_APP_PREDICTION_INPUT_BYTES];
        world_prediction_input_z(in, k_world_prediction_accels[i], k_world_prediction_accels_y[i],
                                 k_world_prediction_accels_z[i]);
        ok = core_app_prediction_step(NULL, expected_state, in, expected_state);
    }
    expected_position = (i32)le32(expected_state);
    expected_velocity = (i32)le32(expected_state + 4u);
    expected_y = (i32)le32(expected_state + 8u);
    expected_vy = (i32)le32(expected_state + 12u);
    expected_z = (i32)le32(expected_state + 16u);
    expected_vz = (i32)le32(expected_state + 20u);
    check(ok, "world_prediction_local_reference");
    ok = ok && expected_position == NET_CLIENT_WORLD_PREDICTION_POSITION &&
         expected_velocity == NET_CLIENT_WORLD_PREDICTION_VELOCITY &&
         expected_y == NET_CLIENT_WORLD_PREDICTION_Y &&
         expected_vy == NET_CLIENT_WORLD_PREDICTION_VY;
    check(ok, "world_prediction_reference_is_away_from_rest");
    if (ok) ok = client_open(&a);
    check(ok, "world_prediction_tls_challenge");
    if (ok) ok = client_auth(&a, g_psk);
    check(ok, "world_prediction_auth_sent");
    if (ok) ok = client_next_snapshot(&a, &snapshot, 15000u) == 1;
    check(ok, "world_prediction_received_snapshot");
    if (ok) ok = world_peer_init_ex(&peer, snapshot.level_generation, true, false, anonymous);
    check(ok, "world_prediction_local_session_with_slot_schema");
    if (ok) {
        ok = world_receive_attempt(&a, &peer, &full) && full.kind == BREAK_WORLD_DELTA_WIRE_FULL;
        check(ok, "world_prediction_received_server_full");
    }
    if (ok) {
        world_prediction_read_slots_ex(&peer, &slots, anonymous);
        check(slots.complete && slots.occupied == 1u && slots.position == 0 &&
                  slots.velocity == 0 && slots.y == 0 && slots.vy == 0,
              "world_prediction_full_shows_one_open_slot_at_rest");
        fprintf(g_report,
                "world_prediction full fragments=%zu bytes=%zu occupied=%u slot=%u\n",
                full.fragment_count, world_attempt_payload_bytes(&full), slots.occupied,
                slots.occupied_slot);
    }
    for (u32 tick = 1u; ok && tick <= NET_CLIENT_WORLD_PREDICTION_INPUTS; ++tick) {
        u8 in[CORE_APP_PREDICTION_INPUT_BYTES];
        world_prediction_input_z(in, k_world_prediction_accels[tick - 1u],
                                 k_world_prediction_accels_y[tick - 1u],
                                 k_world_prediction_accels_z[tick - 1u]);
        ok = break_prediction_apply_input(p, tick, in) == BREAK_PREDICTION_OK;
        if (ok) {
            memcpy(history[tick], break_prediction_predicted_state(p),
                   CORE_APP_PREDICTION_STATE_BYTES);
        }
    }
    if (ok) {
        ok = memcmp(history[NET_CLIENT_WORLD_PREDICTION_INPUTS], expected_state,
                    CORE_APP_PREDICTION_STATE_BYTES) == 0 &&
             prediction_send_batch(&a, p) &&
             prediction_wait_tick(&a, p,
                                  (const u8(*)[CORE_APP_PREDICTION_STATE_BYTES])history,
                                  NET_CLIENT_WORLD_PREDICTION_INPUTS, &snapshots, &matched,
                                  &mispredicted, &last_tick, 10000u);
        check(ok && break_prediction_pending_count(p) == 0u && snapshots == matched &&
                  mispredicted == 0u,
              "world_prediction_server_confirmed_last_input");
    }
    last = full;
    while (ok && !converged && packets < NET_CLIENT_WORLD_PREDICTION_PACKETS) {
        WorldAttempt attempt;
        ok = world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last) &&
             world_receive_attempt(&a, &peer, &attempt);
        if (!ok) break;
        packets++;
        last = attempt;
        world_prediction_read_slots_ex(&peer, &slots, anonymous);
        converged = slots.complete && slots.occupied == 1u &&
                    slots.position == expected_position && slots.velocity == expected_velocity &&
                    slots.y == expected_y && slots.vy == expected_vy && slots.z == expected_z &&
                    slots.vz == expected_vz;
    }
    check(ok, "world_prediction_acked_and_rebuilt_world_packets");
    check(slots.complete && slots.occupied == 1u, "world_prediction_exactly_one_occupied_slot");
    check(converged, "world_prediction_slot_matches_local_prediction_step");
    if (anonymous) {
        const Entity slot_entity = {3u + slots.occupied_slot, 1u};
        check(world_get_component(peer.world, slot_entity, 10u) == NULL,
              "world_prediction_anonymous_publishes_no_key_id");
    } else {
        check(slots.occupied == 1u && slots.identity == le64(k_key_id),
              "world_prediction_slot_identity_is_own_key_id");
    }
    check(peer.delta_attempts > 0u, "world_prediction_delta_applied");
    check_welcome(&a, "worldprediction");
    fprintf(g_report,
            "world_prediction anonymous=%u packets=%u full=%llu delta=%llu occupied=%u position=%d"
            " velocity=%d expected_position=%d expected_velocity=%d identity=%016llx"
            " expected_identity=%016llx y=%d vy=%d expected_y=%d expected_vy=%d"
            " z=%d vz=%d expected_z=%d expected_vz=%d\n",
            anonymous ? 1u : 0u, packets, (unsigned long long)peer.full_attempts,
            (unsigned long long)peer.delta_attempts, slots.occupied, slots.position,
            slots.velocity, expected_position, expected_velocity,
            (unsigned long long)slots.identity, (unsigned long long)le64(k_key_id), slots.y,
            slots.vy, expected_y, expected_vy, slots.z, slots.vz, expected_z, expected_vz);
    client_close(&a);
    world_peer_dispose(&peer);
    break_prediction_destroy(p);
}

/* World prediction interest peers (MODE=world_prediction_interest, server
 * --world-replication --prediction --prediction-interest-radius 5 with a
 * two-device keyring). Peer A authenticates as coreapp1, stays at 0 and
 * applies every World packet it receives; peer B authenticates as device02
 * after A's first full. A ACKs a packet only once B's latest move is
 * confirmed by the server's prediction snapshot, and the server publishes
 * one packet per ACK, so each packet shows B's settled position. B moves to
 * 8 (out of range), 5 (exactly the radius), 13 (out) and 5 (in). B's slot
 * must be in A's World exactly when B is within the radius, at B's position;
 * the fixed objects and A's own slot must always be there, every change of
 * B's presence must arrive as a delta, and A's World session must never
 * need a full. */
#define NET_CLIENT_INTEREST_RADIUS 5
#define NET_CLIENT_INTEREST_STEPS 4u
#define NET_CLIENT_INTEREST_PACKETS (2u + NET_CLIENT_INTEREST_STEPS)

static const u8 k_interest_key_id_b[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', '2'};
static const char k_interest_psk_b_hex[] =
    "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
/* Each pair of inputs moves B by its first input and leaves it at rest. */
static const i32 k_interest_accels[2u * NET_CLIENT_INTEREST_STEPS] = {8, -8, -3, 3,
                                                                       8, -8, -8, 8};
static const i32 k_interest_positions[NET_CLIENT_INTEREST_STEPS] = {8, 5, 13, 5};

typedef struct WorldInterestView {
    bool fixed_present;
    bool own_present;
    i32 own_position;
    u32 others;
    bool b_present;
    i32 b_position;
    /* slot index of A's own slot when own_present, and of the last other
     * slot entity present */
    u32 own_slot;
    u32 other_slot;
} WorldInterestView;

static void world_interest_read(const WorldPeer *peer, WorldInterestView *out) {
    memset(out, 0, sizeof(*out));
    out->fixed_present = world_entity_exists(peer->world, (Entity){1u, 1u}) &&
                         world_entity_exists(peer->world, (Entity){2u, 1u});
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const Entity slot = {3u + i, 1u};
        const i32 *position;
        const u32 *flags;
        const void *identity;
        u64 key = 0u;
        if (!world_entity_exists(peer->world, slot)) continue;
        position = (const i32 *)world_get_component(peer->world, slot, 7u);
        flags = (const u32 *)world_get_component(peer->world, slot, 9u);
        identity = world_get_component(peer->world, slot, 10u);
        if (identity) memcpy(&key, identity, sizeof(key));
        if (position && flags && (*flags & 1u) != 0u && key == le64(k_key_id)) {
            out->own_present = true;
            out->own_position = *position;
            out->own_slot = i;
            continue;
        }
        out->others++;
        out->other_slot = i;
        if (position && flags && (*flags & 1u) != 0u && key == le64(k_interest_key_id_b)) {
            out->b_present = true;
            out->b_position = *position;
        }
    }
}

/* B applies the two inputs of `step` and waits until the server confirms
 * them; returns B's confirmed position in *out_position. */
static bool world_interest_step(NetClient *b, BreakPrediction *p,
                                u8 history[][CORE_APP_PREDICTION_STATE_BYTES], u32 step,
                                i32 *out_position) {
    u32 snapshots = 0u;
    u32 matched = 0u;
    u32 mispredicted = 0u;
    u64 last_tick = 0u;
    const u32 last = 2u * step + 2u;
    for (u32 tick = 2u * step + 1u; tick <= last; ++tick) {
        u8 in[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
        const u32 accel = (u32)k_interest_accels[tick - 1u];
        for (u32 i = 0u; i < 4u; ++i) in[i] = (u8)(accel >> (8u * i));
        if (break_prediction_apply_input(p, tick, in) != BREAK_PREDICTION_OK) return false;
        memcpy(history[tick], break_prediction_predicted_state(p),
               CORE_APP_PREDICTION_STATE_BYTES);
    }
    if (!prediction_send_batch(b, p) ||
        !prediction_wait_tick(b, p, (const u8(*)[CORE_APP_PREDICTION_STATE_BYTES])history, last,
                              &snapshots, &matched, &mispredicted, &last_tick, 10000u)) {
        return false;
    }
    *out_position = (i32)le32(history[last]);
    return break_prediction_pending_count(p) == 0u && snapshots == matched &&
           mispredicted == 0u && *out_position == k_interest_positions[step];
}

static void scenario_world_prediction_interest(void) {
    NetClient a;
    NetClient b;
    WorldPeer peer;
    CoreAppSnapshot snapshot;
    WorldAttempt last;
    BreakWorldSessionStats stats;
    BreakPrediction *p = NULL;
    BreakPredictionConfig cfg;
    static const u8 zero[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    u8 history[NET_CLIENT_PREDICTION_TICKS + 1u][CORE_APP_PREDICTION_STATE_BYTES];
    u8 psk_b[32];
    u32 packets = 0u, full = 0u, delta = 0u, own_present = 0u;
    u32 b_present = 0u, b_absent = 0u, enters = 0u, leaves = 0u, reenters = 0u;
    u32 transitions_as_delta = 0u, view_mismatches = 0u;
    bool was_present = false, left = false, b_connected = false;
    i32 b_position = 0;
    bool ok;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&peer, 0, sizeof(peer));
    memset(&last, 0, sizeof(last));
    memset(&stats, 0, sizeof(stats));
    memset(history, 0, sizeof(history));
    a.fd = -1;
    b.fd = -1;
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = CORE_APP_PREDICTION_STATE_BYTES;
    cfg.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    cfg.capacity = 64u;
    cfg.step = core_app_prediction_step;
    cfg.initial_tick = 0u;
    cfg.initial_state = zero;
    ok = decode_hex(k_interest_psk_b_hex, psk_b, sizeof(psk_b)) &&
         break_prediction_create(&cfg, &p) == BREAK_PREDICTION_OK;
    check(ok, "world_interest_local_setup");
    if (ok) {
        ok = client_open(&a) && client_auth(&a, g_psk) &&
             client_next_snapshot(&a, &snapshot, 15000u) == 1;
        check(ok, "world_interest_a_authenticated");
    }
    if (ok) {
        ok = world_peer_init(&peer, snapshot.level_generation, true);
        check(ok, "world_interest_a_slot_schema");
    }
    for (u32 packet = 0u; ok && packet < NET_CLIENT_INTEREST_PACKETS; ++packet) {
        WorldAttempt attempt;
        WorldInterestView view;
        bool expect_present;
        if (packet == 1u) {
            ok = client_open(&b) && client_auth_with_key(&b, k_interest_key_id_b, psk_b) &&
                 client_next_snapshot(&b, &snapshot, 15000u) == 1;
            b_connected = ok;
            check(ok, "world_interest_b_authenticated");
        } else if (packet >= 2u) {
            ok = world_interest_step(&b, p, history, packet - 2u, &b_position);
            check(ok, "world_interest_b_move_confirmed");
        }
        if (ok && packet > 0u) {
            ok = world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last);
        }
        if (ok) ok = world_receive_attempt(&a, &peer, &attempt);
        if (!ok) break;
        last = attempt;
        packets++;
        if (attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL) full++;
        if (attempt.kind == BREAK_WORLD_DELTA_WIRE_DELTA) delta++;
        world_interest_read(&peer, &view);
        expect_present = b_connected && b_position >= -NET_CLIENT_INTEREST_RADIUS &&
                         b_position <= NET_CLIENT_INTEREST_RADIUS;
        if (view.fixed_present && view.own_present && view.own_position == 0) own_present++;
        if (view.b_present) {
            b_present++;
        } else {
            b_absent++;
        }
        if (view.b_present != expect_present || view.others != (expect_present ? 1u : 0u) ||
            (view.b_present && view.b_position != b_position)) {
            view_mismatches++;
        }
        if (view.b_present != was_present) {
            if (attempt.kind == BREAK_WORLD_DELTA_WIRE_DELTA) transitions_as_delta++;
            if (!view.b_present) {
                leaves++;
                left = true;
            } else if (left) {
                reenters++;
            } else {
                enters++;
            }
        }
        was_present = view.b_present;
        fprintf(g_report,
                "world_prediction_interest packet=%u kind=%s own=%s own_position=%d b=%s"
                " b_position=%d b_server_position=%d\n",
                packet, attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL ? "full" : "delta",
                view.own_present ? "present" : "absent", view.own_position,
                view.b_present ? "present" : "absent", view.b_position, b_position);
    }
    if (peer.session) break_world_session_stats(peer.session, &stats);
    check(ok && packets == NET_CLIENT_INTEREST_PACKETS, "world_interest_received_every_packet");
    check(own_present == packets, "world_interest_fixed_objects_and_own_slot_always_present");
    check(view_mismatches == 0u, "world_interest_b_present_exactly_within_radius");
    check(leaves >= 1u && reenters >= 1u &&
              transitions_as_delta == enters + leaves + reenters,
          "world_interest_leave_and_reenter_as_deltas");
    check(stats.need_full_packets == 0u && stats.rejected_packets == 0u,
          "world_interest_a_never_needs_a_full");
    check_welcome(&a, "interesta");
    if (b_connected) check_welcome(&b, "interestb");
    fprintf(g_report,
            "world_prediction_interest packets=%u full=%u delta=%u own_present=%u b_present=%u"
            " b_absent=%u enters=%u leaves=%u reenters=%u transitions_as_delta=%u"
            " mismatches=%u client_need_full=%zu client_rejected=%zu\n",
            packets, full, delta, own_present, b_present, b_absent, enters, leaves, reenters,
            transitions_as_delta, view_mismatches, stats.need_full_packets,
            stats.rejected_packets);
    client_close(&a);
    client_close(&b);
    world_peer_dispose(&peer);
    break_prediction_destroy(p);
}

typedef struct WorldIdentityView {
    i32 own_slot;
    u32 own_identity_count;
    u32 foreign_identity_count;
} WorldIdentityView;

static WorldIdentityView world_identity_view(const WorldPeer *peer, const u8 own_key_id[8]) {
    WorldIdentityView out;
    memset(&out, 0, sizeof(out));
    out.own_slot = -1;
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const Entity slot = {3u + i, 1u};
        const u64 *identity = (const u64 *)world_get_component(peer->world, slot, 10u);
        if (identity && *identity != 0u && *identity == le64(own_key_id)) {
            out.own_slot = (i32)i;
            out.own_identity_count++;
        }
    }
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const Entity slot = {3u + i, 1u};
        const u64 *identity = (const u64 *)world_get_component(peer->world, slot, 10u);
        if (identity && *identity != 0u && (i32)i != out.own_slot) {
            out.foreign_identity_count++;
        }
    }
    return out;
}

static bool world_peer_wait_identity(NetClient *c, WorldPeer *peer, const u8 own_key_id[8],
                                     i32 expected_slot, u32 timeout_ms) {
    const u64 deadline = now_ms() + timeout_ms;
    while (now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(c, &env, 50u);
        if (got < 0) return false;
        if (got == 0 || env.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA) continue;
        if (!world_peer_accept_envelope(c, peer, &env)) return false;
        {
            const WorldIdentityView identity = world_identity_view(peer, own_key_id);
            if (identity.own_slot == expected_slot && identity.own_identity_count == 1u &&
                identity.foreign_identity_count == 0u) {
                return true;
            }
        }
    }
    return false;
}

static void world_identity_check(const WorldPeer *peer, const u8 own_key_id[8],
                                 i32 expected_slot, u32 *out_seen, u32 *out_mismatches) {
    const WorldIdentityView identity = world_identity_view(peer, own_key_id);
    if (identity.own_slot == expected_slot && identity.own_identity_count == 1u) {
        (*out_seen)++;
    } else if (*out_seen != 0u || identity.own_slot != -1 ||
               identity.own_identity_count != 0u) {
        (*out_mismatches)++;
    }
    if (identity.foreign_identity_count != 0u) (*out_mismatches)++;
}

typedef struct WorldIdentityState {
    const u8 *key_id;
    i32 expected_slot;
    u32 seen;
    u32 mismatches;
} WorldIdentityState;

static void world_identity_attempt_applied(WorldPeer *peer, void *user) {
    WorldIdentityState *state = (WorldIdentityState *)user;
    world_identity_check(peer, state->key_id, state->expected_slot,
                         &state->seen, &state->mismatches);
}

#define NET_CLIENT_SELF_ONLY_B_SLOT 1u
#define NET_CLIENT_SELF_ONLY_SETTLE 40u

static bool world_self_only_b_present(const WorldPeer *peer, i32 *out_position) {
    const Entity slot = {3u + NET_CLIENT_SELF_ONLY_B_SLOT, 1u};
    const i32 *position = (const i32 *)world_get_component(peer->world, slot, 7u);
    const u32 *flags = (const u32 *)world_get_component(peer->world, slot, 9u);
    if (!position || !flags || (*flags & 1u) == 0u) return false;
    *out_position = *position;
    return true;
}

static void scenario_world_prediction_identity_self_only_impl(bool reliable) {
    NetClient a;
    NetClient b;
    WorldPeer a_peer;
    WorldPeer b_peer;
    CoreAppSnapshot snapshot;
    WorldAttempt last;
    WorldAttempt b_last;
    BreakWorldSessionStats a_stats;
    BreakWorldSessionStats b_stats;
    BreakPrediction *p = NULL;
    BreakPredictionConfig cfg;
    static const u8 zero[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    u8 history[NET_CLIENT_PREDICTION_TICKS + 1u][CORE_APP_PREDICTION_STATE_BYTES];
    u8 psk_b[32];
    u32 packets = 0u;
    u32 full = 0u;
    u32 delta = 0u;
    u32 identity_mismatches = 0u;
    u32 own_present_packets = 0u;
    u32 b_view_mismatches = 0u;
    u32 b_full = 0u;
    u32 b_delta_after_full = 0u;
    WorldIdentityState b_identity = {
        k_interest_key_id_b, (i32)NET_CLIENT_SELF_ONLY_B_SLOT, 0u, 0u};
    i32 b_position = 0;
    u64 b_level_generation = 0u;
    bool b_connected = false;
    bool b_peer_started = false;
    bool ok;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&a_peer, 0, sizeof(a_peer));
    memset(&b_peer, 0, sizeof(b_peer));
    memset(&last, 0, sizeof(last));
    memset(&b_last, 0, sizeof(b_last));
    memset(&a_stats, 0, sizeof(a_stats));
    memset(&b_stats, 0, sizeof(b_stats));
    memset(history, 0, sizeof(history));
    a.fd = -1;
    b.fd = -1;
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = CORE_APP_PREDICTION_STATE_BYTES;
    cfg.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    cfg.capacity = 64u;
    cfg.step = core_app_prediction_step;
    cfg.initial_tick = 0u;
    cfg.initial_state = zero;
    ok = decode_hex(k_interest_psk_b_hex, psk_b, sizeof(psk_b)) &&
         break_prediction_create(&cfg, &p) == BREAK_PREDICTION_OK;
    check(ok, "world_identity_self_only_local_setup");
    if (ok) {
        ok = client_open(&a) && client_auth(&a, g_psk) &&
             client_next_snapshot(&a, &snapshot, 15000u) == 1;
        check(ok, "world_identity_self_only_a_authenticated");
    }
    if (ok) {
        ok = world_peer_init(&a_peer, snapshot.level_generation, true);
        check(ok, "world_identity_self_only_a_schema");
    }
    for (u32 packet = 0u; ok && packet < NET_CLIENT_INTEREST_PACKETS; ++packet) {
        WorldAttempt attempt;
        WorldIdentityView identity;
        bool expect_present;
        if (packet == 1u) {
            ok = client_open(&b) && client_auth_with_key(&b, k_interest_key_id_b, psk_b) &&
                 client_next_snapshot(&b, &snapshot, 15000u) == 1;
            b_connected = ok;
            b_level_generation = snapshot.level_generation;
            check(ok, "world_identity_self_only_b_authenticated");
            if (ok) {
                b_peer_started = world_peer_init(&b_peer, b_level_generation, true);
                ok = b_peer_started && world_receive_attempt(&b, &b_peer, &b_last);
                check(ok, "world_identity_self_only_b_first_full");
            }
            if (ok) {
                ok = world_send_control(&b, &b_peer, BREAK_WORLD_SESSION_CONTROL_ACK, &b_last);
                check(ok, "world_identity_self_only_b_first_full_ack");
            }
            if (ok) {
                b_full++;
                b.world_peer = &b_peer;
                b_peer.attempt_applied = world_identity_attempt_applied;
                b_peer.attempt_user = &b_identity;
                world_identity_attempt_applied(&b_peer, &b_identity);
            }
        } else if (packet >= 2u) {
            ok = world_interest_step(&b, p, history, packet - 2u, &b_position);
            check(ok, "world_identity_self_only_b_move_confirmed");
            if (ok) {
                b_last = b_peer.last_attempt;
                b_delta_after_full++;
                if (b_identity.seen == 0u) {
                    ok = world_peer_wait_identity(&b, &b_peer, k_interest_key_id_b,
                                                  (i32)NET_CLIENT_SELF_ONLY_B_SLOT, 5000u);
                }
                b_last = b_peer.last_attempt;
            }
        }
        if (ok && packet > 0u) {
            ok = world_send_control(&a, &a_peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last);
        }
        if (ok) ok = world_receive_attempt(&a, &a_peer, &attempt);
        if (!ok) break;
        last = attempt;
        expect_present = b_connected && b_position >= -NET_CLIENT_INTEREST_RADIUS &&
                         b_position <= NET_CLIENT_INTEREST_RADIUS;
        if (reliable) {
            for (u32 catchup = 0u; catchup < NET_CLIENT_SELF_ONLY_SETTLE; ++catchup) {
                i32 actual_position = 0;
                const bool actual_present = world_self_only_b_present(&a_peer, &actual_position);
                if (actual_present == expect_present &&
                    (!actual_present || actual_position == b_position)) {
                    break;
                }
                ok = world_send_control(&a, &a_peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last) &&
                     world_receive_attempt(&a, &a_peer, &attempt);
                if (!ok) break;
                last = attempt;
                packets++;
                if (attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL) full++;
                if (attempt.kind == BREAK_WORLD_DELTA_WIRE_DELTA) delta++;
                world_identity_check(&a_peer, k_key_id, 0, &own_present_packets,
                                     &identity_mismatches);
            }
        }
        packets++;
        if (attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL) full++;
        if (attempt.kind == BREAK_WORLD_DELTA_WIRE_DELTA) delta++;
        world_identity_check(&a_peer, k_key_id, 0, &own_present_packets,
                             &identity_mismatches);
        identity = world_identity_view(&a_peer, k_key_id);
        {
            i32 actual_position = 0;
            const bool actual_present = world_self_only_b_present(&a_peer, &actual_position);
            if (actual_present != expect_present ||
                (actual_present && actual_position != b_position)) {
                b_view_mismatches++;
                fprintf(g_report,
                        "world_prediction_identity_self_only_aoi_mismatch packet=%u "
                        "actual_present=%d actual_position=%d expected_present=%d "
                        "expected_position=%d\n",
                        packet, actual_present ? 1 : 0, actual_position,
                        expect_present ? 1 : 0, b_position);
            }
        }
        fprintf(g_report,
                "world_prediction_identity_self_only packet=%u kind=%s own_slot=%d "
                "foreign=%u b=%s b_position=%d b_server_position=%d\n",
                packet, attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL ? "full" : "delta",
                identity.own_slot, identity.foreign_identity_count,
                expect_present ? "present" : "absent", b_position, b_position);
    }
    if (b_peer_started) {
        b_full = (u32)b_peer.full_attempts;
        b_delta_after_full = (u32)b_peer.delta_attempts;
    }
    identity_mismatches += b_identity.mismatches;
    if (a_peer.session) break_world_session_stats(a_peer.session, &a_stats);
    if (b_peer.session) break_world_session_stats(b_peer.session, &b_stats);
    check(ok && (reliable ? packets >= NET_CLIENT_INTEREST_PACKETS
                          : packets == NET_CLIENT_INTEREST_PACKETS),
          "world_identity_self_only_received_packets");
    check(identity_mismatches == 0u, "world_identity_self_only_own_identity_only");
    check(own_present_packets != 0u, "world_identity_self_only_observed_own_identity");
    check(b_identity.seen != 0u, "world_identity_self_only_b_observed_own_identity");
    check(b_view_mismatches == 0u, "world_identity_self_only_aoi_unchanged");
    check(full >= 1u && delta >= 1u, "world_identity_self_only_full_and_delta");
    check(b_full >= 1u && b_delta_after_full >= 1u, "world_identity_self_only_b_full_and_delta");
    check(a_stats.need_full_packets == 0u && a_stats.rejected_packets == 0u &&
              b_stats.need_full_packets == 0u && b_stats.rejected_packets == 0u,
          "world_identity_self_only_no_protocol_errors");
    check_welcome(&a, "identityselfonlya");
    if (b_connected) check_welcome(&b, "identityselfonlyb");
    fprintf(g_report,
            "world_prediction_identity_self_only packets=%u full=%u delta=%u "
            "identity_mismatches=%u aoi_mismatches=%u b_full=%u b_delta=%u "
            "a_need_full=%zu a_rejected=%zu b_need_full=%zu b_rejected=%zu\n",
            packets, full, delta, identity_mismatches, b_view_mismatches, b_full,
            b_delta_after_full, a_stats.need_full_packets, a_stats.rejected_packets,
            b_stats.need_full_packets, b_stats.rejected_packets);
    client_close(&a);
    client_close(&b);
    world_peer_dispose(&b_peer);
    world_peer_dispose(&a_peer);
    break_prediction_destroy(p);
}

static void scenario_world_prediction_identity_self_only(void) {
    scenario_world_prediction_identity_self_only_impl(false);
}

static void scenario_world_reliable_prediction_identity_self_only(void) {
    scenario_world_prediction_identity_self_only_impl(true);
}

static bool world_persistent_visible(const WorldPeer *peer, BreakNetEntityId id, Entity expected) {
    Entity actual = ENTITY_NULL;
    BreakNetEntityId reverse = 0u;
    return break_world_session_identity_entity(peer->session, NET_CLIENT_WORLD_CONNECTION, id,
                                               &actual) &&
           actual.index == expected.index && actual.generation == expected.generation &&
           break_world_session_identity_id(peer->session, NET_CLIENT_WORLD_CONNECTION, expected,
                                           &reverse) &&
           reverse == id;
}

static bool world_persistent_hidden(const WorldPeer *peer, BreakNetEntityId id) {
    Entity actual = ENTITY_NULL;
    return !break_world_session_identity_entity(peer->session, NET_CLIENT_WORLD_CONNECTION, id,
                                                &actual);
}

static bool world_attempt_has_identity(const WorldAttempt *attempt,
                                       BreakWorldDeltaWireIdentityKind kind,
                                       BreakNetEntityId id, Entity entity) {
    for (u32 i = 0u; i < attempt->identity_record_count; ++i) {
        const BreakWorldDeltaWireIdentityRecord *record = &attempt->identity_records[i];
        if (record->kind == kind && record->identity == id &&
            record->entity.index == entity.index && record->entity.generation == entity.generation) {
            return true;
        }
    }
    return false;
}

static bool world_identity_receive_ack(NetClient *c, WorldPeer *peer, WorldAttempt *attempt) {
    return world_read_attempt(c, peer, attempt) && world_apply_identity_attempt(peer, attempt) &&
           world_send_control(c, peer, BREAK_WORLD_SESSION_CONTROL_ACK, attempt);
}

static bool world_identity_receive_delta_ack(NetClient *c, WorldPeer *peer) {
    for (u32 i = 0u; i < 8u; ++i) {
        WorldAttempt attempt;
        if (!world_identity_receive_ack(c, peer, &attempt)) return false;
        if (attempt.kind == BREAK_WORLD_DELTA_WIRE_DELTA) return true;
    }
    return false;
}

static bool world_attempt_transition_matches(const WorldAttempt *attempt,
                                             BreakWorldDeltaWireIdentityKind kind,
                                             BreakNetEntityId id, Entity entity,
                                             bool allow_full_resync)
{
    if (attempt->kind == BREAK_WORLD_DELTA_WIRE_DELTA) {
        return world_attempt_has_identity(attempt, kind, id, entity);
    }
    return allow_full_resync && attempt->kind == BREAK_WORLD_DELTA_WIRE_FULL &&
           world_attempt_has_identity(attempt, kind, id, entity);
}

static bool world_wait_persistent_transition(NetClient *c, WorldPeer *peer,
                                             BreakWorldDeltaWireIdentityKind kind,
                                             BreakNetEntityId id, Entity entity,
                                             bool allow_full_resync) {
    const u64 deadline = now_ms() + 10000u;
    while (now_ms() < deadline) {
        WorldAttempt attempt;
        bool visible;
        if (!world_identity_receive_ack(c, peer, &attempt)) return false;
        visible = world_persistent_visible(peer, id, entity);
        if (world_attempt_transition_matches(&attempt, kind, id, entity, allow_full_resync) &&
            ((kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND && visible) ||
             (kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND &&
              world_persistent_hidden(peer, id)))) {
            return true;
        }
        if (allow_full_resync && attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL &&
            ((kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND && visible) ||
             (kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND &&
              world_persistent_hidden(peer, id)))) {
            return true;
        }
    }
    return false;
}

static bool world_identity_fixed_objects(const WorldPeer *peer) {
    return world_persistent_visible(peer, 1u, (Entity){1u, 1u}) &&
           world_persistent_visible(peer, 2u, (Entity){2u, 1u});
}

static bool world_identity_expect_a_on_b(NetClient *c, WorldPeer *peer, bool reliable) {
    if (world_persistent_visible(peer, 3u, (Entity){3u, 1u})) return true;
    return reliable && world_wait_persistent_transition(
        c, peer, BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 3u, (Entity){3u, 1u}, reliable);
}

#define WORLD_IDENTITY_CHECK(x) do { \
    ok = (x); \
    check(ok, #x); \
    if (!ok) goto done; \
} while (0)

static void scenario_world_identity_impl(bool reliable) {
    static const u8 interest_key_id_b[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', '2'};
    static const char interest_psk_b_hex[] =
        "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    NetClient a;
    NetClient b;
    WorldPeer a_peer;
    WorldPeer b_peer;
    CoreAppSnapshot snapshot;
    WorldAttempt attempt;
    BreakWorldSessionStats a_stats;
    BreakWorldSessionStats b_stats;
    u8 psk_b[32];
    u32 full_a = 0u;
    u32 full_b = 0u;
    u32 hidden = 0u;
    u32 rebind = 0u;
    u32 wrong_hash = 0u;
    u32 recovered = 0u;
    u32 independent = 0u;
    bool ok;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&a_peer, 0, sizeof(a_peer));
    memset(&b_peer, 0, sizeof(b_peer));
    memset(&a_stats, 0, sizeof(a_stats));
    memset(&b_stats, 0, sizeof(b_stats));
    a.fd = -1;
    b.fd = -1;
    g_world_identity = true;
    WORLD_IDENTITY_CHECK(decode_hex(interest_psk_b_hex, psk_b, sizeof(psk_b)));

    WORLD_IDENTITY_CHECK(client_open(&a) && client_auth(&a, g_psk) &&
                         client_next_snapshot(&a, &snapshot, 15000u) == 1);
    WORLD_IDENTITY_CHECK(world_peer_init(&a_peer, snapshot.level_generation, true));
    WORLD_IDENTITY_CHECK(world_identity_receive_ack(&a, &a_peer, &attempt));
    WORLD_IDENTITY_CHECK(attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL);
    full_a++;
    WORLD_IDENTITY_CHECK(!world_attempt_transition_matches(
        &attempt, BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 3u, (Entity){3u, 1u}, false));
    WORLD_IDENTITY_CHECK(world_attempt_transition_matches(
        &attempt, BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 3u, (Entity){3u, 1u}, true));
    WORLD_IDENTITY_CHECK(world_identity_fixed_objects(&a_peer));
    WORLD_IDENTITY_CHECK(world_persistent_visible(&a_peer, 3u, (Entity){3u, 1u}));
    WORLD_IDENTITY_CHECK(world_persistent_hidden(&a_peer, 4u));
    WORLD_IDENTITY_CHECK(world_persistent_hidden(&a_peer, 10u));

    WORLD_IDENTITY_CHECK(client_open(&b) && client_auth_with_key(&b, interest_key_id_b, psk_b) &&
                         client_next_snapshot(&b, &snapshot, 15000u) == 1);
    WORLD_IDENTITY_CHECK(world_peer_init(&b_peer, snapshot.level_generation, true));
    WORLD_IDENTITY_CHECK(world_identity_receive_ack(&b, &b_peer, &attempt));
    WORLD_IDENTITY_CHECK(attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL);
    full_b++;
    WORLD_IDENTITY_CHECK(world_identity_fixed_objects(&b_peer));
    WORLD_IDENTITY_CHECK(world_identity_expect_a_on_b(&b, &b_peer, reliable));
    WORLD_IDENTITY_CHECK(world_persistent_visible(&b_peer, 4u, (Entity){4u, 1u}));
    WORLD_IDENTITY_CHECK(world_persistent_hidden(&b_peer, 10u));
    WORLD_IDENTITY_CHECK(world_wait_persistent_transition(
        &a, &a_peer, BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 4u, (Entity){4u, 1u}, reliable));

    client_close(&b);
    world_peer_dispose(&b_peer);
    memset(&b, 0, sizeof(b));
    memset(&b_peer, 0, sizeof(b_peer));
    b.fd = -1;
    WORLD_IDENTITY_CHECK(world_wait_persistent_transition(
        &a, &a_peer, BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND, 4u, (Entity){4u, 1u}, reliable));
    hidden++;

    WORLD_IDENTITY_CHECK(client_open(&b) && client_auth_with_key(&b, interest_key_id_b, psk_b) &&
                         client_next_snapshot(&b, &snapshot, 15000u) == 1);
    WORLD_IDENTITY_CHECK(world_peer_init(&b_peer, snapshot.level_generation, true));
    WORLD_IDENTITY_CHECK(world_identity_receive_ack(&b, &b_peer, &attempt));
    WORLD_IDENTITY_CHECK(attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL);
    full_b++;
    WORLD_IDENTITY_CHECK(world_identity_fixed_objects(&b_peer));
    WORLD_IDENTITY_CHECK(world_identity_expect_a_on_b(&b, &b_peer, reliable));
    WORLD_IDENTITY_CHECK(world_persistent_visible(&b_peer, 4u, (Entity){4u, 1u}));
    WORLD_IDENTITY_CHECK(world_wait_persistent_transition(
        &a, &a_peer, BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 4u, (Entity){4u, 1u}, reliable));
    rebind++;
    WORLD_IDENTITY_CHECK(world_identity_receive_delta_ack(&a, &a_peer));
    WORLD_IDENTITY_CHECK(world_identity_receive_delta_ack(&b, &b_peer));

    if (reliable) {
        WORLD_IDENTITY_CHECK(a_peer.full_attempts >= 2u && a_peer.delta_attempts >= 1u);
    }
    WORLD_IDENTITY_CHECK(world_read_attempt(&a, &a_peer, &attempt));
    WORLD_IDENTITY_CHECK(attempt.kind == BREAK_WORLD_DELTA_WIRE_DELTA);
    WORLD_IDENTITY_CHECK(world_reject_identity_attempt(&a, &a_peer, &attempt));
    wrong_hash++;
    WORLD_IDENTITY_CHECK(world_persistent_visible(&a_peer, 4u, (Entity){4u, 1u}));
    WORLD_IDENTITY_CHECK(world_identity_receive_ack(&b, &b_peer, &attempt));
    WORLD_IDENTITY_CHECK(attempt.kind == BREAK_WORLD_DELTA_WIRE_DELTA);
    for (u32 i = 0u; i < 64u && recovered == 0u; ++i) {
        WORLD_IDENTITY_CHECK(world_read_attempt(&a, &a_peer, &attempt));
        if (attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL) {
            WORLD_IDENTITY_CHECK(world_apply_attempt(&a_peer, &attempt) &&
                                 world_send_control(&a, &a_peer,
                                                    BREAK_WORLD_SESSION_CONTROL_ACK, &attempt));
            WORLD_IDENTITY_CHECK(world_identity_fixed_objects(&a_peer));
            WORLD_IDENTITY_CHECK(world_persistent_visible(&a_peer, 4u, (Entity){4u, 1u}));
            recovered = 1u;
        } else {
            WORLD_IDENTITY_CHECK(world_discard_rejected_attempt(&a, &a_peer, &attempt));
        }
    }
    WORLD_IDENTITY_CHECK(recovered == 1u);
    WORLD_IDENTITY_CHECK(world_identity_receive_delta_ack(&a, &a_peer));

    if (reliable) {
        WORLD_IDENTITY_CHECK(a_peer.full_attempts >= 2u && a_peer.delta_attempts >= 1u);
    }
    break_world_session_stats(a_peer.session, &a_stats);
    break_world_session_stats(b_peer.session, &b_stats);
    independent = a_peer.session != b_peer.session && a_stats.rejected_packets != 0u &&
                  a_stats.need_full_packets != 0u && b_stats.rejected_packets == 0u &&
                  b_stats.need_full_packets == 0u;
    WORLD_IDENTITY_CHECK(independent != 0u);
    check_welcome(&a, "worldidentitya");
    check_welcome(&b, "worldidentityb");

done:
    fprintf(g_report,
            "world_identity_summary reliable=%u full_a=%u full_b=%u hidden=%u rebind=%u "
            "wrong_hash=%u recovered=%u independent=%u a_need_full=%zu a_rejected=%zu "
            "b_need_full=%zu b_rejected=%zu\n",
            reliable ? 1u : 0u, full_a, full_b, hidden, rebind, wrong_hash, recovered, independent,
            a_stats.need_full_packets, a_stats.rejected_packets,
            b_stats.need_full_packets, b_stats.rejected_packets);
    client_close(&a);
    client_close(&b);
    world_peer_dispose(&b_peer);
    world_peer_dispose(&a_peer);
    g_world_identity = false;
}

static void scenario_world_identity(void) {
    scenario_world_identity_impl(false);
}

static void scenario_world_reliable_identity(void) {
    scenario_world_identity_impl(true);
}

#undef WORLD_IDENTITY_CHECK

/* Reliable World peer (MODE=world_reliable, server --world-reliable). Every
 * World packet is reassembled by delta_id and ACKed at once, then the next
 * one is read. Its decoded target tick must be exactly one more than the
 * previous packet's: the reliable path never coalesces a tick. Deltas must
 * build on the previous target. The server runs ticks much faster than the
 * peer reads, so ticks queue in its log; backpressure and eviction are
 * covered by test_core_app_net_transport. */
#define NET_CLIENT_RELIABLE_PACKETS 60u

static bool reliable_next_packet(NetClient *c, u64 epoch, WorldAttempt *out, u64 *out_level,
                                 u32 timeout_ms) {
    BreakReplicationReassembler *reassembler = NULL;
    u64 current = 0u;
    u64 deadline = now_ms() + timeout_ms;
    bool done = false;
    memset(out, 0, sizeof(*out));
    while (!done && now_ms() < deadline) {
        BreakNetEnvelope env;
        BreakReplicationFragment fragment;
        u8 *payload = NULL;
        usize payload_size = 0u;
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got < 0) break;
        if (got == 0 || env.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA) continue;
        if (break_replication_wire_decode(env.payload, env.payload_size, &fragment) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
            break;
        }
        if (!reassembler || fragment.delta_id != current) {
            break_replication_reassembler_destroy(reassembler);
            reassembler = break_replication_reassembler_create(epoch);
            current = fragment.delta_id;
            if (!reassembler) break;
        }
        if (break_replication_reassembler_push(reassembler, &fragment, &payload, &payload_size) ==
            BREAK_REPLICATION_REASSEMBLY_COMPLETE) {
            BreakWorldDeltaWire decoded;
            if (break_world_delta_wire_decode(payload, payload_size, &decoded) ==
                BREAK_WORLD_DELTA_WIRE_OK) {
                out->delta_id = fragment.delta_id;
                out->kind = decoded.kind;
                out->base_snapshot_id = decoded.base_snapshot_id;
                out->target_snapshot_id = decoded.target_snapshot_id;
                out->target_tick = decoded.target_tick;
                *out_level = decoded.level_generation;
                break_world_delta_wire_clear(&decoded);
                done = true;
            }
            break_replication_reassembly_free(payload);
        }
    }
    break_replication_reassembler_destroy(reassembler);
    return done;
}

static void scenario_world_reliable(void) {
    NetClient a;
    WorldPeer peer;
    CoreAppSnapshot snapshot;
    WorldAttempt previous;
    u32 packets = 0u;
    u32 full = 0u;
    u32 delta = 0u;
    u32 gaps = 0u;
    u32 broken_chain = 0u;
    bool ok;
    memset(&peer, 0, sizeof(peer));
    memset(&previous, 0, sizeof(previous));
    check(client_open(&a), "world_reliable_tls_challenge");
    check(client_auth(&a, g_psk), "world_reliable_auth_sent");
    ok = g_failures == 0 && client_next_snapshot(&a, &snapshot, 15000u) == 1;
    check(ok, "world_reliable_received_snapshot");
    if (ok) {
        ok = world_peer_init(&peer, snapshot.level_generation, false);
        check(ok, "world_reliable_local_session");
    }
    while (ok && packets < NET_CLIENT_RELIABLE_PACKETS) {
        WorldAttempt attempt;
        u64 level = 0u;
        if (!reliable_next_packet(&a, peer.epoch, &attempt, &level, 10000u)) {
            fprintf(g_report, "world_reliable stalled after packets=%u last_tick=%llu kind=%d\n",
                    packets, (unsigned long long)previous.target_tick, (int)previous.kind);
            ok = false;
            break;
        }
        /* ACK at the level the server stamped on the packet */
        peer.level_generation = level;
        if (packets != 0u) {
            if (attempt.target_tick != previous.target_tick + 1u) gaps++;
            if (attempt.kind == BREAK_WORLD_DELTA_WIRE_DELTA &&
                attempt.base_snapshot_id != previous.target_snapshot_id) {
                broken_chain++;
            }
        }
        if (attempt.kind == BREAK_WORLD_DELTA_WIRE_FULL) full++; else delta++;
        packets++;
        previous = attempt;
        if (!world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &attempt)) {
            ok = false;
            break;
        }
    }
    check(ok && packets == NET_CLIENT_RELIABLE_PACKETS, "world_reliable_received_every_packet");
    check(gaps == 0u, "world_reliable_no_tick_skipped");
    check(broken_chain == 0u, "world_reliable_deltas_chain_on_previous_target");
    check(delta > 0u, "world_reliable_deltas_after_ack");
    check_welcome(&a, "worldreliable");
    fprintf(g_report, "world_reliable packets=%u full=%u delta=%u gaps=%u broken_chain=%u\n",
            packets, full, delta, gaps, broken_chain);
    client_close(&a);
    world_peer_dispose(&peer);
}

/* Reliable World prediction peer (MODE=world_reliable_prediction, server
 * --world-replication --world-reliable --prediction). The peer holds the ACK
 * of the first World full while it sends the inputs of
 * scenario_world_prediction and waits for the server's snapshot of the last
 * one; the held full pauses the reliable sender for this connection. It then
 * reads 60 World packets, ACKing each as soon as it is whole and checking the
 * reliable rules of scenario_world_reliable. Rebuilding a packet into the
 * World takes far longer than reading it, and a reader the log leaves behind
 * by more than CORE_APP_NET_WORLD_LOG_CAPACITY epochs is evicted, so the
 * packets are kept and rebuilt in order only after the last ACK, once the
 * connection is closed. All eight slot entities must carry components 7..12
 * after every rebuilt packet, and the peer's own slot must end at the state
 * core_app_prediction_step computes locally (its inputs have ay 0, so y and vy
 * stay 0), with its own key_id in component 10. */
static WorldAttempt g_reliable_prediction_attempts[NET_CLIENT_RELIABLE_PACKETS];

static void scenario_world_reliable_prediction(void) {
    NetClient a;
    WorldPeer peer;
    CoreAppSnapshot snapshot;
    WorldPredictionSlots slots;
    BreakPrediction *p = NULL;
    BreakPredictionConfig cfg;
    static const u8 zero[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    u8 history[NET_CLIENT_PREDICTION_TICKS + 1u][CORE_APP_PREDICTION_STATE_BYTES];
    u8 expected_state[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    i32 expected_position = 0;
    i32 expected_velocity = 0;
    u32 snapshots = 0u;
    u32 matched = 0u;
    u32 mispredicted = 0u;
    u64 last_tick = 0u;
    u32 packets = 0u;
    u32 applied = 0u;
    u32 converged_at = 0u;
    u32 gaps = 0u;
    u32 broken_chain = 0u;
    u32 slots_missing = 0u;
    bool converged = false;
    bool ok;
    memset(&a, 0, sizeof(a));
    memset(&peer, 0, sizeof(peer));
    memset(&slots, 0, sizeof(slots));
    a.fd = -1;
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = CORE_APP_PREDICTION_STATE_BYTES;
    cfg.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    cfg.capacity = 64u;
    cfg.step = core_app_prediction_step;
    cfg.initial_tick = 0u;
    cfg.initial_state = zero;
    memset(history, 0, sizeof(history));
    ok = break_prediction_create(&cfg, &p) == BREAK_PREDICTION_OK;
    for (u32 tick = 1u; ok && tick <= NET_CLIENT_WORLD_PREDICTION_INPUTS; ++tick) {
        u8 in[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
        const u32 accel = (u32)k_world_prediction_accels[tick - 1u];
        for (u32 b = 0u; b < 4u; ++b) in[b] = (u8)(accel >> (8u * b));
        ok = core_app_prediction_step(NULL, expected_state, in, expected_state) &&
             break_prediction_apply_input(p, tick, in) == BREAK_PREDICTION_OK;
        if (ok) {
            memcpy(history[tick], break_prediction_predicted_state(p),
                   CORE_APP_PREDICTION_STATE_BYTES);
        }
    }
    expected_position = (i32)le32(expected_state);
    expected_velocity = (i32)le32(expected_state + 4u);
    ok = ok && expected_position == NET_CLIENT_WORLD_PREDICTION_POSITION &&
         expected_velocity == NET_CLIENT_WORLD_PREDICTION_VELOCITY &&
         memcmp(history[NET_CLIENT_WORLD_PREDICTION_INPUTS], expected_state,
                CORE_APP_PREDICTION_STATE_BYTES) == 0;
    check(ok, "world_reliable_prediction_local_reference_is_away_from_rest");
    if (ok) ok = client_open(&a);
    check(ok, "world_reliable_prediction_tls_challenge");
    if (ok) ok = client_auth(&a, g_psk);
    check(ok, "world_reliable_prediction_auth_sent");
    if (ok) ok = client_next_snapshot(&a, &snapshot, 15000u) == 1;
    check(ok, "world_reliable_prediction_received_snapshot");
    if (ok) ok = world_peer_init(&peer, snapshot.level_generation, true);
    check(ok, "world_reliable_prediction_local_session_with_slot_schema");
    while (ok && packets < NET_CLIENT_RELIABLE_PACKETS) {
        WorldAttempt *attempt = &g_reliable_prediction_attempts[packets];
        if (!world_read_attempt(&a, &peer, attempt)) {
            fprintf(g_report,
                    "world_reliable_prediction stalled after packets=%u\n", packets);
            ok = false;
            break;
        }
        if (packets == 0u) {
            ok = attempt->kind == BREAK_WORLD_DELTA_WIRE_FULL;
            check(ok, "world_reliable_prediction_first_packet_is_full");
            if (!ok) break;
            ok = prediction_send_batch(&a, p) &&
                 prediction_wait_tick(&a, p,
                                      (const u8(*)[CORE_APP_PREDICTION_STATE_BYTES])history,
                                      NET_CLIENT_WORLD_PREDICTION_INPUTS, &snapshots, &matched,
                                      &mispredicted, &last_tick, 10000u);
            check(ok && break_prediction_pending_count(p) == 0u && snapshots == matched &&
                      mispredicted == 0u,
                  "world_reliable_prediction_server_confirmed_last_input_before_full_ack");
            if (!ok) break;
        } else {
            const WorldAttempt *before = &g_reliable_prediction_attempts[packets - 1u];
            if (attempt->target_tick != before->target_tick + 1u) gaps++;
            if (attempt->kind == BREAK_WORLD_DELTA_WIRE_DELTA &&
                attempt->base_snapshot_id != before->target_snapshot_id) {
                broken_chain++;
            }
        }
        packets++;
        ok = world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, attempt);
    }
    check(ok && packets == NET_CLIENT_RELIABLE_PACKETS,
          "world_reliable_prediction_read_and_acked_every_packet");
    check_welcome(&a, "worldreliableprediction");
    client_close(&a);
    while (ok && applied < packets) {
        ok = world_apply_attempt(&peer, &g_reliable_prediction_attempts[applied]);
        if (!ok) break;
        applied++;
        world_prediction_read_slots(&peer, &slots);
        if (!slots.complete) slots_missing++;
        if (!converged && slots.complete && slots.occupied == 1u &&
            slots.position == expected_position && slots.velocity == expected_velocity) {
            converged = true;
            converged_at = applied;
        }
    }
    check(ok && applied == packets, "world_reliable_prediction_rebuilt_every_packet_in_order");
    check(gaps == 0u, "world_reliable_prediction_no_tick_skipped");
    check(broken_chain == 0u, "world_reliable_prediction_deltas_chain_on_previous_target");
    check(peer.delta_attempts > 0u, "world_reliable_prediction_delta_applied");
    check(applied == packets && slots_missing == 0u,
          "world_reliable_prediction_slot_components_after_every_packet");
    check(slots.complete && slots.occupied == 1u,
          "world_reliable_prediction_exactly_one_occupied_slot");
    check(converged && slots.position == expected_position &&
              slots.velocity == expected_velocity && slots.y == 0 && slots.vy == 0,
          "world_reliable_prediction_slot_matches_local_prediction_step");
    check(slots.occupied == 1u && slots.identity == le64(k_key_id),
          "world_reliable_prediction_slot_identity_is_own_key_id");
    fprintf(g_report,
            "world_reliable_prediction packets=%u full=%llu delta=%llu gaps=%u broken_chain=%u"
            " slots_missing=%u occupied=%u position=%d velocity=%d expected_position=%d"
            " expected_velocity=%d identity=%016llx expected_identity=%016llx\n",
            packets, (unsigned long long)peer.full_attempts,
            (unsigned long long)peer.delta_attempts, gaps, broken_chain, slots_missing,
            slots.occupied,
            slots.position, slots.velocity, expected_position, expected_velocity,
            (unsigned long long)slots.identity, (unsigned long long)le64(k_key_id));
    fprintf(g_report, "world_reliable_prediction converged_at=%u first_tick=%llu last_tick=%llu\n",
            converged_at, (unsigned long long)g_reliable_prediction_attempts[0].target_tick,
            (unsigned long long)(packets != 0u
                                     ? g_reliable_prediction_attempts[packets - 1u].target_tick
                                     : 0u));
    world_peer_dispose(&peer);
    break_prediction_destroy(p);
}

/* Reliable World prediction interest peers (MODE=world_reliable_prediction_interest,
 * server --world-replication --world-reliable --prediction
 * --prediction-interest-radius 5 with the two-device keyring of
 * world_prediction_interest). A reads every World packet and ACKs it as soon
 * as it is whole, as scenario_world_reliable_prediction does, because the
 * server ticks far faster than a peer rebuilds and evicts a reader the log
 * leaves behind. Between A's packets B authenticates and then makes the moves
 * of scenario_world_prediction_interest (8, 5, 13, 5), each one tick long, so
 * every epoch shows B at one of those settled positions; A keeps reading
 * NET_CLIENT_RELIABLE_INTEREST_SETTLE packets after each confirmed move. Once
 * both are closed, A rebuilds every packet in order. A's log reader starts at
 * the epoch the server publishes in the tick that opens A's connection, at
 * whatever tick that is. A's slot is occupied only after the TLS handshake
 * and AUTH, which take later ticks, so the first packets show only the fixed
 * objects and A's unoccupied slot entity (the slot index A's occupied slot
 * later has); A's slot must be occupied, at 0,
 * before B connects and from then on after every packet, with B's slot there
 * exactly when B is within the radius. Collapsing repeats, A's views must run
 * unopened, absent, B at 0, absent, B at 5, absent, B at 5. Every tick arrives in order as one packet,
 * every change of B's presence arrives as a delta, and A never needs a full. */
#define NET_CLIENT_RELIABLE_INTEREST_BEFORE_B 3u
#define NET_CLIENT_RELIABLE_INTEREST_SETTLE 40u
#define NET_CLIENT_RELIABLE_INTEREST_MAX_PACKETS 400u
#define NET_CLIENT_RELIABLE_INTEREST_PATTERN_BYTES 96u

static WorldAttempt g_reliable_interest_attempts[NET_CLIENT_RELIABLE_INTEREST_MAX_PACKETS];

/* B applies the two inputs of `step` and sends them; the server confirms them
 * later (prediction_wait_tick). */
static bool world_reliable_interest_send_step(NetClient *b, BreakPrediction *p,
                                              u8 history[][CORE_APP_PREDICTION_STATE_BYTES],
                                              u32 step) {
    for (u32 tick = 2u * step + 1u; tick <= 2u * step + 2u; ++tick) {
        u8 in[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
        const u32 accel = (u32)k_interest_accels[tick - 1u];
        for (u32 i = 0u; i < 4u; ++i) in[i] = (u8)(accel >> (8u * i));
        if (break_prediction_apply_input(p, tick, in) != BREAK_PREDICTION_OK) return false;
        memcpy(history[tick], break_prediction_predicted_state(p),
               CORE_APP_PREDICTION_STATE_BYTES);
    }
    return prediction_send_batch(b, p);
}

static void world_reliable_interest_label(const WorldInterestView *view, char *out, usize size) {
    if (!view->own_present) {
        /* A's first epochs come from ticks before A authenticated: its
         * unoccupied entity is then the only slot in A's view */
        snprintf(out, size, view->fixed_present && view->others == 1u && !view->b_present
                                ? "unopened"
                                : "other%u",
                 view->others);
    } else if (view->b_present && view->others == 1u) {
        snprintf(out, size, "b%d", view->b_position);
    } else if (!view->b_present && view->others == 0u) {
        snprintf(out, size, "absent");
    } else {
        snprintf(out, size, "other%u", view->others);
    }
}

static void scenario_world_reliable_prediction_interest(void) {
    NetClient a;
    NetClient b;
    WorldPeer peer;
    CoreAppSnapshot snapshot;
    BreakWorldSessionStats stats;
    BreakPrediction *p = NULL;
    BreakPredictionConfig cfg;
    static const u8 zero[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    u8 history[NET_CLIENT_PREDICTION_TICKS + 1u][CORE_APP_PREDICTION_STATE_BYTES];
    u8 psk_b[32];
    char pattern[NET_CLIENT_RELIABLE_INTEREST_PATTERN_BYTES];
    char label[16];
    char previous_label[16];
    u32 packets = 0u, applied = 0u, gaps = 0u, broken_chain = 0u;
    u32 own_present = 0u, unopened = 0u, b_present = 0u, b_absent = 0u, others = 0u;
    u32 unopened_slots = 0u;
    u32 own_slot = NET_CLIENT_WORLD_PREDICTION_SLOTS;
    u32 enters = 0u, leaves = 0u, reenters = 0u, transitions_as_delta = 0u;
    u32 confirmed_moves = 0u, step = 0u, settle = 0u, mispredicted_moves = 0u;
    u32 snapshots = 0u, matched = 0u, mispredicted = 0u;
    u64 last_tick = 0u;
    bool b_connected = false, step_sent = false, done = false, was_present = false;
    bool left = false;
    bool ok;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&peer, 0, sizeof(peer));
    memset(&stats, 0, sizeof(stats));
    memset(history, 0, sizeof(history));
    pattern[0] = '\0';
    previous_label[0] = '\0';
    a.fd = -1;
    b.fd = -1;
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = CORE_APP_PREDICTION_STATE_BYTES;
    cfg.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    cfg.capacity = 64u;
    cfg.step = core_app_prediction_step;
    cfg.initial_tick = 0u;
    cfg.initial_state = zero;
    ok = decode_hex(k_interest_psk_b_hex, psk_b, sizeof(psk_b)) &&
         break_prediction_create(&cfg, &p) == BREAK_PREDICTION_OK;
    check(ok, "reliable_interest_local_setup");
    if (ok) {
        ok = client_open(&a) && client_auth(&a, g_psk) &&
             client_next_snapshot(&a, &snapshot, 15000u) == 1;
        check(ok, "reliable_interest_a_authenticated");
    }
    if (ok) {
        ok = world_peer_init(&peer, snapshot.level_generation, true);
        check(ok, "reliable_interest_a_slot_schema");
    }
    while (ok && !done && packets < NET_CLIENT_RELIABLE_INTEREST_MAX_PACKETS) {
        WorldAttempt *attempt = &g_reliable_interest_attempts[packets];
        if (!world_read_attempt(&a, &peer, attempt)) {
            fprintf(g_report, "world_reliable_prediction_interest stalled after packets=%u\n",
                    packets);
            ok = false;
            break;
        }
        if (packets != 0u) {
            const WorldAttempt *before = &g_reliable_interest_attempts[packets - 1u];
            if (attempt->target_tick != before->target_tick + 1u) gaps++;
            if (attempt->kind == BREAK_WORLD_DELTA_WIRE_DELTA &&
                attempt->base_snapshot_id != before->target_snapshot_id) {
                broken_chain++;
            }
        }
        packets++;
        ok = world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, attempt);
        if (!ok) break;
        if (!b_connected) {
            if (packets == NET_CLIENT_RELIABLE_INTEREST_BEFORE_B) {
                ok = client_open(&b) && client_auth_with_key(&b, k_interest_key_id_b, psk_b) &&
                     client_next_snapshot(&b, &snapshot, 15000u) == 1;
                b_connected = ok;
                check(ok, "reliable_interest_b_authenticated");
            }
        } else if (settle != 0u) {
            settle--;
            if (settle == 0u && step == NET_CLIENT_INTEREST_STEPS) done = true;
        } else if (!step_sent) {
            ok = world_reliable_interest_send_step(&b, p, history, step);
            step_sent = ok;
            snapshots = matched = mispredicted = 0u;
            last_tick = 0u;
            check(ok, "reliable_interest_b_move_sent");
        } else if (prediction_wait_tick(&b, p,
                                        (const u8(*)[CORE_APP_PREDICTION_STATE_BYTES])history,
                                        2u * step + 2u, &snapshots, &matched, &mispredicted,
                                        &last_tick, 5u)) {
            if (break_prediction_pending_count(p) != 0u || snapshots != matched ||
                mispredicted != 0u ||
                (i32)le32(history[2u * step + 2u]) != k_interest_positions[step]) {
                mispredicted_moves++;
            }
            confirmed_moves++;
            step++;
            step_sent = false;
            settle = NET_CLIENT_RELIABLE_INTEREST_SETTLE;
        }
    }
    check(ok && done, "reliable_interest_a_read_and_acked_every_packet");
    check(confirmed_moves == NET_CLIENT_INTEREST_STEPS && mispredicted_moves == 0u,
          "reliable_interest_b_moves_confirmed");
    check_welcome(&a, "reliableinteresta");
    if (b_connected) check_welcome(&b, "reliableinterestb");
    client_close(&a);
    client_close(&b);
    while (ok && applied < packets) {
        const WorldAttempt *attempt = &g_reliable_interest_attempts[applied];
        WorldInterestView view;
        ok = world_apply_attempt(&peer, attempt);
        if (!ok) break;
        applied++;
        world_interest_read(&peer, &view);
        if (view.fixed_present && view.own_present && view.own_position == 0) {
            if (own_present == 0u) own_slot = view.own_slot;
            own_present++;
        } else if (own_present == 0u && view.fixed_present && !view.own_present &&
                   view.others == 1u && !view.b_present) {
            unopened++;
            unopened_slots |= 1u << view.other_slot;
        }
        if (view.b_present) {
            b_present++;
        } else {
            b_absent++;
        }
        if (view.own_present && view.others != (view.b_present ? 1u : 0u)) others++;
        if (view.b_present != was_present) {
            if (attempt->kind == BREAK_WORLD_DELTA_WIRE_DELTA) transitions_as_delta++;
            if (!view.b_present) {
                leaves++;
                left = true;
            } else if (left) {
                reenters++;
            } else {
                enters++;
            }
        }
        was_present = view.b_present;
        world_reliable_interest_label(&view, label, sizeof(label));
        if (strcmp(label, previous_label) != 0) {
            const usize used = strlen(pattern);
            snprintf(pattern + used, sizeof(pattern) - used, "%s%s", used != 0u ? "," : "",
                     label);
            fprintf(g_report,
                    "world_reliable_prediction_interest packet=%u tick=%llu kind=%s view=%s\n",
                    applied - 1u, (unsigned long long)attempt->target_tick,
                    attempt->kind == BREAK_WORLD_DELTA_WIRE_FULL ? "full" : "delta", label);
            memcpy(previous_label, label, sizeof(label));
        }
    }
    if (peer.session) break_world_session_stats(peer.session, &stats);
    check(ok && applied == packets, "reliable_interest_rebuilt_every_packet_in_order");
    check(gaps == 0u, "reliable_interest_no_tick_skipped");
    check(broken_chain == 0u, "reliable_interest_deltas_chain_on_previous_target");
    check(peer.full_attempts == 1u, "reliable_interest_a_received_one_full");
    check(unopened + own_present == packets,
          "reliable_interest_fixed_objects_and_own_slot_present_once_occupied");
    check(unopened != 0u && own_slot < NET_CLIENT_WORLD_PREDICTION_SLOTS &&
              unopened_slots == 1u << own_slot,
          "reliable_interest_unopened_packets_hold_only_a_own_slot_entity");
    check(others == 0u, "reliable_interest_no_slot_but_b_and_own");
    check(strcmp(pattern, "unopened,absent,b0,absent,b5,absent,b5") == 0,
          "reliable_interest_b_present_exactly_within_radius");
    check(leaves == 2u && reenters == 2u && enters == 1u &&
              transitions_as_delta == enters + leaves + reenters,
          "reliable_interest_leave_and_reenter_as_deltas");
    check(stats.need_full_packets == 0u && stats.rejected_packets == 0u,
          "reliable_interest_a_never_needs_a_full");
    fprintf(g_report,
            "world_reliable_prediction_interest packets=%u full=%llu delta=%llu gaps=%u"
            " broken_chain=%u unopened=%u own_present=%u others=%u enters=%u leaves=%u reenters=%u"
            " transitions_as_delta=%u moves=%u client_need_full=%zu client_rejected=%zu"
            " pattern=%s\n",
            packets, (unsigned long long)peer.full_attempts,
            (unsigned long long)peer.delta_attempts, gaps, broken_chain, unopened, own_present,
            others,
            enters, leaves, reenters, transitions_as_delta, confirmed_moves,
            stats.need_full_packets, stats.rejected_packets, pattern);
    fprintf(g_report,
            "world_reliable_prediction_interest b_present=%u b_absent=%u first_tick=%llu"
            " last_tick=%llu\n",
            b_present, b_absent, (unsigned long long)g_reliable_interest_attempts[0].target_tick,
            (unsigned long long)(packets != 0u
                                     ? g_reliable_interest_attempts[packets - 1u].target_tick
                                     : 0u));
    world_peer_dispose(&peer);
    break_prediction_destroy(p);
}

static void scenario_authenticated(void) {
    NetClient a;
    CoreAppSnapshot first, later, forged;
    check(client_open(&a), "a_tls_challenge");
    check(client_auth(&a, g_psk), "a_auth_sent");
    int got = client_next_snapshot(&a, &first, 15000u);
    check(got == 1, "a_received_snapshot");
    check_welcome(&a, "a");
    {
        /* A welcome sent the other way has no handler on the server: it is
         * counted and the session stays open (A keeps working below). */
        u8 welcome[CORE_APP_SESSION_WELCOME_BYTES];
        size_t welcome_size = 0u;
        check(core_app_session_welcome_encode(a.session_id ? a.session_id : 1u, welcome,
                                              sizeof(welcome), &welcome_size) ==
                      CORE_APP_SNAPSHOT_OK &&
                  client_send(&a, CORE_APP_SESSION_WELCOME_MESSAGE_ID, 1u, welcome,
                              welcome_size),
              "a_sent_welcome_to_server");
    }
    if (got == 1) {
        check(snapshot_shape_ok(&first), "a_snapshot_fields");
        fprintf(g_report,
                "snapshot frame=%llu generation=%llu user_index=%u user_generation=%u"
                " chaser_index=%u chaser_generation=%u\n",
                (unsigned long long)first.frame_id, (unsigned long long)first.level_generation,
                first.entities[0].index, first.entities[0].generation, first.entities[1].index,
                first.entities[1].generation);
        forged = first;
        forged.level_generation = first.level_generation + 100u;
        check(send_snapshot(&a, &forged, 0u), "a_sent_stale_generation");
        forged = first;
        forged.schema_hash ^= 0x5a5a5a5au;
        check(send_snapshot(&a, &forged, 0u), "a_sent_forged_schema");
        forged = first;
        forged.entities[0].x = 9999.0f;
        forged.entities[0].z = -9999.0f;
        check(send_snapshot(&a, &forged, 16u), "a_sent_forged_position_with_trailing_bytes");
        /* Current generation and schema, forged position, exact length: the
         * firewall admits it as a diagnostic, and the driver still requires
         * the networked trace to match the offline one. */
        check(send_snapshot(&a, &forged, 0u), "a_sent_admissible_forged_position");
        /* A second authenticated peer that never reports a desync must not
         * receive the correction A asks for. */
        NetClient a2;
        CoreAppSnapshot a2_first;
        check(client_open(&a2), "a2_tls_challenge");
        check(client_auth(&a2, g_psk), "a2_auth_sent");
        check(client_next_snapshot(&a2, &a2_first, 10000u) == 1, "a2_authenticated");
        check_welcome(&a2, "a2");
        check(a2.session_id != a.session_id, "a2_session_differs_from_a");
        /* Echo the authority's own physics report (a match), then the same
         * report with a flipped hash (a desync), then a short payload. */
        u8 report[NET_CLIENT_PHYSICS_REPORT_BYTES];
        got = client_next_physics_report(&a, report, 10000u);
        check(got == 1, "a_received_physics_report");
        if (got == 1) {
            fprintf(g_report, "physics_report tick=%u\n", le32(report + 4u));
            check(client_send(&a, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, 1u, report,
                              sizeof(report)),
                  "a_sent_matching_physics_report");
            report[8] ^= 0xffu;
            check(client_send(&a, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, 1u, report,
                              sizeof(report)),
                  "a_sent_desynced_physics_report");
            check(client_send(&a, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, 1u, report,
                              sizeof(report)),
                  "a_sent_repeated_desynced_physics_report");
            check(client_send(&a, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, 1u, report,
                              sizeof(report) - 1u),
                  "a_sent_short_physics_report");
            u32 correction_tick = 0u;
            size_t correction_bytes = 0u;
            check(client_next_physics_correction(&a, &correction_tick, &correction_bytes,
                                                 10000u) == 1,
                  "a_received_physics_correction");
            fprintf(g_report, "physics_correction tick=%u bytes=%zu\n", correction_tick,
                    correction_bytes);
            check(client_apply_correction("physics_correction", correction_tick,
                                          correction_bytes),
                  "a_applied_physics_correction");
            check(!client_receives_correction_before(&a2, correction_tick, 10000u),
                  "a2_never_receives_correction");
            client_delta_correction_exchange(&a, correction_bytes);
            client_release_world();
        }
        client_clock_probe_exchange(&a);
        client_close(&a2);
        /* Wait for a frame built well after the hostile sends: the outbox
         * may already hold the next few frames, and closing with those
         * hostile bytes still unread by the server would let the RST from
         * close() drop them. */
        bool advanced = false;
        u64 deadline = now_ms() + 10000u;
        while (!advanced && now_ms() < deadline) {
            if (client_next_snapshot(&a, &later, 2000u) != 1) break;
            advanced = later.frame_id >= first.frame_id + 60u &&
                       later.level_generation == first.level_generation &&
                       snapshot_shape_ok(&later) && later.entities[0].x != 9999.0f;
        }
        check(advanced, "a_session_survives_and_frames_advance");
    }
    client_close(&a);
}

/* B: TLS but no AUTH. A snapshot from it is phase-rejected, and it must
 * never receive one. */
static void scenario_unauthenticated(void) {
    NetClient b;
    CoreAppSnapshot snapshot, probe;
    memset(&snapshot, 0, sizeof(snapshot));
    check(client_open(&b), "b_tls_challenge");
    core_app_snapshot_build(&snapshot, 1u, 1u, core_app_snapshot_schema_hash(), NULL, 0u);
    check(send_snapshot(&b, &snapshot, 0u), "b_sent_unauthenticated_snapshot");
    /* 0 means the probe timed out with the connection still open; a closed
     * connection (-1) would also hide a snapshot, so it does not count. */
    check(client_next_snapshot(&b, &probe, 1500u) == 0, "b_never_receives_snapshot_and_stays_open");
    client_close(&b);
}

/* C: an unregistered message id closes the connection. */
static void scenario_unknown_id(void) {
    NetClient c;
    check(client_open(&c), "c_tls_challenge");
    check(client_send_raw_id(&c, 0x7777u), "c_sent_unknown_id");
    check(client_closed_without_snapshot(&c, 5000u), "c_closed_after_unknown_id");
    client_close(&c);
}

/* D: AUTH with the wrong key closes the connection without a snapshot. */
static void scenario_wrong_psk(void) {
    NetClient d;
    u8 wrong[32];
    memcpy(wrong, g_psk, sizeof(wrong));
    wrong[0] ^= 0xffu;
    check(client_open(&d), "d_tls_challenge");
    check(client_auth(&d, wrong), "d_sent_wrong_auth");
    check(client_closed_without_snapshot(&d, 5000u), "d_closed_after_wrong_psk");
    client_close(&d);
}

/* E: TLS but no AUTH and no traffic. The server closes it once the
 * authentication deadline passes. */
static void scenario_auth_deadline(void) {
    NetClient e;
    check(client_open(&e), "e_tls_challenge");
    check(client_closed_without_snapshot(&e, 10000u), "e_closed_after_auth_deadline");
    client_close(&e);
}

/* F: a second authenticated peer at the end. Receiving a snapshot proves
 * the server was still running, so the closures in C, D and E were
 * decisions of a live server and not its shutdown. */
static void scenario_alive_at_end(void) {
    NetClient f;
    CoreAppSnapshot snapshot;
    check(client_open(&f), "f_tls_challenge");
    check(client_auth(&f, g_psk), "f_auth_sent");
    check(client_next_snapshot(&f, &snapshot, 5000u) == 1, "f_server_alive_at_end");
    check_welcome(&f, "f");
    client_close(&f);
}

/* G: TLS, then a pause of about one second, then AUTH. The deadline is
 * measured in wall-clock time, so a server that ticks every millisecond
 * must still accept a peer that authenticates within it. */
static void scenario_late_auth(void) {
    NetClient g;
    CoreAppSnapshot snapshot;
    struct timespec pause = {1, 0};
    check(client_open(&g), "g_tls_challenge");
    nanosleep(&pause, NULL);
    check(client_auth(&g, g_psk), "g_auth_sent_after_pause");
    check(client_next_snapshot(&g, &snapshot, 5000u) == 1, "g_receives_snapshot_after_late_auth");
    check_welcome(&g, "g");
    client_close(&g);
}

/* S: one connection, one session, nothing else. With --trace this produces
 * a document naming exactly one session, which is what trace_merge's
 * self-naming path expects (design 2026-11-20-single-session-peer). */
static void scenario_single(void) {
    NetClient s;
    CoreAppSnapshot snapshot;
    check(client_open(&s), "s_tls_challenge");
    check(client_auth(&s, g_psk), "s_auth_sent");
    check(client_next_snapshot(&s, &snapshot, 15000u) == 1, "s_received_snapshot");
    check_welcome(&s, "s");
    /* the server traces an offset only after enough accepted samples, so
     * answer its probes until it has them */
    check(client_answer_server_probes(&s, 4u, 4u, 20000u), "s_answered_server_probes");
    fprintf(g_report, "single probes_answered=%u\n", g_server_probes_answered);
    client_close(&s);
}

/* V: authenticates, then decodes the server's voice messages through a
 * real BreakVoiceReceiver. Every message must be version 1, BRV2 mono
 * 48 kHz with 480 samples at the exact ADPCM size, in consecutive
 * sequence. */
#define NET_CLIENT_VOICE_FRAMES 30u
#define NET_CLIENT_VOICE_BACK_FRAMES 20u

/* 20 consecutive BRV2 frames (sequences first..first+19) of a 0.25 square
 * tone, then a duplicate of the last one and one frame that claims 16 kHz. */
static void tone_frame_init(BreakVoiceFrame *frame) {
    memset(frame, 0, sizeof(*frame));
    frame->sample_rate = 48000u;
    frame->channels = 1u;
    frame->sample_count = BREAK_VOICE_MAX_SAMPLES;
    for (u32 i = 0u; i < BREAK_VOICE_MAX_SAMPLES; ++i) {
        frame->samples[i] = (i / 24u) % 2u == 0u ? (i16)8191 : (i16)-8191;
    }
}

static bool client_send_tone_burst(NetClient *c, u32 first) {
    BreakVoiceFrame back;
    u8 wire[BREAK_VOICE_MAX_DATAGRAM_SIZE];
    u32 wire_size = 0u;
    bool sent = true;
    tone_frame_init(&back);
    for (u32 i = 0u; i < NET_CLIENT_VOICE_BACK_FRAMES && sent; ++i) {
        back.sequence = first + i;
        sent = break_voice_encode_adpcm(&back, wire, sizeof(wire), &wire_size) ==
                   BREAK_RUNTIME_OK &&
               client_send(c, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u, wire, wire_size);
    }
    sent = sent && client_send(c, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u, wire, wire_size);
    wire[8] = 0x80u;
    wire[9] = 0x3eu;
    wire[10] = 0u;
    wire[11] = 0u;
    return sent && client_send(c, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u, wire, wire_size);
}

/* Relay messages one peer received, decoded through its own receiver. */
typedef struct RelayTally {
    BreakVoiceReceiver *receiver;
    u64 expected_source;
    u32 received;
    u32 foreign;
    u32 gaps;
    u32 malformed;
    u32 played;
    u32 next;
    u32 peak;
} RelayTally;

static void relay_tally_add(RelayTally *tally, const BreakNetEnvelope *env) {
    u64 source = 0u;
    const u8 *bytes = NULL;
    size_t size = 0u;
    tally->received++;
    if (env->protocol_version != 1u ||
        core_app_voice_relay_decode((const u8 *)env->payload, env->payload_size, &source,
                                    &bytes, &size) != CORE_APP_SNAPSHOT_OK ||
        size != BREAK_VOICE_ADPCM_SIZE(1u, BREAK_VOICE_MAX_SAMPLES) ||
        memcmp(bytes, "BRV2", 4u) != 0 || le32(bytes + 8u) != 48000u) {
        tally->malformed++;
        return;
    }
    if (source != tally->expected_source) tally->foreign++;
    u32 sequence = le32(bytes + 4u);
    if (sequence != tally->next) tally->gaps++;
    tally->next = sequence + 1u;
    const u64 virtual_ms = (u64)sequence * 10u;
    if (!tally->receiver ||
        break_voice_receiver_push(tally->receiver, bytes, (u32)size) != BREAK_RUNTIME_OK ||
        break_voice_receiver_pump(tally->receiver, 8u, virtual_ms) != BREAK_RUNTIME_OK) {
        tally->malformed++;
        return;
    }
    for (;;) {
        BreakVoicePlayback playback;
        bool ready = false;
        if (break_voice_receiver_pop(tally->receiver, virtual_ms, &playback, &ready) !=
                BREAK_RUNTIME_OK ||
            !ready) {
            break;
        }
        if (playback.concealed) continue;
        tally->played++;
        for (u32 i = 0u; i < playback.sample_count; ++i) {
            i32 sample = playback.samples[i];
            u32 magnitude = (u32)(sample < 0 ? -sample : sample);
            if (magnitude > tally->peak) tally->peak = magnitude;
        }
    }
}

/* Sends a clock probe and reads until its reply, adding every relay
 * message on the way to the tally. The server applies one session's
 * messages in order and sends relays before clock replies, so the reply
 * follows everything this peer sent and every relay queued before it. */
static bool client_barrier(NetClient *c, RelayTally *tally, u32 timeout_ms) {
    CoreAppClockProbe probe = {CORE_APP_CLOCK_PROBE_REQUEST, 0u, 0u, 0u};
    probe.t0 = now_us();
    if (!send_clock_probe(c, &probe, CORE_APP_CLOCK_PROBE_BYTES)) return false;
    u64 deadline = now_ms() + timeout_ms;
    for (;;) {
        u64 now = now_ms();
        if (now >= deadline) return false;
        BreakNetEnvelope env;
        CoreAppClockProbe reply;
        if (client_recv(c, &env, (u32)(deadline - now)) != 1) return false;
        if (env.message_id == CORE_APP_VOICE_RELAY_MESSAGE_ID) {
            relay_tally_add(tally, &env);
            continue;
        }
        if (env.message_id == CORE_APP_CLOCK_PROBE_MESSAGE_ID &&
            core_app_clock_probe_decode((const u8 *)env.payload, env.payload_size, &reply) ==
                CORE_APP_SNAPSHOT_OK &&
            reply.kind == CORE_APP_CLOCK_PROBE_REPLY && reply.t0 == probe.t0) {
            return true;
        }
    }
    return false;
}

static BreakVoiceReceiver *relay_receiver_create(void) {
    BreakVoiceReceiver *receiver = NULL;
    BreakVoiceStreamConfig config;
    memset(&config, 0, sizeof(config));
    config.sample_rate = 48000u;
    config.channels = 1u;
    config.sample_count = BREAK_VOICE_MAX_SAMPLES;
    config.jitter_capacity = 8u;
    config.queue_capacity = 8u;
    return break_voice_receiver_create(NULL, &config, &receiver) == BREAK_RUNTIME_OK ? receiver
                                                                                    : NULL;
}

/* R: two peers. A sends the tone burst; with --voice-relay the server must
 * forward the 20 frames it accepted to B, tagged with A's session, and
 * none back to A. B also sends a relay message to the server, which has no
 * handler for it and must keep B connected. The driver checks the counts
 * against the server's mode. */
static void scenario_voice_relay(void) {
    NetClient a;
    NetClient b;
    CoreAppSnapshot snapshot;
    RelayTally at_a;
    RelayTally at_b;
    memset(&at_a, 0, sizeof(at_a));
    memset(&at_b, 0, sizeof(at_b));
    at_a.receiver = relay_receiver_create();
    at_b.receiver = relay_receiver_create();
    check(at_a.receiver && at_b.receiver, "r_receivers_created");
    check(client_open(&a), "ra_tls_challenge");
    check(client_auth(&a, g_psk), "ra_auth_sent");
    check(client_next_snapshot(&a, &snapshot, 10000u) == 1, "ra_authenticated");
    check_welcome(&a, "ra");
    check(client_open(&b), "rb_tls_challenge");
    check(client_auth(&b, g_psk), "rb_auth_sent");
    check(client_next_snapshot(&b, &snapshot, 10000u) == 1, "rb_authenticated");
    check_welcome(&b, "rb");
    check(a.session_id != b.session_id, "rb_session_differs_from_ra");
    at_a.expected_source = a.session_id;
    at_b.expected_source = a.session_id;
    check(client_send_tone_burst(&a, 0u), "ra_sent_voice_to_server");
    check(client_barrier(&a, &at_a, 10000u), "ra_server_handled_voice");
    {
        static const u8 frame[4] = {'B', 'R', 'V', '2'};
        u8 wire[CORE_APP_VOICE_RELAY_MAX_BYTES];
        size_t size = 0u;
        check(core_app_voice_relay_encode(b.session_id ? b.session_id : 1u, frame,
                                          sizeof(frame), wire, sizeof(wire), &size) ==
                      CORE_APP_SNAPSHOT_OK &&
                  client_send(&b, CORE_APP_VOICE_RELAY_MESSAGE_ID, 1u, wire, size),
              "rb_sent_relay_to_server");
    }
    check(client_barrier(&b, &at_b, 10000u), "rb_session_survives_relay_to_server");
    check(at_a.received == 0u, "ra_never_receives_own_voice");
    fprintf(g_report,
            "voice_relay received=%u foreign=%u gaps=%u malformed=%u played=%u peak=%u"
            " echoed=%u\n",
            at_b.received, at_b.foreign, at_b.gaps, at_b.malformed, at_b.played, at_b.peak,
            at_a.received);
    client_close(&b);
    client_close(&a);
    if (at_a.receiver) break_voice_receiver_destroy(at_a.receiver);
    if (at_b.receiver) break_voice_receiver_destroy(at_b.receiver);
}

static bool client_send_mute(NetClient *c, u64 target, bool muted) {
    u8 wire[CORE_APP_VOICE_MUTE_BYTES];
    size_t size = 0u;
    return core_app_voice_mute_encode(target, muted, wire, sizeof(wire), &size) ==
               CORE_APP_SNAPSHOT_OK &&
           client_send(c, CORE_APP_VOICE_MUTE_MESSAGE_ID, 1u, wire, size);
}

/* M: two peers on a --voice-relay server. B sends a malformed mute, then
 * mutes A twice; A's first burst (sequences 0..19) must not reach B. One
 * unmute clears A (the repeated mute was not stored twice), B then mutes
 * 17 unknown ids (the last is rejected: the list holds 16), and A's
 * second burst (20..39) must reach B in full. */
static void scenario_voice_mute(void) {
    NetClient a;
    NetClient b;
    CoreAppSnapshot snapshot;
    RelayTally at_a;
    RelayTally muted;
    RelayTally unmuted;
    memset(&at_a, 0, sizeof(at_a));
    memset(&muted, 0, sizeof(muted));
    memset(&unmuted, 0, sizeof(unmuted));
    at_a.receiver = relay_receiver_create();
    muted.receiver = relay_receiver_create();
    unmuted.receiver = relay_receiver_create();
    check(at_a.receiver && muted.receiver && unmuted.receiver, "m_receivers_created");
    check(client_open(&a), "ma_tls_challenge");
    check(client_auth(&a, g_psk), "ma_auth_sent");
    check(client_next_snapshot(&a, &snapshot, 10000u) == 1, "ma_authenticated");
    check_welcome(&a, "ma");
    check(client_open(&b), "mb_tls_challenge");
    check(client_auth(&b, g_psk), "mb_auth_sent");
    check(client_next_snapshot(&b, &snapshot, 10000u) == 1, "mb_authenticated");
    check_welcome(&b, "mb");
    at_a.expected_source = a.session_id;
    muted.expected_source = a.session_id;
    unmuted.expected_source = a.session_id;
    unmuted.next = NET_CLIENT_VOICE_BACK_FRAMES;
    {
        u8 wire[CORE_APP_VOICE_MUTE_BYTES];
        size_t size = 0u;
        bool built = core_app_voice_mute_encode(a.session_id ? a.session_id : 1u, true, wire,
                                                sizeof(wire), &size) == CORE_APP_SNAPSHOT_OK;
        wire[4] = 0x03u;
        check(built && client_send(&b, CORE_APP_VOICE_MUTE_MESSAGE_ID, 1u, wire, size),
              "mb_sent_malformed_mute");
    }
    check(client_send_mute(&b, a.session_id, true), "mb_sent_mute");
    check(client_send_mute(&b, a.session_id, true), "mb_sent_repeated_mute");
    check(client_barrier(&b, &muted, 10000u), "mb_server_applied_mute");
    check(client_send_tone_burst(&a, 0u), "ma_sent_first_burst");
    check(client_barrier(&a, &at_a, 10000u), "ma_server_handled_first_burst");
    check(client_barrier(&b, &muted, 10000u), "mb_barrier_after_first_burst");
    check(client_send_mute(&b, a.session_id, false), "mb_sent_unmute");
    {
        /* Ids no peer holds fill the 16-entry list; the 17th is rejected.
         * A is no longer in the list, so its second burst still reaches B. */
        bool sent = true;
        for (u64 i = 0u; i < 17u && sent; ++i) {
            sent = client_send_mute(&b, 1000000u + i, true);
        }
        check(sent, "mb_sent_mutes_past_capacity");
    }
    check(client_barrier(&b, &unmuted, 10000u), "mb_server_applied_unmute");
    check(client_send_tone_burst(&a, NET_CLIENT_VOICE_BACK_FRAMES), "ma_sent_second_burst");
    check(client_barrier(&a, &at_a, 10000u), "ma_server_handled_second_burst");
    check(client_barrier(&b, &unmuted, 10000u), "mb_barrier_after_second_burst");
    check(at_a.received == 0u, "ma_never_receives_own_voice");
    fprintf(g_report, "voice_mute muted_received=%u\n", muted.received);
    fprintf(g_report,
            "voice_unmute received=%u foreign=%u gaps=%u malformed=%u played=%u peak=%u"
            " first=%u echoed=%u\n",
            unmuted.received, unmuted.foreign, unmuted.gaps, unmuted.malformed,
            unmuted.played, unmuted.peak, unmuted.next - unmuted.received, at_a.received);
    client_close(&b);
    client_close(&a);
    if (at_a.receiver) break_voice_receiver_destroy(at_a.receiver);
    if (muted.receiver) break_voice_receiver_destroy(muted.receiver);
    if (unmuted.receiver) break_voice_receiver_destroy(unmuted.receiver);
}

/* F: two peers on a --voice-relay server. A sends 200 consecutive frames
 * as fast as TLS allows, far above the server's voice rate limit. The
 * session must stay open, and B must receive exactly the frames the
 * server relayed (the driver compares the counts with network_stats). */
#define NET_CLIENT_VOICE_FLOOD_FRAMES 200u
static void scenario_voice_flood(void) {
    NetClient a;
    NetClient b;
    CoreAppSnapshot snapshot;
    RelayTally at_a;
    RelayTally at_b;
    memset(&at_a, 0, sizeof(at_a));
    memset(&at_b, 0, sizeof(at_b));
    at_a.receiver = relay_receiver_create();
    at_b.receiver = relay_receiver_create();
    check(at_a.receiver && at_b.receiver, "f_receivers_created");
    check(client_open(&a), "fa_tls_challenge");
    check(client_auth(&a, g_psk), "fa_auth_sent");
    check(client_next_snapshot(&a, &snapshot, 10000u) == 1, "fa_authenticated");
    check_welcome(&a, "fa");
    check(client_open(&b), "fb_tls_challenge");
    check(client_auth(&b, g_psk), "fb_auth_sent");
    check(client_next_snapshot(&b, &snapshot, 10000u) == 1, "fb_authenticated");
    check_welcome(&b, "fb");
    at_a.expected_source = a.session_id;
    at_b.expected_source = a.session_id;
    {
        BreakVoiceFrame frame;
        u8 wire[BREAK_VOICE_MAX_DATAGRAM_SIZE];
        u32 wire_size = 0u;
        bool sent = true;
        tone_frame_init(&frame);
        for (u32 i = 0u; i < NET_CLIENT_VOICE_FLOOD_FRAMES && sent; ++i) {
            frame.sequence = i;
            sent = break_voice_encode_adpcm(&frame, wire, sizeof(wire), &wire_size) ==
                       BREAK_RUNTIME_OK &&
                   client_send(&a, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u, wire, wire_size);
        }
        check(sent, "fa_sent_voice_flood");
    }
    check(client_barrier(&a, &at_a, 15000u), "fa_session_survives_flood");
    check(client_barrier(&b, &at_b, 15000u), "fb_barrier_after_flood");
    check(at_a.received == 0u, "fa_never_receives_own_voice");
    fprintf(g_report, "voice_flood relayed_received=%u foreign=%u malformed=%u echoed=%u\n",
            at_b.received, at_b.foreign, at_b.malformed, at_a.received);
    client_close(&b);
    client_close(&a);
    if (at_a.receiver) break_voice_receiver_destroy(at_a.receiver);
    if (at_b.receiver) break_voice_receiver_destroy(at_b.receiver);
}

static void scenario_voice(void) {
    NetClient v;
    CoreAppSnapshot snapshot;
    BreakVoiceReceiver *receiver = NULL;
    BreakVoiceStreamConfig config;
    memset(&config, 0, sizeof(config));
    config.sample_rate = 48000u;
    config.channels = 1u;
    config.sample_count = BREAK_VOICE_MAX_SAMPLES;
    config.jitter_delay_ms = 0u;
    config.jitter_capacity = 8u;
    config.queue_capacity = 8u;
    check(break_voice_receiver_create(NULL, &config, &receiver) == BREAK_RUNTIME_OK,
          "v_receiver_created");
    check(client_open(&v), "v_tls_challenge");
    check(client_auth(&v, g_psk), "v_auth_sent");
    check(client_next_snapshot(&v, &snapshot, 10000u) == 1, "v_authenticated");
    check_welcome(&v, "v");
    u32 frames = 0u;
    u32 gaps = 0u;
    u32 malformed = 0u;
    u32 played = 0u;
    u32 next = 0u;
    u32 first = 0u;
    u32 peak = 0u;
    u64 deadline = now_ms() + 15000u;
    while (receiver && frames < NET_CLIENT_VOICE_FRAMES && now_ms() < deadline) {
        BreakNetEnvelope env;
        if (client_recv(&v, &env, (u32)(deadline - now_ms()) + 1u) != 1) break;
        if (env.message_id != BREAK_NET_MESSAGE_ID_CORE_VOICE) continue;
        const u8 *bytes = (const u8 *)env.payload;
        if (env.protocol_version != 1u ||
            env.payload_size != BREAK_VOICE_ADPCM_SIZE(1u, BREAK_VOICE_MAX_SAMPLES) ||
            memcmp(bytes, "BRV2", 4u) != 0 || le32(bytes + 8u) != 48000u ||
            bytes[12] != 1u || bytes[13] != 0u ||
            (u32)bytes[14] + ((u32)bytes[15] << 8u) != BREAK_VOICE_MAX_SAMPLES) {
            malformed++;
            continue;
        }
        u32 sequence = le32(bytes + 4u);
        if (frames == 0u) first = sequence;
        if (frames > 0u && sequence != next) gaps++;
        next = sequence + 1u;
        /* A virtual playout clock driven by the sequence: 10 ms per frame
         * since the first one. Network jitter cannot make the jitter buffer
         * conceal, and a frame the server skipped is concealed once while
         * the frame after it still plays. */
        const u64 virtual_ms = (u64)(sequence - first) * 10u;
        frames++;
        if (break_voice_receiver_push(receiver, bytes, (u32)env.payload_size) !=
                BREAK_RUNTIME_OK ||
            break_voice_receiver_pump(receiver, 8u, virtual_ms) != BREAK_RUNTIME_OK) {
            malformed++;
            continue;
        }
        for (;;) {
            BreakVoicePlayback playback;
            bool ready = false;
            if (break_voice_receiver_pop(receiver, virtual_ms, &playback, &ready) !=
                    BREAK_RUNTIME_OK ||
                !ready) {
                break;
            }
            if (playback.concealed) continue;
            played++;
            for (u32 i = 0u; i < playback.sample_count; ++i) {
                i32 sample = playback.samples[i];
                u32 magnitude = (u32)(sample < 0 ? -sample : sample);
                if (magnitude > peak) peak = magnitude;
            }
        }
    }
    check(frames == NET_CLIENT_VOICE_FRAMES, "v_received_voice_frames");
    check(malformed == 0u, "v_voice_frames_well_formed");
    check(played == frames, "v_voice_frames_decoded");
    /* The other direction: a burst of 20 consecutive BRV2 frames of a 0.25
     * square tone, then a duplicate of the last one and one frame that
     * claims 16 kHz. The server buffers them per session with a 40 ms
     * playout delay, so most of the burst is still buffered when this peer
     * closes and plays only through the tail flush. The last two count as
     * dropped and the session stays open. */
    {
        check(client_send_tone_burst(&v, 0u), "v_sent_voice_to_server");
        /* Nothing acknowledges voice, but the server applies one session's
         * messages in order: a reply to a clock probe sent after the voice
         * proves every voice message was handled before this peer closes. */
        CoreAppClockProbe probe = {CORE_APP_CLOCK_PROBE_REQUEST, 0u, 0u, 0u};
        CoreAppClockProbe reply;
        u64 t3 = 0u;
        probe.t0 = now_us();
        check(send_clock_probe(&v, &probe, CORE_APP_CLOCK_PROBE_BYTES) &&
                  client_next_clock_reply(&v, probe.t0, &reply, &t3, 10000u) == 1,
              "v_server_handled_voice_before_close");
        /* Close at once: most of the burst must still be buffered, so only
         * the tail flush can play it. The reply already shows the session
         * survived the voice. */
    }
    fprintf(g_report, "voice frames=%u gaps=%u malformed=%u played=%u peak=%u\n", frames, gaps,
            malformed, played, peak);
    client_close(&v);
    if (receiver) break_voice_receiver_destroy(receiver);
}

static bool client_redeem(NetClient *c, const u8 code[16], u8 result[41]) {
    BreakNetEnvelope env;
    u64 deadline;
    if (!client_send(c, BREAK_NET_MESSAGE_ID_ENROLL, 1u, code, 16u)) return false;
    deadline = now_ms() + 10000u;
    while (now_ms() < deadline) {
        int got = client_recv(c, &env, (u32)(deadline - now_ms()) + 1u);
        if (got != 1) return false;
        if (env.message_id != BREAK_NET_MESSAGE_ID_ENROLL_RESULT) continue;
        if (env.protocol_version != 1u || env.payload_size != 41u) return false;
        memcpy(result, env.payload, 41u);
        return true;
    }
    return false;
}

static bool enroll_state_write(const char *path, const u8 key_id[8], const u8 psk[32]) {
    static const char hex[] = "0123456789abcdef";
    FILE *file;
    bool ok = true;
    if (!path) return false;
    file = fopen(path, "wb");
    if (!file) return false;
    for (u32 i = 0u; i < 8u; ++i) {
        ok = ok && fputc(hex[key_id[i] >> 4], file) != EOF &&
             fputc(hex[key_id[i] & 0x0fu], file) != EOF;
    }
    ok = ok && fputc(' ', file) != EOF;
    for (u32 i = 0u; i < 32u; ++i) {
        ok = ok && fputc(hex[psk[i] >> 4], file) != EOF &&
             fputc(hex[psk[i] & 0x0fu], file) != EOF;
    }
    ok = ok && fputc('\n', file) != EOF;
    return fclose(file) == 0 && ok;
}

static bool enroll_state_read(const char *path, u8 key_id[8], u8 psk[32]) {
    char line[83];
    FILE *file = path ? fopen(path, "rb") : NULL;
    bool ok;
    if (!file) return false;
    ok = fread(line, 1u, 82u, file) == 82u && line[16] == ' ' && line[81] == '\n' &&
         fgetc(file) == EOF;
    fclose(file);
    if (!ok) return false;
    line[16] = '\0';
    line[81] = '\0';
    return decode_hex(line, key_id, 8u) && decode_hex(line + 17, psk, 32u);
}

static void scenario_enroll(void) {
    NetClient enrollee, device, again;
    CoreAppSnapshot snapshot;
    u8 code[16] = {0};
    u8 issued[41] = {0};
    u8 reused[41] = {0};
    const char *state_path = getenv("CORE_APP_TEST_ENROLL_STATE");
    bool ok, issued_valid = false;
    memset(&enrollee, 0, sizeof(enrollee));
    memset(&device, 0, sizeof(device));
    memset(&again, 0, sizeof(again));
    enrollee.fd = -1;
    device.fd = -1;
    again.fd = -1;
    ok = decode_hex(getenv("CORE_APP_TEST_ENROLL_CODE"), code, sizeof(code));
    check(ok, "enroll_code_from_environment");
    if (ok) ok = client_open(&enrollee);
    check(ok, "enroll_tls_challenge");
    if (ok) ok = client_redeem(&enrollee, code, issued);
    check(ok, "enroll_result_received");
    if (ok) {
        check(issued[0] == 0u, "enroll_result_success");
        ok = issued[0] == 0u;
        issued_valid = ok;
    }
    if (ok) {
        check(client_closed_without_snapshot(&enrollee, 5000u), "enroll_connection_closed");
        ok = enroll_state_write(state_path, issued + 1u, issued + 9u);
        check(ok, "enroll_test_credential_saved");
    }
    client_close(&enrollee);
    if (ok) ok = client_open(&device);
    check(ok, "issued_key_tls_challenge");
    if (ok) ok = client_auth_with_key(&device, issued + 1u, issued + 9u);
    check(ok, "issued_key_auth_sent");
    if (ok) ok = client_next_snapshot(&device, &snapshot, 15000u) == 1;
    check(ok, "issued_key_authenticated");
    if (ok) check_welcome(&device, "enrolled");
    client_close(&device);
    if (ok) ok = client_open(&again);
    check(ok, "enroll_reuse_tls_challenge");
    if (ok) ok = client_redeem(&again, code, reused);
    check(ok, "enroll_reuse_result_received");
    if (ok) {
        bool rejected = reused[0] == 1u;
        for (u32 i = 1u; i < sizeof(reused); ++i) rejected = rejected && reused[i] == 0u;
        check(rejected, "enroll_code_cannot_be_reused");
        check(client_closed_without_snapshot(&again, 5000u), "enroll_reuse_connection_closed");
    }
    client_close(&again);
    if (issued_valid) {
        fprintf(g_report, "enroll key_id=");
        for (u32 i = 0u; i < 8u; ++i) fprintf(g_report, "%02x", issued[1u + i]);
        fprintf(g_report, "\n");
    }
}

static void scenario_issued_auth(void) {
    NetClient device;
    CoreAppSnapshot snapshot;
    u8 key_id[8] = {0};
    u8 psk[32] = {0};
    bool ok;
    memset(&device, 0, sizeof(device));
    device.fd = -1;
    ok = enroll_state_read(getenv("CORE_APP_TEST_ENROLL_STATE"), key_id, psk);
    check(ok, "issued_test_credential_loaded");
    if (ok) ok = client_open(&device);
    check(ok, "restart_issued_key_tls_challenge");
    if (ok) ok = client_auth_with_key(&device, key_id, psk);
    check(ok, "restart_issued_key_auth_sent");
    if (ok) ok = client_next_snapshot(&device, &snapshot, 15000u) == 1;
    check(ok, "restart_issued_key_authenticated");
    if (ok) check_welcome(&device, "restart");
    client_close(&device);
}


#define NET_CLIENT_LEVEL_USER_INPUTS 8u
#define NET_CLIENT_LEVEL_USER_PACKETS 60u

/* Components 13 (x) and 16 (flags) of one prediction slot, the level user
 * state the server publishes with --level-users. */
static bool level_user_read_slot(const WorldPeer *peer, u32 slot, f32 *out_x, u32 *out_flags) {
    const Entity entity = {3u + slot, 1u};
    const f32 *x = (const f32 *)world_get_component(peer->world, entity, 13u);
    const u32 *flags = (const u32 *)world_get_component(peer->world, entity, 16u);
    if (!x || !flags) return false;
    *out_x = *x;
    *out_flags = *flags;
    return true;
}

static bool world_slot_find_own(const WorldPeer *peer, const u8 key_id[8], u32 *out_slot);

static void scenario_world_level_users(void) {
    NetClient a;
    WorldPeer peer;
    CoreAppSnapshot snapshot;
    WorldAttempt full;
    WorldAttempt last;
    WorldPredictionSlots slots;
    PredictionContextPeer context;
    u32 own_slot = 0u;
    u32 packets = 0u;
    f32 join_x = 0.0f;
    f32 last_x = 0.0f;
    u32 last_flags = 0u;
    bool live_seen = false;
    bool moved = false;
    bool ok;
    memset(&a, 0, sizeof(a));
    memset(&peer, 0, sizeof(peer));
    memset(&full, 0, sizeof(full));
    memset(&slots, 0, sizeof(slots));
    a.fd = -1;
    ok = prediction_context_peer_init(&context);
    check(ok, "level_users_character_context");
    if (ok) ok = client_open(&a);
    check(ok, "level_users_tls_challenge");
    if (ok) ok = client_auth(&a, g_psk);
    check(ok, "level_users_auth_sent");
    if (ok) ok = client_next_snapshot(&a, &snapshot, 15000u) == 1;
    check(ok, "level_users_received_snapshot");
    if (ok) ok = world_peer_init_ex(&peer, snapshot.level_generation, true, true, false);
    check(ok, "level_users_local_session_with_level_user_schema");
    if (ok) {
        ok = world_receive_attempt(&a, &peer, &full) && full.kind == BREAK_WORLD_DELTA_WIRE_FULL;
        check(ok, "level_users_received_server_full");
    }
    if (ok) {
        world_prediction_read_slots(&peer, &slots);
        check(slots.complete && slots.occupied == 1u, "level_users_full_has_one_open_slot");
    }
    if (ok) ok = prediction_context_wait_for(&context, &a, 1u, 1u, 1u);
    if (ok) ok = world_slot_find_own(&peer, k_key_id, &own_slot);
    check(ok, "level_users_character_slot_identity");
    if (ok) ok = character_prediction_begin(&context, own_slot, false) &&
                 character_prediction_wait_snapshot(&context, &a, 10000u);
    check(ok, "level_users_accept_real_birth_baseline");
    for (u32 tick = 1u; ok && tick <= NET_CLIENT_LEVEL_USER_INPUTS; ++tick) {
        u8 in[CORE_APP_PREDICTION_INPUT_BYTES];
        world_prediction_input(in, 8, 0);
        ok = character_prediction_apply(&context, tick, in);
    }
    if (ok) ok = prediction_send_batch(&a, context.predictor);
    check(ok, "level_users_inputs_sent");
    last = full;
    while (ok && !moved && packets < NET_CLIENT_LEVEL_USER_PACKETS) {
        WorldAttempt attempt;
        f32 x = 0.0f;
        u32 flags = 0u;
        ok = world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last) &&
             world_receive_attempt(&a, &peer, &attempt);
        if (!ok) break;
        packets++;
        last = attempt;
        world_prediction_read_slots(&peer, &slots);
        if (!slots.complete || slots.occupied != 1u) continue;
        if (!level_user_read_slot(&peer, slots.occupied_slot, &x, &flags)) continue;
        last_x = x;
        last_flags = flags;
        if ((flags & CORE_APP_LEVEL_USER_LIVE) == 0u) continue;
        if (!live_seen) {
            live_seen = true;
            join_x = x;
        } else if (x != join_x) {
            moved = true;
        }
    }
    if (ok) {
        ok = character_prediction_wait_converged(&context, &a, NET_CLIENT_LEVEL_USER_INPUTS,
                                                 10000u);
    }
    check(ok && break_prediction_pending_count(context.predictor) == 0u &&
              context.character.inputs == NET_CLIENT_LEVEL_USER_INPUTS &&
              context.character.converged && context.character.protocol_errors == 0u,
          "level_users_server_confirmed_all_inputs");
    check(ok, "level_users_acked_and_rebuilt_world_packets");
    check(live_seen, "level_user_state_is_published_live");
    check(moved, "level_user_character_moved_with_the_inputs");
    check((last_flags & CORE_APP_LEVEL_USER_GROUNDED) != 0u, "level_user_character_is_grounded");
    check_welcome(&a, "levelusers");
    fprintf(g_report,
            "world_level_users packets=%u full=%llu delta=%llu live=%u grounded=%u moved=%u"
            " join_x=%.6f x=%.6f inputs=%u\n",
            packets, (unsigned long long)peer.full_attempts,
            (unsigned long long)peer.delta_attempts, live_seen ? 1u : 0u,
            (last_flags & CORE_APP_LEVEL_USER_GROUNDED) != 0u ? 1u : 0u, moved ? 1u : 0u,
            (double)join_x, (double)last_x, NET_CLIENT_LEVEL_USER_INPUTS);
    fprintf(g_report,
            "level_user_prediction inputs=%llu corrections=%llu replayed=%llu"
            " protocol_errors=%llu converged=%u\n",
            (unsigned long long)context.character.inputs,
            (unsigned long long)context.character.corrections,
            (unsigned long long)context.character.replayed,
            (unsigned long long)context.character.protocol_errors,
            context.character.converged ? 1u : 0u);
    client_close(&a);
    world_peer_dispose(&peer);
    prediction_context_peer_dispose(&context);
}

static bool world_slot_find_own(const WorldPeer *peer, const u8 key_id[8], u32 *out_slot) {
    const u64 wanted = le64(key_id);
    bool found = false;
    *out_slot = 0u;
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const Entity entity = {3u + i, 1u};
        const u32 *flags = (const u32 *)world_get_component(peer->world, entity, 9u);
        const u64 *identity = (const u64 *)world_get_component(peer->world, entity, 10u);
        if (!flags || !identity || (*flags & 1u) == 0u || *identity != wanted) continue;
        if (found) return false;
        found = true;
        *out_slot = i;
    }
    return found;
}

static bool world_slot_publish_report(const char *report_path, const char *suffix, u32 slot,
                                      const u8 key_id[8], u32 packets) {
    char path[512];
    char temporary[520];
    FILE *file;
    bool ok;
    int path_size = snprintf(path, sizeof(path), "%s%s", report_path, suffix);
    int temporary_size = snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    if (path_size <= 0 || (usize)path_size >= sizeof(path) || temporary_size <= 0 ||
        (usize)temporary_size >= sizeof(temporary)) {
        return false;
    }
    file = fopen(temporary, "wb");
    if (!file) return false;
    ok = fprintf(file, "slot=%u identity=", slot) > 0;
    for (u32 i = 0u; i < 8u; ++i) ok = ok && fprintf(file, "%02x", key_id[i]) > 0;
    ok = ok && fprintf(file, " packets=%u\n", packets) > 0;
    if (fclose(file) != 0) ok = false;
    if (ok && rename(temporary, path) != 0) ok = false;
    if (!ok) (void)remove(temporary);
    return ok;
}

static bool world_slot_update_expected(const char *hold_file, u32 *expected_slot) {
    char path[520];
    unsigned value = 0u;
    char extra;
    FILE *file;
    int fields;
    int path_size = snprintf(path, sizeof(path), "%s.slot", hold_file);
    if (path_size <= 0 || (usize)path_size >= sizeof(path)) return false;
    file = fopen(path, "rb");
    if (!file) return errno == ENOENT;
    fields = fscanf(file, " %u %c", &value, &extra);
    if (fclose(file) != 0) return false;
    if (fields != 1 || value >= NET_CLIENT_WORLD_PREDICTION_SLOTS) return false;
    *expected_slot = (u32)value;
    return true;
}

static void scenario_world_slot(u32 expected_slot, const char *hold_file, const char *report_path,
                                const u8 key_id[8]) {
    NetClient a;
    WorldPeer peer;
    CoreAppSnapshot snapshot;
    WorldAttempt last;
    u32 actual_slot = 0u;
    u32 initial_slot = NET_CLIENT_WORLD_PREDICTION_SLOTS;
    u32 packets = 0u;
    bool ok;
    bool done = false;
    bool released = false;
    u64 migration_deadline;
    u64 hold_deadline;
    char progress_path[520];
    int progress_path_size;
    memset(&a, 0, sizeof(a));
    memset(&peer, 0, sizeof(peer));
    memset(&last, 0, sizeof(last));
    a.fd = -1;
    ok = client_open(&a);
    check(ok, "world_slot_tls_challenge");
    if (ok) ok = client_auth_with_key(&a, key_id, g_psk);
    check(ok, "world_slot_auth_sent");
    if (ok) ok = client_next_snapshot(&a, &snapshot, 15000u) == 1;
    check(ok, "world_slot_received_snapshot");
    if (ok) check_welcome(&a, "worldslot");
    if (ok) ok = world_peer_init(&peer, snapshot.level_generation, true);
    check(ok, "world_slot_local_session_with_slot_schema");
    if (ok) {
        ok = world_receive_attempt(&a, &peer, &last) && last.kind == BREAK_WORLD_DELTA_WIRE_FULL;
        check(ok, "world_slot_received_server_full");
    }
    if (ok) {
        packets = 1u;
        ok = world_slot_find_own(&peer, key_id, &actual_slot);
        check(ok, "world_slot_initial_identity_unique_and_occupied");
    }
    if (ok) {
        initial_slot = actual_slot;
        ok = world_slot_publish_report(report_path, ".initial", initial_slot, key_id, packets);
        check(ok, "world_slot_initial_report_published");
    }
    if (ok) {
        ok = world_slot_publish_report(report_path, ".progress", actual_slot, key_id, packets);
        check(ok, "world_slot_progress_report_published");
    }
    if (ok && expected_slot == NET_CLIENT_WORLD_PREDICTION_SLOTS) {
        ok = world_slot_update_expected(hold_file, &expected_slot);
    }
    done = ok && actual_slot == expected_slot;
    migration_deadline = now_ms() + 15000u;
    while (ok && !done && now_ms() < migration_deadline) {
        WorldAttempt attempt;
        bool found;
        u32 observed_slot;
        if (expected_slot == NET_CLIENT_WORLD_PREDICTION_SLOTS) {
            ok = world_slot_update_expected(hold_file, &expected_slot);
            if (!ok) break;
        }
        ok = world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last) &&
             world_receive_attempt(&a, &peer, &attempt);
        if (!ok) break;
        packets++;
        last = attempt;
        found = world_slot_find_own(&peer, key_id, &actual_slot);
        observed_slot = found ? actual_slot : NET_CLIENT_WORLD_PREDICTION_SLOTS;
        ok = world_slot_publish_report(report_path, ".progress", observed_slot, key_id, packets);
        check(ok, "world_slot_progress_report_published");
        if (!ok) break;
        done = found && actual_slot == expected_slot;
    }
    check(ok, "world_slot_packet_progress");
    check(done, "world_slot_reached_expected_identity_slot");
    if (done) {
        ok = world_slot_publish_report(report_path, ".ready", actual_slot, key_id, packets);
        check(ok, "world_slot_ready_report_published");
    }
    progress_path_size = snprintf(progress_path, sizeof(progress_path), "%s.progress", hold_file);
    if (progress_path_size <= 0 || (usize)progress_path_size >= sizeof(progress_path)) ok = false;
    if (done && ok) {
        hold_deadline = now_ms() + 15000u;
        while (!released && ok && now_ms() < hold_deadline) {
            WorldAttempt attempt;
            struct timespec pause = {0, 20000000L};
            released = access(hold_file, F_OK) == 0;
            if (released) break;
            if (access(progress_path, F_OK) != 0) {
                nanosleep(&pause, NULL);
                continue;
            }
            ok = world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last) &&
                 world_receive_attempt(&a, &peer, &attempt);
            if (!ok) break;
            packets++;
            last = attempt;
            ok = world_slot_find_own(&peer, key_id, &actual_slot) &&
                 actual_slot == expected_slot &&
                 world_slot_publish_report(report_path, ".progress", actual_slot, key_id, packets);
        }
        if (access(hold_file, F_OK) == 0) released = true;
        check(released, "world_slot_hold_file_released");
    }
    if (done && ok) ok = world_send_control(&a, &peer, BREAK_WORLD_SESSION_CONTROL_ACK, &last);
    check(ok, "world_slot_acknowledged_every_received_packet");
    fprintf(g_report, "world_slot initial=%u final=%u expected=%u packets=%u released=%u\n",
            initial_slot, actual_slot, expected_slot, packets, released ? 1u : 0u);
    client_close(&a);
    world_peer_dispose(&peer);
}

/* --world-client-view: connection A writes its own slot's view yaw through
 * an inbound World full, connection B then receives it in the authoritative
 * World; A's write to B's slot does not land. */
static bool client_view_read(const WorldPeer *peer, u32 slot, u32 *out) {
    const Entity entity = {3u + slot, 1u};
    const u32 *yaw = (const u32 *)world_get_component(peer->world, entity, 19u);
    if (!yaw) return false;
    *out = *yaw;
    return true;
}

static bool client_view_wait(NetClient *c, WorldPeer *peer, WorldAttempt *last, u32 slot,
                             u32 wanted, u32 max_packets) {
    for (u32 i = 0u; i < max_packets; ++i) {
        WorldAttempt attempt;
        u32 yaw = 0u;
        if (client_view_read(peer, slot, &yaw) && yaw == wanted) return true;
        if (!world_send_control(c, peer, BREAK_WORLD_SESSION_CONTROL_ACK, last) ||
            !world_receive_attempt(c, peer, &attempt)) {
            return false;
        }
        *last = attempt;
    }
    return false;
}

/* The open slot other than `excluded` (both connections share one PSK key,
 * so the key id cannot tell them apart). */
static bool client_view_other_slot(const WorldPeer *peer, u32 excluded, u32 *out_slot) {
    bool found = false;
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const u32 *flags =
            (const u32 *)world_get_component(peer->world, (Entity){3u + i, 1u}, 9u);
        if (i == excluded || !flags || (*flags & 1u) == 0u) continue;
        if (found) return false;
        found = true;
        *out_slot = i;
    }
    return found;
}

static void scenario_world_client_view(void) {
    NetClient a;
    NetClient b;
    WorldPeer peer_a;
    WorldPeer peer_b;
    WorldAttempt last_a;
    WorldAttempt last_b;
    CoreAppSnapshot snapshot;
    BreakWorldSnapshot *outbound = NULL;
    u8 *wire = NULL;
    usize wire_size = 0u;
    u32 slot_a = 0u;
    u32 slot_b = 0u;
    u32 seen_b = 0u;
    u32 seen_a_other = 0u;
    bool ok;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&peer_a, 0, sizeof(peer_a));
    memset(&peer_b, 0, sizeof(peer_b));
    a.fd = -1;
    b.fd = -1;
    g_world_client_view = true;
    ok = client_open(&a) && client_auth(&a, g_psk) &&
         client_next_snapshot(&a, &snapshot, 15000u) == 1 &&
         world_peer_init(&peer_a, snapshot.level_generation, true) &&
         world_receive_attempt(&a, &peer_a, &last_a) &&
         last_a.kind == BREAK_WORLD_DELTA_WIRE_FULL &&
         world_slot_find_own(&peer_a, k_key_id, &slot_a);
    check(ok, "client_view_a_received_full_with_its_slot");
    if (ok) {
        ok = client_open(&b) && client_auth(&b, g_psk) &&
             client_next_snapshot(&b, &snapshot, 15000u) == 1 &&
             world_peer_init(&peer_b, snapshot.level_generation, true) &&
             world_receive_attempt(&b, &peer_b, &last_b) &&
             last_b.kind == BREAK_WORLD_DELTA_WIRE_FULL &&
             client_view_other_slot(&peer_b, slot_a, &slot_b);
        check(ok, "client_view_b_received_full_with_a_second_slot");
    }
    if (ok) {
        /* A's World must show B's slot before A can write into it. */
        for (u32 i = 0u; ok && i < 256u; ++i) {
            u32 other = 0u;
            WorldAttempt attempt;
            if (client_view_other_slot(&peer_a, slot_a, &other) && other == slot_b) break;
            ok = world_send_control(&a, &peer_a, BREAK_WORLD_SESSION_CONTROL_ACK, &last_a) &&
                 world_receive_attempt(&a, &peer_a, &attempt);
            if (!ok) break;
            last_a = attempt;
        }
        check(ok, "client_view_a_sees_both_slots");
    }
    if (ok) {
        /* A writes its own slot and B's slot in the World it received. */
        u32 *own = (u32 *)world_get_component(peer_a.world, (Entity){3u + slot_a, 1u}, 19u);
        u32 *other = (u32 *)world_get_component(peer_a.world, (Entity){3u + slot_b, 1u}, 19u);
        ok = own && other;
        if (ok) {
            *own = 0x4000u;
            *other = 0x1234u;
            outbound = break_world_snapshot_build(peer_a.world, peer_a.schemas,
                                                  last_a.target_tick + 10u);
            ok = outbound && world_encode_full(&peer_a, outbound, &wire, &wire_size);
            ok = ok && world_send_packet_sized(&a, &peer_a, 300u, wire, wire_size, false, 64u);
        }
        check(ok, "client_view_a_sent_its_view");
        free(wire);
        wire = NULL;
    }
    if (ok) {
        ok = world_wait_control(&a, &peer_a, BREAK_WORLD_SESSION_CONTROL_ACK, 300u,
                                break_world_snapshot_id(outbound),
                                break_world_snapshot_tick(outbound));
        check(ok, "client_view_server_drained_the_inbound_full");
    }
    if (ok) {
        ok = client_view_wait(&b, &peer_b, &last_b, slot_a, 0x4000u, 256u);
        check(ok, "client_view_b_sees_a_view");
    }
    if (ok) {
        (void)client_view_read(&peer_b, slot_b, &seen_b);
        (void)client_view_read(&peer_b, slot_a, &seen_a_other);
        check(seen_b == 0u, "client_view_a_cannot_write_b_slot");
    }
    check_welcome(&a, "clientviewa");
    check_welcome(&b, "clientviewb");
    fprintf(g_report, "client_view slot_a=%u slot_b=%u a_view=%u b_view=%u\n", slot_a, slot_b,
            seen_a_other, seen_b);
    break_world_snapshot_release(outbound);
    client_close(&a);
    client_close(&b);
    world_peer_dispose(&peer_a);
    world_peer_dispose(&peer_b);
    g_world_client_view = false;
}

static void scenario_world_prediction(void) {
    scenario_world_prediction_impl(false);
}

static void scenario_world_prediction_anonymous(void) {
    scenario_world_prediction_impl(true);
}

static void scenario_prediction_context(void) {
    PredictionContextPeer peer;
    NetClient a;
    NetClient b;
    CoreAppSnapshot snapshot;
    WorldPeer world;
    WorldAttempt world_full;
    u32 own_slot = 0u;
    PhysicsReplayContextView old_view;
    PhysicsReplayContextFrame old_frame;
    PhysicsReplayContextFrame changed_frame;
    PhysicsReplayContextFrame reconnected_frame;
    PhysicsReplayContextView reconnected_view;
    u8 old_wire[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize old_size = 0u;
    u64 old_session = 0u;
    u64 old_tick = 0u;
    u64 old_revision = 0u;
    u64 changed_tick = 0u;
    u64 changed_revision = 0u;
    u64 messages_before_reconnect = 0u;
    bool vehicle_changed = false;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    a.fd = -1;
    b.fd = -1;
    memset(&old_frame, 0, sizeof(old_frame));
    memset(&changed_frame, 0, sizeof(changed_frame));
    memset(&reconnected_frame, 0, sizeof(reconnected_frame));
    memset(&world, 0, sizeof(world));
    memset(&world_full, 0, sizeof(world_full));
    bool ok = prediction_context_peer_init(&peer);
    check(ok, "prediction_context_bounded_history_and_world");
    if (ok) ok = client_open(&a);
    check(ok, "prediction_context_tls_challenge");
    if (ok) ok = client_auth(&a, g_psk);
    check(ok, "prediction_context_auth_sent");
    if (ok) ok = client_next_snapshot(&a, &snapshot, 15000u) == 1;
    check(ok, "prediction_context_received_snapshot");
    if (ok) ok = world_peer_init_ex(&world, snapshot.level_generation, true, true, false);
    check(ok, "prediction_context_world_slot_schema");
    if (ok) {
        ok = world_receive_attempt(&a, &world, &world_full) &&
             world_full.kind == BREAK_WORLD_DELTA_WIRE_FULL;
    }
    check(ok, "prediction_context_received_world_full");
    if (ok) ok = world_slot_find_own(&world, k_key_id, &own_slot);
    check(ok, "prediction_context_character_slot_identity");

    if (ok) ok = prediction_context_wait_for(&peer, &a, 1u, 2u, 1u);
    check(ok, "prediction_context_received_initial_wall_and_vehicle");
    if (ok) {
        ok = prediction_context_select_frame(&peer, peer.latest.effective_input_tick,
                                             &old_view, &old_frame);
    }
    if (ok) {
        old_tick = old_view.header.effective_input_tick;
        old_revision = old_view.header.revision;
        old_session = a.session_id;
        old_size = old_view.encoded_size;
        memcpy(old_wire, old_view.encoded, old_size);
        old_view.encoded = old_wire;
        check(old_frame.header.body_count >= 3u, "prediction_context_real_body_count");
        check(physics_replay_context_world_revision(peer.world) == 0u &&
                  physics_replay_context_world_active(peer.world)->count == 0u,
              "prediction_context_receive_does_not_apply");
    }
    if (ok && old_frame.header.body_count >= 3u) {
        const RigidBody *ground = &old_frame.bodies[0];
        const RigidBody *wall = &old_frame.bodies[2];
        check(ground->shape == SHAPE_BOX && ground->is_static && ground->generation != 0u &&
                  ground->collision_layer == 1u && ground->collision_mask == ~0u,
              "prediction_context_ground_shape_filter_generation");
        check(wall->shape == SHAPE_BOX && wall->is_static && wall->generation != 0u &&
                  wall->position.e[0] == 2.5f && wall->position.e[1] == 1.0f &&
                  wall->position.e[2] == 1.5f && wall->collision_layer == 1u &&
                  wall->collision_mask == ~0u,
              "prediction_context_real_wall_fields");
    }

    if (ok) ok = character_prediction_begin(&peer, own_slot, false) &&
                 character_prediction_wait_snapshot(&peer, &a, 10000u);
    check(ok, "prediction_context_accept_real_birth_baseline");
    for (u32 tick = 1u; ok && tick <= NET_CLIENT_LEVEL_USER_INPUTS; ++tick) {
        u8 input[CORE_APP_PREDICTION_INPUT_BYTES];
        world_prediction_input(input, 8, 0);
        ok = character_prediction_apply(&peer, tick, input);
    }
    if (ok) {
        ok = prediction_send_batch(&a, peer.predictor) &&
             character_prediction_wait_converged(&peer, &a, NET_CLIENT_LEVEL_USER_INPUTS,
                                                 10000u);
        check(ok && break_prediction_pending_count(peer.predictor) == 0u &&
                  peer.character.inputs == NET_CLIENT_LEVEL_USER_INPUTS &&
                  peer.character.converged && peer.character.protocol_errors == 0u,
              "prediction_context_real_inputs_confirmed");
    }
    if (ok) {
        ok = prediction_context_wait_for(&peer, &a, peer.messages + 1u,
                                         old_revision + 1u, old_tick + 1u);
    }
    check(ok, "prediction_context_received_real_vehicle_revision");
    if (ok) {
        PhysicsReplayContextView selected;
        ok = prediction_context_select_frame(&peer, peer.latest.effective_input_tick,
                                             &selected, &changed_frame);
        if (ok) {
            changed_tick = selected.header.effective_input_tick;
            changed_revision = selected.header.revision;
        }
    }
    if (ok && old_frame.header.body_count >= 3u && changed_frame.header.body_count >= 3u) {
        vehicle_changed = old_frame.bodies[1].position.e[0] != changed_frame.bodies[1].position.e[0] ||
                          old_frame.bodies[1].position.e[2] != changed_frame.bodies[1].position.e[2];
        check(vehicle_changed, "prediction_context_vehicle_position_actually_changed");
        check(changed_tick > old_tick && changed_revision > old_revision,
              "prediction_context_retains_distinct_tick_predecessor");
    }
    bool retained_old = false;
    for (u64 tick = 1u; ok && tick < changed_tick; ++tick) {
        PhysicsReplayContextView selected;
        if (physics_replay_context_history_select(peer.history, peer.level_generation, tick,
                                                  &selected) == PHYSICS_REPLAY_CONTEXT_OK) {
            old_tick = selected.header.effective_input_tick;
            old_revision = selected.header.revision;
            old_size = selected.encoded_size;
            memcpy(old_wire, selected.encoded, old_size);
            old_view = selected;
            old_view.encoded = old_wire;
            retained_old = physics_replay_context_decode(old_wire, old_size, &old_frame);
            break;
        }
    }
    ok = ok && retained_old && old_revision < changed_revision;
    check(ok, "prediction_context_retained_old_tick_available");
    if (ok) {
        ok = physics_replay_context_world_reset(peer.world, peer.level_generation) ==
             PHYSICS_REPLAY_CONTEXT_OK;
        check(ok, "prediction_context_old_tick_starts_from_fresh_world");
    }
    if (ok) {
        ok = prediction_context_apply_tick(&peer, old_tick) == PHYSICS_REPLAY_CONTEXT_OK;
        check(ok && prediction_context_world_matches(&peer, &old_frame),
              "prediction_context_explicit_old_tick_apply");
    }
    if (ok) {
        ok = prediction_context_apply_tick(&peer, changed_tick) == PHYSICS_REPLAY_CONTEXT_OK;
        check(ok && prediction_context_world_matches(&peer, &changed_frame),
              "prediction_context_explicit_changed_tick_apply");
    }
    if (ok) {
        PhysicsWorld *active = physics_replay_context_world_active(peer.world);
        u64 before = 0u;
        u64 after = 0u;
        u64 revision = physics_replay_context_world_revision(peer.world);
        check(physics_replay_context_fingerprint(active, &before), "prediction_context_stale_before");
        PhysicsReplayContextResult result = prediction_context_apply_view(&peer, &old_view);
        check(result == PHYSICS_REPLAY_CONTEXT_STALE &&
                  physics_replay_context_fingerprint(active, &after) && before == after &&
                  physics_replay_context_world_revision(peer.world) == revision,
              "prediction_context_stale_revision_is_atomic");
    }
    if (ok) check_welcome(&a, "predictioncontext");
    const char *reconnect_trace = getenv("CORE_APP_TEST_RECONNECT_SERVER_TRACE");
    if (ok && reconnect_trace) ok = wait_server_frame(reconnect_trace, 90u);
    if (reconnect_trace) check(ok, "prediction_context_reconnect_fixture_boundary");
    messages_before_reconnect = peer.messages;
    client_close(&a);

    if (ok) ok = client_open(&b);
    check(ok, "prediction_context_reconnect_tls_challenge");
    if (ok) ok = client_auth(&b, g_psk);
    check(ok, "prediction_context_reconnect_auth_sent");
    if (ok) ok = client_next_snapshot(&b, &snapshot, 15000u) == 1;
    check(ok, "prediction_context_reconnect_snapshot");
    if (ok) {
        check(b.session_id != old_session && peer.character.session_changes == 1u,
              "prediction_context_new_session_resets_history");
        check(physics_replay_context_world_revision(peer.world) == 0u &&
                  physics_replay_context_world_active(peer.world)->count == 0u,
              "prediction_context_reconnect_starts_unapplied");
        ok = prediction_context_wait_for(&peer, &b, messages_before_reconnect + 1u, 1u, 1u);
    }
    check(ok, "prediction_context_reconnect_received_new_context");
    if (ok) {
        ok = prediction_context_select_frame(&peer, peer.latest.effective_input_tick,
                                             &reconnected_view, &reconnected_frame) &&
             prediction_context_apply_tick(&peer, reconnected_view.header.effective_input_tick) ==
                 PHYSICS_REPLAY_CONTEXT_OK;
        check(ok && prediction_context_world_matches(&peer, &reconnected_frame),
              "prediction_context_reconnect_explicit_apply");
    }
    if (ok) {
        PhysicsWorld *active = physics_replay_context_world_active(peer.world);
        u64 before = 0u;
        u64 after = 0u;
        u64 revision = physics_replay_context_world_revision(peer.world);
        u64 messages = peer.messages;
        u32 history_count = physics_replay_context_history_count(peer.history);
        check(physics_replay_context_fingerprint(active, &before),
              "prediction_context_old_session_before");
        prediction_context_accept(&peer, old_session, PHYSICS_REPLAY_CONTEXT_VERSION,
                                  reconnected_view.encoded, reconnected_view.encoded_size);
        check(physics_replay_context_fingerprint(active, &after) && before == after &&
                  physics_replay_context_world_revision(peer.world) == revision &&
                  physics_replay_context_history_count(peer.history) == history_count &&
                  peer.messages == messages,
              "prediction_context_old_session_cannot_overwrite");
    }
    if (ok) check_welcome(&b, "predictioncontextrestart");
    check(peer.character.protocol_errors == 0u, "prediction_context_no_protocol_errors");
    check(peer.character.stale_rejected >= 2u, "prediction_context_stale_revision_and_session_rejected");
    fprintf(g_report,
            "prediction_context messages=%llu applied=%llu latest_revision=%llu"
            " session_changes=%llu protocol_errors=%llu stale_rejected=%llu\n",
            (unsigned long long)peer.messages, (unsigned long long)peer.applied,
            (unsigned long long)peer.latest_revision,
            (unsigned long long)peer.character.session_changes,
            (unsigned long long)peer.character.protocol_errors,
            (unsigned long long)peer.character.stale_rejected);
    fprintf(g_report,
            "prediction_context_ticks old=%llu changed=%llu old_revision=%llu"
            " changed_revision=%llu vehicle_changed=%u\n",
            (unsigned long long)old_tick, (unsigned long long)changed_tick,
            (unsigned long long)old_revision, (unsigned long long)changed_revision,
            vehicle_changed ? 1u : 0u);
    client_close(&b);
    world_peer_dispose(&world);
    prediction_context_peer_dispose(&peer);
}

static bool character_prediction_history_pruning(const PredictionContextPeer *source) {
    PredictionContextPeer probe;
    if (!prediction_context_peer_init(&probe)) return false;
    probe.session_id = source->session_id;
    probe.level_generation = source->level_generation;
    probe.step_context.level_generation = source->level_generation;
    probe.slot_valid = true;
    PhysicsReplayContextView initial;
    bool ok = physics_replay_context_history_select(source->history, source->level_generation,
                                                     1u, &initial) == PHYSICS_REPLAY_CONTEXT_OK &&
              physics_replay_context_world_apply(probe.world, &initial) == PHYSICS_REPLAY_CONTEXT_OK;
    u32 accepted = 0u;
    for (u64 tick = 1u; ok && tick <= 70u; ++tick) {
        PhysicsWorld *world = physics_replay_context_world_active(probe.world);
        if (!world || world->count == 0u) {
            ok = false;
            break;
        }
        world->bodies[0].position.e[0] += 0.001f;
        u8 encoded[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
        usize size = physics_replay_context_encode(world, probe.level_generation, tick + 1u,
                                                   tick, encoded, sizeof(encoded));
        PhysicsReplayContextView selected;
        ok = size != 0u && physics_replay_context_history_append(probe.history, encoded, size) ==
                               PHYSICS_REPLAY_CONTEXT_OK &&
             physics_replay_context_history_select(probe.history, probe.level_generation,
                                                   tick + 1u, &selected) == PHYSICS_REPLAY_CONTEXT_OK;
        if (ok) {
            CoreAppCharacterPredictionState snapshot = source->presented;
            snapshot.collision_context_fingerprint = selected.header.content_fingerprint;
            probe.latest = selected.header;
            ok = core_app_character_prediction_encode(&snapshot, probe.pending_state,
                                                      sizeof(probe.pending_state));
        }
        if (ok) {
            probe.pending_session = probe.session_id;
            probe.pending_level = probe.level_generation;
            probe.pending_tick = tick;
            probe.pending_valid = true;
            ok = character_prediction_flush(&probe);
            if (ok) accepted++;
        }
    }
    ok = ok && accepted == 70u && probe.character.protocol_errors == 0u &&
         physics_replay_context_history_count(probe.history) <= 64u;
    prediction_context_peer_dispose(&probe);
    return ok;
}

static void require_real_character_replay(const CharacterPredictionReport *report) {
    check(report->mispredicted && report->corrections >= 1u && report->replayed >= 1u,
          "character_prediction_real_rollback_replayed_pending_inputs");
    check(report->protocol_errors == 0u && report->converged,
          "character_prediction_converged_without_server_fixtures");
}

static bool character_prediction_same_tick_revision(const PredictionContextPeer *source) {
    PredictionContextPeer probe;
    PhysicsWorld *changed_world = NULL;
    PhysicsReplayContextView base;
    PhysicsReplayContextFrame current_frame;
    PhysicsReplayContextFrame changed_frame;
    u8 current_bytes[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    u8 changed_bytes[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize changed_size = 0u;
    memset(&probe, 0, sizeof(probe));
    bool ok = source && source->predictor && source->level_generation != 0u;
    if (ok) {
        probe.history = physics_replay_context_history_create(64u);
        probe.world = physics_replay_context_world_create(PHYSICS_REPLAY_CONTEXT_MAX_BODIES);
        ok = probe.history && probe.world;
    }
    if (ok) {
        probe.step_context.history = probe.history;
        probe.step_context.world = probe.world;
        probe.session_id = source->session_id;
        probe.level_generation = source->level_generation;
        probe.step_context.level_generation = probe.level_generation;
        probe.slot_valid = true;
        ok = physics_replay_context_history_select(
                 source->history, source->level_generation,
                 break_prediction_confirmed_tick(source->predictor) + 1u, &base) ==
                 PHYSICS_REPLAY_CONTEXT_OK &&
             physics_replay_context_world_apply(probe.world, &base) == PHYSICS_REPLAY_CONTEXT_OK;
    }
    if (ok) {
        u64 tick = break_prediction_confirmed_tick(source->predictor) + 1u;
        usize size = physics_replay_context_encode(
            physics_replay_context_world_active(probe.world), probe.level_generation, tick,
            base.header.revision + 1u, current_bytes, sizeof(current_bytes));
        ok = size != 0u &&
             physics_replay_context_decode(current_bytes, size, &current_frame) &&
             physics_replay_context_history_append(probe.history, current_bytes, size) ==
                 PHYSICS_REPLAY_CONTEXT_OK;
        if (ok) {
            probe.latest = current_frame.header;
            probe.latest_revision = current_frame.header.revision;
            ok = character_prediction_create(
                &probe, break_prediction_confirmed_tick(source->predictor),
                break_prediction_confirmed_state(source->predictor));
        }
    }
    if (ok) {
        changed_world = physics_world_create(1u);
        ok = changed_world != NULL;
    }
    if (ok) {
        changed_size = physics_replay_context_encode(
            changed_world, probe.level_generation, current_frame.header.effective_input_tick,
            current_frame.header.revision + 1u, changed_bytes, sizeof(changed_bytes));
        ok = changed_size != 0u &&
             physics_replay_context_decode(changed_bytes, changed_size, &changed_frame) &&
             changed_frame.header.content_fingerprint !=
                 current_frame.header.content_fingerprint;
    }
    if (ok) {
        CoreAppCharacterPredictionState changed;
        ok = core_app_character_prediction_decode(
            break_prediction_confirmed_state(source->predictor),
            CORE_APP_CHARACTER_PREDICTION_STATE_BYTES, &changed);
        if (ok) {
            changed.collision_context_fingerprint = changed_frame.header.content_fingerprint;
            ok = core_app_character_prediction_encode(&changed, probe.pending_state,
                                                      sizeof(probe.pending_state));
        }
        probe.pending_session = probe.session_id;
        probe.pending_level = probe.level_generation;
        probe.pending_tick = break_prediction_confirmed_tick(source->predictor);
        probe.pending_valid = ok;
    }
    bool deferred = ok && character_prediction_flush(&probe) && probe.pending_valid &&
                    probe.character.protocol_errors == 0u &&
                    break_prediction_confirmed_tick(probe.predictor) == probe.pending_tick;
    check(deferred, "character_prediction_same_tick_waits_for_matching_revision");
    bool accepted = false;
    if (deferred) {
        accepted = physics_replay_context_history_append(probe.history, changed_bytes,
                                                         changed_size) == PHYSICS_REPLAY_CONTEXT_OK;
        if (accepted) {
            probe.latest = changed_frame.header;
            probe.latest_revision = changed_frame.header.revision;
            accepted = character_prediction_flush(&probe) && !probe.pending_valid &&
                       probe.character.protocol_errors == 0u &&
                       memcmp(break_prediction_confirmed_state(probe.predictor),
                              probe.pending_state, sizeof(probe.pending_state)) == 0;
        }
    }
    check(accepted, "character_prediction_same_tick_applies_matching_revision");
    break_prediction_destroy(probe.predictor);
    physics_replay_context_history_destroy(probe.history);
    physics_replay_context_world_destroy(probe.world);
    physics_world_destroy(changed_world);
    return deferred && accepted;
}

static void scenario_character_prediction(void) {
    PredictionContextPeer peer;
    NetClient client;
    CoreAppSnapshot snapshot;
    WorldPeer world;
    WorldAttempt full;
    u32 own_slot = 0u;
    memset(&client, 0, sizeof(client));
    memset(&world, 0, sizeof(world));
    memset(&full, 0, sizeof(full));
    client.fd = -1;
    bool ok = prediction_context_peer_init(&peer);
    check(ok, "character_prediction_context_created");
    if (ok) ok = client_open(&client);
    check(ok, "character_prediction_tls_challenge");
    if (ok) ok = client_auth(&client, g_psk);
    check(ok, "character_prediction_auth_sent");
    if (ok) ok = client_next_snapshot(&client, &snapshot, 15000u) == 1;
    check(ok, "character_prediction_received_snapshot");
    if (ok) ok = world_peer_init_ex(&world, snapshot.level_generation, true, true, false);
    check(ok, "character_prediction_world_schema");
    if (ok) {
        ok = world_receive_attempt(&client, &world, &full) &&
             full.kind == BREAK_WORLD_DELTA_WIRE_FULL;
    }
    check(ok, "character_prediction_received_world_full");
    if (ok) ok = world_slot_find_own(&world, k_key_id, &own_slot);
    check(ok, "character_prediction_own_slot");
    if (ok) ok = prediction_context_wait_for(&peer, &client, 1u, 1u, 1u);
    check(ok, "character_prediction_initial_context");
    if (ok) ok = character_prediction_begin(&peer, own_slot, true);
    check(ok, "character_prediction_local_initial_assumption");
    for (u64 tick = 1u; ok && tick <= 2u; ++tick) {
        u8 input[CORE_APP_PREDICTION_INPUT_BYTES];
        world_prediction_input(input, 8, 0);
        ok = character_prediction_apply(&peer, tick, input);
    }
    check(ok && break_prediction_pending_count(peer.predictor) == 2u,
          "character_prediction_two_inputs_pending_before_baseline");
    if (ok) ok = prediction_send_batch(&client, peer.predictor);
    if (ok) ok = character_prediction_wait_converged(&peer, &client, 2u, 15000u);
    check(ok, "character_prediction_latest_server_state_converged");
    require_real_character_replay(&peer.character);
    if (ok) ok = character_prediction_same_tick_revision(&peer);
    check(ok, "character_prediction_same_tick_revision_order");
    if (ok) {
        PredictionContextPeer malformed;
        PhysicsReplayContextView view;
        CoreAppCharacterPredictionState invalid = peer.presented;
        bool rejected = false;
        if (physics_replay_context_history_select(peer.history, peer.level_generation, 1u,
                                                  &view) == PHYSICS_REPLAY_CONTEXT_OK &&
            prediction_context_peer_init(&malformed)) {
            malformed.session_id = client.session_id;
            malformed.level_generation = peer.level_generation;
            malformed.step_context.level_generation = peer.level_generation;
            malformed.latest = view.header;
            malformed.slot_valid = true;
            malformed.pending_session = client.session_id;
            malformed.pending_level = peer.level_generation;
            malformed.pending_valid = true;
            invalid.collision_context_fingerprint ^= 1u;
            if (physics_replay_context_history_append(malformed.history, view.encoded,
                                                      view.encoded_size) ==
                    PHYSICS_REPLAY_CONTEXT_OK &&
                core_app_character_prediction_encode(&invalid, malformed.pending_state,
                                                     sizeof(malformed.pending_state))) {
                rejected = !character_prediction_flush(&malformed) &&
                           malformed.predictor == NULL &&
                           malformed.character.protocol_errors == 1u;
            }
            prediction_context_peer_dispose(&malformed);
        }
        check(rejected, "character_prediction_wrong_fingerprint_rejected_before_reconcile");
        ok = ok && rejected;
    }
    if (ok) ok = character_prediction_history_pruning(&peer);
    check(ok, "character_prediction_prunes_confirmed_history_beyond_64");
    check(peer.character.inputs == 2u && break_prediction_pending_count(peer.predictor) == 0u,
          "character_prediction_all_inputs_confirmed");
    if (ok) check_welcome(&client, "characterprediction");
    fprintf(g_report,
            "character_prediction inputs=%llu corrections=%llu replayed=%llu"
            " protocol_errors=%llu stale_rejected=%llu session_changes=%llu"
            " mispredicted=%u converged=%u\n",
            (unsigned long long)peer.character.inputs,
            (unsigned long long)peer.character.corrections,
            (unsigned long long)peer.character.replayed,
            (unsigned long long)peer.character.protocol_errors,
            (unsigned long long)peer.character.stale_rejected,
            (unsigned long long)peer.character.session_changes,
            peer.character.mispredicted ? 1u : 0u, peer.character.converged ? 1u : 0u);
    client_close(&client);
    world_peer_dispose(&world);
    prediction_context_peer_dispose(&peer);
}

static int directory_resolve_main(const char *port_path, const char *report_path,
                                  u32 expected_slot, u32 candidate_slot,
                                  const char *ca_path, const char *cert_path,
                                  const char *key_path) {
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client = NULL;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectoryClientEvent event;
    u8 key_id[8];
    u64 correlation = 0u;
    u64 deadline;
    bool confirmed = false;
    bool resolved = false;
    u32 actual_slot = 8u;
    memset(&snapshot, 0, sizeof(snapshot));
    g_report = fopen(report_path, "wb");
    if (!g_report) return 2;
    check(decode_hex(getenv("CORE_APP_TEST_KEY_ID"), key_id, sizeof(key_id)),
          "directory_resolve_key_id");
    check(wait_port(port_path), "directory_resolve_port_file_published");
    memset(&config, 0, sizeof(config));
    config.address = "127.0.0.1";
    config.port = g_port;
    config.ca_file = ca_path;
    config.cert_file = cert_path;
    config.key_file = key_path;
    if (g_failures == 0) client = break_identity_directory_client_create(&config);
    check(client != NULL, "directory_resolve_client_created");
    if (client) {
        check(break_identity_directory_client_bootstrap(client, &snapshot) ==
                  BREAK_IDENTITY_DIRECTORY_CLIENT_OK,
              "directory_resolve_initial_full");
        for (u32 i = 0u; i < snapshot.count; ++i) {
            if (memcmp(snapshot.records[i].key_id, key_id, 8u) == 0) {
                confirmed = snapshot.records[i].preferred_slot == expected_slot;
                actual_slot = snapshot.records[i].preferred_slot;
            }
        }
        check(confirmed, "directory_resolve_key_was_already_confirmed");
        while (break_identity_directory_client_poll_event(client, &event)) {}
        check(break_identity_directory_client_send_resolve(client, key_id, candidate_slot,
                                                           &correlation),
              "directory_resolve_same_key_new_candidate_sent");
    }
    deadline = now_ms() + 10000u;
    while (client && !resolved && g_failures == 0 && now_ms() < deadline) {
        if (break_identity_directory_client_step(client) != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) {
            check(false, "directory_resolve_step");
            break;
        }
        while (break_identity_directory_client_poll_event(client, &event)) {
            if (event.type == BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE &&
                event.correlation == correlation) {
                resolved = true;
                actual_slot = event.value.resolve.preferred_slot;
                check(event.result == BREAK_IDENTITY_DIRECTORY_CLIENT_OK &&
                          event.value.resolve.status == BREAK_IDENTITY_DIRECTORY_OK &&
                          memcmp(event.value.resolve.key_id, key_id, 8u) == 0 &&
                          event.value.resolve.revision == snapshot.revision &&
                          memcmp(event.value.resolve.epoch.bytes, snapshot.epoch.bytes, 16u) == 0,
                      "directory_resolve_response_identity_and_revision");
            }
        }
        if (!resolved) {
            struct timespec pause = {0, 1000000L};
            nanosleep(&pause, NULL);
        }
    }
    check(resolved && actual_slot == expected_slot,
          "directory_resolve_first_commit_wins_over_later_candidate");
    fprintf(g_report,
            "directory_resolve slot=%u expected=%u candidate=%u revision=%llu resolved=%u\n",
            actual_slot, expected_slot, candidate_slot,
            (unsigned long long)snapshot.revision, resolved ? 1u : 0u);
    fprintf(g_report, "client failures=%d\n", g_failures);
    break_identity_directory_client_destroy(client);
    fclose(g_report);
    g_report = NULL;
    return g_failures == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc == 9 && strcmp(argv[3], "directory-resolve") == 0) {
        if (argv[4][0] < '0' || argv[4][0] > '7' || argv[4][1] != '\0' ||
            argv[5][0] < '0' || argv[5][0] > '7' || argv[5][1] != '\0') {
            return 2;
        }
        return directory_resolve_main(argv[1], argv[2], (u32)(argv[4][0] - '0'),
                                      (u32)(argv[5][0] - '0'), argv[6], argv[7], argv[8]);
    }
    bool enroll = argc == 4 && strcmp(argv[3], "enroll") == 0;
    bool issued_auth = argc == 4 && strcmp(argv[3], "issued-auth") == 0;
    bool late_auth = argc == 4 && strcmp(argv[3], "late-auth") == 0;
    bool voice = argc == 4 && strcmp(argv[3], "voice") == 0;
    bool voice_relay = argc == 4 && strcmp(argv[3], "voice-relay") == 0;
    bool voice_mute = argc == 4 && strcmp(argv[3], "voice-mute") == 0;
    bool voice_flood = argc == 4 && strcmp(argv[3], "voice-flood") == 0;
    bool single = argc == 4 && strcmp(argv[3], "single") == 0;
    bool aspect = argc == 4 && strcmp(argv[3], "aspect") == 0;
    bool aspect_identity = argc == 4 && strcmp(argv[3], "aspect-identity") == 0;
    bool combat = argc == 4 && strcmp(argv[3], "combat") == 0;
    bool combat_origin_tamper = argc == 4 && strcmp(argv[3], "combat-origin-tamper") == 0;
    bool combat_revive = argc == 4 && strcmp(argv[3], "combat-revive") == 0;
    bool combat_projectile = argc == 4 && strcmp(argv[3], "combat-projectile") == 0;
    bool combat_projectile_origin_tamper =
        argc == 4 && strcmp(argv[3], "combat-projectile-origin-tamper") == 0;
    bool combat_projectile_drop = argc == 4 && strcmp(argv[3], "combat-projectile-drop") == 0;
    bool combat_spread = argc == 4 && strcmp(argv[3], "combat-spread") == 0;
    bool combat_projectile_spread =
        argc == 4 && strcmp(argv[3], "combat-projectile-spread") == 0;
    bool combat_projectile_spread_tamper =
        argc == 4 && strcmp(argv[3], "combat-projectile-spread-tamper") == 0;
    bool combat_projectile_lifecycle =
        argc == 4 && strcmp(argv[3], "combat-projectile-lifecycle") == 0;
    bool combat_projectile_fire_only =
        argc == 6 && strcmp(argv[3], "combat-projectile-fire-only") == 0;
    bool combat_projectile_fire_only_reload =
        argc == 6 && strcmp(argv[3], "combat-projectile-fire-only-reload") == 0;
    bool combat_projectile_fire_only_inflight =
        argc == 6 && strcmp(argv[3], "combat-projectile-fire-only-inflight") == 0;
    bool combat_projectile_fire_only_lethal =
        argc == 6 && strcmp(argv[3], "combat-projectile-fire-only-lethal") == 0;
    u64 fire_only_receiver_session = 0u;
    bool world = argc == 4 && strcmp(argv[3], "world") == 0;
    bool prediction = argc == 4 && strcmp(argv[3], "prediction") == 0;
    bool world_reliable = argc == 4 && strcmp(argv[3], "world-reliable") == 0;
    bool world_identity = argc == 4 && strcmp(argv[3], "world-identity") == 0;
    bool world_reliable_identity = argc == 4 && strcmp(argv[3], "world-reliable-identity") == 0;
    bool world_prediction = argc == 4 && strcmp(argv[3], "world-prediction") == 0;
    bool world_reliable_prediction =
        argc == 4 && strcmp(argv[3], "world-reliable-prediction") == 0;
    bool world_prediction_interest =
        argc == 4 && strcmp(argv[3], "world-prediction-interest") == 0;
    bool world_prediction_identity_self_only =
        argc == 4 && strcmp(argv[3], "world-prediction-identity-self-only") == 0;
    bool world_reliable_identity_self_only =
        argc == 4 && strcmp(argv[3], "world-reliable-prediction-identity-self-only") == 0;
    bool world_reliable_prediction_interest =
        argc == 4 && strcmp(argv[3], "world-reliable-prediction-interest") == 0;
    bool world_level_users = argc == 4 && strcmp(argv[3], "world-level-users") == 0;
    bool prediction_context = argc == 4 && strcmp(argv[3], "prediction-context") == 0;
    bool character_prediction = argc == 4 && strcmp(argv[3], "character-prediction") == 0;
    bool world_prediction_anonymous =
        argc == 4 && strcmp(argv[3], "world-prediction-anonymous") == 0;
    bool world_client_view = argc == 4 && strcmp(argv[3], "world-client-view") == 0;
    bool world_slot = argc == 6 && strcmp(argv[3], "world-slot") == 0;
    u8 world_slot_key_id[8];
    u32 world_slot_expected_slot = 0u;
    const char *trace_path = NULL;
    if (world_slot) {
        if (argv[4][0] < '0' || argv[4][0] > '8' || argv[4][1] != '\0' ||
            !decode_hex(getenv("CORE_APP_TEST_KEY_ID"), world_slot_key_id,
                        sizeof(world_slot_key_id))) {
            fprintf(stderr,
                    "world-slot requires EXPECTED_SLOT 0..8 and CORE_APP_TEST_KEY_ID\n");
            return 2;
        }
        world_slot_expected_slot = (u32)(argv[4][0] - '0');
    }
    /* --trace PATH may follow the arguments above */
    for (int i = 3; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--trace") == 0) {
            trace_path = argv[i + 1];
            break;
        }
    }
    if (trace_path != NULL) {
        /* the scenario name, when given, is still argv[3] */
        enroll = argc > 4 && strcmp(argv[3], "enroll") == 0;
        issued_auth = argc > 4 && strcmp(argv[3], "issued-auth") == 0;
        late_auth = argc > 4 && strcmp(argv[3], "late-auth") == 0;
        voice = argc > 4 && strcmp(argv[3], "voice") == 0;
        voice_relay = argc > 4 && strcmp(argv[3], "voice-relay") == 0;
        voice_mute = argc > 4 && strcmp(argv[3], "voice-mute") == 0;
        voice_flood = argc > 4 && strcmp(argv[3], "voice-flood") == 0;
        single = argc > 4 && strcmp(argv[3], "single") == 0;
        aspect = argc > 4 && strcmp(argv[3], "aspect") == 0;
        aspect_identity = argc > 4 && strcmp(argv[3], "aspect-identity") == 0;
        combat = argc > 4 && strcmp(argv[3], "combat") == 0;
        combat_origin_tamper = argc > 4 && strcmp(argv[3], "combat-origin-tamper") == 0;
        combat_revive = argc > 4 && strcmp(argv[3], "combat-revive") == 0;
        combat_projectile = argc > 4 && strcmp(argv[3], "combat-projectile") == 0;
        combat_projectile_origin_tamper =
            argc > 4 && strcmp(argv[3], "combat-projectile-origin-tamper") == 0;
        combat_projectile_drop = argc > 4 && strcmp(argv[3], "combat-projectile-drop") == 0;
        combat_spread = argc > 4 && strcmp(argv[3], "combat-spread") == 0;
        combat_projectile_spread =
            argc > 4 && strcmp(argv[3], "combat-projectile-spread") == 0;
        combat_projectile_spread_tamper =
            argc > 4 && strcmp(argv[3], "combat-projectile-spread-tamper") == 0;
        combat_projectile_lifecycle =
            argc > 4 && strcmp(argv[3], "combat-projectile-lifecycle") == 0;
        combat_projectile_fire_only =
            argc == 8 && strcmp(argv[3], "combat-projectile-fire-only") == 0 &&
            strcmp(argv[6], "--trace") == 0 && argv[7][0] != '\0';
        combat_projectile_fire_only_reload =
            argc == 8 && strcmp(argv[3], "combat-projectile-fire-only-reload") == 0 &&
            strcmp(argv[6], "--trace") == 0 && argv[7][0] != '\0';
        combat_projectile_fire_only_inflight =
            argc == 8 && strcmp(argv[3], "combat-projectile-fire-only-inflight") == 0 &&
            strcmp(argv[6], "--trace") == 0 && argv[7][0] != '\0';
        combat_projectile_fire_only_lethal =
            argc == 8 && strcmp(argv[3], "combat-projectile-fire-only-lethal") == 0 &&
            strcmp(argv[6], "--trace") == 0 && argv[7][0] != '\0';
        world = argc > 4 && strcmp(argv[3], "world") == 0;
        prediction = argc > 4 && strcmp(argv[3], "prediction") == 0;
        world_reliable = argc > 4 && strcmp(argv[3], "world-reliable") == 0;
        world_identity = argc > 4 && strcmp(argv[3], "world-identity") == 0;
        world_reliable_identity = argc > 4 && strcmp(argv[3], "world-reliable-identity") == 0;
        world_prediction = argc > 4 && strcmp(argv[3], "world-prediction") == 0;
        world_reliable_prediction =
            argc > 4 && strcmp(argv[3], "world-reliable-prediction") == 0;
        world_prediction_interest =
            argc > 4 && strcmp(argv[3], "world-prediction-interest") == 0;
        world_prediction_identity_self_only =
            argc > 4 && strcmp(argv[3], "world-prediction-identity-self-only") == 0;
        world_reliable_identity_self_only =
            argc > 4 && strcmp(argv[3], "world-reliable-prediction-identity-self-only") == 0;
        world_reliable_prediction_interest =
            argc > 4 && strcmp(argv[3], "world-reliable-prediction-interest") == 0;
        world_level_users = argc > 4 && strcmp(argv[3], "world-level-users") == 0;
        prediction_context = argc > 4 && strcmp(argv[3], "prediction-context") == 0;
        character_prediction = argc > 4 && strcmp(argv[3], "character-prediction") == 0;
        world_prediction_anonymous =
            argc > 4 && strcmp(argv[3], "world-prediction-anonymous") == 0;
        world_client_view = argc > 4 && strcmp(argv[3], "world-client-view") == 0;
    } else if (argc != 3 && !enroll && !issued_auth && !late_auth && !voice && !voice_relay &&
               !voice_mute && !voice_flood && !single && !aspect && !aspect_identity && !combat && !combat_origin_tamper && !combat_revive && !combat_projectile && !combat_projectile_origin_tamper && !combat_projectile_drop && !combat_spread && !combat_projectile_spread && !combat_projectile_spread_tamper && !combat_projectile_lifecycle && !combat_projectile_fire_only && !combat_projectile_fire_only_reload && !combat_projectile_fire_only_inflight && !combat_projectile_fire_only_lethal && !world && !prediction &&
               !world_reliable && !world_identity && !world_reliable_identity && !world_prediction &&
               !world_reliable_prediction &&
               !world_prediction_interest && !world_prediction_identity_self_only &&
               !world_reliable_identity_self_only && !world_reliable_prediction_interest &&
               !world_level_users && !prediction_context && !character_prediction &&
               !world_prediction_anonymous && !world_client_view && !world_slot) {
        fprintf(stderr, "usage: test_core_app_net_client PORT_FILE REPORT_FILE"
                        " [enroll|issued-auth|late-auth|voice|voice-relay|voice-mute|voice-flood|single|aspect|aspect-identity|combat-origin-tamper|combat-revive|combat-projectile|combat-projectile-origin-tamper|combat-projectile-drop|combat-spread|combat-projectile-spread|combat-projectile-spread-tamper|combat-projectile-lifecycle|world|prediction|world-reliable|world-identity|world-reliable-identity|world-prediction|world-reliable-prediction|world-prediction-interest|world-prediction-identity-self-only|world-reliable-prediction-identity-self-only|world-reliable-prediction-interest|world-level-users|world-prediction-anonymous|world-client-view|prediction-context|character-prediction]"
                        " [--trace PATH]\n"
                        "       test_core_app_net_client PORT_FILE REPORT_FILE world-slot"
                        " EXPECTED_SLOT HOLD_FILE\n"
                        "       test_core_app_net_client PORT_FILE REPORT_FILE"
                        " combat-projectile-fire-only SERVER_TRACE RECEIVER_SESSION"
                        " [--trace PATH]\n"
                        "       test_core_app_net_client PORT_FILE REPORT_FILE"
                        " combat-projectile-fire-only-reload SERVER_TRACE RECEIVER_SESSION"
                        " [--trace PATH]\n"
                        "       test_core_app_net_client PORT_FILE REPORT_FILE"
                        " combat-projectile-fire-only-inflight SERVER_TRACE RECEIVER_SESSION"
                        " [--trace PATH]\n"
                        "       test_core_app_net_client PORT_FILE REPORT_FILE"
                        " combat-projectile-fire-only-lethal SERVER_TRACE RECEIVER_SESSION"
                        " [--trace PATH]\n");
        return 2;
    }
    if (argc > 3 &&
        (strcmp(argv[3], "combat-projectile-fire-only") == 0 ||
         strcmp(argv[3], "combat-projectile-fire-only-reload") == 0 ||
         strcmp(argv[3], "combat-projectile-fire-only-inflight") == 0 ||
         strcmp(argv[3], "combat-projectile-fire-only-lethal") == 0) &&
        ((!combat_projectile_fire_only && !combat_projectile_fire_only_reload &&
          !combat_projectile_fire_only_inflight && !combat_projectile_fire_only_lethal) ||
         argv[4][0] == '\0' ||
         !parse_nonzero_u64(argv[5], &fire_only_receiver_session))) {
        fprintf(stderr, "fire-only requires SERVER_TRACE and a nonzero decimal RECEIVER_SESSION\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    g_report = fopen(argv[2], "wb");
    if (!g_report) return 2;
    if (trace_path != NULL) {
        g_trace = fopen(trace_path, "wb");
        if (!g_trace) return 2;
        /* the same stamping a core_app peer's trace would carry */
        break_trace_core_app_set_clock(now_us);
    }
    check(read_psk(), "psk_from_environment");
    check(wait_port(argv[1]), "port_file_published");
    if (g_failures == 0 && enroll) {
        scenario_enroll();
    } else if (g_failures == 0 && issued_auth) {
        scenario_issued_auth();
    } else if (g_failures == 0 && late_auth) {
        scenario_late_auth();
    } else if (g_failures == 0 && voice) {
        scenario_voice();
    } else if (g_failures == 0 && voice_relay) {
        scenario_voice_relay();
    } else if (g_failures == 0 && voice_mute) {
        scenario_voice_mute();
    } else if (g_failures == 0 && voice_flood) {
        scenario_voice_flood();
    } else if (g_failures == 0 && single) {
        scenario_single();
    } else if (g_failures == 0 && aspect) {
        scenario_aspect();
    } else if (g_failures == 0 && aspect_identity) {
        scenario_aspect_identity();
    } else if (g_failures == 0 && combat) {
        scenario_combat();
    } else if (g_failures == 0 && combat_origin_tamper) {
        scenario_combat_origin_tamper();
    } else if (g_failures == 0 && combat_projectile) {
        scenario_combat_projectile();
    } else if (g_failures == 0 && combat_projectile_origin_tamper) {
        scenario_combat_projectile_origin_tamper();
    } else if (g_failures == 0 && combat_projectile_drop) {
        scenario_combat_projectile_drop();
    } else if (g_failures == 0 && combat_spread) {
        scenario_combat_spread();
    } else if (g_failures == 0 && combat_projectile_spread) {
        scenario_combat_projectile_spread();
    } else if (g_failures == 0 && combat_projectile_spread_tamper) {
        scenario_combat_projectile_spread_tamper();
    } else if (g_failures == 0 && combat_revive) {
        scenario_combat_revive();
    } else if (g_failures == 0 && combat_projectile_lifecycle) {
        scenario_combat_projectile_lifecycle();
    } else if (g_failures == 0 && combat_projectile_fire_only) {
        scenario_combat_projectile_fire_only(argv[4], fire_only_receiver_session);
    } else if (g_failures == 0 && combat_projectile_fire_only_reload) {
        scenario_combat_projectile_fire_only_reload(argv[4], fire_only_receiver_session);
    } else if (g_failures == 0 && combat_projectile_fire_only_inflight) {
        scenario_combat_projectile_fire_only_inflight(argv[4], fire_only_receiver_session);
    } else if (g_failures == 0 && combat_projectile_fire_only_lethal) {
        scenario_combat_projectile_fire_only_lethal(argv[4], fire_only_receiver_session);
    } else if (g_failures == 0 && world) {
        scenario_world();
    } else if (g_failures == 0 && prediction) {
        scenario_prediction();
    } else if (g_failures == 0 && world_reliable) {
        scenario_world_reliable();
    } else if (g_failures == 0 && world_identity) {
        scenario_world_identity();
    } else if (g_failures == 0 && world_reliable_identity) {
        scenario_world_reliable_identity();
    } else if (g_failures == 0 && world_prediction) {
        scenario_world_prediction();
    } else if (g_failures == 0 && world_slot) {
        scenario_world_slot(world_slot_expected_slot, argv[5], argv[2], world_slot_key_id);
    } else if (g_failures == 0 && world_reliable_prediction) {
        scenario_world_reliable_prediction();
    } else if (g_failures == 0 && world_prediction_identity_self_only) {
        scenario_world_prediction_identity_self_only();
    } else if (g_failures == 0 && world_reliable_identity_self_only) {
        scenario_world_reliable_prediction_identity_self_only();
    } else if (g_failures == 0 && world_prediction_interest) {
        scenario_world_prediction_interest();
    } else if (g_failures == 0 && world_reliable_prediction_interest) {
        scenario_world_reliable_prediction_interest();
    } else if (g_failures == 0 && world_level_users) {
        scenario_world_level_users();
    } else if (g_failures == 0 && prediction_context) {
        scenario_prediction_context();
    } else if (g_failures == 0 && character_prediction) {
        scenario_character_prediction();
    } else if (g_failures == 0 && world_prediction_anonymous) {
        scenario_world_prediction_anonymous();
    } else if (g_failures == 0 && world_client_view) {
        scenario_world_client_view();
    } else if (g_failures == 0) {
        scenario_authenticated();
        scenario_unauthenticated();
        scenario_unknown_id();
        scenario_wrong_psk();
        scenario_auth_deadline();
        scenario_alive_at_end();
    }
    fprintf(g_report, "client trace_lines=%u\n", g_trace_lines);
    fprintf(g_report, "client failures=%d\n", g_failures);
    fclose(g_report);
    if (g_trace) fclose(g_trace);
    return g_failures == 0 ? 0 : 1;
}
