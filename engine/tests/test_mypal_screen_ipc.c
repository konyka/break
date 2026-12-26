#if defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#else
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "test_framework.h"
#include "mypal/screen/my_pal_screen_ipc.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__SANITIZE_THREAD__)
#define TEST_UNDER_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define TEST_UNDER_TSAN 1
#endif
#endif

#define TEST_HEADER_SIZE 16u
#define TEST_MAX_PAYLOAD (MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 4u)
#define TEST_MAX_FRAME (TEST_HEADER_SIZE + TEST_MAX_PAYLOAD)
#define TEST_REQ_HELLO 1u
#define TEST_REQ_CLIPBOARD_SET 2u
#define TEST_REQ_CLIPBOARD_GET 3u
#define TEST_REQ_CLIPBOARD_CLEAR 4u
#define TEST_REQ_IME_SUBSCRIBE 5u
#define TEST_REQ_IME_PREEDIT 6u
#define TEST_REQ_IME_COMMIT 7u
#define TEST_RESPONSE 0x80u
#define TEST_EVENT_PREEDIT 0x81u
#define TEST_EVENT_COMMIT 0x82u
#define TEST_MAX_FDS 256

extern char** environ;

typedef struct ipc_fixture_t {
  char path[128];
  my_pal_screen_ipc_server_t* server;
} ipc_fixture_t;

static const char* g_program_path;
static char g_private_dir[512];

static uint64_t now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

static void sleep_ms(long ms) {
  struct timespec delay;
  delay.tv_sec = ms / 1000;
  delay.tv_nsec = (ms % 1000) * 1000000L;
  while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {
  }
}

static void put16(uint8_t* p, uint16_t value) {
  p[0] = (uint8_t)(value >> 8);
  p[1] = (uint8_t)value;
}

static void put32(uint8_t* p, uint32_t value) {
  p[0] = (uint8_t)(value >> 24);
  p[1] = (uint8_t)(value >> 16);
  p[2] = (uint8_t)(value >> 8);
  p[3] = (uint8_t)value;
}

static uint32_t get32(const uint8_t* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void make_frame(uint8_t* frame, uint8_t kind, uint32_t id,
                       const void* payload, uint32_t length) {
  memcpy(frame, "MYIP", 4u);
  put16(frame + 4u, MY_PAL_SCREEN_IPC_PROTOCOL_VERSION);
  frame[6] = kind;
  frame[7] = 0u;
  put32(frame + 8u, id);
  put32(frame + 12u, length);
  if (length > 0u) memcpy(frame + TEST_HEADER_SIZE, payload, length);
}

static void fill_address(struct sockaddr_un* address, const char* path) {
  memset(address, 0, sizeof(*address));
  address->sun_family = AF_UNIX;
  memcpy(address->sun_path, path, strlen(path) + 1u);
#if defined(__APPLE__) || defined(__QNXNTO__)
  address->sun_len = (unsigned char)sizeof(*address);
#endif
}

static int raw_socket(void) {
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
#if defined(SO_NOSIGPIPE)
  int one = 1;
  if (fd >= 0) (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
  return fd;
}

static int raw_connect_bare(const char* path) {
  struct sockaddr_un address;
  int fd;
  if (strlen(path) >= sizeof(address.sun_path)) return -1;
  fd = raw_socket();
  if (fd < 0) return -1;
  fill_address(&address, path);
  if (connect(fd, (struct sockaddr*)&address, (socklen_t)sizeof(address)) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static bool write_all(int fd, const void* data, size_t length);
static bool read_frame(int fd, uint8_t* frame);

static int raw_connect(const char* path) {
  uint8_t frame[TEST_MAX_FRAME];
  int fd = raw_connect_bare(path);
  if (fd < 0) return -1;
  memcpy(frame, "MYIP", 4u);
  frame[4] = 0u;
  frame[5] = (uint8_t)MY_PAL_SCREEN_IPC_PROTOCOL_VERSION;
  frame[6] = TEST_REQ_HELLO;
  frame[7] = 0u;
  memset(frame + 8u, 0, 8u);
  frame[11] = 0x5au;
  if (!write_all(fd, frame, TEST_HEADER_SIZE) || !read_frame(fd, frame) ||
      frame[6] != TEST_RESPONSE || frame[11] != 0x5au) {
    close(fd);
    return -1;
  }
  return fd;
}

static int raw_listen(const char* path) {
  struct sockaddr_un address;
  int fd = raw_socket();
  if (fd < 0) return -1;
  fill_address(&address, path);
  if (bind(fd, (struct sockaddr*)&address, (socklen_t)sizeof(address)) != 0 ||
      listen(fd, 4) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static bool write_all(int fd, const void* data, size_t length) {
  const uint8_t* p = (const uint8_t*)data;
  int flags = 0;
#if defined(MSG_NOSIGNAL) && !defined(__APPLE__)
  flags = MSG_NOSIGNAL;
#endif
  while (length > 0u) {
    ssize_t written = send(fd, p, length, flags);
    if (written < 0 && errno == EINTR) continue;
    if (written <= 0) return false;
    p += (size_t)written;
    length -= (size_t)written;
  }
  return true;
}

static bool read_all(int fd, void* data, size_t length) {
  uint8_t* p = (uint8_t*)data;
  while (length > 0u) {
    ssize_t count = recv(fd, p, length, 0);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return false;
    p += (size_t)count;
    length -= (size_t)count;
  }
  return true;
}

static bool read_frame(int fd, uint8_t* frame) {
  uint32_t length;
  if (!read_all(fd, frame, TEST_HEADER_SIZE)) return false;
  length = get32(frame + 12u);
  if (length > TEST_MAX_PAYLOAD) return false;
  return read_all(fd, frame + TEST_HEADER_SIZE, length);
}

static bool pipe_write(int fd, char value) {
  ssize_t result;
  do {
    result = write(fd, &value, 1u);
  } while (result < 0 && errno == EINTR);
  return result == 1;
}

static bool pipe_read(int fd, char* value) {
  ssize_t result;
  do {
    result = read(fd, value, 1u);
  } while (result < 0 && errno == EINTR);
  return result == 1;
}

/* Waits until the peer closes; any bytes it sends first are discarded. */
static bool wait_closed(int fd, int timeout_ms) {
  uint64_t deadline = now_ms() + (uint64_t)timeout_ms;
  for (;;) {
    struct pollfd pfd;
    uint8_t buffer[256];
    ssize_t count;
    uint64_t now = now_ms();
    int result;
    if (now >= deadline) return false;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    result = poll(&pfd, 1u, (int)(deadline - now));
    if (result < 0 && errno == EINTR) continue;
    if (result <= 0) return false;
    count = recv(fd, buffer, sizeof(buffer), 0);
    if (count == 0 || (count < 0 && errno == ECONNRESET)) return true;
    if (count < 0 && errno != EINTR && errno != EAGAIN) return false;
  }
}

static void socket_path(char* path, size_t capacity, const char* name) {
  int written = snprintf(path, capacity, "%s/%s", g_private_dir, name);
  if (written < 0 || (size_t)written >= capacity) test_tmp_path_truncated();
  (void)unlink(path);
}

/* Best-effort cleanup of whatever a failed case left in the private dir. */
static void remove_private_dir(void) {
  static const char* leftovers[] = {"screen_ipc_socket", "screen_ipc_missing",
                                    "screen_ipc_clobber",
                                    "screen_ipc_clobber_target",
                                    "screen_ipc_fake", "parent_link",
                                    "parent/s"};
  char path[sizeof(g_private_dir) + 64u];
  size_t i;
  for (i = 0u; i < sizeof(leftovers) / sizeof(leftovers[0]); ++i) {
    (void)snprintf(path, sizeof(path), "%s/%s", g_private_dir, leftovers[i]);
    (void)unlink(path);
  }
  (void)snprintf(path, sizeof(path), "%s/parent", g_private_dir);
  (void)chmod(path, 0700);
  (void)rmdir(path);
  (void)rmdir(path);
  (void)snprintf(path, sizeof(path), "%s/screen_ipc_clobber", g_private_dir);
  (void)rmdir(path);
  (void)chmod(g_private_dir, 0700);
  (void)rmdir(g_private_dir);
}

static bool private_dir_create(void) {
  char base[512];
  int written;
  test_tmp(base, sizeof(base), "ipc");
  written = snprintf(g_private_dir, sizeof(g_private_dir), "%s_XXXXXX", base);
  if (written < 0 || (size_t)written >= sizeof(g_private_dir)) return false;
  return mkdtemp(g_private_dir) != NULL;
}

static bool fixture_start(ipc_fixture_t* fixture,
                          const my_allocator_t* allocator) {
  memset(fixture, 0, sizeof(*fixture));
  socket_path(fixture->path, sizeof(fixture->path), "screen_ipc_socket");
  return my_pal_screen_ipc_server_start(allocator, fixture->path,
                                        &fixture->server) == MY_RET_OK;
}

static void fixture_stop(ipc_fixture_t* fixture) {
  my_pal_screen_ipc_server_destroy(fixture->server);
  fixture->server = NULL;
  (void)unlink(fixture->path);
}

static bool fd_is_open(int fd) { return fcntl(fd, F_GETFD) != -1; }

static void open_fd_set(bool* open) {
  int fd;
  for (fd = 0; fd < TEST_MAX_FDS; ++fd) open[fd] = fd_is_open(fd);
}

TEST(api_rejects_invalid_arguments_and_unknown_endpoint)
{
  my_pal_screen_ipc_server_t* server = NULL;
  my_pal_screen_ipc_client_t* client = NULL;
  my_pal_screen_ipc_ime_event_t event;
  char path[128];
  char output[8];
  size_t length = 99u;
  socket_path(path, sizeof(path), "screen_ipc_missing");
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, NULL, &server),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, "", &server),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, "relative.sock", &server),
            MY_RET_INVALID_PARAMS);
  ASSERT_TRUE(server == NULL);
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, path, NULL),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, path, &client), MY_RET_FAIL);
  ASSERT_TRUE(client == NULL);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, "relative.sock", &client),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, path, NULL),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_client_set_timeout(NULL, 10u),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(NULL, "x"), MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(NULL, output, sizeof(output), &length),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_clear(NULL), MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_ime_set_subscribed(NULL, true),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_ime_preedit(NULL, "x", 1), MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_ime_commit(NULL, "x"), MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(NULL, &event, 0u),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(access(path, F_OK), -1);
  my_pal_screen_ipc_server_destroy(NULL);
  my_pal_screen_ipc_client_destroy(NULL);
}

