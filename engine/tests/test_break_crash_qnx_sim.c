#define _DEFAULT_SOURCE

#include "test_framework.h"

#include <crash/break_crash.h>

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define SIM_CRASH_SIGNAL_COUNT 5

static const int SIM_CRASH_SIGNALS[SIM_CRASH_SIGNAL_COUNT] = {
    SIGSEGV, SIGABRT, SIGILL, SIGFPE, SIGBUS
};
static const u64 injected_nonzero_pthread_id = UINT64_C(0x12345678);

static sigset_t g_initial_mask;
static struct sigaction g_old_actions[SIM_CRASH_SIGNAL_COUNT];
static int g_mask_query_count;
static int g_mask_restore_count;
static int g_mask_restore_index;
static int g_mask_restore_matches_initial;
static int g_fail_mask_query;
static int g_handler_install_count;
static int g_fail_handler_install_at;
static int g_rollback_active;
static int g_rollback_count;
static int g_rollback_signals[SIM_CRASH_SIGNAL_COUNT];
static int g_last_old_action_index;
static int g_track_uninstall;
static int g_uninstall_ignore_count;
static int g_uninstall_old_count;
static int g_uninstall_unexpected_count;
static u32 g_uninstall_ignore_mask;
static u32 g_uninstall_old_mask;
static int g_noop_after_old;
static int g_seen_old_action;
static int g_event_index;
static int noop_restore_index;
static int old_action_restore_index;

int __real_sigaction(int sig, const struct sigaction *act, struct sigaction *oldact);
int __real_sigprocmask(int how, const sigset_t *set, sigset_t *oldset);

static int sim_signal_slot(int sig) {
    int i;
    for (i = 0; i < SIM_CRASH_SIGNAL_COUNT; i++) {
        if (SIM_CRASH_SIGNALS[i] == sig) return i;
    }
    return -1;
}

static bool sim_same_action(const struct sigaction *a, const struct sigaction *b) {
    if (((a->sa_flags ^ b->sa_flags) & SA_SIGINFO) != 0) return false;
    if (a->sa_flags & SA_SIGINFO) return a->sa_sigaction == b->sa_sigaction;
    return a->sa_handler == b->sa_handler;
}

static bool sim_is_ignore_action(const struct sigaction *a) {
    return (a->sa_flags & SA_SIGINFO) == 0 && a->sa_handler == SIG_IGN;
}

static bool sim_mask_matches_initial(const sigset_t *set) {
    static const int signals[] = {
        SIGUSR1, SIGUSR2, SIGSEGV, SIGABRT, SIGILL, SIGFPE, SIGBUS
    };
    usize i;
    for (i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
        if (sigismember(set, signals[i]) != sigismember(&g_initial_mask, signals[i])) {
            return false;
        }
    }
    return true;
}

static void sim_probe_reset(void) {
    memset(&g_initial_mask, 0, sizeof(g_initial_mask));
    memset(g_old_actions, 0, sizeof(g_old_actions));
    memset(g_rollback_signals, 0, sizeof(g_rollback_signals));
    g_mask_query_count = 0;
    g_mask_restore_count = 0;
    g_mask_restore_index = -1;
    g_mask_restore_matches_initial = 0;
    g_fail_mask_query = 0;
    g_handler_install_count = 0;
    g_fail_handler_install_at = -1;
    g_rollback_active = 0;
    g_rollback_count = 0;
    g_last_old_action_index = -1;
    g_track_uninstall = 0;
    g_uninstall_ignore_count = 0;
    g_uninstall_old_count = 0;
    g_uninstall_unexpected_count = 0;
    g_uninstall_ignore_mask = 0;
    g_uninstall_old_mask = 0;
    g_noop_after_old = 0;
    g_seen_old_action = 0;
    g_event_index = 0;
    noop_restore_index = -1;
    old_action_restore_index = -1;
}

pthread_t __wrap_pthread_self(void) {
    return (pthread_t)(uintptr_t)injected_nonzero_pthread_id;
}

int __wrap_sigprocmask(int how, const sigset_t *set, sigset_t *oldset) {
    if (set == NULL && oldset != NULL) {
        g_mask_query_count++;
        if (g_fail_mask_query) {
            errno = EIO;
            return -1;
        }
    }
    if (how == SIG_SETMASK && set != NULL) {
        g_mask_restore_count++;
        g_mask_restore_index = g_event_index++;
        g_mask_restore_matches_initial = sim_mask_matches_initial(set);
    }
    return __real_sigprocmask(how, set, oldset);
}

