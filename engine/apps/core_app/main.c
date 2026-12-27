#include "core_app.h"

#if CORE_APP_CRASH_CONTEXT
#include "core_app_diagnostics.h"
#endif

#include <audio/audio_voice_processor.h>
#include <core/log.h>
#include <core/trace_core_app.h>
#include <platform/time.h>
#include <system/break_console.h>

#if CORE_APP_NET_TRANSPORT
#include "core_app_net_transport.h"
#include "core_app_remote.h"
#include "core_app_remote_voice.h"

#include <signal.h>
#endif

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#endif

static void print_help(void) {
    puts("Usage: core_app [OPTIONS]\n"
         "  --render record|auto|vulkan|opengl\n"
         "  --audio record|null|device\n"
         "  --audio-device NAME\n"
         "  --voice off|fake|device\n"
         "  --voice-capture-device NAME\n"
         "  --voice-null-capture\n"
         "  --voice-aligner-sinc\n"
         "  --voice-aligner-crossfade FRAMES (1..48000)\n"
         "  --voice-bypass LIST (comma-separated echo,noise,gate,agc)\n"
         "  --assets DIR\n"
         "  --scenario PATH\n"
         "  --checkpoint DIR\n"
         "  --crash-context DIR\n"
         "  --trace PATH\n"
         "  --trace-json PATH\n"
         "  --vfs-access-log PATH (list the files the run opened)\n"
         "  --input-bindings PATH (action bindings asset)\n"
         "  --movie PATH (play a Track View sequence from the first level tick)\n"
         "  --environment-shake X,Y,Z (CShake source, Radius 30 and Shake 0.05)\n"
         "  --environment-shake-radius R (override Radius)\n"
         "  --environment-shake-amount A (override Shake)\n"
         "  --trace-timestamps\n"
         "  --level-users-replay PATH (offline only)\n"
         "  --screenshot PATH\n"
         "  --fixed-step\n"
         "  --ai-occupancy-steering (Chaser steers around the User on the reference occupancy map)\n"
         "  --frames N\n"
         "  --log-level LEVEL (trace|debug|info|warn|error|fatal, default info)\n"
         "  --log-file PATH (append log records)\n"
         "  --config PATH (console file, applied before other arguments)\n"
         "  +name=value | +name value | +exec PATH  set console variables\n"
         "  --require-device\n"
         "  --network\n"
#if CORE_APP_NET_TRANSPORT
         "  --bind HOST:PORT\n"
         "  --connect HOST:PORT (remote World/combat client; optional scenario fire input;"
         " received mirrors remain read-only; with --level-users it also sends scenario"
         " movement)\n"
         "  --auto-fire (requires --connect and --scenario; repeat fire on new snapshots)\n"
         "  --client-ca PATH\n"
         "  --client-cert PATH\n"
         "  --client-key PATH\n"
         "  --client-key-id-hex 16_HEX_DIGITS\n"
         "  --tls-cert PATH\n"
         "  --tls-key PATH\n"
         "  --psk-env NAME\n"
         "  --keyring-file PATH\n"
         "  --enroll-codes-file PATH\n"
         "  --enroll-per-ip-per-minute N (default 60)\n"
         "  --port-file PATH\n"
         "  --net-poll-ms 0..100\n"
         "  --voice-relay\n"
         "  --aspect-replication\n"
         "  --aspect-identity (server: requires --aspect-replication; --connect: independent)\n"
         "  --combat (requires --network --aspect-replication)\n"
         "  --world-replication\n"
         "  --world-identity (requires --world-replication)\n"
         "  --world-reliable\n"
         "  --prediction\n"
         "  --level-users\n"
         "  --prediction-anonymous\n"
         "  --prediction-identity-self-only\n"
         "  --world-client-view (each connection writes its own slot's view yaw and pitch)\n"
         "  --level-user-interest-radius N (1..1000000)\n"
         "  --interest-cull-fixed-objects\n"
         "  --prediction-interest-same-group\n"
         "  --identity-directory-file PATH\n"
         "  --identity-directory-shared-file PATH\n"
         "  --identity-directory-address IPV4_OR_IPV6\n"
         "  --identity-directory-port PORT (1..65535)\n"
         "  --identity-directory-ca PATH\n"
         "  --identity-directory-cert PATH\n"
         "  --identity-directory-key PATH\n"
         "  --identity-directory-server-name DNS_NAME\n"
         "  --prediction-interest-radius N (1..1000000)\n"
         "  --level-users-record PATH (requires the level user hooks)\n"
#endif
         "  --combat-projectile (requires --combat; uniform point projectiles)\n"
         "  --combat-projectile-damage-drop-per-meter F (requires --combat-projectile)\n"
         "  --combat-projectile-damage-drop-min-distance F (requires --combat-projectile)\n"
         "  --combat-weapon-spread (requires --combat; reference rifle spread)\n"
         "  --combat-weapon-spread-seed N (requires --combat-weapon-spread)\n"
         "  --combat-auto-revive (requires --combat; revive the Chaser 2.5 s after death)\n"
         "  --help");
}

static int cli_error(const char *message) {
    fprintf(stderr, "core_app: %s\n", message);
    return 2;
}

static int take_value(int argc, char **argv, int *index, const char *name,
                      const char **out) {
    const char *arg = argv[*index];
    usize length = strlen(name);
    if (strcmp(arg, name) == 0) {
        if (*index + 1 >= argc || argv[*index + 1][0] == '\0') return -1;
        *out = argv[++*index];
        return 1;
    }
    if (strncmp(arg, name, length) == 0 && arg[length] == '=') {
        if (arg[length + 1] == '\0') return -1;
        *out = arg + length + 1;
        return 1;
    }
    return 0;
}

static bool parse_render(const char *value, CoreAppRenderMode *out) {
    if (strcmp(value, "record") == 0) *out = CORE_APP_RENDER_RECORD;
    else if (strcmp(value, "auto") == 0) *out = CORE_APP_RENDER_AUTO;
    else if (strcmp(value, "vulkan") == 0) *out = CORE_APP_RENDER_VULKAN;
    else if (strcmp(value, "opengl") == 0) *out = CORE_APP_RENDER_OPENGL;
    else return false;
    return true;
}

#if CORE_APP_CRASH_CONTEXT
static const char *requested_render_backend(CoreAppRenderMode mode) {
    switch (mode) {
        case CORE_APP_RENDER_RECORD: return "record";
        case CORE_APP_RENDER_VULKAN: return "vulkan";
        case CORE_APP_RENDER_OPENGL: return "opengl";
        case CORE_APP_RENDER_AUTO:
        default: return "auto";
    }
}
#endif

static bool parse_audio(const char *value, CoreAppAudioMode *out) {
    if (strcmp(value, "record") == 0) *out = CORE_APP_AUDIO_RECORD;
    else if (strcmp(value, "null") == 0) *out = CORE_APP_AUDIO_NULL;
    else if (strcmp(value, "device") == 0) *out = CORE_APP_AUDIO_DEVICE;
    else return false;
    return true;
}

static bool parse_voice(const char *value, CoreAppVoiceMode *out) {
    if (strcmp(value, "off") == 0) *out = CORE_APP_VOICE_OFF;
    else if (strcmp(value, "fake") == 0) *out = CORE_APP_VOICE_FAKE;
    else if (strcmp(value, "device") == 0) *out = CORE_APP_VOICE_DEVICE;
    else return false;
    return true;
}