TEST(socket_path_length_is_bounded_by_sun_path)
{
  struct sockaddr_un address;
  char longest[sizeof(address.sun_path)];
  char too_long[sizeof(address.sun_path) + 1u];
  char prefix[512];
  my_pal_screen_ipc_server_t* server = NULL;
  my_pal_screen_ipc_client_t* client = NULL;
  size_t prefix_length;
  socket_path(prefix, sizeof(prefix), "len_");
  prefix_length = strlen(prefix);
  ASSERT_TRUE(prefix_length + 2u < sizeof(longest));
  memcpy(longest, prefix, prefix_length);
  memset(longest + prefix_length, 'p', sizeof(longest) - 1u - prefix_length);
  longest[sizeof(longest) - 1u] = '\0';
  memcpy(too_long, longest, sizeof(longest) - 1u);
  too_long[sizeof(too_long) - 2u] = 'p';
  too_long[sizeof(too_long) - 1u] = '\0';
  (void)unlink(longest);
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, too_long, &server),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, too_long, &client),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, longest, &server), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, longest, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, "edge"), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(client);
  my_pal_screen_ipc_server_destroy(server);
  ASSERT_EQ(access(longest, F_OK), -1);
}

static my_ret_t start_and_open(const char* path) {
  my_pal_screen_ipc_server_t* server = NULL;
  my_pal_screen_ipc_client_t* client = NULL;
  my_ret_t start = my_pal_screen_ipc_server_start(NULL, path, &server);
  my_ret_t open = my_pal_screen_ipc_client_open(NULL, path, &client);
  my_pal_screen_ipc_client_destroy(client);
  my_pal_screen_ipc_server_destroy(server);
  if (start != open) return MY_RET_FAIL;
  return start;
}

TEST(socket_parent_directory_must_be_private)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  char dir[96];
  char path[128];
  char link_dir[96];
  char link_path[128];
  static const char* foreign_dirs[] = {"/var/cache/ldconfig", "/var/lib/private",
                                       "/var/spool/cron", "/var/db/sudo"};
  size_t i;
  socket_path(dir, sizeof(dir), "parent");
  (void)rmdir(dir);
  ASSERT_EQ(mkdir(dir, 0700), 0);
  (void)snprintf(path, sizeof(path), "%s/s", dir);
  ASSERT_EQ(start_and_open(path), MY_RET_OK);
  ASSERT_EQ(chmod(dir, 0770), 0);
  ASSERT_EQ(start_and_open(path), MY_RET_INVALID_PARAMS);
  ASSERT_EQ(chmod(dir, 0701), 0);
  ASSERT_EQ(start_and_open(path), MY_RET_INVALID_PARAMS);
  ASSERT_EQ(chmod(dir, 0750), 0);
  ASSERT_EQ(start_and_open(path), MY_RET_INVALID_PARAMS);
  ASSERT_EQ(chmod(dir, 0700), 0);
  ASSERT_EQ(start_and_open("/tmp/break_ipc_shared_tmp_socket"),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(access("/tmp/break_ipc_shared_tmp_socket", F_OK), -1);
  ASSERT_EQ(start_and_open("/break_ipc_root_socket"), MY_RET_INVALID_PARAMS);

  socket_path(link_dir, sizeof(link_dir), "parent_link");
  (void)unlink(link_dir);
  ASSERT_EQ(symlink(dir, link_dir), 0);
  (void)snprintf(link_path, sizeof(link_path), "%s/s", link_dir);
  ASSERT_EQ(start_and_open(link_path), MY_RET_INVALID_PARAMS);

  ASSERT_TRUE(fixture_start(&fixture, NULL));
  (void)snprintf(link_path, sizeof(link_path), "%s/via_link", link_dir);
  ASSERT_EQ(unlink(link_dir), 0);
  ASSERT_EQ(symlink(g_private_dir, link_dir), 0);
  (void)snprintf(link_path, sizeof(link_path), "%s/screen_ipc_socket", link_dir);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, link_path, &client),
            MY_RET_INVALID_PARAMS);
  ASSERT_TRUE(client == NULL);
  ASSERT_EQ(chmod(g_private_dir, 0755), 0);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(chmod(g_private_dir, 0700), 0);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(client);
  fixture_stop(&fixture);
  ASSERT_EQ(unlink(link_dir), 0);

  if (geteuid() == 0) {
    printf("(running as root: foreign-owner case not exercised) ");
  } else {
    bool foreign_checked = false;
    for (i = 0u; i < sizeof(foreign_dirs) / sizeof(foreign_dirs[0]); ++i) {
      struct stat info;
      char foreign[128];
      if (lstat(foreign_dirs[i], &info) != 0 || !S_ISDIR(info.st_mode) ||
          info.st_uid == geteuid() || (info.st_mode & 077u) != 0u) {
        continue;
      }
      (void)snprintf(foreign, sizeof(foreign), "%s/break_ipc", foreign_dirs[i]);
      ASSERT_EQ(start_and_open(foreign), MY_RET_INVALID_PARAMS);
      foreign_checked = true;
      printf("(foreign owner: %s) ", foreign_dirs[i]);
      break;
    }
    if (!foreign_checked) printf("(no foreign-owned 0700 directory found) ");
  }
  ASSERT_EQ(rmdir(dir), 0);
}

TEST(socket_is_owner_only_and_unlinked_on_shutdown)
{
  ipc_fixture_t fixture;
  struct stat info;
  mode_t previous = umask(0);
  bool started = fixture_start(&fixture, NULL);
  (void)umask(previous);
  ASSERT_TRUE(started);
  ASSERT_EQ(lstat(fixture.path, &info), 0);
  ASSERT_TRUE(S_ISSOCK(info.st_mode));
  ASSERT_EQ(info.st_mode & 0777u, 0600u);
  ASSERT_EQ(info.st_uid, geteuid());
  my_pal_screen_ipc_server_destroy(fixture.server);
  ASSERT_EQ(access(fixture.path, F_OK), -1);
  ASSERT_EQ(errno, ENOENT);
}

static bool file_has(const char* path, const char* expected) {
  char buffer[64];
  FILE* file = fopen(path, "rb");
  size_t count;
  if (file == NULL) return false;
  count = fread(buffer, 1u, sizeof(buffer) - 1u, file);
  fclose(file);
  buffer[count] = '\0';
  return strcmp(buffer, expected) == 0;
}

static bool write_file(const char* path, const char* text) {
  FILE* file = fopen(path, "wb");
  if (file == NULL) return false;
  fputs(text, file);
  return fclose(file) == 0;
}

