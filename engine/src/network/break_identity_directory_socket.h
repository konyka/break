#pragma once

#include <core/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakIdentityDirectorySocket BreakIdentityDirectorySocket;
typedef enum BreakIdentityDirectorySocketConnectResult {
    BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_ERROR = -1,
    BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_IN_PROGRESS = 0,
    BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECTED = 1
} BreakIdentityDirectorySocketConnectResult;
typedef enum BreakIdentityDirectorySocketPollResult {
    BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR = -1,
    BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_IDLE = 0,
    BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_READY = 1
} BreakIdentityDirectorySocketPollResult;

#define BREAK_IDENTITY_DIRECTORY_SOCKET_IO_WOULD_BLOCK (-1)
#define BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR (-2)

BreakIdentityDirectorySocket *break_identity_directory_socket_create(void);
BreakIdentityDirectorySocketConnectResult break_identity_directory_socket_connect(
    BreakIdentityDirectorySocket *socket, const char *address, u16 port);
BreakIdentityDirectorySocketPollResult break_identity_directory_socket_poll(
    BreakIdentityDirectorySocket *socket, bool *out_readable, bool *out_writable,
    bool *out_connected);
isize break_identity_directory_socket_read(
    BreakIdentityDirectorySocket *socket, void *out, usize capacity);
isize break_identity_directory_socket_write(
    BreakIdentityDirectorySocket *socket, const void *data, usize size);
int break_identity_directory_socket_error(const BreakIdentityDirectorySocket *socket);
void break_identity_directory_socket_close(BreakIdentityDirectorySocket *socket);

#ifdef BREAK_NET_TESTING
void break_identity_directory_socket_hold_connect_for_test(bool hold);
#endif

#ifdef __cplusplus
}
#endif