int __wrap_sigaction(int sig, const struct sigaction *act, struct sigaction *oldact) {
    int slot = sim_signal_slot(sig);
    if (act != NULL && slot >= 0 && (act->sa_flags & SA_SIGINFO) != 0 &&
        !g_rollback_active && !g_track_uninstall) {
        int install_index = g_handler_install_count++;
        if (install_index == g_fail_handler_install_at) {
            g_rollback_active = 1;
            errno = EIO;
            return -1;
        }
    }
    if (act != NULL && slot >= 0 && g_rollback_active &&
        sim_same_action(act, &g_old_actions[slot])) {
        int event = g_event_index++;
        if (g_rollback_count < SIM_CRASH_SIGNAL_COUNT) {
            g_rollback_signals[g_rollback_count] = sig;
        }
        g_rollback_count++;
        g_last_old_action_index = event;
    }
    if (g_track_uninstall) {
        int event = g_event_index++;
        if (act == NULL || slot < 0) {
            g_uninstall_unexpected_count++;
        } else if (sim_is_ignore_action(act)) {
            g_uninstall_ignore_count++;
            g_uninstall_ignore_mask |= (u32)1u << slot;
            if (noop_restore_index < 0) noop_restore_index = event;
            if (g_seen_old_action) g_noop_after_old = 1;
        } else if (sim_same_action(act, &g_old_actions[slot])) {
            g_uninstall_old_count++;
            g_uninstall_old_mask |= (u32)1u << slot;
            if (old_action_restore_index < 0) old_action_restore_index = event;
            g_last_old_action_index = event;
            g_seen_old_action = 1;
        } else {
            g_uninstall_unexpected_count++;
        }
    }
    return __real_sigaction(sig, act, oldact);
}

static void sim_join(char *out, usize cap, const char *a, const char *b) {
    int n = snprintf(out, cap, "%s/%s", a, b);
    if (n < 0 || (usize)n >= cap) {
        fprintf(stderr, "fixture path too long: %s/%s\n", a, b);
        abort();
    }
}

static void sim_rm_tree(const char *root) {
    static const char *const subdirs[] = {"pending", "sent", "discarded"};
    char dir[700];
    char path[900];
    int i;
    for (i = 0; i < 3; i++) {
        sim_join(dir, sizeof(dir), root, subdirs[i]);
        DIR *dp = opendir(dir);
        if (dp != NULL) {
            struct dirent *entry;
            while ((entry = readdir(dp)) != NULL) {
                if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                    continue;
                }
                sim_join(path, sizeof(path), dir, entry->d_name);
                (void)remove(path);
            }
            (void)closedir(dp);
        }
        (void)rmdir(dir);
    }
    sim_join(path, sizeof(path), root, "crash.inbox");
    (void)remove(path);
    (void)rmdir(root);
}

static int sim_inbox_is_open(const char *root) {
    char inbox[700];
    sim_join(inbox, sizeof(inbox), root, "crash.inbox");
    DIR *dp = opendir("/proc/self/fd");
    if (dp == NULL) return -1;
    int found = 0;
    struct dirent *entry;
    while ((entry = readdir(dp)) != NULL) {
        char fdpath[128];
        char target[1200];
        int n = snprintf(fdpath, sizeof(fdpath), "/proc/self/fd/%s", entry->d_name);
        if (n < 0 || (usize)n >= sizeof(fdpath)) continue;
        ssize_t len = readlink(fdpath, target, sizeof(target) - 1u);
        if (len < 0) continue;
        target[len] = '\0';
        if (strcmp(target, inbox) == 0) {
            found = 1;
            break;
        }
    }
    (void)closedir(dp);
    return found;
}

static int sim_signal_is_blocked(int sig) {
    sigset_t current;
    if (__real_sigprocmask(SIG_SETMASK, NULL, &current) != 0) return -1;
    return sigismember(&current, sig);
}

static bool sim_read_old_actions(void) {
    int i;
    for (i = 0; i < SIM_CRASH_SIGNAL_COUNT; i++) {
        if (__real_sigaction(SIM_CRASH_SIGNALS[i], NULL, &g_old_actions[i]) != 0) {
            return false;
        }
    }
    return true;
}

static void sim_make_initial_mask(void) {
    sigemptyset(&g_initial_mask);
    sigaddset(&g_initial_mask, SIGUSR1);
}

static void sim_child_abort(const char *root) {
    BreakCrashConfig config = {root};
    if (!break_crash_install(&config)) _exit(41);
    if (!break_crash_is_installed()) _exit(42);
    abort();
    _exit(43);
}