TEST(start_refuses_to_clobber_non_socket_or_live_paths)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_server_t* other = NULL;
  my_pal_screen_ipc_client_t* client = NULL;
  char path[128];
  char target[128];
  struct stat info;
  int stale;
  socket_path(path, sizeof(path), "screen_ipc_clobber");
  socket_path(target, sizeof(target), "screen_ipc_clobber_target");
  ASSERT_TRUE(write_file(path, "keep"));
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, path, &other), MY_RET_FAIL);
  ASSERT_TRUE(other == NULL);
  ASSERT_TRUE(file_has(path, "keep"));
  ASSERT_EQ(unlink(path), 0);
  ASSERT_EQ(mkdir(path, 0700), 0);
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, path, &other), MY_RET_FAIL);
  ASSERT_EQ(lstat(path, &info), 0);
  ASSERT_TRUE(S_ISDIR(info.st_mode));
  ASSERT_EQ(rmdir(path), 0);
  ASSERT_TRUE(write_file(target, "target"));
  ASSERT_EQ(symlink(target, path), 0);
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, path, &other), MY_RET_FAIL);
  ASSERT_EQ(lstat(path, &info), 0);
  ASSERT_TRUE(S_ISLNK(info.st_mode));
  ASSERT_TRUE(file_has(target, "target"));
  ASSERT_EQ(unlink(path), 0);
  ASSERT_EQ(unlink(target), 0);

  stale = raw_listen(path);
  ASSERT_TRUE(stale >= 0);
  close(stale);
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, path, &other), MY_RET_OK);
  my_pal_screen_ipc_server_destroy(other);
  other = NULL;

  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_server_start(NULL, fixture.path, &other),
            MY_RET_FAIL);
  ASSERT_TRUE(other == NULL);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, "first-owner"), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(client);

  ASSERT_EQ(unlink(fixture.path), 0);
  ASSERT_TRUE(write_file(fixture.path, "replaced"));
  my_pal_screen_ipc_server_destroy(fixture.server);
  ASSERT_TRUE(file_has(fixture.path, "replaced"));
  ASSERT_EQ(unlink(fixture.path), 0);
}

TEST(clipboard_round_trip_boundaries_and_utf8)
{
  static const char* invalid[] = {
      "\x80", "\xc0\xaf", "\xe0\x80\xaf", "\xf0\x80\x80\xaf",
      "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80",
      "\xe2\x82", ("a\x80" "b"), "\xff"};
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* first = NULL;
  my_pal_screen_ipc_client_t* second = NULL;
  char* maximum;
  char small[4];
  char output[64];
  size_t length;
  size_t i;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &first), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &second), MY_RET_OK);
  length = 99u;
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(first, output, sizeof(output), &length),
            MY_RET_NOT_FOUND);
  ASSERT_EQ(length, 0u);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, NULL), MY_RET_INVALID_PARAMS);
  for (i = 0u; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
    ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, invalid[i]),
              MY_RET_INVALID_PARAMS);
  }
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, "\xf4\x8f\xbf\xbf"), MY_RET_OK);
  length = 0u;
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, small, sizeof(small), &length),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(length, 4u);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, NULL, 0u, &length), MY_RET_OK);
  ASSERT_EQ(length, 4u);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, NULL, 4u, &length),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, output, sizeof(output), &length),
            MY_RET_OK);
  ASSERT_EQ(length, 4u);
  ASSERT_STR_EQ(output, "\xf4\x8f\xbf\xbf");
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, "\xe4\xb8\xad\xe6\x96\x87"),
            MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, output, sizeof(output), &length),
            MY_RET_OK);
  ASSERT_STR_EQ(output, "\xe4\xb8\xad\xe6\x96\x87");
  ASSERT_EQ(my_pal_screen_ipc_clipboard_clear(second), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(first, output, sizeof(output), &length),
            MY_RET_NOT_FOUND);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, ""), MY_RET_OK);
  output[0] = 'x';
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, output, sizeof(output), &length),
            MY_RET_OK);
  ASSERT_EQ(length, 0u);
  ASSERT_STR_EQ(output, "");
  maximum = (char*)malloc(MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 2u);
  ASSERT_NOT_NULL(maximum);
  memset(maximum, 'q', MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES);
  maximum[MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES] = '\0';
  maximum[MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 1u] = '\0';
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, maximum), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, NULL, 0u, &length), MY_RET_OK);
  ASSERT_EQ(length, MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES);
  maximum[MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES] = 'x';
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, maximum),
            MY_RET_INVALID_PARAMS);
  free(maximum);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, NULL, 0u, &length), MY_RET_OK);
  ASSERT_EQ(length, MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES);
  ASSERT_EQ(my_pal_screen_ipc_ime_preedit(first, "\xe4\xb8\xad", 2),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_ime_preedit(first, "\xe4\xb8\xad", -1),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_ime_commit(first, "\xed\xa0\x80"),
            MY_RET_INVALID_PARAMS);
  my_pal_screen_ipc_client_destroy(second);
  my_pal_screen_ipc_client_destroy(first);
  fixture_stop(&fixture);
}

static bool raw_expect_closed(const char* path, const uint8_t* frame,
                              size_t length, bool half_close) {
  int fd = raw_connect(path);
  uint64_t start;
  bool closed;
  if (fd < 0) return false;
  start = now_ms();
  if (!write_all(fd, frame, length) ||
      (half_close && shutdown(fd, SHUT_WR) != 0)) {
    close(fd);
    return false;
  }
  closed = wait_closed(fd, 3000);
  close(fd);
  /* Faster than the 1 s stalled-frame drop: rejected on validation. */
  return closed && now_ms() - start < 900u;
}

static bool raw_reject(const char* path, uint8_t kind, uint32_t id,
                       const void* payload, uint32_t length) {
  uint8_t frame[TEST_MAX_FRAME];
  make_frame(frame, kind, id, payload, length);
  return raw_expect_closed(path, frame, TEST_HEADER_SIZE + length, false);
}

TEST(wire_rejects_bad_headers_lengths_types_and_payloads)
{
  static const char* invalid[] = {
      "\x80", "\xc0\xaf", "\xe0\x80\xaf", "\xf0\x80\x80\xaf",
      "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80", "\xe2\x82"};
  static const uint8_t bad_kinds[] = {0u, 8u, 0x7fu, TEST_RESPONSE,
                                      TEST_EVENT_PREEDIT, TEST_EVENT_COMMIT};
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  uint8_t frame[TEST_MAX_FRAME];
  uint8_t payload[8];
  char output[32];
  size_t length;
  size_t i;
  int fd;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  make_frame(frame, TEST_REQ_CLIPBOARD_GET, 1u, NULL, 0u);
  frame[0] ^= 1u;
  ASSERT_TRUE(raw_expect_closed(fixture.path, frame, TEST_HEADER_SIZE, false));
  make_frame(frame, TEST_REQ_CLIPBOARD_GET, 1u, NULL, 0u);
  put16(frame + 4u, MY_PAL_SCREEN_IPC_PROTOCOL_VERSION + 1u);
  ASSERT_TRUE(raw_expect_closed(fixture.path, frame, TEST_HEADER_SIZE, false));
  make_frame(frame, TEST_REQ_CLIPBOARD_GET, 1u, NULL, 0u);
  frame[7] = 1u;
  ASSERT_TRUE(raw_expect_closed(fixture.path, frame, TEST_HEADER_SIZE, false));
  make_frame(frame, TEST_REQ_CLIPBOARD_GET, 1u, NULL, 0u);
  put32(frame + 12u, TEST_MAX_PAYLOAD + 1u);
  ASSERT_TRUE(raw_expect_closed(fixture.path, frame, TEST_HEADER_SIZE, false));
  make_frame(frame, TEST_REQ_CLIPBOARD_GET, 1u, NULL, 0u);
  put32(frame + 12u, UINT32_MAX);
  ASSERT_TRUE(raw_expect_closed(fixture.path, frame, TEST_HEADER_SIZE, false));
  for (i = 0u; i < sizeof(bad_kinds); ++i) {
    ASSERT_TRUE(raw_reject(fixture.path, bad_kinds[i], 7u, NULL, 0u));
  }
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_CLIPBOARD_GET, 0u, NULL, 0u));
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_HELLO, 7u, NULL, 0u));
  fd = raw_connect_bare(fixture.path);
  ASSERT_TRUE(fd >= 0);
  make_frame(frame, TEST_REQ_HELLO, 7u, "x", 1u);
  ASSERT_TRUE(write_all(fd, frame, TEST_HEADER_SIZE + 1u));
  ASSERT_TRUE(wait_closed(fd, 900));
  close(fd);
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_CLIPBOARD_GET, 7u, "x", 1u));
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_CLIPBOARD_CLEAR, 7u, "x", 1u));
  payload[0] = 2u;
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_IME_SUBSCRIBE, 7u, payload, 1u));
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_IME_SUBSCRIBE, 7u, NULL, 0u));
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_IME_PREEDIT, 7u, "x", 1u));
  memcpy(payload, "a\0b", 3u);
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_CLIPBOARD_SET, 7u, payload, 3u));
  for (i = 0u; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
    ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_CLIPBOARD_SET, 7u, invalid[i],
                           (uint32_t)strlen(invalid[i])));
  }
  put32(payload, 2u);
  payload[4] = 'a';
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_IME_PREEDIT, 7u, payload, 5u));
  put32(payload, UINT32_MAX);
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_IME_PREEDIT, 7u, payload, 5u));
  put32(payload, 1u);
  ASSERT_TRUE(raw_reject(fixture.path, TEST_REQ_IME_COMMIT, 7u, payload, 5u));
  make_frame(frame, TEST_REQ_CLIPBOARD_SET, 7u, NULL, 0u);
  put32(frame + 12u, MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 1u);
  memset(frame + TEST_HEADER_SIZE, 'o', MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 1u);
  ASSERT_TRUE(raw_expect_closed(fixture.path, frame,
                                TEST_HEADER_SIZE + MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES +
                                    1u,
                                false));
  make_frame(frame, TEST_REQ_CLIPBOARD_SET, 9u, "abcd", 4u);
  ASSERT_TRUE(raw_expect_closed(fixture.path, frame, TEST_HEADER_SIZE + 2u, true));

  fd = raw_connect(fixture.path);
  ASSERT_TRUE(fd >= 0);
  make_frame(frame, TEST_REQ_CLIPBOARD_SET, 11u, "raw", 3u);
  ASSERT_TRUE(write_all(fd, frame, TEST_HEADER_SIZE + 3u));
  ASSERT_TRUE(read_frame(fd, frame));
  ASSERT_EQ(frame[6], TEST_RESPONSE);
  ASSERT_EQ(get32(frame + 8u), 11u);
  ASSERT_EQ(get32(frame + 12u), 4u);
  ASSERT_EQ(get32(frame + TEST_HEADER_SIZE), (uint32_t)MY_RET_OK);
  close(fd);

  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(client, output, sizeof(output), &length),
            MY_RET_OK);
  ASSERT_STR_EQ(output, "raw");
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, "still-alive"), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(client, output, sizeof(output), &length),
            MY_RET_OK);
  ASSERT_STR_EQ(output, "still-alive");
  my_pal_screen_ipc_client_destroy(client);
  fixture_stop(&fixture);
}

