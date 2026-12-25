#ifndef TEST_FRAMEWORK_H
#define TEST_FRAMEWORK_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* R444: several suites used fixed /tmp paths, so parallel ctest runs from
 * different build trees wrote the same files and failed intermittently.
 * test_tmp() builds a per-process path; every fixed-name user passes a
 * stack buffer through it. */
#if defined(_WIN32)
#include <process.h>
#include <direct.h>
#define TEST_GETPID() _getpid()
#define TEST_MKDIR(path) _mkdir(path)
#define TEST_RMDIR(path) _rmdir(path)
/* Windows has no setenv/unsetenv; _putenv_s("NAME", "") deletes the variable.
 * Both return 0 on success like their POSIX counterparts. */
#define TEST_SETENV(name, value) _putenv_s((name), (value))
#define TEST_UNSETENV(name) _putenv_s((name), "")
#else
#include <unistd.h>
#define TEST_GETPID() getpid()
#define TEST_MKDIR(path) mkdir(path, 0755)
#define TEST_RMDIR(path) rmdir(path)
/* The engine builds at _POSIX_C_SOURCE=199309L, which hides these on glibc;
 * declare them so callers need no feature-test macro of their own. */
extern int setenv(const char *, const char *, int);
extern int unsetenv(const char *);
#define TEST_SETENV(name, value) setenv((name), (value), 1)
#define TEST_UNSETENV(name) unsetenv(name)
#endif

static inline void test_tmp_path_truncated(void) {
    fputs("TEST PATH TRUNCATED\n", stderr);
    fflush(stderr);
    abort();
}

static inline const char *test_tmp(char *buf, size_t cap, const char *name) {
    int written;
#if defined(_WIN32)
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) {
        tmp = ".";
    }
    /* Always use '/' separators so path-joining helpers (snprintf("%s/%s"),
     * strrchr('/'), remove_deep_dir) work identically on both platforms.
     * %TEMP% on Windows is conventionally backslash-separated. */
    char norm[512];
    size_t i = 0;
    for (; tmp[i] && i + 1 < sizeof(norm); i++) {
        norm[i] = (tmp[i] == '\\') ? '/' : tmp[i];
    }
    norm[i] = '\0';
    if (tmp[i] != '\0') test_tmp_path_truncated();
    written = snprintf(buf, cap, "%s/break_%s_%d", norm, name, (int)TEST_GETPID());
#else
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    written = snprintf(buf, cap, "%s/break_%s_%d", tmp, name, (int)TEST_GETPID());
#endif
    if (written < 0) test_tmp_path_truncated();
    if ((size_t)written < cap) return buf;

    if (strchr(name, '/') || strchr(name, '\\') || cap < 32u)
        test_tmp_path_truncated();
    {
        const unsigned char *p = (const unsigned char *)name;
        unsigned long hash = 2166136261UL;
        while (*p) {
            hash ^= (unsigned long)*p++;
            hash *= 16777619UL;
            hash &= 0xffffffffUL;
        }
#if defined(_WIN32)
        written = snprintf(buf, cap, "%s/break_%08lx_%d", norm, hash,
                           (int)TEST_GETPID());
#else
        written = snprintf(buf, cap, "%s/break_%08lx_%d", tmp, hash,
                           (int)TEST_GETPID());
#endif
    }
    if (written < 0 || (size_t)written >= cap) test_tmp_path_truncated();
    return buf;
}

static inline const char *test_tmp_root(void) {
#if defined(_WIN32)
    static char root[512];
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = ".";
    size_t i = 0;
    for (; tmp[i] && i + 1 < sizeof(root); i++)
        root[i] = (tmp[i] == '\\') ? '/' : tmp[i];
    root[i] = '\0';
    if (tmp[i] != '\0') test_tmp_path_truncated();
    return root;
#else
    {
        const char *tmp = getenv("TMPDIR");
        return tmp && *tmp ? tmp : "/tmp";
    }
#endif
}

static inline FILE *test_tmpfile(void) {
#if defined(_WIN32)
    return tmpfile();
#else
    char path[512];
    FILE *stream;
    (void)test_tmp(path, sizeof(path), "tmpfile");
    stream = fopen(path, "w+b");
    if (stream != NULL && remove(path) != 0) {
        fclose(stream);
        return NULL;
    }
    return stream;
#endif
}

static int g_test_count = 0;
static int g_test_pass = 0;
static int g_test_fail = 0;

#define TEST(name) static void test_##name(void)

#define ASSERT_TRUE(x) do { \
    if (!(x)) { \
        printf("  FAIL: %s:%d: %s is false\n", __FILE__, __LINE__, #x); \
        g_test_fail++; \
        return; \
    } \
} while(0)

#define ASSERT_FALSE(x) do { \
    if ((x)) { \
        printf("  FAIL: %s:%d: %s is true\n", __FILE__, __LINE__, #x); \
        g_test_fail++; \
        return; \
    } \
} while(0)

#define ASSERT_EQ(a, b) do { \
    if ((a) != (b)) { \
        printf("  FAIL: %s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b); \
        g_test_fail++; \
        return; \
    } \
} while(0)

#define ASSERT_NEQ(a, b) do { \
    if ((a) == (b)) { \
        printf("  FAIL: %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b); \
        g_test_fail++; \
        return; \
    } \
} while(0)

#define ASSERT_FLOAT_EQ(a, b, eps) do { \
    if (fabs((double)(a) - (double)(b)) > (double)(eps)) { \
        printf("  FAIL: %s:%d: %s != %s (diff=%g)\n", \
               __FILE__, __LINE__, #a, #b, \
               fabs((double)(a)-(double)(b))); \
        g_test_fail++; \
        return; \
    } \
} while(0)

#define ASSERT_STR_EQ(a, b) do { \
    if (strcmp((a), (b)) != 0) { \
        printf("  FAIL: %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); \
        g_test_fail++; \
        return; \
    } \
} while(0)

#define ASSERT_NOT_NULL(p) do { \
    if ((p) == NULL) { \
        printf("  FAIL: %s:%d: %s is NULL\n", __FILE__, __LINE__, #p); \
        g_test_fail++; \
        return; \
    } \
} while(0)

#define RUN_TEST(name) do { \
    int _fail_before = g_test_fail; \
    g_test_count++; \
    printf("  [%d] %s ... ", g_test_count, #name); \
    fflush(stdout); \
    test_##name(); \
    if (g_test_fail == _fail_before) { \
        g_test_pass++; \
        printf("OK\n"); \
    } else { \
        /* FAIL already printed by ASSERT macro */ \
    } \
} while(0)

#define TEST_MAIN_BEGIN() int main(void) { \
    printf("=== Running Tests ===\n");

#define TEST_MAIN_END() \
    printf("\n=== Results: %d passed, %d failed, %d total ===\n", \
           g_test_pass, g_test_fail, g_test_count); \
    return g_test_fail > 0 ? 1 : 0; \
}

#endif /* TEST_FRAMEWORK_H */