/* Comma-separated stage names; every item must be one of the four names. */
static bool parse_voice_bypass(const char *value, u32 *out) {
    static const struct {
        const char *name;
        u32 bit;
    } kStages[] = {
        {"echo", AUDIO_VOICE_PROCESSOR_STAGE_ECHO},
        {"noise", AUDIO_VOICE_PROCESSOR_STAGE_NOISE},
        {"gate", AUDIO_VOICE_PROCESSOR_STAGE_GATE},
        {"agc", AUDIO_VOICE_PROCESSOR_STAGE_AGC},
    };
    u32 stages = 0u;
    const char *item = value;
    for (;;) {
        const char *comma = strchr(item, ',');
        const usize length = comma ? (usize)(comma - item) : strlen(item);
        u32 bit = 0u;
        for (usize i = 0u; i < sizeof(kStages) / sizeof(kStages[0]); ++i) {
            if (strlen(kStages[i].name) == length &&
                strncmp(item, kStages[i].name, length) == 0) {
                bit = kStages[i].bit;
            }
        }
        if (bit == 0u) return false;
        stages |= bit;
        if (!comma) break;
        item = comma + 1;
    }
    *out = stages;
    return true;
}

static bool parse_frames(const char *value, u32 *out) {
    char *end = NULL;
    unsigned long long parsed;
    for (const char *p = value; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return false;
    }
    parsed = strtoull(value, &end, 10);
    if (end == value || *end != '\0' || parsed == 0u || parsed > UINT32_MAX)
        return false;
    *out = (u32)parsed;
    return true;
}

static bool parse_environment_shake(const char *value, Vec3 *out) {
    const char *cursor = value;
    for (u32 axis = 0u; axis < 3u; ++axis) {
        char *end = NULL;
        errno = 0;
        const f32 parsed = strtof(cursor, &end);
        if (end == cursor || errno == ERANGE || !isfinite(parsed)) return false;
        if (axis < 2u) {
            if (*end != ',') return false;
            cursor = end + 1;
        } else if (*end != '\0') {
            return false;
        }
        out->e[axis] = parsed;
    }
    return true;
}

