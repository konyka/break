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
    struct sigaction action;
    bool crash_after_commit = false;
    bool port_file_durability_unknown = false;
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    const char *request_journal = NULL;
#endif
    int status = 0;
    int i;
    memset(&config, 0, sizeof(config));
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
    server = core_app_identity_directory_server_create(&config);
    if (server == NULL) return 1;
#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
    core_app_identity_directory_server_set_crash_after_commit_for_test(
        server, crash_after_commit);
    if (request_journal != NULL &&
        !core_app_identity_directory_server_set_request_journal_for_test(
            server, request_journal)) {
        (void)core_app_identity_directory_server_destroy(server);
        return 1;
    }
    if (port_file_durability_unknown) {
        core_app_identity_directory_server_inject_port_commit_for_test(
            server, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    }
#else
    (void)crash_after_commit;
    (void)port_file_durability_unknown;
#endif
    if (!core_app_identity_directory_server_start(server)) {
        (void)core_app_identity_directory_server_destroy(server);
        return 1;
    }
    while (g_directory_signal == 0) {
        if (!core_app_identity_directory_server_step(server, 10)) {
            status = 1;
            break;
        }
    }
    core_app_identity_directory_server_request_stop(server);
    if (!core_app_identity_directory_server_destroy(server)) status = 1;
    return status;
}