TEST(stalled_partial_frame_is_dropped_but_idle_client_is_kept)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* idle = NULL;
  uint8_t frame[TEST_MAX_FRAME];
  char output[16];
  size_t length;
  uint64_t start;
  int fd;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &idle), MY_RET_OK);
  fd = raw_connect(fixture.path);
  ASSERT_TRUE(fd >= 0);
  make_frame(frame, TEST_REQ_CLIPBOARD_SET, 3u, "abcd", 4u);
  start = now_ms();
  ASSERT_TRUE(write_all(fd, frame, 10u));
  ASSERT_TRUE(wait_closed(fd, 4000));
  ASSERT_TRUE(now_ms() - start >= 500u);
  close(fd);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(idle, "idle-ok"), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(idle, output, sizeof(output), &length),
            MY_RET_OK);
  ASSERT_STR_EQ(output, "idle-ok");
  my_pal_screen_ipc_client_destroy(idle);
  fixture_stop(&fixture);
}

TEST(connections_without_hello_are_dropped_after_grace)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  uint8_t frame[TEST_MAX_FRAME];
  int idle[MY_PAL_SCREEN_IPC_MAX_CLIENTS];
  uint64_t start;
  uint32_t i;
  int fd;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  fd = raw_connect_bare(fixture.path);
  ASSERT_TRUE(fd >= 0);
  make_frame(frame, TEST_REQ_CLIPBOARD_GET, 3u, NULL, 0u);
  start = now_ms();
  ASSERT_TRUE(write_all(fd, frame, TEST_HEADER_SIZE));
  ASSERT_TRUE(wait_closed(fd, 3000));
  ASSERT_TRUE(now_ms() - start < 900u);
  close(fd);
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    idle[i] = raw_connect_bare(fixture.path);
    ASSERT_TRUE(idle[i] >= 0);
  }
  sleep_ms(100);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_FAIL);
  start = now_ms();
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    ASSERT_TRUE(wait_closed(idle[i], 3000));
    close(idle[i]);
  }
  printf("(idle dropped after %llu ms) ", (unsigned long long)(now_ms() - start));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, "after-grace"), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(client);
  fixture_stop(&fixture);
}

/* Full 4 KiB replies the peer can buffer before a nonblocking send would
 * block, measured on a socketpair of the same family. */
static uint32_t socket_reply_capacity(void) {
  uint8_t reply[TEST_HEADER_SIZE + 4u + MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES];
  uint32_t count = 0u;
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) return 0u;
  (void)fcntl(pair[0], F_SETFL, fcntl(pair[0], F_GETFL) | O_NONBLOCK);
  memset(reply, 'r', sizeof(reply));
  while (count < 4096u && send(pair[0], reply, sizeof(reply), 0) ==
                              (ssize_t)sizeof(reply)) {
    count++;
  }
  close(pair[0]);
  close(pair[1]);
  return count;
}

/* Socket buffer plus a few queued replies: EOF reaches the server while its
 * reply queue is non-empty and the socket is full. */
TEST(half_closed_client_still_receives_replies)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  uint8_t frame[TEST_MAX_FRAME];
  uint8_t* requests;
  char* text;
  uint32_t gets = socket_reply_capacity() + 4u;
  uint32_t i;
  int fd;
  ASSERT_TRUE(gets > 4u);
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  text = (char*)malloc(MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 1u);
  ASSERT_NOT_NULL(text);
  memset(text, 'h', MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES);
  text[MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES] = '\0';
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, text), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(client);
  free(text);
  requests = (uint8_t*)malloc((size_t)gets * TEST_HEADER_SIZE);
  ASSERT_NOT_NULL(requests);
  for (i = 0u; i < gets; ++i) {
    make_frame(requests + (size_t)i * TEST_HEADER_SIZE, TEST_REQ_CLIPBOARD_GET,
               100u + i, NULL, 0u);
  }
  fd = raw_connect(fixture.path);
  if (fd < 0) free(requests);
  ASSERT_TRUE(fd >= 0);
  if (!write_all(fd, requests, (size_t)gets * TEST_HEADER_SIZE) ||
      shutdown(fd, SHUT_WR) != 0) {
    free(requests);
    close(fd);
    ASSERT_TRUE(false);
  }
  free(requests);
  sleep_ms(200);
  for (i = 0u; i < gets; ++i) {
    bool received = read_frame(fd, frame);
    if (!received) printf("\n  reply %u of %u missing\n", i, gets);
    ASSERT_TRUE(received);
    ASSERT_EQ(frame[6], TEST_RESPONSE);
    ASSERT_EQ(get32(frame + 8u), 100u + i);
    ASSERT_EQ(get32(frame + 12u), 4u + MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES);
  }
  printf("(%u replies after half-close) ", gets);
  ASSERT_TRUE(wait_closed(fd, 3000));
  close(fd);
  fixture_stop(&fixture);
}

/* A client that pipelines far more replies than the queue holds before it
 * reads is throttled through the socket, not disconnected. */
TEST(pipelining_client_is_throttled_not_dropped)
{
  enum { kGets = 240 };
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  uint8_t frame[TEST_MAX_FRAME];
  uint8_t requests[kGets * TEST_HEADER_SIZE];
  char* text;
  uint32_t i;
  int fd;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  text = (char*)malloc(MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 1u);
  ASSERT_NOT_NULL(text);
  memset(text, 'p', MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES);
  text[MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES] = '\0';
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, text), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(client);
  free(text);
  fd = raw_connect(fixture.path);
  ASSERT_TRUE(fd >= 0);
  for (i = 0u; i < kGets; ++i) {
    make_frame(requests + i * TEST_HEADER_SIZE, TEST_REQ_CLIPBOARD_GET,
               500u + i, NULL, 0u);
  }
  ASSERT_TRUE(write_all(fd, requests, sizeof(requests)));
  sleep_ms(200);
  for (i = 0u; i < kGets; ++i) {
    bool received = read_frame(fd, frame);
    if (!received) printf("\n  reply %u of %u missing\n", i, (unsigned)kGets);
    ASSERT_TRUE(received);
    ASSERT_EQ(get32(frame + 8u), 500u + i);
  }
  close(fd);
  fixture_stop(&fixture);
}