#if CORE_APP_NET_TRANSPORT
static bool parse_seed(const char *value, u64 *out) {
    char *end = NULL;
    if (value[0] == '\0') return false;
    for (const char *p = value; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return false;
    }
    errno = 0;
    unsigned long long parsed = strtoull(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0') return false;
    *out = (u64)parsed;
    return true;
}
#endif

static bool parse_finite_f32(const char *value, f32 *out) {
    char *end = NULL;
    errno = 0;
    f32 parsed = strtof(value, &end);
    if (end == value || *end != '\0' || errno == ERANGE || !isfinite(parsed)) {
        return false;
    }
    *out = parsed;
    return true;
}

/* Rewrites the finished text trace as a break.trace Chrome JSON document. */
static bool write_trace_json(const char *trace_path, const char *json_path) {
    bool ok = false;
    char *text = NULL;
    char *json = NULL;
    long size = -1;
    FILE *in = fopen(trace_path, "rb");
    if (!in) return false;
    if (fseek(in, 0, SEEK_END) == 0) size = ftell(in);
    if (size >= 0 && fseek(in, 0, SEEK_SET) == 0) text = malloc((usize)size + 1u);
    if (text && fread(text, 1u, (usize)size, in) == (usize)size) {
        BreakTraceCoreAppReport report;
        if (break_trace_core_app_to_chrome(text, (usize)size, NULL, 0u, &report) ==
                BREAK_TRACE_CONVERT_TOO_SMALL &&
            (json = malloc((usize)report.bytes + 1u)) != NULL &&
            break_trace_core_app_to_chrome(text, (usize)size, json, (usize)report.bytes + 1u,
                                           &report) == BREAK_TRACE_CONVERT_OK) {
            FILE *out = fopen(json_path, "wb");
            if (out) {
                ok = fwrite(json, 1u, (usize)report.bytes, out) == (usize)report.bytes;
                ok = fclose(out) == 0 && ok;
            }
        }
    }
    fclose(in);
    free(json);
    free(text);
    return ok;
}

#if CORE_APP_NET_TRANSPORT
/* One to three decimal digits, at most 100. Unlike --frames, zero (also
 * written "00" or "000") is valid: it means no pacing. */
static bool parse_poll_ms(const char *value, u32 *out) {
    u32 parsed = 0u;
    usize length = 0u;
    for (const char *p = value; *p != '\0'; ++p, ++length) {
        if (*p < '0' || *p > '9' || length >= 3u) return false;
        parsed = parsed * 10u + (u32)(*p - '0');
    }
    if (length == 0u || parsed > 100u) return false;
    *out = parsed;
    return true;
}

static bool parse_remote_key_id(const char *text, u8 out[8]) {
    u8 decoded[8];
    if (!text || strlen(text) != 16u) return false;
    for (usize i = 0u; i < 8u; ++i) {
        u32 value = 0u;
        for (u32 nibble = 0u; nibble < 2u; ++nibble) {
            char c = text[i * 2u + nibble];
            u32 digit;
            if (c >= '0' && c <= '9') digit = (u32)(c - '0');
            else if (c >= 'a' && c <= 'f') digit = (u32)(c - 'a') + 10u;
            else if (c >= 'A' && c <= 'F') digit = (u32)(c - 'A') + 10u;
            else return false;
            value = value * 16u + digit;
        }
        decoded[i] = (u8)value;
    }
    memcpy(out, decoded, 8u);
    return true;
}

static BreakRuntimeError run_remote_client(CoreAppRemoteConfig *config,
                                           const char *psk_env, u32 target_packets,
                                           const char *trace_path,
                                           const CoreAppConfig *app_config,
                                           bool voice_playback, int *out_exit_code) {
    CoreAppRemoteClient *client = NULL;
    CoreAppVoice *capture = NULL;
    AudioSystem *playback = NULL;
    AudioSystem *reference = NULL;
    FILE *trace = NULL;
    BreakRuntimeError result = BREAK_RUNTIME_OK;
    *out_exit_code = 2;
    if (!app_config) return BREAK_RUNTIME_INVALID;
    if (!core_app_net_take_secret_env(psk_env, config->psk, sizeof(config->psk))) {
        fprintf(stderr, "core_app: could not read --psk-env\n");
        return BREAK_RUNTIME_INVALID;
    }
    if (voice_playback) {
        config->voice_server_receive = true;
        if (app_config->audio_mode == CORE_APP_AUDIO_NULL) {
            playback = audio_system_create_ex(AUDIO_BACKEND_NULL);
        } else if (app_config->audio_mode == CORE_APP_AUDIO_DEVICE) {
            const AudioResult created = audio_system_create_named(
                AUDIO_BACKEND_DEFAULT, app_config->audio_device_name, &playback);
            if (created != AUDIO_OK) {
                fprintf(stderr, "core_app: remote voice playback device rejected\n");
                return BREAK_RUNTIME_REJECTED;
            }
            if (strcmp(audio_system_backend_name(playback), "Null") == 0) {
                audio_system_destroy(playback);
                fprintf(stderr, "core_app: remote voice playback device unavailable\n");
                return BREAK_RUNTIME_UNAVAILABLE;
            }
        } else {
            return BREAK_RUNTIME_INVALID;
        }
        if (!playback) {
            fprintf(stderr, "core_app: remote voice playback device unavailable\n");
            return BREAK_RUNTIME_UNAVAILABLE;
        }
        config->voice_playback = playback;
    }
    if (app_config->voice_mode != CORE_APP_VOICE_OFF) {
        AudioSystem *voice_reference = playback;
        if (app_config->voice_mode == CORE_APP_VOICE_FAKE) {
            reference = audio_system_create_ex(AUDIO_BACKEND_FAKE);
            voice_reference = reference;
        }
        if (!voice_reference) {
            result = BREAK_RUNTIME_UNAVAILABLE;
            goto done;
        }
        result = core_app_remote_capture_create(app_config, voice_reference, &capture);
        if (result != BREAK_RUNTIME_OK) {
            fprintf(stderr, "core_app: remote voice capture unavailable\n");
            goto done;
        }
        config->voice_capture = capture;
        config->voice_reference = reference;
        config->voice_capture_threaded = app_config->voice_mode == CORE_APP_VOICE_DEVICE;
    }
    result = core_app_remote_open(config, &client);
    if (result == BREAK_RUNTIME_OK) {
        trace = fopen(trace_path, "wb");
        if (!trace) {
            fprintf(stderr, "core_app: could not open remote trace %s\n", trace_path);
            result = BREAK_RUNTIME_FAILED;
        }
    }
    if (trace) {
        result = core_app_remote_run(client, target_packets, trace);
        if (fclose(trace) != 0 && result == BREAK_RUNTIME_OK) result = BREAK_RUNTIME_FAILED;
        trace = NULL;
    }
done:
    core_app_remote_destroy(client);
    core_app_voice_destroy(capture);
    if (reference) audio_system_destroy(reference);
    if (playback) audio_system_destroy(playback);
    *out_exit_code = result == BREAK_RUNTIME_OK ? 0 : 2;
    return result;
}
#endif

static void console_output(const char *line, void *user) {
    (void)user;
    fprintf(stderr, "core_app: %s\n", line);
}

static bool register_int_cvar(BreakCVarRegistry *cvars, const char *name, i64 value, i64 max,
                              const char *help) {
    BreakCVarDesc desc = {.name = name, .type = BREAK_CVAR_INT, .max_integer = max, .help = help};
    desc.default_value.integer = value;
    return break_cvar_register(cvars, &desc) == BREAK_CVAR_OK;
}

static bool register_string_cvar(BreakCVarRegistry *cvars, const char *name, const char *value,
                                 u32 flags, const char *help) {
    BreakCVarDesc desc = {.name = name, .type = BREAK_CVAR_STRING, .flags = flags, .help = help};
    desc.default_value.string = value;
    return break_cvar_register(cvars, &desc) == BREAK_CVAR_OK;
}

static bool register_cvars(BreakCVarRegistry *cvars, const CoreAppConfig *config) {
    BreakCVarDesc fixed_step = {
        .name = "app.fixed_step",
        .type = BREAK_CVAR_BOOL,
        .flags = BREAK_CVAR_REQUIRE_RESTART,
        .help = "advance by a fixed tick instead of wall time",
    };
    fixed_step.default_value.boolean = config->fixed_step;
    return register_int_cvar(cvars, "app.max_frames", config->max_frames, UINT32_MAX,
                             "stop after N ticks; 0 = no limit") &&
           break_cvar_register(cvars, &fixed_step) == BREAK_CVAR_OK &&
           register_string_cvar(cvars, "log.level", "info", 0u,
                                "minimum log level: trace|debug|info|warn|error|fatal") &&
           register_string_cvar(cvars, "log.file", "", BREAK_CVAR_REQUIRE_RESTART,
                                "append log records to this file; empty = off");
}

static bool set_string_cvar(BreakCVarRegistry *cvars, const char *name, const char *value) {
    BreakCVarValue cvar_value = {.string = value};
    return break_cvar_set(cvars, name, cvar_value, false) == BREAK_CVAR_OK;
}

/* log.level holds the lowercase name once parsed (indexed by LogLevel). */
static const char *const kLogLevelCVarNames[] = {"trace", "debug", "info",
                                                 "warn",  "error", "fatal"};

static int invalid_log_level(const char *value) {
    fprintf(stderr, "core_app: invalid log.level '%s'\n", value);
    return 2;
}

static bool set_int_cvar(BreakCVarRegistry *cvars, const char *name, u32 value) {
    BreakCVarValue cvar_value = {.integer = value};
    return break_cvar_set(cvars, name, cvar_value, false) == BREAK_CVAR_OK;
}

static int apply_console_arg(BreakConsole *console, int argc, char **argv, int *index) {
    bool assignment = strchr(argv[*index], '=') != NULL;
    int end = assignment || *index + 1 >= argc ? *index + 1 : *index + 2;
    BreakConsoleStatus status = BREAK_CONSOLE_OK;
    if (break_console_apply_args(console, end, argv, *index, NULL, &status) >= 0) {
        fprintf(stderr, "core_app: console argument %d (%s) failed: %s\n", *index, argv[*index],
                break_console_status_name(status));
        return 2;
    }
    if (!assignment) ++*index;
    return 0;
}

/* Every option the main loop reads with take_value, so the --config pre-pass
 * can skip their separate values (test_core_app_target_contract keeps the
 * list in sync). */
static const char *const kValueOptions[] = {
    "--config", "--render", "--audio", "--audio-device", "--voice-capture-device",
    "--voice-aligner-crossfade", "--voice-bypass", "--voice", "--assets", "--scenario",
    "--checkpoint", "--crash-context", "--level-users-replay", "--level-users-record",
    "--trace", "--trace-json", "--vfs-access-log", "--input-bindings", "--movie",
    "--environment-shake", "--environment-shake-radius", "--environment-shake-amount",
    "--screenshot", "--frames",
    "--log-level", "--log-file",
#if CORE_APP_NET_TRANSPORT
    "--bind", "--connect", "--client-ca", "--client-cert", "--client-key",
    "--client-key-id-hex", "--tls-cert", "--tls-key", "--psk-env", "--keyring-file",
    "--enroll-codes-file", "--enroll-per-ip-per-minute", "--port-file", "--net-poll-ms",
    "--identity-directory-file", "--identity-directory-shared-file",
    "--identity-directory-address", "--identity-directory-port", "--identity-directory-ca",
    "--identity-directory-cert", "--identity-directory-key",
    "--identity-directory-server-name", "--level-user-interest-radius",
    "--prediction-interest-radius", "--combat-projectile-damage-drop-per-meter",
    "--combat-projectile-damage-drop-min-distance", "--combat-weapon-spread-seed",
#endif
};

/* True when argv[index] consumes argv[index + 1] in the main loop: a value
 * option without "=" or a "+name"/"+exec" console argument without "=". */
static bool takes_next_argument(const char *arg) {
    if (arg[0] == '+') return arg[1] != '\0' && strchr(arg, '=') == NULL;
    for (usize i = 0u; i < sizeof(kValueOptions) / sizeof(kValueOptions[0]); ++i) {
        if (strcmp(arg, kValueOptions[i]) == 0) return true;
    }
    return false;
}

static int core_app_cli_main(int argc, char **argv, BreakConsole *console,
                             LogFileSink **log_sink) {
    BreakCVarRegistry *cvars = break_console_cvars(console);
    const char *config_path = NULL;
    BreakCVarValue cvar_value;
    /* --log-file keeps its path here (any length, like --trace), so argv order
     * decides against the CVar two ways: a later +log.file clears it, and a
     * later +exec that changes log.file away from the value snapshotted at the
     * last --log-file makes the CVar win. */
    const char *log_file_arg = NULL;
    char log_file_snapshot[BREAK_CVAR_STRING_CAPACITY] = "";
    CoreAppConfig config = {
        .asset_root = "assets/core_app",
        .render_mode = CORE_APP_RENDER_AUTO,
        .audio_mode = CORE_APP_AUDIO_DEVICE,
        .environment_shake_radius = 30.0f,
        .environment_shake_amount = 0.05f,
    };
    int exit_code = 2;
    const char *trace_json_path = NULL;
    bool trace_timestamps = false;
    LogLevel log_level = LOG_INFO;
    BreakRuntimeError result;
#if CORE_APP_CRASH_CONTEXT
    const char *crash_context = NULL;
    CoreAppDiagnosticsHooks diagnostics_hooks = {0};
    bool diagnostics_started = false;
#endif
    const char *remote_endpoint = NULL;
    bool projectile_option_seen = false;
    bool projectile_drop_option_seen = false;
    bool spread_option_seen = false;
    bool spread_seed_option_seen = false;
#if CORE_APP_NET_TRANSPORT
    CoreAppNetTransportConfig net_config = {0};
    CoreAppRemoteConfig remote_config = {0};
    CoreAppNetTransport *transport = NULL;
    CoreAppNetworkHooks net_hooks;
    char remote_host[256];
    bool net_option_seen = false;
    bool remote_option_seen = false;
    bool net_poll_option_seen = false;
    remote_config.io_timeout_ms = 3000u;
    memcpy(remote_config.key_id, "coreapp1", 8u);
#endif

    if (!register_cvars(cvars, &config)) return cli_error("could not register console variables");
#if CORE_APP_NET_TRANSPORT
    if (!register_int_cvar(cvars, "net.poll_ms", net_config.poll_ms, 100,
                           "network poll pacing in milliseconds; 0 = no pacing"))
        return cli_error("could not register console variables");
    {
        BreakCVarDesc invert_mouse = {
            .name = "cl.invert_mouse",
            .type = BREAK_CVAR_BOOL,
            .help = "negate the mouse pitch delta, the reference cl_invertMouse",
        };
        invert_mouse.default_value.boolean = false;
        if (break_cvar_register(cvars, &invert_mouse) != BREAK_CVAR_OK)
            return cli_error("could not register console variables");
    }
#endif
    for (int i = 1; i < argc; ++i) {
        const char *value = NULL;
        int matched = take_value(argc, argv, &i, "--config", &value);
        if (matched < 0) return cli_error("--config requires a nonempty path");
        if (matched == 0) {
            if (takes_next_argument(argv[i]) && i + 1 < argc) ++i;
            continue;
        }
        if (config_path) return cli_error("--config may be given only once");
        config_path = value;
    }
    if (config_path) {
        BreakConsoleStatus status = break_console_exec_file(console, config_path);
        if (status != BREAK_CONSOLE_OK) {
            fprintf(stderr, "core_app: could not apply --config %s: %s\n", config_path,
                    break_console_status_name(status));
            return 2;
        }
    }

    for (int i = 1; i < argc; ++i) {
        const char *value = NULL;
        int matched;
        if (argv[i][0] == '+' && argv[i][1] != '\0') {
            if (strncmp(argv[i], "+log.file", sizeof("+log.file") - 1u) == 0 &&
                (argv[i][sizeof("+log.file") - 1u] == '=' ||
                 argv[i][sizeof("+log.file") - 1u] == '\0')) {
                log_file_arg = NULL;
            }
            if (apply_console_arg(console, argc, argv, &i) != 0) return 2;
        } else if (take_value(argc, argv, &i, "--config", &value) != 0) {
            continue;
        } else if ((matched = take_value(argc, argv, &i, "--render", &value)) != 0) {
            if (matched < 0 || !parse_render(value, &config.render_mode))
                return cli_error("invalid --render value");
        } else if ((matched = take_value(argc, argv, &i, "--audio", &value)) != 0) {
            if (matched < 0 || !parse_audio(value, &config.audio_mode))
                return cli_error("invalid --audio value");
        } else if ((matched = take_value(argc, argv, &i, "--audio-device", &value)) != 0) {
            if (matched < 0) return cli_error("--audio-device requires a nonempty name");
            config.audio_device_name = value;
        } else if ((matched = take_value(argc, argv, &i, "--voice-capture-device", &value)) !=
                   0) {
            if (matched < 0) return cli_error("--voice-capture-device requires a nonempty name");
            config.voice_capture_device_name = value;
        } else if (strcmp(argv[i], "--voice-null-capture") == 0) {
            config.voice_null_capture = true;
        } else if (strcmp(argv[i], "--voice-aligner-sinc") == 0) {
            config.voice_aligner_sinc = true;
        } else if ((matched = take_value(argc, argv, &i, "--voice-aligner-crossfade", &value)) !=
                   0) {
            if (matched < 0 || !parse_frames(value, &config.voice_aligner_crossfade_frames) ||
                config.voice_aligner_crossfade_frames > 48000u)
                return cli_error("invalid --voice-aligner-crossfade value");
        } else if ((matched = take_value(argc, argv, &i, "--voice-bypass", &value)) != 0) {
            if (matched < 0 || !parse_voice_bypass(value, &config.voice_bypass_stages))
                return cli_error("invalid --voice-bypass value");
        } else if ((matched = take_value(argc, argv, &i, "--voice", &value)) != 0) {
            if (matched < 0 || !parse_voice(value, &config.voice_mode))
                return cli_error("invalid --voice value");
        } else if ((matched = take_value(argc, argv, &i, "--assets", &value)) != 0) {
            if (matched < 0) return cli_error("--assets requires a nonempty directory");
            config.asset_root = value;
        } else if ((matched = take_value(argc, argv, &i, "--scenario", &value)) != 0) {
            if (matched < 0) return cli_error("--scenario requires a nonempty path");
            config.scenario_path = value;
        } else if ((matched = take_value(argc, argv, &i, "--checkpoint", &value)) != 0) {
            if (matched < 0) return cli_error("--checkpoint requires a nonempty directory");
            config.checkpoint_dir = value;
        } else if ((matched = take_value(argc, argv, &i, "--crash-context", &value)) != 0) {
            if (matched < 0) return cli_error("--crash-context requires a nonempty directory");
#if CORE_APP_CRASH_CONTEXT
            crash_context = value;
#else
            return cli_error("--crash-context is unavailable in this build");
#endif
        } else if ((matched = take_value(argc, argv, &i, "--level-users-replay", &value)) != 0) {
            if (matched < 0) return cli_error("--level-users-replay requires a nonempty path");
            config.level_users_replay_path = value;
        } else if ((matched = take_value(argc, argv, &i, "--level-users-record", &value)) != 0) {
            if (matched < 0) return cli_error("--level-users-record requires a nonempty path");
#if CORE_APP_NET_TRANSPORT
            config.level_users_record_path = value;
            net_option_seen = true;
#else
            return cli_error("--level-users-record is unavailable in this build");
#endif
        } else if ((matched = take_value(argc, argv, &i, "--trace", &value)) != 0) {
            if (matched < 0) return cli_error("--trace requires a nonempty path");
            config.trace_path = value;
        } else if ((matched = take_value(argc, argv, &i, "--trace-json", &value)) != 0) {
            if (matched < 0) return cli_error("--trace-json requires a nonempty path");
            trace_json_path = value;
        } else if ((matched = take_value(argc, argv, &i, "--vfs-access-log", &value)) != 0) {
            if (matched < 0) return cli_error("--vfs-access-log requires a nonempty path");
            config.vfs_access_log_path = value;
        } else if ((matched = take_value(argc, argv, &i, "--input-bindings", &value)) != 0) {
            if (matched < 0) return cli_error("--input-bindings requires a nonempty path");
            config.input_bindings_path = value;
        } else if ((matched = take_value(argc, argv, &i, "--movie", &value)) != 0) {
            if (matched < 0) return cli_error("--movie requires a nonempty path");
            config.movie_path = value;
        } else if ((matched = take_value(argc, argv, &i, "--environment-shake", &value)) != 0) {
            Vec3 position;
            if (matched < 0 || !parse_environment_shake(value, &position)) {
                return cli_error("--environment-shake requires finite X,Y,Z");
            }
            config.environment_shake = true;
            config.environment_shake_position = position;
        } else if ((matched = take_value(argc, argv, &i, "--environment-shake-radius", &value)) != 0) {
            f32 radius;
            if (matched < 0 || !parse_finite_f32(value, &radius)) {
                return cli_error("--environment-shake-radius requires a finite value");
            }
            config.environment_shake = true;
            config.environment_shake_radius = radius;
            config.environment_shake_radius_override = true;
        } else if ((matched = take_value(argc, argv, &i, "--environment-shake-amount", &value)) != 0) {
            f32 amount;
            if (matched < 0 || !parse_finite_f32(value, &amount)) {
                return cli_error("--environment-shake-amount requires a finite value");
            }
            config.environment_shake = true;
            config.environment_shake_amount = amount;
            config.environment_shake_amount_override = true;
        } else if ((matched = take_value(argc, argv, &i, "--screenshot", &value)) != 0) {
            if (matched < 0) return cli_error("--screenshot requires a nonempty path");
            config.screenshot_path = value;
        } else if ((matched = take_value(argc, argv, &i, "--frames", &value)) != 0) {
            if (matched < 0 || !parse_frames(value, &config.max_frames))
                return cli_error("--frames requires a positive 32-bit integer");
            if (!set_int_cvar(cvars, "app.max_frames", config.max_frames))
                return cli_error("could not set app.max_frames");
        } else if ((matched = take_value(argc, argv, &i, "--log-level", &value)) != 0) {
            if (matched < 0) return cli_error("--log-level requires a nonempty value");
            if (!log_parse_level(value, &log_level) ||
                !set_string_cvar(cvars, "log.level", kLogLevelCVarNames[log_level]))
                return invalid_log_level(value);
        } else if ((matched = take_value(argc, argv, &i, "--log-file", &value)) != 0) {
            if (matched < 0) return cli_error("--log-file requires a nonempty path");
            if (break_cvar_get(cvars, "log.file", BREAK_CVAR_STRING, &cvar_value) != BREAK_CVAR_OK)
                return cli_error("could not read log.file");
            (void)snprintf(log_file_snapshot, sizeof(log_file_snapshot), "%s", cvar_value.string);
            log_file_arg = value;
        } else if ((matched = take_value(argc, argv, &i, "--connect", &value)) != 0) {
            if (matched < 0) return cli_error("--connect requires HOST:PORT");
            if (remote_endpoint) return cli_error("--connect may be given only once");
            remote_endpoint = value;
        } else if (strcmp(argv[i], "--combat-projectile") == 0) {
            projectile_option_seen = true;
#if CORE_APP_NET_TRANSPORT
            net_config.combat_projectile = true;
            net_option_seen = true;
#endif
        } else if (strcmp(argv[i], "--combat-auto-revive") == 0) {
#if CORE_APP_NET_TRANSPORT
            net_config.combat_auto_revive = true;
            net_option_seen = true;
#else
            return cli_error("--combat-auto-revive is unavailable in this build");
#endif
        } else if (strcmp(argv[i], "--combat-weapon-spread") == 0) {
            spread_option_seen = true;
#if CORE_APP_NET_TRANSPORT
            net_config.combat_weapon_spread = true;
            net_option_seen = true;
#endif
        } else if ((matched = take_value(argc, argv, &i, "--combat-weapon-spread-seed",
                                         &value)) != 0) {
            spread_seed_option_seen = true;
#if CORE_APP_NET_TRANSPORT
            if (matched < 0 || !parse_seed(value, &net_config.combat_spread_seed))
                return cli_error("invalid --combat-weapon-spread-seed value");
            net_option_seen = true;
#endif
        } else if ((matched = take_value(argc, argv, &i, "--combat-projectile-damage-drop-per-meter",
                                         &value)) != 0) {
            projectile_drop_option_seen = true;
#if CORE_APP_NET_TRANSPORT
            f32 parsed;
            if (matched < 0 || !parse_finite_f32(value, &parsed))
                return cli_error("invalid --combat-projectile-damage-drop-per-meter value");
            net_config.projectile_damage_drop_per_meter = parsed;
            net_option_seen = true;
#endif
        } else if ((matched = take_value(argc, argv, &i, "--combat-projectile-damage-drop-min-distance",
                                         &value)) != 0) {
            projectile_drop_option_seen = true;
#if CORE_APP_NET_TRANSPORT
            f32 parsed;
            if (matched < 0 || !parse_finite_f32(value, &parsed) ||
                !isfinite(parsed * parsed))
                return cli_error("invalid --combat-projectile-damage-drop-min-distance value");
            net_config.projectile_damage_drop_min_distance = parsed;
            net_option_seen = true;
#endif
#if CORE_APP_NET_TRANSPORT
        } else if ((matched = take_value(argc, argv, &i, "--client-ca", &value)) != 0) {
            if (matched < 0) return cli_error("--client-ca requires a nonempty path");
            remote_config.ca_file = value;
            net_option_seen = true;
            remote_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--client-cert", &value)) != 0) {
            if (matched < 0) return cli_error("--client-cert requires a nonempty path");
            remote_config.cert_file = value;
            net_option_seen = true;
            remote_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--client-key", &value)) != 0) {
            if (matched < 0) return cli_error("--client-key requires a nonempty path");
            remote_config.key_file = value;
            net_option_seen = true;
            remote_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--client-key-id-hex", &value)) != 0) {
            if (matched < 0 || !parse_remote_key_id(value, remote_config.key_id))
                return cli_error("--client-key-id-hex requires exactly 16 hexadecimal digits");
            net_option_seen = true;
            remote_option_seen = true;
        } else if (strcmp(argv[i], "--auto-fire") == 0) {
            remote_config.automatic_fire = true;
            net_option_seen = true;
            remote_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--bind", &value)) != 0) {
            if (matched < 0) return cli_error("--bind requires HOST:PORT");
            net_config.bind = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--tls-cert", &value)) != 0) {
            if (matched < 0) return cli_error("--tls-cert requires a nonempty path");
            net_config.tls_cert = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--tls-key", &value)) != 0) {
            if (matched < 0) return cli_error("--tls-key requires a nonempty path");
            net_config.tls_key = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--psk-env", &value)) != 0) {
            if (matched < 0) return cli_error("--psk-env requires a variable name");
            net_config.psk_env = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--keyring-file", &value)) != 0) {
            if (matched < 0) return cli_error("--keyring-file requires a nonempty path");
            net_config.keyring_file = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--enroll-codes-file", &value)) != 0) {
            if (matched < 0) return cli_error("--enroll-codes-file requires a nonempty path");
            net_config.enroll_codes_file = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--enroll-per-ip-per-minute", &value)) !=
                   0) {
            u32 per_minute = 0u;
            if (matched < 0 || !parse_frames(value, &per_minute))
                return cli_error("--enroll-per-ip-per-minute requires a positive 32-bit integer");
            net_config.enroll_per_ip_per_minute = per_minute;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--port-file", &value)) != 0) {
            if (matched < 0) return cli_error("--port-file requires a nonempty path");
            net_config.port_file = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--net-poll-ms", &value)) != 0) {
            u32 poll_ms = 0u;
            if (matched < 0 || !parse_poll_ms(value, &poll_ms))
                return cli_error("--net-poll-ms requires 0..100");
            if (!set_int_cvar(cvars, "net.poll_ms", poll_ms))
                return cli_error("could not set net.poll_ms");
            net_poll_option_seen = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--voice-relay") == 0) {
            net_config.voice_relay = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--aspect-replication") == 0) {
            net_config.aspect_replication = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--aspect-identity") == 0) {
            net_config.aspect_identity = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--combat") == 0) {
            config.combat = true;
            net_config.combat = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--world-replication") == 0) {
            net_config.world_replication = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--world-identity") == 0) {
            net_config.world_identity = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--world-reliable") == 0) {
            net_config.world_reliable_publish = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--prediction") == 0) {
            net_config.prediction = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--level-users") == 0) {
            net_config.level_users = true;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--identity-directory-file",
                                         &value)) != 0) {
            if (matched < 0) return cli_error("--identity-directory-file requires a nonempty path");
            net_config.identity_directory_file = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--identity-directory-shared-file",
                                         &value)) != 0) {
            if (matched < 0) {
                return cli_error("--identity-directory-shared-file requires a nonempty path");
            }
            net_config.identity_directory_shared_file = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--identity-directory-address",
                                         &value)) != 0) {
            if (matched < 0) {
                return cli_error("--identity-directory-address requires a nonempty value");
            }
            net_config.identity_directory_address = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--identity-directory-port",
                                         &value)) != 0) {
            u32 port = 0u;
            if (matched < 0 || !parse_frames(value, &port) || port == 0u ||
                port > 65535u) {
                return cli_error("--identity-directory-port requires 1..65535");
            }
            net_config.identity_directory_port = port;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--identity-directory-ca",
                                         &value)) != 0) {
            if (matched < 0) return cli_error("--identity-directory-ca requires a nonempty value");
            net_config.identity_directory_ca = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--identity-directory-cert",
                                         &value)) != 0) {
            if (matched < 0) {
                return cli_error("--identity-directory-cert requires a nonempty value");
            }
            net_config.identity_directory_cert = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--identity-directory-key",
                                         &value)) != 0) {
            if (matched < 0) return cli_error("--identity-directory-key requires a nonempty value");
            net_config.identity_directory_key = value;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--identity-directory-server-name",
                                         &value)) != 0) {
            if (matched < 0) {
                return cli_error("--identity-directory-server-name requires a nonempty value");
            }
            net_config.identity_directory_server_name = value;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--prediction-interest-same-group") == 0) {
            net_config.prediction_interest_same_group = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--interest-cull-fixed-objects") == 0) {
            net_config.interest_cull_fixed_objects = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--world-client-view") == 0) {
            net_config.world_client_view = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--prediction-anonymous") == 0) {
            net_config.prediction_anonymous = true;
            net_option_seen = true;
        } else if (strcmp(argv[i], "--prediction-identity-self-only") == 0) {
            net_config.prediction_identity_self_only = true;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--level-user-interest-radius",
                                         &value)) != 0) {
            u32 radius = 0u;
            if (matched < 0 || !parse_frames(value, &radius) ||
                radius > CORE_APP_NET_PREDICTION_INTEREST_RADIUS_MAX)
                return cli_error("--level-user-interest-radius requires 1..1000000");
            net_config.level_user_interest_radius = radius;
            net_option_seen = true;
        } else if ((matched = take_value(argc, argv, &i, "--prediction-interest-radius",
                                         &value)) != 0) {
            u32 radius = 0u;
            if (matched < 0 || !parse_frames(value, &radius) ||
                radius > CORE_APP_NET_PREDICTION_INTEREST_RADIUS_MAX)
                return cli_error("--prediction-interest-radius requires 1..1000000");
            net_config.prediction_interest_radius = radius;
            net_option_seen = true;
#endif
        } else if (strcmp(argv[i], "--trace-timestamps") == 0) {
            trace_timestamps = true;
        } else if (strcmp(argv[i], "--ai-occupancy-steering") == 0) {
            config.ai_occupancy_steering = true;
        } else if (strcmp(argv[i], "--fixed-step") == 0) {
            cvar_value.boolean = true;
            if (break_cvar_set(cvars, "app.fixed_step", cvar_value, false) != BREAK_CVAR_OK)
                return cli_error("could not set app.fixed_step");
        } else if (strcmp(argv[i], "--require-device") == 0) {
            config.require_device = true;
        } else if (strcmp(argv[i], "--network") == 0) {
#if CORE_APP_ENABLE_NETWORK
            config.network = true;
#else
            return cli_error("--network is unavailable in this build");
#endif
        } else {
            return cli_error("unknown or malformed argument");
        }
    }
    break_cvar_lock_startup(cvars);
    if (break_cvar_get(cvars, "app.max_frames", BREAK_CVAR_INT, &cvar_value) != BREAK_CVAR_OK)
        return cli_error("could not read app.max_frames");
    config.max_frames = (u32)cvar_value.integer;
    if (break_cvar_get(cvars, "app.fixed_step", BREAK_CVAR_BOOL, &cvar_value) != BREAK_CVAR_OK)
        return cli_error("could not read app.fixed_step");
    config.fixed_step = cvar_value.boolean;
