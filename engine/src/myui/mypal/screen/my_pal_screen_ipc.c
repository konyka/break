#if defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#elif defined(__linux__)
#define _GNU_SOURCE 1
#else
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#if defined(__QNXNTO__) && !defined(_QNX_SOURCE)
#define _QNX_SOURCE 1
#endif
#endif

#include "mypal/screen/my_pal_screen_ipc.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#if defined(MSG_NOSIGNAL) && !defined(__APPLE__)
#define IPC_SEND_FLAGS MSG_NOSIGNAL
#define IPC_NOSIGPIPE_REQUIRED 0
#elif defined(SO_NOSIGPIPE)
#define IPC_SEND_FLAGS 0
#define IPC_NOSIGPIPE_REQUIRED 1
#else
#error "my_pal_screen_ipc needs MSG_NOSIGNAL or SO_NOSIGPIPE"
#endif

#define IPC_HEADER_SIZE 16u
#define IPC_MAX_PAYLOAD (MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 4u)
#define IPC_MAX_FRAME (IPC_HEADER_SIZE + IPC_MAX_PAYLOAD)
#define IPC_OUT_CAPACITY (8u * IPC_MAX_FRAME)
#define IPC_CLIENT_EVENTS 8u
#define IPC_PARTIAL_FRAME_NS 1000000000ull
#define IPC_HELLO_GRACE_NS 1000000000ull
#define IPC_SERVICE_POLL_MS 1000
#define IPC_NS_PER_MS 1000000ull

typedef enum ipc_kind_t {
  IPC_HELLO = 1,
  IPC_CLIPBOARD_SET = 2,
  IPC_CLIPBOARD_GET = 3,
  IPC_CLIPBOARD_CLEAR = 4,
  IPC_IME_SUBSCRIBE = 5,
  IPC_IME_PREEDIT = 6,
  IPC_IME_COMMIT = 7,
  IPC_RESPONSE = 0x80,
  IPC_EVENT_PREEDIT = 0x81,
  IPC_EVENT_COMMIT = 0x82
} ipc_kind_t;

typedef struct ipc_connection_t {
  int fd;
  uint32_t id;
  bool subscribed;
  bool closing;
  bool hello_done;
  bool read_closed;
  uint64_t accepted_ns;
  uint64_t partial_since_ns;
  size_t in_length;
  size_t out_offset;
  size_t out_length;
  uint8_t in[IPC_MAX_FRAME];
  uint8_t out[IPC_OUT_CAPACITY];
} ipc_connection_t;

struct my_pal_screen_ipc_server_t {
  const my_allocator_t* allocator;
  char path[sizeof(((struct sockaddr_un*)0)->sun_path)];
  dev_t socket_dev;
  ino_t socket_ino;
  bool bound;
  int listen_fd;
  int wake_fds[2];
  pthread_t thread;
  bool thread_started;
  atomic_bool stopping;
  atomic_bool failed;
  uint32_t next_client_id;
  bool has_clipboard;
  size_t clipboard_length;
  char clipboard[MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 1u];
  ipc_connection_t* connections;
};

struct my_pal_screen_ipc_client_t {
  const my_allocator_t* allocator;
  pthread_mutex_t mutex;
  int fd;
  uint32_t timeout_ms;
  uint32_t next_request_id;
  size_t in_length;
  uint8_t in[IPC_MAX_FRAME];
  my_pal_screen_ipc_ime_event_t events[IPC_CLIENT_EVENTS];
  uint32_t event_head;
  uint32_t event_count;
};

static void ipc_put16(uint8_t* p, uint16_t value) {
  p[0] = (uint8_t)(value >> 8);
  p[1] = (uint8_t)value;
}

static void ipc_put32(uint8_t* p, uint32_t value) {
  p[0] = (uint8_t)(value >> 24);
  p[1] = (uint8_t)(value >> 16);
  p[2] = (uint8_t)(value >> 8);
  p[3] = (uint8_t)value;
}

static uint16_t ipc_get16(const uint8_t* p) {
  return (uint16_t)(((unsigned)p[0] << 8) | (unsigned)p[1]);
}

