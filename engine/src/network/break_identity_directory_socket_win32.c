#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "network/break_identity_directory_socket.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct BreakIdentityDirectorySocket {
    SOCKET fd;
    bool connecting;
    bool wsa_acquired;
    int last_error;
};

static SRWLOCK g_directory_wsa_lock = SRWLOCK_INIT;
static LONG g_directory_wsa_references = 0;

#ifdef BREAK_NET_TESTING
static bool g_directory_hold_connect = false;
void break_identity_directory_socket_hold_connect_for_test(bool hold)
{
    g_directory_hold_connect = hold;
}
#endif

static bool directory_wsa_acquire(void)
{
    bool ok = true;
    WSADATA data;
    AcquireSRWLockExclusive(&g_directory_wsa_lock);
    if (g_directory_wsa_references == 0) {
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
            ok = false;
        } else {
            g_directory_wsa_references = 1;
        }
    } else {
        ++g_directory_wsa_references;
    }
    ReleaseSRWLockExclusive(&g_directory_wsa_lock);
    return ok;
}

static void directory_wsa_release(void)
{
    AcquireSRWLockExclusive(&g_directory_wsa_lock);
    if (g_directory_wsa_references > 0) {
        --g_directory_wsa_references;
        if (g_directory_wsa_references == 0) WSACleanup();
    }
    ReleaseSRWLockExclusive(&g_directory_wsa_lock);
}

static bool directory_nonblocking(SOCKET fd)
{
    u_long enabled = 1u;
    int one = 1;
    if (ioctlsocket(fd, FIONBIO, &enabled) != 0) return false;
    (void)SetHandleInformation((HANDLE)fd, HANDLE_FLAG_INHERIT, 0);
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
    return true;
}

BreakIdentityDirectorySocket *break_identity_directory_socket_create(void)
{
    BreakIdentityDirectorySocket *sock;
    if (!directory_wsa_acquire()) return NULL;
    sock = calloc(1u, sizeof(*sock));
    if (sock == NULL) {
        directory_wsa_release();
        return NULL;
    }
    sock->fd = INVALID_SOCKET;
    sock->wsa_acquired = true;
    return sock;
}

BreakIdentityDirectorySocketConnectResult break_identity_directory_socket_connect(
    BreakIdentityDirectorySocket *sock, const char *address, u16 port)
{
    struct addrinfo hints;
    struct addrinfo *addresses = NULL;
    struct addrinfo *current;
    char service[6];
    int status;
    if (sock == NULL || sock->fd != INVALID_SOCKET || address == NULL ||
        address[0] == '\0' || port == 0u) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_ERROR;
    }
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
    (void)snprintf(service, sizeof(service), "%u", (unsigned)port);
    status = getaddrinfo(address, service, &hints, &addresses);
    if (status != 0 || addresses == NULL) {
        sock->last_error = status;
        return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_ERROR;
    }
    for (current = addresses; current != NULL; current = current->ai_next) {
        SOCKET fd = socket(current->ai_family, current->ai_socktype, current->ai_protocol);
        if (fd == INVALID_SOCKET) continue;
        if (!directory_nonblocking(fd)) {
            (void)closesocket(fd);
            continue;
        }
        sock->fd = fd;
        sock->connecting = true;
        sock->last_error = 0;
#ifdef BREAK_NET_TESTING
        if (g_directory_hold_connect) {
            freeaddrinfo(addresses);
            return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_IN_PROGRESS;
        }
#endif
        if (connect(fd, current->ai_addr, (int)current->ai_addrlen) == 0) {
            sock->connecting = false;
            freeaddrinfo(addresses);
            return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECTED;
        }
        status = WSAGetLastError();
        if (status == WSAEINPROGRESS || status == WSAEWOULDBLOCK ||
            status == WSAEALREADY || status == WSAEINTR) {
            sock->last_error = status;
            freeaddrinfo(addresses);
            return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_IN_PROGRESS;
        }
        sock->last_error = status;
        (void)closesocket(fd);
        sock->fd = INVALID_SOCKET;
        sock->connecting = false;
    }
    freeaddrinfo(addresses);
    return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_ERROR;
}