#if CORE_APP_NET_TRANSPORT
    if (break_cvar_get(cvars, "net.poll_ms", BREAK_CVAR_INT, &cvar_value) != BREAK_CVAR_OK)
        return cli_error("could not read net.poll_ms");
    if ((u32)cvar_value.integer != net_config.poll_ms) net_option_seen = true;
    net_config.poll_ms = (u32)cvar_value.integer;
    if (break_cvar_get(cvars, "cl.invert_mouse", BREAK_CVAR_BOOL, &cvar_value) != BREAK_CVAR_OK)
        return cli_error("could not read cl.invert_mouse");
    remote_config.invert_mouse = cvar_value.boolean;
#endif
    fprintf(stderr, "core_app: event=console cvars=%u commands=%u config=%s\n",
            break_cvar_enumerate(cvars, NULL, NULL, NULL), break_console_command_count(console),
            config_path ? config_path : "none");
    if (break_cvar_get(cvars, "log.level", BREAK_CVAR_STRING, &cvar_value) != BREAK_CVAR_OK)
        return cli_error("could not read log.level");
    if (!log_parse_level(cvar_value.string, &log_level))
        return invalid_log_level(cvar_value.string);
    log_set_level(log_level);
    if (!set_string_cvar(cvars, "log.level", kLogLevelCVarNames[log_level]))
        return cli_error("could not set log.level");
    if (break_cvar_get(cvars, "log.file", BREAK_CVAR_STRING, &cvar_value) != BREAK_CVAR_OK)
        return cli_error("could not read log.file");
    {
        const char *log_path = log_file_arg && strcmp(cvar_value.string, log_file_snapshot) == 0
                                   ? log_file_arg
                                   : cvar_value.string;
        if (log_path[0] != '\0') {
            *log_sink = log_file_sink_open(log_path, log_level);
            if (!*log_sink) {
                fprintf(stderr, "core_app: could not open --log-file %s\n", log_path);
                return 2;
            }
        }
    }
    if (config.voice_mode == CORE_APP_VOICE_DEVICE && config.audio_mode != CORE_APP_AUDIO_DEVICE)
        return cli_error("--voice=device requires --audio=device");
    if ((config.voice_aligner_sinc || config.voice_aligner_crossfade_frames > 0u ||
         config.voice_bypass_stages != 0u) &&
        config.voice_mode == CORE_APP_VOICE_OFF)
        return cli_error("--voice-aligner-sinc/--voice-aligner-crossfade/--voice-bypass require --voice=fake|device");
    if (config.voice_null_capture && config.voice_mode != CORE_APP_VOICE_DEVICE)
        return cli_error("--voice-null-capture requires --voice=device");
    if (config.audio_device_name && config.audio_mode != CORE_APP_AUDIO_DEVICE)
        return cli_error("--audio-device requires --audio=device");
    if (config.voice_capture_device_name && config.voice_mode != CORE_APP_VOICE_DEVICE)
        return cli_error("--voice-capture-device requires --voice=device");
    if (config.voice_capture_device_name && config.voice_null_capture)
        return cli_error("--voice-capture-device conflicts with --voice-null-capture");
    if (config.level_users_replay_path && config.network)
        return cli_error("--level-users-replay conflicts with --network");
    if (trace_json_path && !config.trace_path)
        return cli_error("--trace-json requires --trace");
    if (trace_timestamps && !config.trace_path)
        return cli_error("--trace-timestamps requires --trace");
    if (trace_timestamps) {
        time_init();
        break_trace_core_app_set_clock(time_microseconds);
    }