static uint32_t ipc_get32(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int32_t ipc_get_i32(const uint8_t* p) {
  uint32_t value = ipc_get32(p);
  if (value <= (uint32_t)INT32_MAX) return (int32_t)value;
  return -1 - (int32_t)(UINT32_MAX - value);
}

static uint64_t ipc_now_ns(void) {
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0u;
  return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

static int ipc_remaining_ms(uint64_t deadline_ns) {
  uint64_t now = ipc_now_ns();
  uint64_t remaining;
  if (now >= deadline_ns) return 0;
  remaining = (deadline_ns - now + IPC_NS_PER_MS - 1u) / IPC_NS_PER_MS;
  return remaining > (uint64_t)MY_PAL_SCREEN_IPC_MAX_TIMEOUT_MS
             ? (int)MY_PAL_SCREEN_IPC_MAX_TIMEOUT_MS
             : (int)remaining;
}

static void ipc_make_header(uint8_t* frame, uint8_t kind, uint32_t id,
                            uint32_t length) {
  memcpy(frame, "MYIP", 4u);
  ipc_put16(frame + 4u, MY_PAL_SCREEN_IPC_PROTOCOL_VERSION);
  frame[6] = kind;
  frame[7] = 0u;
  ipc_put32(frame + 8u, id);
  ipc_put32(frame + 12u, length);
}

static bool ipc_header_valid(const uint8_t* frame, uint32_t* payload_length) {
  if (memcmp(frame, "MYIP", 4u) != 0 ||
      ipc_get16(frame + 4u) != MY_PAL_SCREEN_IPC_PROTOCOL_VERSION ||
      frame[7] != 0u) {
    return false;
  }
  *payload_length = ipc_get32(frame + 12u);
  return *payload_length <= IPC_MAX_PAYLOAD;
}

static bool ipc_utf8_valid(const uint8_t* text, size_t length,
                           size_t* codepoints) {
  size_t i = 0u;
  size_t count = 0u;
  if (length > MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES) return false;
  while (i < length) {
    uint8_t a = text[i];
    size_t width;
    if (a == 0u) return false;
    if (a <= 0x7fu) {
      width = 1u;
    } else if (a >= 0xc2u && a <= 0xdfu) {
      if (length - i < 2u || (text[i + 1u] & 0xc0u) != 0x80u) return false;
      width = 2u;
    } else if (a >= 0xe0u && a <= 0xefu) {
      uint8_t b;
      if (length - i < 3u) return false;
      b = text[i + 1u];
      if ((text[i + 2u] & 0xc0u) != 0x80u ||
          (a == 0xe0u   ? (b < 0xa0u || b > 0xbfu)
           : a == 0xedu ? (b < 0x80u || b > 0x9fu)
                        : (b & 0xc0u) != 0x80u)) {
        return false;
      }
      width = 3u;
    } else if (a >= 0xf0u && a <= 0xf4u) {
      uint8_t b;
      if (length - i < 4u || (text[i + 2u] & 0xc0u) != 0x80u ||
          (text[i + 3u] & 0xc0u) != 0x80u) {
        return false;
      }
      b = text[i + 1u];
      if (a == 0xf0u   ? (b < 0x90u || b > 0xbfu)
          : a == 0xf4u ? (b < 0x80u || b > 0x8fu)
                       : (b & 0xc0u) != 0x80u) {
        return false;
      }
      width = 4u;
    } else {
      return false;
    }
    i += width;
    count++;
  }
  if (codepoints != NULL) *codepoints = count;
  return true;
}

static bool ipc_cstr_valid(const char* text, size_t* length,
                           size_t* codepoints) {
  size_t size = 0u;
  if (text == NULL) return false;
  while (size <= MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES && text[size] != '\0') size++;
  if (size > MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES ||
      !ipc_utf8_valid((const uint8_t*)text, size, codepoints)) {
    return false;
  }
  *length = size;
  return true;
}

static bool ipc_ime_payload_valid(const uint8_t* payload, size_t length,
                                  bool preedit) {
  size_t codepoints;
  int32_t cursor;
  if (length < 4u || !ipc_utf8_valid(payload + 4u, length - 4u, &codepoints)) {
    return false;
  }
  cursor = ipc_get_i32(payload);
  if (preedit) return cursor >= 0 && (size_t)cursor <= codepoints;
  return cursor == 0;
}

/* Absolute, fits sun_path, and the parent is a real directory owned by the
 * effective uid with no group/other permissions. */
static bool ipc_path_valid(const char* path, size_t* out_length) {
  char parent[sizeof(((struct sockaddr_un*)0)->sun_path)];
  struct stat info;
  const char* slash;
  size_t length;
  if (path == NULL || path[0] != '/') return false;
  length = strlen(path);
  if (length >= sizeof(parent)) return false;
  slash = strrchr(path, '/');
  if (slash[1] == '\0' || slash == path) return false;
  memcpy(parent, path, (size_t)(slash - path));
  parent[slash - path] = '\0';
  if (lstat(parent, &info) != 0 || !S_ISDIR(info.st_mode) ||
      info.st_uid != geteuid() || (info.st_mode & 077u) != 0u) {
    return false;
  }
  *out_length = length;
  return true;
}

/* Rejects a peer whose uid differs from ours where the OS reports it. */
static bool ipc_peer_trusted(int fd) {
#if defined(SO_PEERCRED) && defined(__linux__)
  struct ucred credentials;
  socklen_t size = (socklen_t)sizeof(credentials);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0 ||
      size != (socklen_t)sizeof(credentials)) {
    return false;
  }
  return credentials.uid == geteuid();
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || \
    defined(__OpenBSD__)
  uid_t uid;
  gid_t gid;
  if (getpeereid(fd, &uid, &gid) != 0) return false;
  return uid == geteuid();
#else
  (void)fd;
  return true;
#endif
}

static void ipc_fill_address(struct sockaddr_un* address, const char* path,
                             size_t length) {
  memset(address, 0, sizeof(*address));
  address->sun_family = AF_UNIX;
  memcpy(address->sun_path, path, length + 1u);
#if defined(__APPLE__) || defined(__QNXNTO__) || defined(__FreeBSD__)
  address->sun_len = (unsigned char)sizeof(*address);
#endif
}

static bool ipc_configure_fd(int fd, bool is_socket) {
  int flags = fcntl(fd, F_GETFD);
  if (flags < 0 || fcntl(fd, F_SETFD, flags | FD_CLOEXEC) != 0) return false;
  flags = fcntl(fd, F_GETFL);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) return false;
#if defined(SO_NOSIGPIPE)
  if (is_socket) {
    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) != 0 &&
        IPC_NOSIGPIPE_REQUIRED) {
      return false;
    }
  }
#else
  (void)is_socket;
#endif
  return true;
}

static int ipc_socket(void) {
  int type = SOCK_STREAM;
  int fd;
#if defined(SOCK_CLOEXEC)
  type |= SOCK_CLOEXEC;
#endif
  fd = socket(AF_UNIX, type, 0);
  if (fd >= 0 && !ipc_configure_fd(fd, true)) {
    close(fd);
    return -1;
  }
  return fd;
}