TEST(pipelined_requests_and_trailing_garbage)
{
  ipc_fixture_t fixture;
  uint8_t frame[TEST_MAX_FRAME];
  uint8_t batch[5u * (TEST_HEADER_SIZE + 8u)];
  size_t used = 0u;
  uint32_t i;
  int fd;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  fd = raw_connect(fixture.path);
  ASSERT_TRUE(fd >= 0);
  make_frame(batch + used, TEST_REQ_CLIPBOARD_SET, 31u, "one", 3u);
  used += TEST_HEADER_SIZE + 3u;
  make_frame(batch + used, TEST_REQ_CLIPBOARD_GET, 32u, NULL, 0u);
  used += TEST_HEADER_SIZE;
  make_frame(batch + used, TEST_REQ_CLIPBOARD_SET, 33u, "two", 3u);
  used += TEST_HEADER_SIZE + 3u;
  make_frame(batch + used, TEST_REQ_CLIPBOARD_GET, 34u, NULL, 0u);
  used += TEST_HEADER_SIZE;
  ASSERT_TRUE(write_all(fd, batch, used));
  for (i = 31u; i <= 34u; ++i) {
    ASSERT_TRUE(read_frame(fd, frame));
    ASSERT_EQ(get32(frame + 8u), i);
    if (i == 32u) ASSERT_TRUE(memcmp(frame + TEST_HEADER_SIZE + 4u, "one", 3u) == 0);
    if (i == 34u) ASSERT_TRUE(memcmp(frame + TEST_HEADER_SIZE + 4u, "two", 3u) == 0);
  }
  used = 0u;
  make_frame(batch, TEST_REQ_CLIPBOARD_GET, 35u, NULL, 0u);
  used += TEST_HEADER_SIZE;
  memset(batch + used, 'Z', TEST_HEADER_SIZE);
  used += TEST_HEADER_SIZE;
  ASSERT_TRUE(write_all(fd, batch, used));
  ASSERT_TRUE(read_frame(fd, frame));
  ASSERT_EQ(get32(frame + 8u), 35u);
  ASSERT_TRUE(memcmp(frame + TEST_HEADER_SIZE + 4u, "two", 3u) == 0);
  ASSERT_TRUE(wait_closed(fd, 900));
  close(fd);
  fixture_stop(&fixture);
}

TEST(server_failure_fails_client_calls_fast)
{
#if defined(__linux__)
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  my_pal_screen_ipc_client_t* late = NULL;
  struct rlimit saved;
  struct rlimit tiny;
  uint64_t start;
  uint64_t elapsed;
  my_ret_t first;
  my_ret_t second;
  my_ret_t reopen;
  uint64_t reopen_elapsed;
  uint64_t first_elapsed;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_client_set_timeout(client, 3000u), MY_RET_OK);
  ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &saved), 0);
  tiny = saved;
  tiny.rlim_cur = 1u;
  ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &tiny), 0);
  start = now_ms();
  first = my_pal_screen_ipc_clipboard_set(client, "poll-fails-next");
  first_elapsed = now_ms() - start;
  sleep_ms(50);
  start = now_ms();
  second = my_pal_screen_ipc_clipboard_set(client, "after-failure");
  elapsed = now_ms() - start;
  ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &saved), 0);
  start = now_ms();
  reopen = my_pal_screen_ipc_client_open(NULL, fixture.path, &late);
  reopen_elapsed = now_ms() - start;
  my_pal_screen_ipc_client_destroy(late);
  my_pal_screen_ipc_client_destroy(client);
  fixture_stop(&fixture);
  printf("(failed call %llu ms, reopen %llu ms) ", (unsigned long long)elapsed,
         (unsigned long long)reopen_elapsed);
  /* The server may serve this request before its next poll() fails, or fail
   * first; either way the call must not wait out its 3 s deadline. */
  ASSERT_TRUE(first == MY_RET_OK || first == MY_RET_FAIL);
  ASSERT_TRUE(first_elapsed < 1000u);
  ASSERT_EQ(second, MY_RET_FAIL);
  ASSERT_TRUE(elapsed < 1000u);
  ASSERT_EQ(reopen, MY_RET_FAIL);
  ASSERT_TRUE(reopen_elapsed < 1000u);
#else
  printf("(poll failure injection needs Linux RLIMIT_NOFILE semantics) ");
#endif
}

TEST(two_clients_exchange_ime_in_both_directions)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* first = NULL;
  my_pal_screen_ipc_client_t* second = NULL;
  my_pal_screen_ipc_ime_event_t event;
  uint32_t first_id;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &first), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &second), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_preedit(first, "not-subscribed", 3), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_set_subscribed(first, true), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_set_subscribed(second, true), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(second, &event, 0u), MY_RET_PENDING);
  ASSERT_EQ(my_pal_screen_ipc_ime_preedit(first, "\xe4\xb8\xad", 1), MY_RET_OK);
  memset(&event, 0, sizeof(event));
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(second, &event, 2000u), MY_RET_OK);
  ASSERT_EQ(event.type, MY_PAL_SCREEN_IPC_IME_PREEDIT);
  ASSERT_EQ(event.cursor, 1);
  ASSERT_EQ(event.length, 3u);
  ASSERT_STR_EQ(event.text, "\xe4\xb8\xad");
  ASSERT_TRUE(event.source_client_id != 0u);
  first_id = event.source_client_id;
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(first, &event, 0u), MY_RET_PENDING);
  ASSERT_EQ(my_pal_screen_ipc_ime_commit(second, "done"), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(first, &event, 2000u), MY_RET_OK);
  ASSERT_EQ(event.type, MY_PAL_SCREEN_IPC_IME_COMMIT);
  ASSERT_EQ(event.cursor, 0);
  ASSERT_STR_EQ(event.text, "done");
  ASSERT_TRUE(event.source_client_id != 0u);
  ASSERT_TRUE(event.source_client_id != first_id);
  ASSERT_EQ(my_pal_screen_ipc_ime_preedit(second, "", 0), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, "event-during-call"),
            MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(first, &event, 0u), MY_RET_OK);
  ASSERT_EQ(event.type, MY_PAL_SCREEN_IPC_IME_PREEDIT);
  ASSERT_EQ(event.length, 0u);
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(first, &event,
                                             MY_PAL_SCREEN_IPC_MAX_TIMEOUT_MS + 1u),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_ime_set_subscribed(first, false), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_preedit(second, "ignored", 2), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(first, &event, 50u), MY_RET_PENDING);
  my_pal_screen_ipc_client_destroy(second);
  my_pal_screen_ipc_client_destroy(first);
  fixture_stop(&fixture);
}

TEST(client_count_is_bounded_and_slots_are_reused)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* clients[MY_PAL_SCREEN_IPC_MAX_CLIENTS];
  my_pal_screen_ipc_client_t* extra = NULL;
  uint64_t start;
  uint32_t i;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    clients[i] = NULL;
    ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &clients[i]),
              MY_RET_OK);
  }
  start = now_ms();
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &extra), MY_RET_FAIL);
  ASSERT_TRUE(now_ms() - start < 1000u);
  ASSERT_TRUE(extra == NULL);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(clients[0], "full"), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(clients[3]);
  clients[3] = NULL;
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &extra), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(extra, "reused"), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(extra);
  for (i = 0u; i < MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    my_pal_screen_ipc_client_destroy(clients[i]);
  }
  for (i = 0u; i < 3u * MY_PAL_SCREEN_IPC_MAX_CLIENTS; ++i) {
    ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &extra), MY_RET_OK);
    ASSERT_EQ(my_pal_screen_ipc_clipboard_set(extra, "recycle"), MY_RET_OK);
    my_pal_screen_ipc_client_destroy(extra);
    extra = NULL;
  }
  fixture_stop(&fixture);
}

TEST(slow_subscriber_is_disconnected_with_bounded_queue)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* sender = NULL;
  my_pal_screen_ipc_client_t* slow = NULL;
  my_pal_screen_ipc_ime_event_t event;
  char* text;
  uint32_t sent = 0u;
  uint32_t received = 0u;
  my_ret_t result = MY_RET_OK;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &sender), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &slow), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_set_subscribed(slow, true), MY_RET_OK);
  text = (char*)malloc(MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES + 1u);
  ASSERT_NOT_NULL(text);
  memset(text, 'w', MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES);
  text[MY_PAL_SCREEN_IPC_MAX_TEXT_BYTES] = '\0';
  for (sent = 0u; sent < 4096u; ++sent) {
    if (my_pal_screen_ipc_ime_commit(sender, text) != MY_RET_OK) break;
  }
  free(text);
  ASSERT_EQ(sent, 4096u);
  while (received < sent) {
    result = my_pal_screen_ipc_ime_next_event(slow, &event, 2000u);
    if (result != MY_RET_OK) break;
    received++;
  }
  printf("(received %u of %u) ", received, sent);
  ASSERT_EQ(result, MY_RET_FAIL);
  ASSERT_TRUE(received < sent);
  ASSERT_EQ(my_pal_screen_ipc_ime_set_subscribed(slow, true), MY_RET_FAIL);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(sender, "sender-alive"), MY_RET_OK);
  my_pal_screen_ipc_client_destroy(slow);
  my_pal_screen_ipc_client_destroy(sender);
  fixture_stop(&fixture);
}