#if !CORE_APP_NET_TRANSPORT
    if (remote_endpoint) return cli_error("--connect is unavailable in this build");
    if (projectile_option_seen)
        return cli_error("--combat-projectile is unavailable in this build");
    if (projectile_drop_option_seen)
        return cli_error("--combat-projectile-damage-drop is unavailable in this build");
    if (spread_option_seen || spread_seed_option_seen)
        return cli_error("--combat-weapon-spread is unavailable in this build");
#endif
#if CORE_APP_NET_TRANSPORT
    if (remote_option_seen && !remote_endpoint)
        return cli_error("client options require --connect");
    if (remote_endpoint) {
        remote_config.scenario_path = config.scenario_path;
        remote_config.input_bindings_path = config.input_bindings_path;
        if (!config.network || !net_config.world_replication)
            return cli_error("--connect requires --network --world-replication");
        if (!remote_config.ca_file || !net_config.psk_env || !config.trace_path) {
            return cli_error("--connect requires --client-ca, --psk-env and --trace");
        }
        if (remote_config.automatic_fire && !remote_config.scenario_path)
            return cli_error("--auto-fire requires --scenario");
        if ((!remote_config.cert_file) != (!remote_config.key_file))
            return cli_error("--client-cert and --client-key must be provided together");
        if (!core_app_remote_parse_endpoint(remote_endpoint, remote_host,
                                            sizeof(remote_host), &remote_config.port)) {
            return cli_error("invalid --connect value");
        }
        remote_config.host = remote_host;
        remote_config.level_users = net_config.level_users;
        remote_config.world_client_view = net_config.world_client_view;
        remote_config.world_identity = net_config.world_identity;
        remote_config.aspect_identity = net_config.aspect_identity;
        if (config.voice_mode != CORE_APP_VOICE_OFF && !net_config.voice_relay) {
            return cli_error("--voice=fake|device requires --voice-relay for remote upload");
        }
        if (net_config.voice_relay && config.audio_mode == CORE_APP_AUDIO_RECORD) {
            return cli_error("--voice-relay requires --audio=null|device for remote playback");
        }
        if (net_poll_option_seen || net_config.poll_ms != 0u ||
            net_config.bind || net_config.tls_cert || net_config.tls_key ||
            net_config.keyring_file || net_config.enroll_codes_file ||
            net_config.port_file ||
            net_config.aspect_replication || net_config.combat ||
            net_config.world_reliable_publish || net_config.prediction ||
            net_config.prediction_anonymous || net_config.prediction_identity_self_only ||
            net_config.prediction_interest_same_group ||
            net_config.interest_cull_fixed_objects ||
            net_config.identity_directory_file || net_config.identity_directory_shared_file ||
            net_config.identity_directory_address || net_config.identity_directory_ca ||
            net_config.identity_directory_cert || net_config.identity_directory_key ||
            net_config.identity_directory_server_name ||
            net_config.identity_directory_port != 0u ||
            net_config.level_user_interest_radius != 0u ||
            net_config.prediction_interest_radius != 0u ||
            config.level_users_record_path || config.require_device) {
            return cli_error("--connect conflicts with server-only options");
        }
    }
    if (!remote_endpoint && net_config.aspect_identity && !net_config.aspect_replication)
        return cli_error("--aspect-identity requires --aspect-replication");
    if (projectile_drop_option_seen && !net_config.combat_projectile)
        return cli_error("--combat-projectile-damage-drop requires --combat-projectile");
    if (spread_seed_option_seen && !spread_option_seen)
        return cli_error("--combat-weapon-spread-seed requires --combat-weapon-spread");
    if (spread_option_seen && !net_config.combat)
        return cli_error("--combat-weapon-spread requires --combat");
    if (projectile_option_seen && !net_config.combat)
        return cli_error("--combat-projectile requires --combat");