/* 1 ready, 0 deadline passed, -1 error. EINTR never extends the deadline. */
static int ipc_wait(int fd, short events, uint64_t deadline_ns) {
  for (;;) {
    struct pollfd pfd;
    int result;
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    result = poll(&pfd, 1u, ipc_remaining_ms(deadline_ns));
    if (result > 0) return (pfd.revents & POLLNVAL) != 0 ? -1 : 1;
    if (result == 0) {
      if (ipc_now_ns() >= deadline_ns) return 0;
      continue;
    }
    if (errno != EINTR) return -1;
  }
}

/* ---------------- server ---------------- */

static void ipc_connection_flush(ipc_connection_t* connection) {
  while (!connection->closing &&
         connection->out_offset < connection->out_length) {
    ssize_t written =
        send(connection->fd, connection->out + connection->out_offset,
             connection->out_length - connection->out_offset, IPC_SEND_FLAGS);
    if (written > 0) {
      connection->out_offset += (size_t)written;
    } else if (written < 0 && errno == EINTR) {
      continue;
    } else if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      return;
    } else {
      connection->closing = true;
    }
  }
  if (connection->out_offset == connection->out_length) {
    connection->out_offset = 0u;
    connection->out_length = 0u;
  }
}

static void ipc_connection_queue(ipc_connection_t* connection, uint8_t kind,
                                 uint32_t id, const uint8_t* prefix,
                                 size_t prefix_length, const uint8_t* body,
                                 size_t body_length) {
  size_t pending = connection->out_length - connection->out_offset;
  size_t length = IPC_HEADER_SIZE + prefix_length + body_length;
  uint8_t* frame;
  if (connection->closing) return;
  if (length > IPC_OUT_CAPACITY - pending) {
    connection->closing = true;
    return;
  }
  if (length > IPC_OUT_CAPACITY - connection->out_length) {
    memmove(connection->out, connection->out + connection->out_offset, pending);
    connection->out_offset = 0u;
    connection->out_length = pending;
  }
  frame = connection->out + connection->out_length;
  ipc_make_header(frame, kind, id, (uint32_t)(prefix_length + body_length));
  if (prefix_length > 0u) memcpy(frame + IPC_HEADER_SIZE, prefix, prefix_length);
  if (body_length > 0u) {
    memcpy(frame + IPC_HEADER_SIZE + prefix_length, body, body_length);
  }
  connection->out_length += length;
  ipc_connection_flush(connection);
}

static void ipc_respond(ipc_connection_t* connection, uint32_t id,
                        my_ret_t status, const uint8_t* body,
                        size_t body_length) {
  uint8_t prefix[4];
  ipc_put32(prefix, (uint32_t)status);
  ipc_connection_queue(connection, IPC_RESPONSE, id, prefix, sizeof(prefix),
                       body, body_length);
}

static void ipc_broadcast(my_pal_screen_ipc_server_t* server,
                          const ipc_connection_t* source, uint8_t kind,
                          const uint8_t* payload, size_t length) {
  uint32_t i;
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    ipc_connection_t* connection = &server->connections[i];
    if (connection->fd >= 0 && connection != source && connection->subscribed) {
      ipc_connection_queue(connection, kind, source->id, NULL, 0u, payload,
                           length);
    }
  }
}

static bool ipc_handle_request(my_pal_screen_ipc_server_t* server,
                               ipc_connection_t* connection,
                               const uint8_t* frame) {
  uint8_t kind = frame[6];
  uint32_t id = ipc_get32(frame + 8u);
  uint32_t length = ipc_get32(frame + 12u);
  const uint8_t* payload = frame + IPC_HEADER_SIZE;
  if (id == 0u || connection->hello_done != (kind != IPC_HELLO)) return false;
  switch (kind) {
    case IPC_HELLO: {
      uint8_t body[4];
      if (length != 0u) return false;
      connection->hello_done = true;
      ipc_put32(body, connection->id);
      ipc_respond(connection, id, MY_RET_OK, body, sizeof(body));
      return true;
    }
    case IPC_CLIPBOARD_SET:
      if (!ipc_utf8_valid(payload, length, NULL)) return false;
      memcpy(server->clipboard, payload, length);
      server->clipboard[length] = '\0';
      server->clipboard_length = length;
      server->has_clipboard = true;
      ipc_respond(connection, id, MY_RET_OK, NULL, 0u);
      return true;
    case IPC_CLIPBOARD_GET:
      if (length != 0u) return false;
      if (server->has_clipboard) {
        ipc_respond(connection, id, MY_RET_OK, (const uint8_t*)server->clipboard,
                    server->clipboard_length);
      } else {
        ipc_respond(connection, id, MY_RET_NOT_FOUND, NULL, 0u);
      }
      return true;
    case IPC_CLIPBOARD_CLEAR:
      if (length != 0u) return false;
      server->has_clipboard = false;
      server->clipboard_length = 0u;
      ipc_respond(connection, id, MY_RET_OK, NULL, 0u);
      return true;
    case IPC_IME_SUBSCRIBE:
      if (length != 1u || payload[0] > 1u) return false;
      connection->subscribed = payload[0] != 0u;
      ipc_respond(connection, id, MY_RET_OK, NULL, 0u);
      return true;
    case IPC_IME_PREEDIT:
    case IPC_IME_COMMIT: {
      bool preedit = kind == IPC_IME_PREEDIT;
      if (!ipc_ime_payload_valid(payload, length, preedit)) return false;
      ipc_broadcast(server, connection,
                    preedit ? IPC_EVENT_PREEDIT : IPC_EVENT_COMMIT, payload,
                    length);
      ipc_respond(connection, id, MY_RET_OK, NULL, 0u);
      return true;
    }
    default:
      return false;
  }
}