static int process_child_main(const char* path, int read_fd, int write_fd,
                              const char* inherited) {
  my_pal_screen_ipc_client_t* client = NULL;
  my_pal_screen_ipc_ime_event_t event;
  char output[64];
  size_t length;
  char stage;
  int result = 9;
  const char* cursor = inherited;
  while (*cursor != '\0') {
    char* end = NULL;
    long fd = strtol(cursor, &end, 10);
    if (end == cursor || fd < 0 || fd >= TEST_MAX_FDS) goto done;
    if (fd_is_open((int)fd)) {
      fprintf(stderr, "IPC child inherited descriptor %ld\n", fd);
      goto done;
    }
    cursor = *end == ',' ? end + 1 : end;
  }
  result = 10;
  if (my_pal_screen_ipc_client_open(NULL, path, &client) != MY_RET_OK) goto done;
  result = 11;
  if (my_pal_screen_ipc_clipboard_set(client, "from-child") != MY_RET_OK ||
      my_pal_screen_ipc_ime_set_subscribed(client, true) != MY_RET_OK ||
      !pipe_write(write_fd, 'R')) {
    goto done;
  }
  result = 12;
  if (!pipe_read(read_fd, &stage) || stage != 'G') goto done;
  memset(&event, 0, sizeof(event));
  result = 13;
  if (my_pal_screen_ipc_ime_next_event(client, &event, 3000u) != MY_RET_OK ||
      event.type != MY_PAL_SCREEN_IPC_IME_PREEDIT || event.cursor != 1 ||
      strcmp(event.text, "\xe4\xb8\xad") != 0) {
    goto done;
  }
  result = 14;
  if (my_pal_screen_ipc_ime_commit(client, "child-commit") != MY_RET_OK ||
      !pipe_write(write_fd, 'C')) {
    goto done;
  }
  result = 15;
  if (!pipe_read(read_fd, &stage) || stage != 'X') goto done;
  result = 16;
  if (my_pal_screen_ipc_clipboard_get(client, output, sizeof(output), &length) !=
      MY_RET_NOT_FOUND) {
    goto done;
  }
  result = 0;
done:
  my_pal_screen_ipc_client_destroy(client);
  close(read_fd);
  close(write_fd);
  if (result != 0) fprintf(stderr, "IPC child failed at stage %d\n", result);
  return result;
}

#if !defined(TEST_UNDER_TSAN)
static bool set_cloexec(int fd) {
  int flags = fcntl(fd, F_GETFD);
  return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

TEST(spawned_process_shares_clipboard_and_ime_without_inheriting_fds)
{
  ipc_fixture_t fixture;
  int parent_to_child[2];
  int child_to_parent[2];
  bool before[TEST_MAX_FDS];
  char inherited[512];
  char read_text[16];
  char write_text[16];
  char* arguments[7];
  size_t used = 0u;
  pid_t child;
  char stage;
  int status;
  int fd;
  posix_spawn_file_actions_t actions;
  my_pal_screen_ipc_client_t* parent = NULL;
  my_pal_screen_ipc_ime_event_t event;
  char output[64];
  size_t length;
  ASSERT_NOT_NULL(g_program_path);
  open_fd_set(before);
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &parent), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_set_subscribed(parent, true), MY_RET_OK);
  inherited[0] = '\0';
  for (fd = 0; fd < TEST_MAX_FDS; ++fd) {
    if (!before[fd] && fd_is_open(fd)) {
      int written = snprintf(inherited + used, sizeof(inherited) - used, "%s%d",
                             used == 0u ? "" : ",", fd);
      ASSERT_TRUE(written > 0 && (size_t)written < sizeof(inherited) - used);
      used += (size_t)written;
    }
  }
  ASSERT_TRUE(used > 0u);
  ASSERT_EQ(pipe(parent_to_child), 0);
  ASSERT_EQ(pipe(child_to_parent), 0);
  ASSERT_TRUE(set_cloexec(parent_to_child[1]) && set_cloexec(child_to_parent[0]));
  (void)snprintf(read_text, sizeof(read_text), "%d", parent_to_child[0]);
  (void)snprintf(write_text, sizeof(write_text), "%d", child_to_parent[1]);
  arguments[0] = (char*)g_program_path;
  arguments[1] = (char*)"--ipc-process-child";
  arguments[2] = fixture.path;
  arguments[3] = read_text;
  arguments[4] = write_text;
  arguments[5] = inherited;
  arguments[6] = NULL;
  ASSERT_EQ(posix_spawn_file_actions_init(&actions), 0);
  status = posix_spawn(&child, g_program_path, &actions, NULL, arguments, environ);
  (void)posix_spawn_file_actions_destroy(&actions);
  ASSERT_EQ(status, 0);
  close(parent_to_child[0]);
  close(child_to_parent[1]);
  ASSERT_TRUE(pipe_read(child_to_parent[0], &stage));
  ASSERT_EQ(stage, 'R');
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(parent, output, sizeof(output), &length),
            MY_RET_OK);
  ASSERT_STR_EQ(output, "from-child");
  ASSERT_EQ(my_pal_screen_ipc_clipboard_clear(parent), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_ime_preedit(parent, "\xe4\xb8\xad", 1), MY_RET_OK);
  ASSERT_TRUE(pipe_write(parent_to_child[1], 'G'));
  ASSERT_TRUE(pipe_read(child_to_parent[0], &stage));
  ASSERT_EQ(stage, 'C');
  ASSERT_EQ(my_pal_screen_ipc_ime_next_event(parent, &event, 3000u), MY_RET_OK);
  ASSERT_EQ(event.type, MY_PAL_SCREEN_IPC_IME_COMMIT);
  ASSERT_STR_EQ(event.text, "child-commit");
  ASSERT_TRUE(pipe_write(parent_to_child[1], 'X'));
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  ASSERT_EQ(WEXITSTATUS(status), 0);
  close(parent_to_child[1]);
  close(child_to_parent[0]);
  my_pal_screen_ipc_client_destroy(parent);
  fixture_stop(&fixture);
}
#endif

TEST(module_descriptors_are_close_on_exec)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  bool before[TEST_MAX_FDS];
  int fd;
  int checked = 0;
  open_fd_set(before);
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, "cloexec"), MY_RET_OK);
  for (fd = 0; fd < TEST_MAX_FDS; ++fd) {
    int flags;
    if (before[fd]) continue;
    flags = fcntl(fd, F_GETFD);
    if (flags == -1) continue;
    checked++;
    if ((flags & FD_CLOEXEC) == 0) printf("\n  fd %d lacks FD_CLOEXEC\n", fd);
    ASSERT_TRUE((flags & FD_CLOEXEC) != 0);
  }
  ASSERT_TRUE(checked >= 4);
  my_pal_screen_ipc_client_destroy(client);
  fixture_stop(&fixture);
}

TEST(peer_close_never_raises_sigpipe)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  uint8_t frames[64u * TEST_HEADER_SIZE];
  uint32_t i;
  int fd;
  ASSERT_TRUE(signal(SIGPIPE, SIG_DFL) != SIG_ERR);
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  for (i = 0u; i < 64u; ++i) {
    make_frame(frames + i * TEST_HEADER_SIZE, TEST_REQ_CLIPBOARD_GET, i + 1u,
               NULL, 0u);
  }
  for (i = 0u; i < 8u; ++i) {
    fd = raw_connect(fixture.path);
    ASSERT_TRUE(fd >= 0);
    ASSERT_TRUE(write_all(fd, frames, sizeof(frames)));
    close(fd);
  }
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, "survived"), MY_RET_OK);
  my_pal_screen_ipc_server_destroy(fixture.server);
  fixture.server = NULL;
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, "after-close"), MY_RET_FAIL);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(client, "after-close"), MY_RET_FAIL);
  my_pal_screen_ipc_client_destroy(client);
  fixture_stop(&fixture);
}

typedef struct stress_args_t {
  my_pal_screen_ipc_client_t* shared;
  const char* path;
  atomic_int* failures;
  uint32_t id;
} stress_args_t;

static void* stress_main(void* opaque) {
  static const char* values[] = {"alpha", "beta", "gamma", "delta"};
  stress_args_t* args = (stress_args_t*)opaque;
  my_pal_screen_ipc_client_t* client = args->shared;
  char output[32];
  size_t length;
  uint32_t i;
  if (client == NULL &&
      my_pal_screen_ipc_client_open(NULL, args->path, &client) != MY_RET_OK) {
    atomic_fetch_add(args->failures, 1);
    return NULL;
  }
  for (i = 0u; i < 40u; ++i) {
    const char* expected = values[(args->id + i) % 4u];
    my_ret_t set_result = my_pal_screen_ipc_clipboard_set(client, expected);
    my_ret_t get_result = MY_RET_FAIL;
    size_t j;
    bool matches = false;
    if (set_result == MY_RET_OK) {
      get_result =
          my_pal_screen_ipc_clipboard_get(client, output, sizeof(output), &length);
    }
    if (set_result != MY_RET_OK ||
        (get_result != MY_RET_OK && get_result != MY_RET_NOT_FOUND)) {
      printf("\n  stress id=%u iteration=%u set=%d get=%d\n", args->id, i,
             set_result, get_result);
      atomic_fetch_add(args->failures, 1);
      break;
    }
    if (get_result == MY_RET_OK) {
      for (j = 0u; j < 4u; ++j) {
        if (strcmp(output, values[j]) == 0 && length == strlen(values[j])) {
          matches = true;
        }
      }
      if (!matches) atomic_fetch_add(args->failures, 1);
    }
    if (my_pal_screen_ipc_clipboard_clear(client) != MY_RET_OK) {
      atomic_fetch_add(args->failures, 1);
      break;
    }
  }
  if (args->shared == NULL) my_pal_screen_ipc_client_destroy(client);
  return NULL;
}