TEST(qnx_crash_record_uses_nonzero_pthread_id) {
    char root[512];
    test_tmp(root, sizeof(root), "cr_qnx_tid");
    sim_rm_tree(root);
    sim_probe_reset();

    pid_t pid = fork();
    if (pid == 0) {
        sim_child_abort(root);
        _exit(90);
    }
    int status = -1;
    if (pid > 0 && waitpid(pid, &status, 0) != pid) status = -1;

    u8 *bytes = NULL;
    u64 len = 0;
    BreakCrashSpool *spool = pid > 0 ? break_crash_spool_open(root) : NULL;
    bool recovered = spool != NULL && break_crash_spool_count(spool, 0) == 1u &&
                     break_crash_spool_read_pending(spool, 0, &bytes, &len);
    break_crash_spool_destroy(spool);
    BreakCrashRecord *record = recovered ? break_crash_record_parse(bytes, (usize)len) : NULL;
    u64 record_tid = record ? break_crash_record_tid(record) : 0;
    int record_signo = record ? break_crash_record_signo(record) : 0;
    break_crash_record_destroy(record);
    free(bytes);
    sim_rm_tree(root);

    ASSERT_TRUE(pid > 0);
    ASSERT_TRUE(status >= 0);
    ASSERT_TRUE(WIFSIGNALED(status));
    ASSERT_EQ(WTERMSIG(status), SIGABRT);
    ASSERT_TRUE(recovered);
    ASSERT_NOT_NULL(record);
    ASSERT_EQ(record_signo, SIGABRT);
    ASSERT_EQ(record_tid, injected_nonzero_pthread_id);
}

TEST(qnx_install_uninstall_restores_initial_mask_and_orders_actions) {
    char root[512];
    test_tmp(root, sizeof(root), "cr_qnx_uninstall");
    sim_rm_tree(root);

    sigset_t original_mask;
    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, NULL, &original_mask) == 0);
    sim_probe_reset();
    sim_make_initial_mask();
    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, &g_initial_mask, NULL) == 0);
    bool old_actions_ok = sim_read_old_actions();

    BreakCrashConfig config = {root};
    bool installed = break_crash_install(&config);
    int after_install_usr1 = sim_signal_is_blocked(SIGUSR1);
    int after_install_segv = sim_signal_is_blocked(SIGSEGV);
    int mask_queries_at_install = g_mask_query_count;
    int mask_restores_at_install = g_mask_restore_count;

    sigset_t changed_mask;
    sigemptyset(&changed_mask);
    sigaddset(&changed_mask, SIGUSR2);
    if (installed) {
        ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, &changed_mask, NULL) == 0);
        g_track_uninstall = 1;
        break_crash_uninstall();
        g_track_uninstall = 0;
    }
    int after_uninstall_usr1 = sim_signal_is_blocked(SIGUSR1);
    int after_uninstall_segv = sim_signal_is_blocked(SIGSEGV);
    int after_uninstall_usr2 = sim_signal_is_blocked(SIGUSR2);
    bool is_installed = break_crash_is_installed();
    int uninstall_mask_restores = g_mask_restore_count - mask_restores_at_install;
    int uninstall_mask_restore_index = g_mask_restore_index;
    int uninstall_mask_matches = g_mask_restore_matches_initial;
    int noop_index = noop_restore_index;
    int old_index = old_action_restore_index;
    int last_old_index = g_last_old_action_index;
    int noop_after_old = g_noop_after_old;
    int uninstall_ignore_count = g_uninstall_ignore_count;
    int uninstall_old_count = g_uninstall_old_count;
    int uninstall_unexpected_count = g_uninstall_unexpected_count;
    u32 uninstall_ignore_mask = g_uninstall_ignore_mask;
    u32 uninstall_old_mask = g_uninstall_old_mask;

    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, &original_mask, NULL) == 0);
    sim_rm_tree(root);

    ASSERT_TRUE(old_actions_ok);
    ASSERT_TRUE(installed);
    ASSERT_EQ(mask_queries_at_install, 1);
    ASSERT_EQ(mask_restores_at_install, 1);
    ASSERT_EQ(after_install_usr1, 1);
    ASSERT_EQ(after_install_segv, 0);
    ASSERT_FALSE(is_installed);
    ASSERT_EQ(uninstall_ignore_count, SIM_CRASH_SIGNAL_COUNT);
    ASSERT_EQ(uninstall_old_count, SIM_CRASH_SIGNAL_COUNT);
    ASSERT_EQ(uninstall_unexpected_count, 0);
    ASSERT_EQ(uninstall_ignore_mask, 0x1fu);
    ASSERT_EQ(uninstall_old_mask, 0x1fu);
    ASSERT_TRUE(noop_index >= 0);
    ASSERT_TRUE(noop_index < old_index);
    ASSERT_EQ(noop_after_old, 0);
    ASSERT_EQ(uninstall_mask_restores, 1);
    ASSERT_TRUE(last_old_index < uninstall_mask_restore_index);
    ASSERT_EQ(uninstall_mask_matches, 1);
    ASSERT_EQ(after_uninstall_usr1, 1);
    ASSERT_EQ(after_uninstall_segv, 0);
    ASSERT_EQ(after_uninstall_usr2, 0);
}