static bool ipc_connection_has_room(const ipc_connection_t* connection) {
  return IPC_OUT_CAPACITY - (connection->out_length - connection->out_offset) >=
         IPC_MAX_FRAME;
}

/* Handles buffered frames while a worst-case reply still fits, so a client
 * that pipelines faster than it reads is throttled through the socket
 * buffer instead of overflowing its reply queue. */
static void ipc_connection_process(my_pal_screen_ipc_server_t* server,
                                   ipc_connection_t* connection) {
  size_t used = 0u;
  bool consumed = false;
  while (!connection->closing &&
         connection->in_length - used >= IPC_HEADER_SIZE &&
         ipc_connection_has_room(connection)) {
    uint32_t payload_length;
    size_t frame_length;
    if (!ipc_header_valid(connection->in + used, &payload_length)) {
      connection->closing = true;
      return;
    }
    frame_length = IPC_HEADER_SIZE + payload_length;
    if (connection->in_length - used < frame_length) break;
    if (!ipc_handle_request(server, connection, connection->in + used)) {
      connection->closing = true;
      return;
    }
    used += frame_length;
    consumed = true;
  }
  if (used > 0u) {
    connection->in_length -= used;
    memmove(connection->in, connection->in + used, connection->in_length);
  }
  if (connection->in_length == 0u || !ipc_connection_has_room(connection)) {
    connection->partial_since_ns = 0u;
  } else if (consumed || connection->partial_since_ns == 0u) {
    connection->partial_since_ns = ipc_now_ns();
    if (connection->partial_since_ns == 0u) connection->partial_since_ns = 1u;
  }
}

static bool ipc_connection_wants_input(const ipc_connection_t* connection) {
  return !connection->read_closed && !connection->closing &&
         connection->in_length < sizeof(connection->in) &&
         ipc_connection_has_room(connection);
}

static void ipc_connection_read(my_pal_screen_ipc_server_t* server,
                                ipc_connection_t* connection) {
  ssize_t count;
  if (!ipc_connection_wants_input(connection)) return;
  do {
    count = recv(connection->fd, connection->in + connection->in_length,
                 sizeof(connection->in) - connection->in_length, 0);
  } while (count < 0 && errno == EINTR);
  if (count == 0) {
    connection->read_closed = true;
  } else if (count < 0) {
    if (errno != EAGAIN && errno != EWOULDBLOCK) connection->closing = true;
    return;
  } else {
    connection->in_length += (size_t)count;
  }
  ipc_connection_process(server, connection);
}

static void ipc_connection_close(ipc_connection_t* connection) {
  close(connection->fd);
  connection->fd = -1;
  connection->subscribed = false;
  connection->closing = false;
  connection->hello_done = false;
  connection->read_closed = false;
  connection->partial_since_ns = 0u;
  connection->in_length = 0u;
  connection->out_offset = 0u;
  connection->out_length = 0u;
}

static void ipc_close_finished(my_pal_screen_ipc_server_t* server) {
  uint64_t now = ipc_now_ns();
  uint32_t i;
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    ipc_connection_t* connection = &server->connections[i];
    if (connection->fd < 0) continue;
    if ((connection->partial_since_ns != 0u &&
         now - connection->partial_since_ns >= IPC_PARTIAL_FRAME_NS) ||
        (!connection->hello_done &&
         now - connection->accepted_ns >= IPC_HELLO_GRACE_NS)) {
      connection->closing = true;
    }
    if (connection->read_closed &&
        connection->out_length == connection->out_offset) {
      connection->closing = true;
    }
    if (connection->closing) ipc_connection_close(connection);
  }
}

static ipc_connection_t* ipc_free_slot(my_pal_screen_ipc_server_t* server) {
  uint32_t i;
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    if (server->connections[i].fd < 0) return &server->connections[i];
  }
  return NULL;
}

static void ipc_server_accept(my_pal_screen_ipc_server_t* server) {
  uint32_t accepted;
  for (accepted = 0u; accepted <= MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++accepted) {
    ipc_connection_t* slot;
    uint32_t i;
#if defined(__linux__) && defined(SOCK_CLOEXEC)
    int fd = accept4(server->listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
#else
    int fd = accept(server->listen_fd, NULL, NULL);
#endif
    if (fd < 0) {
      if (errno == EINTR) continue;
      return;
    }
    if (!ipc_configure_fd(fd, true) || !ipc_peer_trusted(fd)) {
      close(fd);
      continue;
    }
    slot = ipc_free_slot(server);
    if (slot == NULL) {
      for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
        ipc_connection_read(server, &server->connections[i]);
      }
      ipc_close_finished(server);
      slot = ipc_free_slot(server);
    }
    if (slot == NULL) {
      close(fd);
      continue;
    }
    slot->fd = fd;
    slot->accepted_ns = ipc_now_ns();
    server->next_client_id++;
    if (server->next_client_id == 0u) server->next_client_id = 1u;
    slot->id = server->next_client_id;
  }
}

static int ipc_service_timeout(const my_pal_screen_ipc_server_t* server) {
  uint64_t now = ipc_now_ns();
  uint64_t timeout_ns = (uint64_t)IPC_SERVICE_POLL_MS * IPC_NS_PER_MS;
  uint32_t i;
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    const ipc_connection_t* connection = &server->connections[i];
    uint64_t expires;
    if (connection->fd < 0) continue;
    if (!connection->hello_done) {
      expires = connection->accepted_ns + IPC_HELLO_GRACE_NS;
      if (expires <= now) return 0;
      if (expires - now < timeout_ns) timeout_ns = expires - now;
    }
    if (connection->partial_since_ns == 0u) continue;
    expires = connection->partial_since_ns + IPC_PARTIAL_FRAME_NS;
    if (expires <= now) return 0;
    if (expires - now < timeout_ns) timeout_ns = expires - now;
  }
  return (int)((timeout_ns + IPC_NS_PER_MS - 1u) / IPC_NS_PER_MS);
}