static void run_stress(bool shared, const my_allocator_t* server_allocator) {
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  pthread_t threads[4];
  stress_args_t args[4];
  atomic_int failures;
  uint32_t created = 0u;
  uint32_t i;
  ASSERT_TRUE(fixture_start(&fixture, server_allocator));
  if (shared) {
    ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  }
  atomic_init(&failures, 0);
  for (i = 0u; i < 4u; ++i) {
    args[i].shared = client;
    args[i].path = fixture.path;
    args[i].failures = &failures;
    args[i].id = i;
    if (pthread_create(&threads[i], NULL, stress_main, &args[i]) != 0) break;
    created++;
  }
  for (i = 0u; i < created; ++i) pthread_join(threads[i], NULL);
  my_pal_screen_ipc_client_destroy(client);
  fixture_stop(&fixture);
  ASSERT_EQ(created, 4u);
  ASSERT_EQ(atomic_load(&failures), 0);
}

TEST(concurrent_clients_and_shared_client_are_serialized)
{
  int before = g_test_fail;
  run_stress(false, NULL);
  if (g_test_fail != before) return;
  run_stress(true, NULL);
}

TEST(concurrent_server_allocator_is_serialized)
{
  my_allocator_t* debug = my_allocator_debug_create(NULL);
  int before = g_test_fail;
  ASSERT_NOT_NULL(debug);
  run_stress(false, debug);
  if (g_test_fail != before) return;
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 0);
  my_allocator_debug_destroy(debug);
}

typedef struct signal_storm_t {
  pthread_t target;
  atomic_bool done;
  atomic_bool done_while_signaling;
  int error;
} signal_storm_t;

static volatile sig_atomic_t g_signal_count;

static void count_signal(int signal_number) {
  (void)signal_number;
  g_signal_count++;
}

static void* signal_storm_main(void* opaque) {
  signal_storm_t* storm = (signal_storm_t*)opaque;
  uint32_t i;
  for (i = 0u; i < 2000u; ++i) {
    sleep_ms(1);
    if (atomic_load_explicit(&storm->done, memory_order_acquire)) {
      atomic_store_explicit(&storm->done_while_signaling, true,
                            memory_order_release);
      break;
    }
    storm->error = pthread_kill(storm->target, SIGUSR1);
    if (storm->error != 0) break;
  }
  return NULL;
}

static bool storm_begin(signal_storm_t* storm, pthread_t* thread,
                        struct sigaction* previous) {
  struct sigaction action;
  memset(&action, 0, sizeof(action));
  action.sa_handler = count_signal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  g_signal_count = 0;
  storm->target = pthread_self();
  storm->error = 0;
  atomic_init(&storm->done, false);
  atomic_init(&storm->done_while_signaling, false);
  if (sigaction(SIGUSR1, &action, previous) != 0) return false;
  return pthread_create(thread, NULL, signal_storm_main, storm) == 0;
}

static void storm_end(signal_storm_t* storm, pthread_t thread,
                      const struct sigaction* previous) {
  atomic_store_explicit(&storm->done, true, memory_order_release);
  pthread_join(thread, NULL);
  (void)sigaction(SIGUSR1, previous, NULL);
}

TEST(client_wait_eintr_keeps_original_deadline)
{
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* client = NULL;
  my_pal_screen_ipc_ime_event_t event;
  struct sigaction previous;
  signal_storm_t storm;
  pthread_t thread;
  uint64_t start;
  uint64_t elapsed;
  my_ret_t result;
  ASSERT_TRUE(fixture_start(&fixture, NULL));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, fixture.path, &client), MY_RET_OK);
  ASSERT_TRUE(storm_begin(&storm, &thread, &previous));
  start = now_ms();
  result = my_pal_screen_ipc_ime_next_event(client, &event, 40u);
  elapsed = now_ms() - start;
  storm_end(&storm, thread, &previous);
  my_pal_screen_ipc_client_destroy(client);
  fixture_stop(&fixture);
  printf("(%llu ms, %d signals) ", (unsigned long long)elapsed,
         (int)g_signal_count);
  ASSERT_EQ(result, MY_RET_PENDING);
  ASSERT_EQ(storm.error, 0);
  ASSERT_TRUE(g_signal_count > 0);
  ASSERT_TRUE(elapsed >= 39u && elapsed < 1000u);
  ASSERT_TRUE(atomic_load_explicit(&storm.done_while_signaling,
                                   memory_order_acquire));
}

typedef struct fake_server_t {
  int listen_fd;
  uint32_t mode;
  int result;
} fake_server_t;

enum {
  kFakeBadVersion,
  kFakeBadUtf8,
  kFakeWrongId,
  kFakeOversize,
  kFakeUnknownKind,
  kFakeBadStatus,
  kFakeExtraBody,
  kFakeBadFlags,
  kFakeBadEventCursor,
  kFakeNotFoundForSet,
  kFakeBadHello,
  kFakeStall,
  kFakeModeCount
};

static void* fake_server_main(void* opaque) {
  fake_server_t* fake = (fake_server_t*)opaque;
  uint8_t request[TEST_MAX_FRAME];
  uint8_t response[TEST_MAX_FRAME];
  uint8_t payload[16];
  uint32_t id;
  uint32_t length;
  size_t send_length;
  int fd = accept(fake->listen_fd, NULL, NULL);
  if (fd < 0) {
    fake->result = 1;
    return NULL;
  }
  if (!read_frame(fd, request) || request[6] != TEST_REQ_HELLO) {
    fake->result = 2;
    close(fd);
    return NULL;
  }
  put32(payload, (uint32_t)MY_RET_OK);
  put32(payload + 4u, fake->mode == kFakeBadHello ? 0u : 5u);
  make_frame(response, TEST_RESPONSE, get32(request + 8u), payload, 8u);
  if (!write_all(fd, response, TEST_HEADER_SIZE + 8u)) fake->result = 3;
  if (fake->mode == kFakeBadHello) {
    (void)wait_closed(fd, 3000);
    close(fd);
    return NULL;
  }
  if (!read_frame(fd, request)) {
    fake->result = 4;
    close(fd);
    return NULL;
  }
  if (fake->mode == kFakeStall) {
    (void)wait_closed(fd, 5000);
    close(fd);
    return NULL;
  }
  id = get32(request + 8u);
  put32(payload, (uint32_t)MY_RET_OK);
  length = 4u;
  if (fake->mode == kFakeBadUtf8) {
    payload[4] = 0xc0u;
    payload[5] = 0xafu;
    length = 6u;
  } else if (fake->mode == kFakeBadStatus) {
    put32(payload, 12345u);
  } else if (fake->mode == kFakeExtraBody) {
    payload[4] = 'x';
    length = 5u;
  } else if (fake->mode == kFakeNotFoundForSet) {
    put32(payload, (uint32_t)MY_RET_NOT_FOUND);
  }
  make_frame(response, TEST_RESPONSE, fake->mode == kFakeWrongId ? id + 1u : id,
             payload, length);
  send_length = TEST_HEADER_SIZE + length;
  if (fake->mode == kFakeBadVersion) {
    put16(response + 4u, MY_PAL_SCREEN_IPC_PROTOCOL_VERSION + 1u);
  } else if (fake->mode == kFakeOversize) {
    put32(response + 12u, TEST_MAX_PAYLOAD + 1u);
    send_length = TEST_HEADER_SIZE;
  } else if (fake->mode == kFakeUnknownKind) {
    response[6] = 0x7fu;
  } else if (fake->mode == kFakeBadFlags) {
    response[7] = 1u;
  } else if (fake->mode == kFakeBadEventCursor) {
    uint8_t event_payload[8];
    put32(event_payload, 9u);
    event_payload[4] = 'a';
    memmove(response + TEST_HEADER_SIZE + 5u, response, send_length);
    make_frame(response, TEST_EVENT_PREEDIT, 6u, event_payload, 5u);
    send_length += TEST_HEADER_SIZE + 5u;
  }
  if (!write_all(fd, response, send_length)) fake->result = 5;
  (void)wait_closed(fd, 3000);
  close(fd);
  return NULL;
}

