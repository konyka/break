#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "core_app_identity_directory_server.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>

static volatile sig_atomic_t g_directory_signal = 0;

static void directory_signal_handler(int signal_number)
{
    (void)signal_number;
    g_directory_signal = 1;
}

typedef struct DirectoryMainDiagnostics {
    CoreAppIdentityDirectoryServer *server;
    CoreAppIdentityDirectoryServerStats stats;
} DirectoryMainDiagnostics;

static const char *directory_stage_name(CoreAppIdentityDirectoryServerStage stage)
{
    static const char *const names[CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COUNT] = {
        "none", "initialization", "lock", "read", "commit", "recovery", "response_send",
        "stop"
    };
    return stage < CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COUNT ? names[stage] : "invalid";
}

static const char *directory_result_name(CoreAppIdentityDirectoryServerResult result)
{
    static const char *const names[CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_COUNT] = {
        "none", "ok", "failed", "busy", "conflict", "retry_later", "timeout",
        "overloaded", "stale"
    };
    return result < CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_COUNT ? names[result] : "invalid";
}

static CoreAppIdentityDirectoryServerStageStats *directory_main_stage_stats(
    CoreAppIdentityDirectoryServerStats *stats, CoreAppIdentityDirectoryServerStage stage)
{
    switch (stage) {
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION:
        return &stats->initialization;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_LOCK:
        return &stats->lock;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_READ:
        return &stats->read;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COMMIT:
        return &stats->commit;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RECOVERY:
        return &stats->recovery;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RESPONSE_SEND:
        return &stats->response_send;
    case CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_STOP:
        return &stats->stop;
    default:
        return NULL;
    }
}

static void directory_main_account_without_server(
    DirectoryMainDiagnostics *diagnostics, CoreAppIdentityDirectoryServerStage stage,
    CoreAppIdentityDirectoryServerResult result)
{
    CoreAppIdentityDirectoryServerStageStats *stats =
        directory_main_stage_stats(&diagnostics->stats, stage);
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
        break;
    }
}

static void directory_main_diagnostic(void *user, CoreAppIdentityDirectoryServerStage stage,
                                      CoreAppIdentityDirectoryServerResult result, u64 revision)
{
    DirectoryMainDiagnostics *diagnostics = (DirectoryMainDiagnostics *)user;
    fprintf(stderr, "event=identity_directory_server stage=%s result=%s revision=%llu\n",
            directory_stage_name(stage), directory_result_name(result),
            (unsigned long long)revision);
    if (diagnostics->server != NULL) {
        diagnostics->stats = core_app_identity_directory_server_stats(diagnostics->server);
    } else {
        directory_main_account_without_server(diagnostics, stage, result);
    }
}

static void directory_main_print_stats(DirectoryMainDiagnostics *diagnostics)
{
    for (CoreAppIdentityDirectoryServerStage stage =
             CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION;
         stage < CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COUNT; ++stage) {
        const CoreAppIdentityDirectoryServerStageStats *stats =
            directory_main_stage_stats(&diagnostics->stats, stage);
        if (stats == NULL) continue;
        fprintf(stderr,
                "event=identity_directory_server_stats stage=%s ok=%llu failed=%llu busy=%llu "
                "conflict=%llu retry_later=%llu timeout=%llu overloaded=%llu stale=%llu\n",
                directory_stage_name(stage), (unsigned long long)stats->ok,
                (unsigned long long)stats->failed, (unsigned long long)stats->busy,
                (unsigned long long)stats->conflict, (unsigned long long)stats->retry_later,
                (unsigned long long)stats->timeout, (unsigned long long)stats->overloaded,
                (unsigned long long)stats->stale);
    }
}

static int directory_usage(const char *executable)
{
    fprintf(stderr,
            "usage: %s --bind HOST:PORT --tls-cert PATH --tls-key PATH "
            "--tls-client-ca PATH --storage PATH [--port-file PATH] [--initialize]\n",
            executable);
    return 2;
}