static void* ipc_server_main(void* opaque) {
  my_pal_screen_ipc_server_t* server = (my_pal_screen_ipc_server_t*)opaque;
  while (!atomic_load_explicit(&server->stopping, memory_order_acquire)) {
    struct pollfd fds[2u + MY_PAL_SCREEN_IPC_MAX_CLIENTS];
    ipc_connection_t* polled[MY_PAL_SCREEN_IPC_MAX_CLIENTS];
    nfds_t count = 2u;
    nfds_t i;
    int result;
    fds[0].fd = server->wake_fds[0];
    fds[0].events = POLLIN;
    fds[1].fd = server->listen_fd;
    fds[1].events = POLLIN;
    for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
      ipc_connection_t* connection = &server->connections[i];
      if (connection->fd < 0) continue;
      fds[count].fd = connection->fd;
      fds[count].events = ipc_connection_wants_input(connection) ? POLLIN : 0;
      if (connection->out_length > connection->out_offset) {
        fds[count].events |= POLLOUT;
      }
      polled[count - 2u] = connection;
      count++;
    }
    for (i = 0u; i < count; ++i) fds[i].revents = 0;
    result = poll(fds, count, ipc_service_timeout(server));
    if (result < 0) {
      if (errno == EINTR) continue;
      atomic_store_explicit(&server->failed, true, memory_order_release);
      break;
    }
    if ((fds[0].revents & POLLIN) != 0) {
      uint8_t buffer[16];
      while (read(server->wake_fds[0], buffer, sizeof(buffer)) > 0) {
      }
    }
    for (i = 2u; i < count; ++i) {
      ipc_connection_t* connection = polled[i - 2u];
      short revents = fds[i].revents;
      if ((revents & POLLNVAL) != 0) connection->closing = true;
      if ((revents & POLLOUT) != 0) {
        ipc_connection_flush(connection);
        ipc_connection_process(server, connection);
      }
      if ((revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        ipc_connection_read(server, connection);
      }
    }
    ipc_close_finished(server);
    if ((fds[1].revents & POLLIN) != 0) ipc_server_accept(server);
  }
  if (atomic_load_explicit(&server->failed, memory_order_acquire)) {
    uint32_t i;
    for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
      if (server->connections[i].fd >= 0) {
        ipc_connection_close(&server->connections[i]);
      }
    }
    (void)shutdown(server->listen_fd, SHUT_RDWR);
  }
  return NULL;
}

static my_ret_t ipc_reclaim_stale_path(const char* path, size_t length) {
  struct sockaddr_un address;
  struct stat before;
  struct stat after;
  int probe;
  int result;
  if (lstat(path, &before) != 0) return errno == ENOENT ? MY_RET_OK : MY_RET_FAIL;
  if (!S_ISSOCK(before.st_mode) || before.st_uid != geteuid()) return MY_RET_FAIL;
  probe = ipc_socket();
  if (probe < 0) return MY_RET_FAIL;
  ipc_fill_address(&address, path, length);
  result = connect(probe, (struct sockaddr*)&address, (socklen_t)sizeof(address));
  if (result == 0 || errno != ECONNREFUSED) {
    close(probe);
    return MY_RET_FAIL;
  }
  close(probe);
  if (lstat(path, &after) != 0 || !S_ISSOCK(after.st_mode) ||
      after.st_dev != before.st_dev || after.st_ino != before.st_ino ||
      unlink(path) != 0) {
    return MY_RET_FAIL;
  }
  return MY_RET_OK;
}

static void ipc_server_release(my_pal_screen_ipc_server_t* server) {
  uint32_t i;
  struct stat info;
  if (server->thread_started) {
    uint8_t value = 1u;
    ssize_t written;
    atomic_store_explicit(&server->stopping, true, memory_order_release);
    do {
      written = write(server->wake_fds[1], &value, 1u);
    } while (written < 0 && errno == EINTR);
    pthread_join(server->thread, NULL);
  }
  if (server->connections != NULL) {
    for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
      if (server->connections[i].fd >= 0) close(server->connections[i].fd);
    }
  }
  if (server->listen_fd >= 0) close(server->listen_fd);
  if (server->wake_fds[0] >= 0) close(server->wake_fds[0]);
  if (server->wake_fds[1] >= 0) close(server->wake_fds[1]);
  if (server->bound && lstat(server->path, &info) == 0 &&
      S_ISSOCK(info.st_mode) && info.st_dev == server->socket_dev &&
      info.st_ino == server->socket_ino) {
    (void)unlink(server->path);
  }
  my_mem_free(server->allocator, server->connections);
  my_mem_free(server->allocator, server);
}

