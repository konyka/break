/**
 * @file my_pal_screen_ipc.h
 * @brief Opt-in application-local Unix-socket clipboard/IME test service.
 *
 * Test-only IPC between processes of one application on one host. It is never
 * an OS clipboard or IME endpoint, never listens on a network, and makes no
 * authentication or confidentiality promise. The Screen PAL does not use it; its
 * clipboard stays process-local and it has no native IME.
 *
 * The caller must supply a private directory: the socket path must be
 * absolute, shorter than sockaddr_un.sun_path, and its parent must be a real
 * directory (not a symlink) owned by the effective uid with no group or other
 * permissions (e.g. a mkdtemp() directory). Server start and client open both
 * return INVALID_PARAMS otherwise. The server chmods the socket to 0600 before
 * listen(), refuses an existing non-socket path or a live socket, reclaims a
 * stale socket owned by the caller, and unlinks the path on destroy only
 * while it is still its socket. Where the OS reports peer credentials
 * (SO_PEERCRED on Linux, getpeereid on Apple/BSD) both ends also reject a
 * peer with a different uid. Every process running as the same uid is
 * trusted: it can read and replace the clipboard and send IME events.
 *
 * Messages carry at most MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES of UTF-8 text and are
 * validated in both directions. The server drops a connection that sends an
 * invalid frame, sends no HELLO within about 1 s, stalls a partial frame, or
 * lets its event queue overflow; after a half-close it sends the pending
 * replies before closing. All waits are bounded and EINTR-safe and sends never
 * raise SIGPIPE. Descriptors are created close-on-exec where the OS allows it
 * atomically (SOCK_CLOEXEC; accept4/pipe2 on Linux); elsewhere FD_CLOEXEC is
 * set right after creation, so a concurrent fork+exec in another thread can
 * still inherit one in that window. If the server thread hits a fatal poll
 * error it closes every connection and the listener, so client calls fail
 * with MY_RET_FAIL instead of waiting out their deadline.
 *
 * Threading: server start/destroy run on one thread; the server serves clients
 * on its own thread. Calls on one client are serialized by a mutex and may come
 * from any thread; destroy a client only after every call on it returned.
 * Deadlines start once the mutex is held, so on a shared client a call can
 * first wait for another thread's ime_next_event (up to MAX_TIMEOUT_MS).
 */
#ifndef MY_PAL_SCREEN_IPC_H
#define MY_PAL_SCREEN_IPC_H

#include "myc/my_error.h"
#include "myc/my_mem.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MY_PAL_SCREEN_IPC_PROTOCOL_VERSION 1u
#define MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES 4096u
#define MY_PAL_SCREEN_IPC_MAX_CLIENTS 8u
#define MY_PAL_SCREEN_IPC_DEFAULT_TIMEOUT_MS 2000u
#define MY_PAL_SCREEN_IPC_MAX_TIMEOUT_MS 60000u

typedef struct my_pal_screen_ipc_server_t my_pal_screen_ipc_server_t;
typedef struct my_pal_screen_ipc_client_t my_pal_screen_ipc_client_t;

typedef enum my_pal_screen_ipc_ime_event_type_t {
  MY_PAL_SCREEN_IPC_IME_PREEDIT = 1,
  MY_PAL_SCREEN_IPC_IME_COMMIT = 2
} my_pal_screen_ipc_ime_event_type_t;

typedef struct my_pal_screen_ipc_ime_event_t {
  my_pal_screen_ipc_ime_event_type_t type;
  uint32_t source_client_id;
  int32_t cursor;
  size_t length;
  char text[MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 1u];
} my_pal_screen_ipc_ime_event_t;

my_ret_t my_pal_screen_ipc_server_start(
    const my_allocator_t* allocator, const char* socket_path,
    my_pal_screen_ipc_server_t** out_server);
void my_pal_screen_ipc_server_destroy(my_pal_screen_ipc_server_t* server);

my_ret_t my_pal_screen_ipc_client_open(
    const my_allocator_t* allocator, const char* socket_path,
    my_pal_screen_ipc_client_t** out_client);
void my_pal_screen_ipc_client_destroy(my_pal_screen_ipc_client_t* client);
/* Per-call deadline for connect and request/response, 1..MAX_TIMEOUT_MS. */
my_ret_t my_pal_screen_ipc_client_set_timeout(
    my_pal_screen_ipc_client_t* client, uint32_t timeout_ms);

/* Any transport or protocol failure returns MY_RET_FAIL and leaves the client
 * closed; later calls also return MY_RET_FAIL. */
my_ret_t my_pal_screen_ipc_clipboard_set(my_pal_screen_ipc_client_t* client,
                                         const char* utf8);
/* out_length excludes the NUL. A small buffer returns INVALID_PARAMS and still
 * reports the required length; text=NULL with capacity=0 queries the length.
 * An empty service clipboard returns NOT_FOUND. */
my_ret_t my_pal_screen_ipc_clipboard_get(my_pal_screen_ipc_client_t* client,
                                         char* text, size_t capacity,
                                         size_t* out_length);
my_ret_t my_pal_screen_ipc_clipboard_clear(my_pal_screen_ipc_client_t* client);

/* Preedit/commit go to every other subscribed client. cursor counts code
 * points and must lie in [0, code points of utf8]. A subscriber must drain
 * events; one whose queue overflows is disconnected. */
my_ret_t my_pal_screen_ipc_ime_set_subscribed(
    my_pal_screen_ipc_client_t* client, bool subscribed);
my_ret_t my_pal_screen_ipc_ime_preedit(my_pal_screen_ipc_client_t* client,
                                       const char* utf8, int32_t cursor);
my_ret_t my_pal_screen_ipc_ime_commit(my_pal_screen_ipc_client_t* client,
                                      const char* utf8);
/* PENDING means timeout_ms (at most MAX_TIMEOUT_MS) expired with no event. */
my_ret_t my_pal_screen_ipc_ime_next_event(
    my_pal_screen_ipc_client_t* client, my_pal_screen_ipc_ime_event_t* out_event,
    uint32_t timeout_ms);

#endif