#if CORE_APP_NET_TRANSPORT
    if (net_config.combat_auto_revive && !net_config.combat)
        return cli_error("--combat-auto-revive requires --combat");
#endif
    if (net_config.combat && (!config.network || !net_config.aspect_replication))
        return cli_error("--combat requires --network --aspect-replication");
    if (net_option_seen && !config.network)
        return cli_error("network options require --network");
    {
        bool remote_identity = net_config.identity_directory_address != NULL ||
                               net_config.identity_directory_ca != NULL ||
                               net_config.identity_directory_cert != NULL ||
                               net_config.identity_directory_key != NULL ||
                               net_config.identity_directory_server_name != NULL ||
                               net_config.identity_directory_port != 0u;
        if (remote_identity &&
            (!net_config.identity_directory_address || net_config.identity_directory_port == 0u ||
             !net_config.identity_directory_ca || !net_config.identity_directory_cert ||
             !net_config.identity_directory_key)) {
            return cli_error(
                "remote identity directory requires --identity-directory-address, "
                "--identity-directory-port, --identity-directory-ca, "
                "--identity-directory-cert and --identity-directory-key");
        }
        if (remote_identity && !net_config.keyring_file)
            return cli_error("remote identity directory requires --keyring-file");
        if (remote_identity &&
            (net_config.identity_directory_file || net_config.identity_directory_shared_file)) {
            return cli_error(
                "remote identity directory conflicts with --identity-directory-file and "
                "--identity-directory-shared-file");
        }
    }
    if (net_config.identity_directory_shared_file && net_config.identity_directory_file) {
        return cli_error("--identity-directory-shared-file conflicts with --identity-directory-file");
    }
    if (net_config.identity_directory_shared_file && !net_config.keyring_file)
        return cli_error("--identity-directory-shared-file requires --keyring-file");
    if (net_config.world_identity && !net_config.world_replication)
        return cli_error("--world-identity requires --world-replication");
    if (net_config.world_reliable_publish && !net_config.world_replication)
        return cli_error("--world-reliable requires --world-replication");
    if (net_config.prediction_interest_same_group &&
        (!net_config.world_replication || !net_config.prediction))
        return cli_error("--prediction-interest-same-group requires --world-replication and --prediction");
    if (net_config.prediction_interest_same_group && net_config.prediction_anonymous)
        return cli_error("--prediction-interest-same-group conflicts with --prediction-anonymous");
    if (net_config.interest_cull_fixed_objects && net_config.level_user_interest_radius == 0u)
        return cli_error("--interest-cull-fixed-objects requires --level-user-interest-radius");
    if (net_config.level_user_interest_radius != 0u && !net_config.level_users)
        return cli_error("--level-user-interest-radius requires --level-users");
    if (net_config.prediction_anonymous &&
        (!net_config.world_replication || !net_config.prediction))
        return cli_error("--prediction-anonymous requires --world-replication and --prediction");
    if (net_config.prediction_identity_self_only &&
        (!net_config.world_replication || !net_config.prediction))
        return cli_error(
            "--prediction-identity-self-only requires --world-replication and --prediction");
    if (net_config.prediction_identity_self_only && net_config.prediction_anonymous)
        return cli_error(
            "--prediction-identity-self-only conflicts with --prediction-anonymous");
    if (net_config.world_client_view && !remote_endpoint &&
        (!net_config.world_replication || !net_config.prediction))
        return cli_error("--world-client-view requires --world-replication and --prediction");
    if (net_config.level_users && !remote_endpoint &&
        (!net_config.world_replication || !net_config.prediction))
        return cli_error("--level-users requires --world-replication and --prediction");
    if (net_config.prediction_interest_radius != 0u &&
        (!net_config.world_replication || !net_config.prediction))
        return cli_error("--prediction-interest-radius requires --world-replication and --prediction");
    if (net_config.enroll_codes_file && !net_config.keyring_file)
        return cli_error("--enroll-codes-file requires --keyring-file");
    if (net_config.enroll_per_ip_per_minute != 0u && !net_config.enroll_codes_file)
        return cli_error("--enroll-per-ip-per-minute requires --enroll-codes-file");
    if (config.network && !remote_endpoint) {
        char host[64];
        u16 port = 0u;
        if (!net_config.bind || !net_config.tls_cert || !net_config.tls_key ||
            (!net_config.psk_env == !net_config.keyring_file) || !net_config.port_file) {
            return cli_error(
                "--network requires --bind, --tls-cert, --tls-key, --port-file and exactly one"
                " of --psk-env and --keyring-file");
        }
        if (!core_app_net_parse_bind(net_config.bind, host, sizeof(host), &port))
            return cli_error("invalid --bind value");
        /* A write to a peer that already closed must fail with EPIPE and be
         * counted by the session layer instead of killing the process. */
#ifdef SIGPIPE
        signal(SIGPIPE, SIG_IGN);
#endif
        transport = core_app_net_transport_create(&net_config);
        if (!transport) return cli_error("invalid network configuration");
        core_app_net_transport_hooks(transport, &net_hooks);
        config.network_hooks = &net_hooks;
    }