my_ret_t my_pal_screen_ipc_server_start(
    const my_allocator_t* allocator, const char* socket_path,
    my_pal_screen_ipc_server_t** out_server) {
  my_pal_screen_ipc_server_t* server;
  struct sockaddr_un address;
  struct stat info;
  size_t length;
  my_ret_t result;
  uint32_t i;
  if (out_server == NULL) return MY_RET_INVALID_PARAMS;
  *out_server = NULL;
  if (!ipc_path_valid(socket_path, &length)) return MY_RET_INVALID_PARAMS;
  server = (my_pal_screen_ipc_server_t*)my_mem_calloc(allocator, 1u,
                                                      sizeof(*server));
  if (server == NULL) return MY_RET_OOM;
  server->allocator = allocator;
  server->listen_fd = -1;
  server->wake_fds[0] = -1;
  server->wake_fds[1] = -1;
  memcpy(server->path, socket_path, length + 1u);
  atomic_init(&server->stopping, false);
  atomic_init(&server->failed, false);
  server->connections = (ipc_connection_t*)my_mem_calloc(
      allocator, MY_PAL_SCREEN_IPC_MAX_CLIENTS, sizeof(ipc_connection_t));
  if (server->connections == NULL) {
    ipc_server_release(server);
    return MY_RET_OOM;
  }
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    server->connections[i].fd = -1;
  }
  result = ipc_reclaim_stale_path(socket_path, length);
  if (result != MY_RET_OK) goto failure;
  result = MY_RET_FAIL;
#if defined(__linux__) && defined(O_CLOEXEC)
  if (pipe2(server->wake_fds, O_CLOEXEC | O_NONBLOCK) != 0) {
#else
  if (pipe(server->wake_fds) != 0) {
#endif
    server->wake_fds[0] = -1;
    server->wake_fds[1] = -1;
    goto failure;
  }
  if (!ipc_configure_fd(server->wake_fds[0], false) ||
      !ipc_configure_fd(server->wake_fds[1], false)) {
    goto failure;
  }
  server->listen_fd = ipc_socket();
  if (server->listen_fd < 0) goto failure;
  ipc_fill_address(&address, socket_path, length);
  if (bind(server->listen_fd, (struct sockaddr*)&address,
           (socklen_t)sizeof(address)) != 0) {
    goto failure;
  }
  if (lstat(socket_path, &info) != 0) {
    (void)unlink(socket_path);
    goto failure;
  }
  server->bound = true;
  server->socket_dev = info.st_dev;
  server->socket_ino = info.st_ino;
  if (chmod(socket_path, S_IRUSR | S_IWUSR) != 0 ||
      lstat(socket_path, &info) != 0 || !S_ISSOCK(info.st_mode) ||
      info.st_dev != server->socket_dev || info.st_ino != server->socket_ino ||
      info.st_uid != geteuid() || (info.st_mode & 0777u) != 0600u) {
    goto failure;
  }
  if (listen(server->listen_fd, (int)MY_PAL_SCREEN_IPC_MAX_CLIENTS) != 0) {
    goto failure;
  }
  if (pthread_create(&server->thread, NULL, ipc_server_main, server) != 0) {
    goto failure;
  }
  server->thread_started = true;
  *out_server = server;
  return MY_RET_OK;
failure:
  ipc_server_release(server);
  return result;
}

void my_pal_screen_ipc_server_destroy(my_pal_screen_ipc_server_t* server) {
  if (server != NULL) ipc_server_release(server);
}

/* ---------------- client ---------------- */

static void ipc_client_close(my_pal_screen_ipc_client_t* client) {
  if (client->fd >= 0) close(client->fd);
  client->fd = -1;
  client->in_length = 0u;
}

static bool ipc_client_send(my_pal_screen_ipc_client_t* client,
                            const uint8_t* frame, size_t length,
                            uint64_t deadline_ns) {
  size_t offset = 0u;
  while (offset < length) {
    ssize_t written =
        send(client->fd, frame + offset, length - offset, IPC_SEND_FLAGS);
    if (written > 0) {
      offset += (size_t)written;
    } else if (written < 0 && errno == EINTR) {
      continue;
    } else if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      if (ipc_wait(client->fd, POLLOUT, deadline_ns) != 1) return false;
    } else {
      return false;
    }
  }
  return true;
}

/* 1 frame, 0 deadline passed, -1 transport or framing error. */
static int ipc_client_read_frame(my_pal_screen_ipc_client_t* client,
                                 uint8_t* frame, uint64_t deadline_ns) {
  for (;;) {
    int wait;
    ssize_t count;
    if (client->in_length >= IPC_HEADER_SIZE) {
      uint32_t payload_length;
      size_t frame_length;
      if (!ipc_header_valid(client->in, &payload_length)) return -1;
      frame_length = IPC_HEADER_SIZE + payload_length;
      if (client->in_length >= frame_length) {
        memcpy(frame, client->in, frame_length);
        client->in_length -= frame_length;
        memmove(client->in, client->in + frame_length, client->in_length);
        return 1;
      }
    }
    wait = ipc_wait(client->fd, POLLIN, deadline_ns);
    if (wait != 1) return wait;
    do {
      count = recv(client->fd, client->in + client->in_length,
                   sizeof(client->in) - client->in_length, 0);
    } while (count < 0 && errno == EINTR);
    if (count > 0) {
      client->in_length += (size_t)count;
    } else if (count == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
      return -1;
    }
  }
}

static bool ipc_client_queue_event(my_pal_screen_ipc_client_t* client,
                                   const uint8_t* frame) {
  my_pal_screen_ipc_ime_event_t* event;
  uint8_t kind = frame[6];
  uint32_t source = ipc_get32(frame + 8u);
  uint32_t length = ipc_get32(frame + 12u);
  const uint8_t* payload = frame + IPC_HEADER_SIZE;
  bool preedit = kind == IPC_EVENT_PREEDIT;
  if ((!preedit && kind != IPC_EVENT_COMMIT) || source == 0u ||
      !ipc_ime_payload_valid(payload, length, preedit) ||
      client->event_count == IPC_CLIENT_EVENTS) {
    return false;
  }
  event = &client->events[(client->event_head + client->event_count) %
                          IPC_CLIENT_EVENTS];
  event->type =
      preedit ? MY_PAL_SCREEN_IPC_IME_PREEDIT : MY_PAL_SCREEN_IPC_IME_COMMIT;
  event->source_client_id = source;
  event->cursor = ipc_get_i32(payload);
  event->length = length - 4u;
  memcpy(event->text, payload + 4u, event->length);
  event->text[event->length] = '\0';
  client->event_count++;
  return true;
}