int main(int argc, char **argv)
{
    CoreAppIdentityDirectoryServerConfig config;
    CoreAppIdentityDirectoryServer *server;
    DirectoryMainDiagnostics diagnostics;
    struct sigaction action;
    bool destroyed;
    bool crash_after_commit = false;
    bool port_file_durability_unknown = false;
    bool cleanup_failure = false;
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    const char *request_journal = NULL;
#endif
    int status = 0;
    int i;
    memset(&config, 0, sizeof(config));
    memset(&diagnostics, 0, sizeof(diagnostics));
    for (i = 1; i < argc; ++i) {
        const char *option = argv[i];
        const char **destination = NULL;
        if (strcmp(option, "--initialize") == 0) {
            if (config.initialize) return directory_usage(argv[0]);
            config.initialize = true;
            continue;
        }
        if (strcmp(option, "--test-crash-after-commit") == 0) {
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
            if (crash_after_commit) return directory_usage(argv[0]);
            crash_after_commit = true;
            continue;
#else
            return directory_usage(argv[0]);
#endif
        }
        if (strcmp(option, "--test-port-file-durability-unknown") == 0) {
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
            if (port_file_durability_unknown) return directory_usage(argv[0]);
            port_file_durability_unknown = true;
            continue;
#else
            return directory_usage(argv[0]);
#endif
        }
        if (strcmp(option, "--test-cleanup-failure") == 0) {
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
            if (cleanup_failure) return directory_usage(argv[0]);
            cleanup_failure = true;
            continue;
#else
            return directory_usage(argv[0]);
#endif
        }
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
        if (strcmp(option, "--test-request-journal") == 0) {
            if (request_journal != NULL || i + 1 >= argc || argv[i + 1][0] == '\0') {
                return directory_usage(argv[0]);
            }
            request_journal = argv[++i];
            continue;
        }
#endif
        if (strcmp(option, "--bind") == 0) {
            destination = &config.bind;
        } else if (strcmp(option, "--tls-cert") == 0) {
            destination = &config.tls_cert;
        } else if (strcmp(option, "--tls-key") == 0) {
            destination = &config.tls_key;
        } else if (strcmp(option, "--tls-client-ca") == 0) {
            destination = &config.tls_client_ca;
        } else if (strcmp(option, "--storage") == 0) {
            destination = &config.storage;
        } else if (strcmp(option, "--port-file") == 0) {
            destination = &config.port_file;
        } else {
            return directory_usage(argv[0]);
        }
        if (*destination != NULL || i + 1 >= argc || argv[i + 1][0] == '\0') {
            return directory_usage(argv[0]);
        }
        *destination = argv[++i];
    }
    if (config.bind == NULL || config.tls_cert == NULL || config.tls_key == NULL ||
        config.tls_client_ca == NULL || config.storage == NULL) {
        return directory_usage(argv[0]);
    }
    memset(&action, 0, sizeof(action));
    action.sa_handler = directory_signal_handler;
    if (sigemptyset(&action.sa_mask) != 0 ||
        sigaction(SIGINT, &action, NULL) != 0 ||
        sigaction(SIGTERM, &action, NULL) != 0) {
        return 1;
    }
    config.diagnostic = directory_main_diagnostic;
    config.diagnostic_user = &diagnostics;
    server = core_app_identity_directory_server_create(&config);
    if (server == NULL) {
        directory_main_print_stats(&diagnostics);
        return 1;
    }
    diagnostics.server = server;
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    core_app_identity_directory_server_set_crash_after_commit_for_test(
        server, crash_after_commit);
    core_app_identity_directory_server_set_cleanup_failure_for_test(
        server, cleanup_failure);
    if (request_journal != NULL &&
        !core_app_identity_directory_server_set_request_journal_for_test(
            server, request_journal)) {
        status = 1;
        goto shutdown;
    }
    if (port_file_durability_unknown) {
        core_app_identity_directory_server_inject_port_commit_for_test(
            server, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    }
#else
    (void)crash_after_commit;
    (void)port_file_durability_unknown;
    (void)cleanup_failure;
#endif
    if (!core_app_identity_directory_server_start(server)) {
        status = 1;
        goto shutdown;
    }
    while (g_directory_signal == 0) {
        if (!core_app_identity_directory_server_step(server, 10)) {
            status = 1;
            break;
        }
    }
shutdown:
    core_app_identity_directory_server_request_stop(server);
    diagnostics.stats = core_app_identity_directory_server_stats(server);
    destroyed = core_app_identity_directory_server_destroy(server);
    if (!destroyed) status = 1;
    directory_main_print_stats(&diagnostics);
    return status;
}