#endif
#if CORE_APP_CRASH_CONTEXT
    if (crash_context) {
        CoreAppDiagnosticsSnapshot initial_snapshot;
        memset(&initial_snapshot, 0, sizeof(initial_snapshot));
        initial_snapshot.rhi_backend = requested_render_backend(config.render_mode);
        initial_snapshot.gpu_name = "pending";
        diagnostics_hooks.publish = core_app_diagnostics_publish;
        config.diagnostics = &diagnostics_hooks;
        if (!core_app_diagnostics_start(crash_context)) {
#if CORE_APP_NET_TRANSPORT
            core_app_net_transport_free(transport);
#endif
            return cli_error("could not start --crash-context");
        }
        diagnostics_started = true;
        core_app_diagnostics_publish(diagnostics_hooks.user, &initial_snapshot);
    }
#endif
    if (remote_endpoint) {
#if CORE_APP_NET_TRANSPORT
        result = run_remote_client(&remote_config, net_config.psk_env,
                                   config.max_frames, config.trace_path, &config,
                                   net_config.voice_relay, &exit_code);
#else
        result = BREAK_RUNTIME_UNAVAILABLE;
        exit_code = 2;
#endif
    } else {
        /* the movie's CVar nodes set the console's variables */
        config.cvars = cvars;
        result = core_app_run(&config, &exit_code);
    }