static void ipc_client_pop_event(my_pal_screen_ipc_client_t* client,
                                 my_pal_screen_ipc_ime_event_t* out_event) {
  *out_event = client->events[client->event_head];
  client->event_head = (client->event_head + 1u) % IPC_CLIENT_EVENTS;
  client->event_count--;
}

static bool ipc_response_valid(uint8_t kind, int32_t status,
                               const uint8_t* body, size_t body_length) {
  switch (kind) {
    case IPC_HELLO:
      return status == MY_RET_OK && body_length == 4u && ipc_get32(body) != 0u;
    case IPC_CLIPBOARD_GET:
      if (status == MY_RET_NOT_FOUND) return body_length == 0u;
      return status == MY_RET_OK && ipc_utf8_valid(body, body_length, NULL);
    default:
      return status == MY_RET_OK && body_length == 0u;
  }
}

/* body receives the response after its status word; capacity IPC_MAX_PAYLOAD. */
static my_ret_t ipc_client_call_locked(my_pal_screen_ipc_client_t* client,
                                       uint8_t kind, const uint8_t* payload,
                                       size_t length, uint8_t* body,
                                       size_t* body_length) {
  uint8_t frame[IPC_MAX_FRAME];
  uint64_t deadline_ns;
  uint32_t id;
  if (client->fd < 0) return MY_RET_FAIL;
  id = client->next_request_id++;
  if (client->next_request_id == 0u) client->next_request_id = 1u;
  ipc_make_header(frame, kind, id, (uint32_t)length);
  if (length > 0u) memcpy(frame + IPC_HEADER_SIZE, payload, length);
  deadline_ns = ipc_now_ns() + (uint64_t)client->timeout_ms * IPC_NS_PER_MS;
  if (!ipc_client_send(client, frame, IPC_HEADER_SIZE + length, deadline_ns)) {
    ipc_client_close(client);
    return MY_RET_FAIL;
  }
  for (;;) {
    uint32_t response_length;
    size_t response_body;
    int32_t status;
    if (ipc_client_read_frame(client, frame, deadline_ns) != 1) break;
    if (frame[6] != IPC_RESPONSE) {
      if (!ipc_client_queue_event(client, frame)) break;
      continue;
    }
    response_length = ipc_get32(frame + 12u);
    if (ipc_get32(frame + 8u) != id || response_length < 4u) break;
    status = ipc_get_i32(frame + IPC_HEADER_SIZE);
    response_body = response_length - 4u;
    if (!ipc_response_valid(kind, status, frame + IPC_HEADER_SIZE + 4u,
                            response_body)) {
      break;
    }
    if (body != NULL && response_body > 0u) {
      memcpy(body, frame + IPC_HEADER_SIZE + 4u, response_body);
    }
    if (body_length != NULL) *body_length = response_body;
    return status;
  }
  ipc_client_close(client);
  return MY_RET_FAIL;
}

static my_ret_t ipc_client_call(my_pal_screen_ipc_client_t* client,
                                uint8_t kind, const uint8_t* payload,
                                size_t length, uint8_t* body,
                                size_t* body_length) {
  my_ret_t result;
  pthread_mutex_lock(&client->mutex);
  result = ipc_client_call_locked(client, kind, payload, length, body,
                                  body_length);
  pthread_mutex_unlock(&client->mutex);
  return result;
}

static bool ipc_client_connect(int fd, const char* path, size_t length,
                               uint64_t deadline_ns) {
  struct sockaddr_un address;
  ipc_fill_address(&address, path, length);
  for (;;) {
    int error = 0;
    socklen_t error_length = (socklen_t)sizeof(error);
    if (connect(fd, (struct sockaddr*)&address, (socklen_t)sizeof(address)) == 0) {
      return true;
    }
    if (errno == EAGAIN) {
      struct timespec delay = {0, 1000000L};
      if (ipc_now_ns() >= deadline_ns) return false;
      (void)nanosleep(&delay, NULL);
      continue;
    }
    if (errno != EINPROGRESS && errno != EINTR) return false;
    if (ipc_wait(fd, POLLOUT, deadline_ns) != 1 ||
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &error_length) != 0) {
      return false;
    }
    return error == 0;
  }
}

my_ret_t my_pal_screen_ipc_client_open(
    const my_allocator_t* allocator, const char* socket_path,
    my_pal_screen_ipc_client_t** out_client) {
  my_pal_screen_ipc_client_t* client;
  uint8_t body[IPC_MAX_PAYLOAD];
  size_t length;
  if (out_client == NULL) return MY_RET_INVALID_PARAMS;
  *out_client = NULL;
  if (!ipc_path_valid(socket_path, &length)) return MY_RET_INVALID_PARAMS;
  client = (my_pal_screen_ipc_client_t*)my_mem_calloc(allocator, 1u,
                                                      sizeof(*client));
  if (client == NULL) return MY_RET_OOM;
  client->allocator = allocator;
  client->timeout_ms = MY_PAL_SCREEN_IPC_DEFAULT_TIMEOUT_MS;
  client->next_request_id = 1u;
  if (pthread_mutex_init(&client->mutex, NULL) != 0) {
    my_mem_free(allocator, client);
    return MY_RET_FAIL;
  }
  client->fd = ipc_socket();
  if (client->fd < 0 ||
      !ipc_client_connect(client->fd, socket_path, length,
                          ipc_now_ns() + (uint64_t)client->timeout_ms *
                                             IPC_NS_PER_MS) ||
      !ipc_peer_trusted(client->fd) ||
      ipc_client_call_locked(client, IPC_HELLO, NULL, 0u, body, NULL) !=
          MY_RET_OK) {
    my_pal_screen_ipc_client_destroy(client);
    return MY_RET_FAIL;
  }
  *out_client = client;
  return MY_RET_OK;
}