BreakIdentityDirectorySocketPollResult break_identity_directory_socket_poll(
    BreakIdentityDirectorySocket *sock, bool *out_readable, bool *out_writable,
    bool *out_connected)
{
    WSAPOLLFD descriptor;
    int result;
    if (out_readable != NULL) *out_readable = false;
    if (out_writable != NULL) *out_writable = false;
    if (out_connected != NULL) *out_connected = false;
    if (sock == NULL || sock->fd == INVALID_SOCKET) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
    }
    descriptor.fd = sock->fd;
    descriptor.events = POLLIN | POLLOUT;
    descriptor.revents = 0;
    result = WSAPoll(&descriptor, 1u, 0);
    if (result == SOCKET_ERROR) {
        sock->last_error = WSAGetLastError();
        return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
    }
#ifdef BREAK_NET_TESTING
    if (g_directory_hold_connect && sock->connecting) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_IDLE;
    }
#endif
    if (result > 0 && (descriptor.revents & POLLNVAL) != 0) {
        sock->last_error = WSAENOTSOCK;
        return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
    }
    if (result > 0 && sock->connecting && descriptor.revents != 0) {
        int error = 0;
        int error_size = sizeof(error);
        if (getsockopt(sock->fd, SOL_SOCKET, SO_ERROR, (char *)&error, &error_size) != 0) {
            sock->last_error = WSAGetLastError();
            return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
        }
        if (error != 0) {
            sock->last_error = error;
            return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
        }
        sock->connecting = false;
    }
    if (out_readable != NULL) *out_readable = (descriptor.revents & (POLLIN | POLLHUP)) != 0;
    if (out_writable != NULL) *out_writable = (descriptor.revents & POLLOUT) != 0;
    if (out_connected != NULL) *out_connected = !sock->connecting;
    if (result == 0 || descriptor.revents == 0) return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_IDLE;
    return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_READY;
}

isize break_identity_directory_socket_read(
    BreakIdentityDirectorySocket *sock, void *out, usize capacity)
{
    int result;
    if (sock == NULL || sock->fd == INVALID_SOCKET || (out == NULL && capacity != 0u)) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR;
    }
    if (capacity > (usize)INT_MAX) capacity = (usize)INT_MAX;
    result = recv(sock->fd, out, (int)capacity, 0);
    if (result >= 0) {
        sock->last_error = 0;
        return (isize)result;
    }
    sock->last_error = WSAGetLastError();
    if (sock->last_error == WSAEWOULDBLOCK || sock->last_error == WSAEINTR) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_WOULD_BLOCK;
    }
    return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR;
}

isize break_identity_directory_socket_write(
    BreakIdentityDirectorySocket *sock, const void *data, usize size)
{
    int result;
    if (sock == NULL || sock->fd == INVALID_SOCKET || (data == NULL && size != 0u)) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR;
    }
    if (size > (usize)INT_MAX) size = (usize)INT_MAX;
    result = send(sock->fd, data, (int)size, 0);
    if (result >= 0) {
        sock->last_error = 0;
        return (isize)result;
    }
    sock->last_error = WSAGetLastError();
    if (sock->last_error == WSAEWOULDBLOCK || sock->last_error == WSAEINTR) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_WOULD_BLOCK;
    }
    return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR;
}

int break_identity_directory_socket_error(const BreakIdentityDirectorySocket *sock)
{
    return sock != NULL ? sock->last_error : -1;
}

void break_identity_directory_socket_close(BreakIdentityDirectorySocket *sock)
{
    if (sock == NULL) return;
    if (sock->fd != INVALID_SOCKET) (void)closesocket(sock->fd);
    if (sock->wsa_acquired) directory_wsa_release();
    free(sock);
}