#if CORE_APP_CRASH_CONTEXT
    if (diagnostics_started) core_app_diagnostics_stop();
#endif
#if CORE_APP_NET_TRANSPORT
    core_app_net_transport_free(transport);
#endif
    if (result != BREAK_RUNTIME_OK)
        fprintf(stderr, "core_app: runtime returned %s\n", break_runtime_error_name(result));
    if (trace_json_path && !write_trace_json(config.trace_path, trace_json_path)) {
        fprintf(stderr, "core_app: could not write --trace-json %s\n", trace_json_path);
        if (exit_code == 0) exit_code = 2;
    }
    return exit_code;
}

static int core_app_main(int argc, char **argv) {
    BreakCVarRegistry *cvars;
    BreakConsole *console;
    LogFileSink *log_sink = NULL;
    int exit_code;
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        print_help();
        return 0;
    }
    cvars = break_cvar_create(32u);
    console = cvars ? break_console_create(cvars, console_output, NULL) : NULL;
    if (!console) {
        break_cvar_destroy(cvars);
        return cli_error("could not create the console");
    }
    exit_code = core_app_cli_main(argc, argv, console, &log_sink);
    log_file_sink_close(log_sink);
    break_console_destroy(console);
    break_cvar_destroy(cvars);
    return exit_code;
}

#if defined(_WIN32)
static bool windows_device_name_arg(char **argv, int index) {
    const char *arg = argv[index];
    if (index > 0 &&
        (strcmp(argv[index - 1], "--audio-device") == 0 ||
         strcmp(argv[index - 1], "--voice-capture-device") == 0)) {
        return true;
    }
    return strncmp(arg, "--audio-device=", sizeof("--audio-device=") - 1u) == 0 ||
           strncmp(arg, "--voice-capture-device=",
                   sizeof("--voice-capture-device=") - 1u) == 0;
}

static char *windows_utf8_arg(const wchar_t *arg) {
    int size = WideCharToMultiByte(CP_UTF8, 0, arg, -1, NULL, 0, NULL, NULL);
    char *result;
    if (size <= 0) return NULL;
    result = malloc((usize)size);
    if (!result) return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, arg, -1, result, size, NULL, NULL) != size) {
        free(result);
        return NULL;
    }
    return result;
}

int main(int argc, char **argv) {
    int wide_argc = 0;
    int i;
    int exit_code = 2;
    bool needed = false;
    LPWSTR *wide_argv;
    char **args;
    for (i = 0; i < argc; ++i) {
        if (windows_device_name_arg(argv, i)) {
            needed = true;
            break;
        }
    }
    if (!needed) return core_app_main(argc, argv);
    wide_argv = CommandLineToArgvW(GetCommandLineW(), &wide_argc);
    if (!wide_argv) return cli_error("could not read the Windows command line");
    if (wide_argc != argc) {
        LocalFree(wide_argv);
        return cli_error("could not match the Windows command line");
    }
    args = malloc(((usize)argc + 1u) * sizeof(*args));
    if (!args) {
        LocalFree(wide_argv);
        return cli_error("could not allocate the Windows command line");
    }
    memcpy(args, argv, ((usize)argc + 1u) * sizeof(*args));
    for (i = 0; i < argc; ++i) {
        if (!windows_device_name_arg(argv, i)) continue;
        args[i] = windows_utf8_arg(wide_argv[i]);
        if (!args[i]) break;
    }
    if (i == argc) {
        exit_code = core_app_main(argc, args);
    } else {
        cli_error("could not convert the Windows audio device name to UTF-8");
    }
    for (i = 0; i < argc; ++i) {
        if (args[i] != argv[i]) free(args[i]);
    }
    free(args);
    LocalFree(wide_argv);
    return exit_code;
}
#else
int main(int argc, char **argv) {
    return core_app_main(argc, argv);
}
#endif