TEST(qnx_partial_install_failure_rolls_back_in_reverse_and_restores_mask) {
    char root[512];
    test_tmp(root, sizeof(root), "cr_qnx_partial");
    sim_rm_tree(root);

    sigset_t original_mask;
    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, NULL, &original_mask) == 0);
    sim_probe_reset();
    sim_make_initial_mask();
    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, &g_initial_mask, NULL) == 0);
    bool old_actions_ok = sim_read_old_actions();
    g_fail_handler_install_at = 3;

    BreakCrashConfig config = {root};
    bool installed = break_crash_install(&config);
    bool is_installed = break_crash_is_installed();
    int usr1_blocked = sim_signal_is_blocked(SIGUSR1);
    int segv_blocked = sim_signal_is_blocked(SIGSEGV);
    int inbox_open = sim_inbox_is_open(root);
    int queries = g_mask_query_count;
    int restores = g_mask_restore_count;
    int restore_index = g_mask_restore_index;
    int restore_matches = g_mask_restore_matches_initial;
    int rollback_count = g_rollback_count;
    int rollback0 = g_rollback_signals[0];
    int rollback1 = g_rollback_signals[1];
    int rollback2 = g_rollback_signals[2];
    int last_old_index = g_last_old_action_index;
    bool actions_restored = true;
    int i;
    for (i = 0; i < SIM_CRASH_SIGNAL_COUNT; i++) {
        struct sigaction current;
        if (__real_sigaction(SIM_CRASH_SIGNALS[i], NULL, &current) != 0 ||
            !sim_same_action(&current, &g_old_actions[i])) {
            actions_restored = false;
        }
    }

    g_rollback_active = 0;
    g_fail_handler_install_at = -1;
    if (installed) break_crash_uninstall();
    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, &original_mask, NULL) == 0);
    sim_rm_tree(root);

    ASSERT_TRUE(old_actions_ok);
    ASSERT_FALSE(installed);
    ASSERT_FALSE(is_installed);
    ASSERT_EQ(rollback_count, 3);
    ASSERT_EQ(rollback0, SIGILL);
    ASSERT_EQ(rollback1, SIGABRT);
    ASSERT_EQ(rollback2, SIGSEGV);
    ASSERT_TRUE(actions_restored);
    ASSERT_EQ(queries, 1);
    ASSERT_EQ(restores, 1);
    ASSERT_TRUE(last_old_index < restore_index);
    ASSERT_EQ(restore_matches, 1);
    ASSERT_EQ(usr1_blocked, 1);
    ASSERT_EQ(segv_blocked, 0);
    ASSERT_EQ(inbox_open, 0);
}

TEST(qnx_initial_mask_query_failure_installs_zero_handlers_and_closes_inbox) {
    char root[512];
    test_tmp(root, sizeof(root), "cr_qnx_mask_fail");
    sim_rm_tree(root);

    sigset_t original_mask;
    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, NULL, &original_mask) == 0);
    sim_probe_reset();
    sim_make_initial_mask();
    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, &g_initial_mask, NULL) == 0);
    g_fail_mask_query = 1;

    BreakCrashConfig config = {root};
    bool installed = break_crash_install(&config);
    bool is_installed = break_crash_is_installed();
    int mask_query_failure_handler_installs = g_handler_install_count;
    int queries = g_mask_query_count;
    int inbox_open = sim_inbox_is_open(root);

    g_fail_mask_query = 0;
    if (is_installed) break_crash_uninstall();
    ASSERT_TRUE(__real_sigprocmask(SIG_SETMASK, &original_mask, NULL) == 0);
    sim_rm_tree(root);

    ASSERT_FALSE(installed);
    ASSERT_FALSE(is_installed);
    ASSERT_EQ(mask_query_failure_handler_installs, 0u);
    ASSERT_EQ(queries, 1);
    ASSERT_EQ(inbox_open, 0);
}

TEST_MAIN_BEGIN()
    RUN_TEST(qnx_crash_record_uses_nonzero_pthread_id);
    RUN_TEST(qnx_install_uninstall_restores_initial_mask_and_orders_actions);
    RUN_TEST(qnx_partial_install_failure_rolls_back_in_reverse_and_restores_mask);
    RUN_TEST(qnx_initial_mask_query_failure_installs_zero_handlers_and_closes_inbox);
TEST_MAIN_END()