static bool fake_begin(fake_server_t* fake, char* path, size_t capacity,
                       uint32_t mode, pthread_t* thread) {
  socket_path(path, capacity, "screen_ipc_fake");
  fake->mode = mode;
  fake->result = 0;
  fake->listen_fd = raw_listen(path);
  if (fake->listen_fd < 0) return false;
  return pthread_create(thread, NULL, fake_server_main, fake) == 0;
}

static void fake_end(fake_server_t* fake, const char* path, pthread_t thread) {
  pthread_join(thread, NULL);
  close(fake->listen_fd);
  (void)unlink(path);
}

TEST(client_rejects_malformed_server_responses)
{
  uint32_t mode;
  for (mode = 0u; mode < kFakeModeCount; ++mode) {
    char path[128];
    fake_server_t fake;
    pthread_t thread;
    my_pal_screen_ipc_client_t* client = NULL;
    my_ret_t open_result;
    my_ret_t call_result = MY_RET_OK;
    size_t length;
    if (mode == kFakeStall) continue;
    ASSERT_TRUE(fake_begin(&fake, path, sizeof(path), mode, &thread));
    open_result = my_pal_screen_ipc_client_open(NULL, path, &client);
    if (mode == kFakeBadHello) {
      if (open_result != MY_RET_FAIL) printf("\n  mode %u open accepted\n", mode);
      ASSERT_EQ(open_result, MY_RET_FAIL);
      ASSERT_TRUE(client == NULL);
    } else {
      ASSERT_EQ(open_result, MY_RET_OK);
      if (mode == kFakeExtraBody || mode == kFakeNotFoundForSet) {
        call_result = my_pal_screen_ipc_clipboard_set(client, "x");
      } else {
        call_result = my_pal_screen_ipc_clipboard_get(client, NULL, 0u, &length);
      }
      if (call_result != MY_RET_FAIL) printf("\n  mode %u accepted\n", mode);
      ASSERT_EQ(call_result, MY_RET_FAIL);
      ASSERT_EQ(my_pal_screen_ipc_clipboard_get(client, NULL, 0u, &length),
                MY_RET_FAIL);
      my_pal_screen_ipc_client_destroy(client);
    }
    fake_end(&fake, path, thread);
    ASSERT_EQ(fake.result, 0);
  }
}

TEST(client_call_deadline_survives_eintr_and_stalled_server)
{
  char path[128];
  fake_server_t fake;
  pthread_t thread;
  pthread_t storm_thread;
  signal_storm_t storm;
  struct sigaction previous;
  my_pal_screen_ipc_client_t* client = NULL;
  uint64_t start;
  uint64_t elapsed;
  my_ret_t result;
  ASSERT_TRUE(fake_begin(&fake, path, sizeof(path), kFakeStall, &thread));
  ASSERT_EQ(my_pal_screen_ipc_client_open(NULL, path, &client), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_client_set_timeout(client, 0u),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_client_set_timeout(
                client, MY_PAL_SCREEN_IPC_MAX_TIMEOUT_MS + 1u),
            MY_RET_INVALID_PARAMS);
  ASSERT_EQ(my_pal_screen_ipc_client_set_timeout(client, 80u), MY_RET_OK);
  ASSERT_TRUE(storm_begin(&storm, &storm_thread, &previous));
  start = now_ms();
  result = my_pal_screen_ipc_clipboard_set(client, "never-answered");
  elapsed = now_ms() - start;
  storm_end(&storm, storm_thread, &previous);
  my_pal_screen_ipc_client_destroy(client);
  fake_end(&fake, path, thread);
  printf("(%llu ms, %d signals) ", (unsigned long long)elapsed,
         (int)g_signal_count);
  ASSERT_EQ(result, MY_RET_FAIL);
  ASSERT_EQ(fake.result, 0);
  ASSERT_TRUE(g_signal_count > 0);
  ASSERT_TRUE(elapsed >= 79u && elapsed < 1000u);
  ASSERT_TRUE(atomic_load_explicit(&storm.done_while_signaling,
                                   memory_order_acquire));
}

TEST(shutdown_reclaims_clients_paths_and_allocations)
{
  my_allocator_t* debug = my_allocator_debug_create(NULL);
  ipc_fixture_t fixture;
  my_pal_screen_ipc_client_t* first = NULL;
  my_pal_screen_ipc_client_t* second = NULL;
  char output[32];
  size_t length;
  ASSERT_NOT_NULL(debug);
  ASSERT_TRUE(fixture_start(&fixture, debug));
  ASSERT_EQ(my_pal_screen_ipc_client_open(debug, fixture.path, &first), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_client_open(debug, fixture.path, &second), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, "allocated"), MY_RET_OK);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, output, sizeof(output), &length),
            MY_RET_OK);
  ASSERT_STR_EQ(output, "allocated");
  my_pal_screen_ipc_server_destroy(fixture.server);
  fixture.server = NULL;
  ASSERT_EQ(access(fixture.path, F_OK), -1);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_set(first, "closed"), MY_RET_FAIL);
  ASSERT_EQ(my_pal_screen_ipc_clipboard_get(second, output, sizeof(output), &length),
            MY_RET_FAIL);
  my_pal_screen_ipc_client_destroy(second);
  my_pal_screen_ipc_client_destroy(first);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 0);
  ASSERT_EQ(my_pal_screen_ipc_client_open(debug, fixture.path, &first), MY_RET_FAIL);
  ASSERT_EQ(my_allocator_debug_leak_count(debug), 0);
  my_allocator_debug_destroy(debug);
}

int main(int argc, char** argv) {
  setvbuf(stdout, NULL, _IONBF, 0);
  if (argc == 6 && strcmp(argv[1], "--ipc-process-child") == 0 &&
      g_program_path == NULL) {
    return process_child_main(argv[2], atoi(argv[3]), atoi(argv[4]), argv[5]);
  }
  g_program_path = argv[0];
  (void)signal(SIGPIPE, SIG_DFL);
  if (!private_dir_create()) {
    printf("FAIL: mkdtemp private socket directory\n");
    return 1;
  }
  if (argc == 2 && strcmp(argv[1], "--spawn") == 0) {
#if defined(TEST_UNDER_TSAN)
    printf("SKIP: ThreadSanitizer builds do not spawn children from this "
           "multithreaded process; the normal/ASan/UBSan trees run this case\n");
    remove_private_dir();
    return 77;
#else
    printf("=== Running Tests ===\n");
    RUN_TEST(spawned_process_shares_clipboard_and_ime_without_inheriting_fds);
    remove_private_dir();
    printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass,
           g_test_fail, g_test_count);
    return g_test_fail > 0 ? 1 : 0;
#endif
  }
  printf("=== Running Tests ===\n");
  RUN_TEST(api_rejects_invalid_arguments_and_unknown_endpoint);
  RUN_TEST(socket_path_length_is_bounded_by_sun_path);
  RUN_TEST(socket_parent_directory_must_be_private);
  RUN_TEST(socket_is_owner_only_and_unlinked_on_shutdown);
  RUN_TEST(start_refuses_to_clobber_non_socket_or_live_paths);
  RUN_TEST(clipboard_round_trip_boundaries_and_utf8);
  RUN_TEST(wire_rejects_bad_headers_lengths_types_and_payloads);
  RUN_TEST(stalled_partial_frame_is_dropped_but_idle_client_is_kept);
  RUN_TEST(connections_without_hello_are_dropped_after_grace);
  RUN_TEST(half_closed_client_still_receives_replies);
  RUN_TEST(pipelining_client_is_throttled_not_dropped);
  RUN_TEST(pipelined_requests_and_trailing_garbage);
  RUN_TEST(server_failure_fails_client_calls_fast);
  RUN_TEST(two_clients_exchange_ime_in_both_directions);
  RUN_TEST(client_count_is_bounded_and_slots_are_reused);
  RUN_TEST(slow_subscriber_is_disconnected_with_bounded_queue);
  RUN_TEST(module_descriptors_are_close_on_exec);
  RUN_TEST(peer_close_never_raises_sigpipe);
  RUN_TEST(concurrent_clients_and_shared_client_are_serialized);
  RUN_TEST(concurrent_server_allocator_is_serialized);
  RUN_TEST(client_wait_eintr_keeps_original_deadline);
  RUN_TEST(client_rejects_malformed_server_responses);
  RUN_TEST(client_call_deadline_survives_eintr_and_stalled_server);
  RUN_TEST(shutdown_reclaims_clients_paths_and_allocations);
  remove_private_dir();
  printf("\n=== Results: %d passed, %d failed, %d total ===\n",
         g_test_pass, g_test_fail, g_test_count);
  return g_test_fail > 0 ? 1 : 0;
}
