#if !defined(__APPLE__)
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "network/break_identity_directory_socket.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

struct BreakIdentityDirectorySocket {
    int fd;
    bool connecting;
    int last_error;
};

#ifdef BREAK_NET_TESTING
static bool g_directory_hold_connect = false;
void break_identity_directory_socket_hold_connect_for_test(bool hold)
{
    g_directory_hold_connect = hold;
}
#endif

static bool directory_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    int one = 1;
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return false;
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    return true;
}

BreakIdentityDirectorySocket *break_identity_directory_socket_create(void)
{
    BreakIdentityDirectorySocket *sock = calloc(1u, sizeof(*sock));
    if (sock != NULL) sock->fd = -1;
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
    if (sock == NULL || sock->fd >= 0 || address == NULL || address[0] == '\0' || port == 0u) {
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
        int fd = socket(current->ai_family, current->ai_socktype, current->ai_protocol);
        if (fd < 0) continue;
        if (!directory_nonblocking(fd)) {
            (void)close(fd);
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
        if (connect(fd, current->ai_addr, current->ai_addrlen) == 0) {
            sock->connecting = false;
            freeaddrinfo(addresses);
            return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECTED;
        }
        status = errno;
        if (status == EINPROGRESS || status == EWOULDBLOCK || status == EAGAIN || status == EINTR) {
            sock->last_error = status;
            freeaddrinfo(addresses);
            return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_IN_PROGRESS;
        }
        sock->last_error = status;
        (void)close(fd);
        sock->fd = -1;
        sock->connecting = false;
    }
    freeaddrinfo(addresses);
    return BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_ERROR;
}

BreakIdentityDirectorySocketPollResult break_identity_directory_socket_poll(
    BreakIdentityDirectorySocket *sock, bool *out_readable, bool *out_writable,
    bool *out_connected)
{
    struct pollfd descriptor;
    int result;
    if (out_readable != NULL) *out_readable = false;
    if (out_writable != NULL) *out_writable = false;
    if (out_connected != NULL) *out_connected = false;
    if (sock == NULL || sock->fd < 0) return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
    descriptor.fd = sock->fd;
    descriptor.events = POLLIN | POLLOUT;
    descriptor.revents = 0;
    result = poll(&descriptor, 1u, 0);
    if (result < 0) {
        sock->last_error = errno;
        return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
    }
#ifdef BREAK_NET_TESTING
    if (g_directory_hold_connect && sock->connecting) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_IDLE;
    }
#endif
    if (result > 0 && (descriptor.revents & POLLNVAL) != 0) {
        sock->last_error = EINVAL;
        return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
    }
    if (result > 0 && sock->connecting && descriptor.revents != 0) {
        int error = 0;
        socklen_t error_size = sizeof(error);
        if (getsockopt(sock->fd, SOL_SOCKET, SO_ERROR, &error, &error_size) != 0) {
            sock->last_error = errno;
            return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
        }
        if (error != 0) {
            sock->last_error = error;
            return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR;
        }
        sock->connecting = false;
    }
    if (out_readable != NULL) {
        *out_readable = (descriptor.revents & (POLLIN | POLLHUP)) != 0;
    }
    if (out_writable != NULL) *out_writable = (descriptor.revents & POLLOUT) != 0;
    if (out_connected != NULL) *out_connected = !sock->connecting;
    if (result == 0 || descriptor.revents == 0) return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_IDLE;
    return BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_READY;
}

isize break_identity_directory_socket_read(
    BreakIdentityDirectorySocket *sock, void *out, usize capacity)
{
    ssize_t result;
    if (sock == NULL || sock->fd < 0 || (out == NULL && capacity != 0u)) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR;
    }
    result = recv(sock->fd, out, capacity, 0);
    if (result >= 0) {
        sock->last_error = 0;
        return (isize)result;
    }
    sock->last_error = errno;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_WOULD_BLOCK;
    }
    return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR;
}

isize break_identity_directory_socket_write(
    BreakIdentityDirectorySocket *sock, const void *data, usize size)
{
    ssize_t result;
    int flags = 0;
    if (sock == NULL || sock->fd < 0 || (data == NULL && size != 0u)) {
        return BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR;
    }
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    result = send(sock->fd, data, size, flags);
    if (result >= 0) {
        sock->last_error = 0;
        return (isize)result;
    }
    sock->last_error = errno;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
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
    if (sock->fd >= 0) (void)close(sock->fd);
    free(sock);
}