void my_pal_screen_ipc_client_destroy(my_pal_screen_ipc_client_t* client) {
  if (client == NULL) return;
  ipc_client_close(client);
  pthread_mutex_destroy(&client->mutex);
  my_mem_free(client->allocator, client);
}

my_ret_t my_pal_screen_ipc_client_set_timeout(
    my_pal_screen_ipc_client_t* client, uint32_t timeout_ms) {
  if (client == NULL || timeout_ms == 0u ||
      timeout_ms > MY_PAL_SCREEN_IPC_MAX_TIMEOUT_MS) {
    return MY_RET_INVALID_PARAMS;
  }
  pthread_mutex_lock(&client->mutex);
  client->timeout_ms = timeout_ms;
  pthread_mutex_unlock(&client->mutex);
  return MY_RET_OK;
}

my_ret_t my_pal_screen_ipc_clipboard_set(my_pal_screen_ipc_client_t* client,
                                         const char* utf8) {
  size_t length;
  if (client == NULL || !ipc_cstr_valid(utf8, &length, NULL)) {
    return MY_RET_INVALID_PARAMS;
  }
  return ipc_client_call(client, IPC_CLIPBOARD_SET, (const uint8_t*)utf8, length,
                         NULL, NULL);
}

my_ret_t my_pal_screen_ipc_clipboard_get(my_pal_screen_ipc_client_t* client,
                                         char* text, size_t capacity,
                                         size_t* out_length) {
  uint8_t body[IPC_MAX_PAYLOAD];
  size_t body_length = 0u;
  my_ret_t result;
  if (client == NULL || out_length == NULL || (text == NULL && capacity != 0u)) {
    return MY_RET_INVALID_PARAMS;
  }
  *out_length = 0u;
  result = ipc_client_call(client, IPC_CLIPBOARD_GET, NULL, 0u, body,
                           &body_length);
  if (result != MY_RET_OK) return result;
  *out_length = body_length;
  if (text == NULL) return MY_RET_OK;
  if (capacity < body_length + 1u) return MY_RET_INVALID_PARAMS;
  if (body_length > 0u) memcpy(text, body, body_length);
  text[body_length] = '\0';
  return MY_RET_OK;
}

my_ret_t my_pal_screen_ipc_clipboard_clear(my_pal_screen_ipc_client_t* client) {
  if (client == NULL) return MY_RET_INVALID_PARAMS;
  return ipc_client_call(client, IPC_CLIPBOARD_CLEAR, NULL, 0u, NULL, NULL);
}

my_ret_t my_pal_screen_ipc_ime_set_subscribed(
    my_pal_screen_ipc_client_t* client, bool subscribed) {
  uint8_t payload = subscribed ? 1u : 0u;
  if (client == NULL) return MY_RET_INVALID_PARAMS;
  return ipc_client_call(client, IPC_IME_SUBSCRIBE, &payload, 1u, NULL, NULL);
}

static my_ret_t ipc_ime_send(my_pal_screen_ipc_client_t* client, uint8_t kind,
                             const char* utf8, int32_t cursor) {
  uint8_t payload[IPC_MAX_PAYLOAD];
  size_t length;
  size_t codepoints;
  if (client == NULL || cursor < 0 ||
      !ipc_cstr_valid(utf8, &length, &codepoints) ||
      (size_t)cursor > codepoints) {
    return MY_RET_INVALID_PARAMS;
  }
  ipc_put32(payload, (uint32_t)cursor);
  if (length > 0u) memcpy(payload + 4u, utf8, length);
  return ipc_client_call(client, kind, payload, length + 4u, NULL, NULL);
}

my_ret_t my_pal_screen_ipc_ime_preedit(my_pal_screen_ipc_client_t* client,
                                       const char* utf8, int32_t cursor) {
  return ipc_ime_send(client, IPC_IME_PREEDIT, utf8, cursor);
}

my_ret_t my_pal_screen_ipc_ime_commit(my_pal_screen_ipc_client_t* client,
                                      const char* utf8) {
  return ipc_ime_send(client, IPC_IME_COMMIT, utf8, 0);
}

my_ret_t my_pal_screen_ipc_ime_next_event(
    my_pal_screen_ipc_client_t* client, my_pal_screen_ipc_ime_event_t* out_event,
    uint32_t timeout_ms) {
  uint8_t frame[IPC_MAX_FRAME];
  my_ret_t result = MY_RET_FAIL;
  int read_result;
  if (client == NULL || out_event == NULL ||
      timeout_ms > MY_PAL_SCREEN_IPC_MAX_TIMEOUT_MS) {
    return MY_RET_INVALID_PARAMS;
  }
  pthread_mutex_lock(&client->mutex);
  if (client->event_count == 0u && client->fd >= 0) {
    read_result = ipc_client_read_frame(
        client, frame, ipc_now_ns() + (uint64_t)timeout_ms * IPC_NS_PER_MS);
    if (read_result == 0) {
      result = MY_RET_PENDING;
    } else if (read_result < 0 || !ipc_client_queue_event(client, frame)) {
      ipc_client_close(client);
    }
  }
  if (client->event_count > 0u) {
    ipc_client_pop_event(client, out_event);
    result = MY_RET_OK;
  }
  pthread_mutex_unlock(&client->mutex);
  return result;
}
