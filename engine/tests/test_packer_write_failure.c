#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define TEST_PATH_CAP 4096
#define INPUT_SIZE 8192u
#define CHILD_STDERR_CAP 16384u
#define CHILD_SIGNAL_SETUP_FAILED 120
#define CHILD_RLIMIT_SETUP_FAILED 121
#define CHILD_DUP2_SETUP_FAILED 122
#define CHILD_EXEC_FAILED 127

static int path_join(char *out, size_t cap, const char *dir, const char *name) {
    int written = snprintf(out, cap, "%s/%s", dir, name);
    if (written < 0 || (size_t)written >= cap) {
        fprintf(stderr, "fixture path is too long: %s/%s\n", dir, name);
        return 0;
    }
    return 1;
}

static int write_file(const char *path, const void *data, size_t size) {
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        return 0;
    }
    if (size && fwrite(data, 1, size, file) != size) {
        perror("fwrite");
        fclose(file);
        return 0;
    }
    if (fclose(file) != 0) {
        perror("fclose");
        return 0;
    }
    return 1;
}

static int output_is_old(const char *path) {
    unsigned char bytes[4];
    FILE *file = fopen(path, "rb");
    size_t count;
    int close_rc;
    if (!file) {
        perror(path);
        return 0;
    }
    count = fread(bytes, 1, sizeof(bytes), file);
    close_rc = fclose(file);
    return count == 3u && close_rc == 0 && memcmp(bytes, "OLD", 3u) == 0;
}

static int scan_tmp_files(const char *work, const char *prefix, int remove_files) {
    DIR *dir = opendir(work);
    struct dirent *entry;
    int found = 0;
    if (!dir) {
        perror(work);
        return -1;
    }
    while ((entry = readdir(dir)) != NULL) {
        char path[TEST_PATH_CAP];
        if (strncmp(entry->d_name, prefix, strlen(prefix)) != 0) continue;
        found = 1;
        if (!path_join(path, sizeof(path), work, entry->d_name)) {
            closedir(dir);
            return -1;
        }
        if (remove_files) {
            if (remove(path) != 0 && errno != ENOENT) {
                perror(path);
                closedir(dir);
                return -1;
            }
        } else {
            fprintf(stderr, "unexpected temporary output: %s\n", path);
        }
    }
    if (closedir(dir) != 0) {
        perror("closedir");
        return -1;
    }
    return found;
}

static int read_all_stderr(int fd, char *text, size_t cap) {
    char chunk[512];
    size_t used = 0;
    int overflow = 0;
    for (;;) {
        ssize_t count = read(fd, chunk, sizeof(chunk));
        if (count > 0) {
            size_t amount = (size_t)count;
            size_t available = cap - 1u - used;
            if (amount > available) {
                amount = available;
                overflow = 1;
            }
            memcpy(text + used, chunk, amount);
            used += amount;
        } else if (count == 0) {
            break;
        } else if (errno != EINTR) {
            perror("read child stderr");
            text[used] = '\0';
            close(fd);
            return -1;
        }
    }
    text[used] = '\0';
    if (close(fd) != 0) {
        perror("close child stderr");
        return -1;
    }
    return overflow ? -1 : 0;
}

int main(int argc, char **argv) {
    unsigned char input_data[INPUT_SIZE];
    char input[TEST_PATH_CAP];
    char output[TEST_PATH_CAP];
    const char *tmp_prefix = "limited.pak.tmp";
    int stderr_pipe[2];
    char child_stderr[CHILD_STDERR_CAP];
    int capture_rc;
    int exit_code = -1;
    pid_t pid;
    pid_t waited;
    int status = 0;
    int ok = 1;
    int tmp_result;

    if (argc != 3) {
        fprintf(stderr, "Usage: %s <packer> <work-dir>\n", argv[0]);
        return 2;
    }
    if (mkdir(argv[2], 0700) != 0 && errno != EEXIST) {
        perror(argv[2]);
        return 1;
    }
    if (!path_join(input, sizeof(input), argv[2], "input.bin") ||
        !path_join(output, sizeof(output), argv[2], "limited.pak")) {
        return 1;
    }
    if (scan_tmp_files(argv[2], tmp_prefix, 1) < 0) return 1;

    memset(input_data, 0xA5, sizeof(input_data));
    if (!write_file(input, input_data, sizeof(input_data)) ||
        !write_file(output, "OLD", 3u)) {
        return 1;
    }

    if (pipe(stderr_pipe) != 0) {
        perror("pipe");
        return 1;
    }
    pid = fork();
    if (pid < 0) {
        perror("fork");
        close(stderr_pipe[0]);
        close(stderr_pipe[1]);
        return 1;
    }
    if (pid == 0) {
        struct rlimit limit = {64u, 64u};
        char *child_argv[4];
        close(stderr_pipe[0]);
        if (dup2(stderr_pipe[1], STDERR_FILENO) < 0) _exit(CHILD_DUP2_SETUP_FAILED);
        close(stderr_pipe[1]);
        if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR) _exit(CHILD_SIGNAL_SETUP_FAILED);
        if (setrlimit(RLIMIT_FSIZE, &limit) != 0) _exit(CHILD_RLIMIT_SETUP_FAILED);
        child_argv[0] = argv[1];
        child_argv[1] = output;
        child_argv[2] = input;
        child_argv[3] = NULL;
        execv(argv[1], child_argv);
        perror("execv");
        _exit(CHILD_EXEC_FAILED);
    }

    close(stderr_pipe[1]);
    child_stderr[0] = '\0';
    capture_rc = read_all_stderr(stderr_pipe[0], child_stderr, sizeof(child_stderr));
    if (child_stderr[0]) fputs(child_stderr, stderr);
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited != pid) {
        perror("waitpid");
        return 1;
    }
    if (!WIFEXITED(status)) {
        if (WIFSIGNALED(status)) {
            fprintf(stderr, "packer died from signal %d instead of reporting write failure\n",
                    WTERMSIG(status));
        } else {
            fprintf(stderr, "packer did not exit normally\n");
        }
        ok = 0;
    } else {
        exit_code = WEXITSTATUS(status);
        if (exit_code == 0) {
            fprintf(stderr, "packer reported success despite RLIMIT_FSIZE\n");
            ok = 0;
        } else if (exit_code == CHILD_SIGNAL_SETUP_FAILED ||
                   exit_code == CHILD_RLIMIT_SETUP_FAILED ||
                   exit_code == CHILD_DUP2_SETUP_FAILED ||
                   exit_code == CHILD_EXEC_FAILED) {
            fprintf(stderr, "child setup/exec failed with reserved exit code %d\n", exit_code);
            ok = 0;
        }
    }
    if (capture_rc != 0) {
        fprintf(stderr, "child stderr capture failed or overflowed\n");
        ok = 0;
    } else if (!strstr(child_stderr, "failed to write data")) {
        fprintf(stderr, "child did not report the expected payload write failure (exit %d)\n",
                exit_code);
        ok = 0;
    }
    if (!output_is_old(output)) {
        fprintf(stderr, "write failure changed the pre-existing output\n");
        ok = 0;
    }
    tmp_result = scan_tmp_files(argv[2], tmp_prefix, 0);
    if (tmp_result != 0) ok = 0;
    if (!ok) return 1;

    if (remove(input) != 0 || remove(output) != 0 || rmdir(argv[2]) != 0) {
        perror("fixture cleanup");
        return 1;
    }
    puts("packer write failure: payload diagnostic, nonzero exit, OLD preserved, no tmp residue");
    return 0;
}
