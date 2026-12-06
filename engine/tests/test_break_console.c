#include "test_framework.h"

#include <system/break_console.h>

#include <stdio.h>
#include <string.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

typedef struct OutputLog {
    char lines[96][BREAK_CONSOLE_OUTPUT_CAPACITY];
    u32 count;
} OutputLog;

static void capture(const char *line, void *user) {
    OutputLog *log = (OutputLog *)user;
    if (log->count < 96u) snprintf(log->lines[log->count], BREAK_CONSOLE_OUTPUT_CAPACITY, "%s", line);
    log->count++;
}

static bool log_has(const OutputLog *log, const char *needle) {
    for (u32 i = 0u; i < log->count && i < 96u; ++i)
        if (strstr(log->lines[i], needle)) return true;
    return false;
}

typedef struct CallLog { u32 calls; u32 argc; char argv[4][64]; } CallLog;

static BreakConsoleStatus record_cmd(BreakConsole *console, u32 argc,
                                     const char *const *argv, void *user) {
    CallLog *log = (CallLog *)user;
    (void)console;
    log->calls++;
    log->argc = argc;
    for (u32 i = 0u; i < argc && i < 4u; ++i) snprintf(log->argv[i], 64, "%s", argv[i]);
    return BREAK_CONSOLE_OK;
}

static BreakCVarRegistry *make_cvars(void) {
    BreakCVarRegistry *r = break_cvar_create(16u);
    BreakCVarDesc d;
    memset(&d, 0, sizeof(d));
    d.name = "app.speed"; d.type = BREAK_CVAR_INT; d.min_integer = 0; d.max_integer = 10;
    d.default_value.integer = 3; d.help = "speed";
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) return NULL;
    memset(&d, 0, sizeof(d));
    d.name = "app.label"; d.type = BREAK_CVAR_STRING; d.default_value.string = "x";
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) return NULL;
    memset(&d, 0, sizeof(d));
    d.name = "sv.cheat"; d.type = BREAK_CVAR_BOOL; d.flags = BREAK_CVAR_CHEAT;
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) return NULL;
    return r;
}

static i64 speed(BreakCVarRegistry *r) {
    BreakCVarValue v;
    return break_cvar_get(r, "app.speed", BREAK_CVAR_INT, &v) == BREAK_CVAR_OK ? v.integer : -1;
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (f) { fputs(text, f); fclose(f); }
}

TEST(register_rejects_duplicates_cvar_names_and_overflow) {
    OutputLog out = {0};
    CallLog calls = {0};
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakConsoleCommandDesc d = { "do.it", "does it", 0u, record_cmd, &calls };
    char name[32];
    u32 registered = 0u;
    ASSERT_NOT_NULL(c);
    ASSERT_TRUE(break_console_create(NULL, capture, &out) == NULL);
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OK);
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_REJECTED);
    d.name = "app.speed";
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_REJECTED);
    d.name = "bad name";
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_INVALID);
    d.name = "set";
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_REJECTED);
    for (u32 i = 0u; i < BREAK_CONSOLE_MAX_COMMANDS; ++i) {
        snprintf(name, sizeof(name), "c%u", i);
        d.name = name;
        if (break_console_register(c, &d) == BREAK_CONSOLE_OK) registered++;
        else break;
    }
    ASSERT_EQ(registered, BREAK_CONSOLE_MAX_COMMANDS - 7u); /* 6 built-ins + do.it */
    ASSERT_EQ(break_console_command_count(c), BREAK_CONSOLE_MAX_COMMANDS);
    snprintf(name, sizeof(name), "overflow");
    d.name = name;
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OVERLOAD);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(tokenizer_quotes_escapes_comments_and_semicolons) {
    OutputLog out = {0};
    CallLog calls = {0};
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakConsoleCommandDesc d = { "rec", NULL, 0u, record_cmd, &calls };
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OK);
    ASSERT_EQ(break_console_execute(c, "rec \"a b\" \"q\\\"x\" c\\d // tail"), BREAK_CONSOLE_OK);
    ASSERT_EQ(calls.argc, 4u);
    ASSERT_STR_EQ(calls.argv[1], "a b");
    ASSERT_STR_EQ(calls.argv[2], "q\"x");
    ASSERT_STR_EQ(calls.argv[3], "c\\d");
    ASSERT_EQ(break_console_execute(c, "app.speed 4; rec \"x;y\" # c"), BREAK_CONSOLE_OK);
    ASSERT_EQ(speed(r), 4);
    ASSERT_STR_EQ(calls.argv[1], "x;y");
    ASSERT_EQ(break_console_execute(c, "rec \"open"), BREAK_CONSOLE_INVALID);
    ASSERT_EQ(break_console_execute(c, "   ;  # only comment"), BREAK_CONSOLE_OK);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(comments_end_the_whole_line) {
    OutputLog out = {0};
    CallLog calls = {0};
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakConsoleCommandDesc d = { "rec", NULL, 0u, record_cmd, &calls };
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OK);
    ASSERT_EQ(break_console_execute(c, "rec 1 # c ; rec 2"), BREAK_CONSOLE_OK);
    ASSERT_EQ(calls.calls, 1u);
    ASSERT_STR_EQ(calls.argv[1], "1");
    ASSERT_EQ(break_console_execute(c, "// a; rec 3"), BREAK_CONSOLE_OK);
    ASSERT_EQ(calls.calls, 1u);
    ASSERT_EQ(break_console_execute(c, "rec 4 // x; app.speed 9"), BREAK_CONSOLE_OK);
    ASSERT_EQ(calls.calls, 2u);
    ASSERT_EQ(speed(r), 3);
    ASSERT_EQ(break_console_execute(c, "rec \"#;\" \"q\\\"#\" \"//;\"; rec 5"), BREAK_CONSOLE_OK);
    ASSERT_EQ(calls.calls, 4u);
    ASSERT_STR_EQ(calls.argv[1], "5");
    ASSERT_EQ(break_console_execute(c, "rec \"#;\" \"q\\\"#\" \"//;\""), BREAK_CONSOLE_OK);
    ASSERT_EQ(calls.argc, 4u);
    ASSERT_STR_EQ(calls.argv[1], "#;");
    ASSERT_STR_EQ(calls.argv[2], "q\"#");
    ASSERT_STR_EQ(calls.argv[3], "//;");
    ASSERT_EQ(break_console_execute(c, "rec a//b; rec 6"), BREAK_CONSOLE_OK);
    ASSERT_STR_EQ(calls.argv[1], "a");
    ASSERT_EQ(calls.calls, 6u);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

typedef struct ReentryCtx { BreakConsole *console; u32 calls; bool argv_intact; } ReentryCtx;

static BreakConsoleStatus reentry_cmd(BreakConsole *console, u32 argc,
                                      const char *const *argv, void *user) {
    ReentryCtx *ctx = (ReentryCtx *)user;
    ctx->calls++;
    (void)break_console_execute(console, "echo nested words here; app.speed 5");
    ctx->argv_intact = argc == 3u && strcmp(argv[0], "outer") == 0 &&
                       strcmp(argv[1], "alpha") == 0 && strcmp(argv[2], "beta") == 0;
    return BREAK_CONSOLE_OK;
}

TEST(nested_execute_keeps_caller_argv) {
    OutputLog out = {0};
    ReentryCtx ctx = {0};
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakConsoleCommandDesc d = { "outer", NULL, 0u, reentry_cmd, &ctx };
    ctx.console = c;
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OK);
    ASSERT_EQ(break_console_execute(c, "outer alpha beta"), BREAK_CONSOLE_OK);
    ASSERT_EQ(ctx.calls, 1u);
    ASSERT_TRUE(ctx.argv_intact);
    ASSERT_EQ(speed(r), 5);
    ASSERT_TRUE(log_has(&out, "nested words here"));
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(line_and_argument_limits) {
    OutputLog out = {0};
    CallLog calls = {0};
    char line[BREAK_CONSOLE_LINE_CAPACITY + 8];
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakConsoleCommandDesc d = { "rec", NULL, 0u, record_cmd, &calls };
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OK);
    memset(line, 'a', BREAK_CONSOLE_LINE_CAPACITY);
    line[BREAK_CONSOLE_LINE_CAPACITY] = '\0';
    ASSERT_EQ(break_console_execute(c, line), BREAK_CONSOLE_OVERLOAD);
    strcpy(line, "rec");
    for (u32 i = 0u; i < BREAK_CONSOLE_MAX_ARGS; ++i) strcat(line, " a");
    ASSERT_EQ(break_console_execute(c, line), BREAK_CONSOLE_OVERLOAD);
    ASSERT_EQ(calls.calls, 0u);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(cvar_query_set_and_status_mapping) {
    OutputLog out = {0};
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    ASSERT_EQ(break_console_execute(c, "app.speed"), BREAK_CONSOLE_OK);
    ASSERT_TRUE(log_has(&out, "app.speed = 3"));
    ASSERT_EQ(break_console_execute(c, "set app.speed 7"), BREAK_CONSOLE_OK);
    ASSERT_EQ(speed(r), 7);
    ASSERT_EQ(break_console_execute(c, "app.speed 11"), BREAK_CONSOLE_OVERLOAD);
    ASSERT_EQ(break_console_execute(c, "app.speed abc"), BREAK_CONSOLE_INVALID);
    ASSERT_EQ(break_console_execute(c, "app.speed 1 2"), BREAK_CONSOLE_INVALID);
    ASSERT_EQ(break_console_execute(c, "nope 1"), BREAK_CONSOLE_NOT_FOUND);
    ASSERT_TRUE(log_has(&out, "unknown command or cvar: nope"));
    ASSERT_EQ(break_console_execute(c, "reset app.speed"), BREAK_CONSOLE_OK);
    ASSERT_EQ(speed(r), 3);
    ASSERT_EQ(break_console_execute(c, "app.label \"two words\""), BREAK_CONSOLE_OK);
    ASSERT_EQ(break_console_execute(c, "app.label"), BREAK_CONSOLE_OK);
    ASSERT_TRUE(log_has(&out, "app.label = two words"));
    ASSERT_EQ(break_console_execute(c, "app.speed 4; nope; app.speed 99"), BREAK_CONSOLE_OVERLOAD);
    ASSERT_EQ(speed(r), 4);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(cheat_gate_for_cvars_and_commands) {
    OutputLog out = {0};
    CallLog calls = {0};
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakConsoleCommandDesc d = { "god", NULL, BREAK_CONSOLE_COMMAND_CHEAT, record_cmd, &calls };
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OK);
    ASSERT_EQ(break_console_execute(c, "sv.cheat 1"), BREAK_CONSOLE_REJECTED);
    ASSERT_EQ(break_console_execute(c, "god"), BREAK_CONSOLE_REJECTED);
    ASSERT_EQ(calls.calls, 0u);
    break_console_set_allow_cheat(c, true);
    ASSERT_EQ(break_console_execute(c, "sv.cheat 1"), BREAK_CONSOLE_OK);
    ASSERT_EQ(break_console_execute(c, "god"), BREAK_CONSOLE_OK);
    ASSERT_EQ(calls.calls, 1u);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(find_help_echo_builtins) {
    OutputLog out = {0};
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    ASSERT_EQ(break_console_command_count(c), 6u);
    ASSERT_EQ(break_console_command_count(NULL), 0u);
    ASSERT_EQ(break_console_execute(c, "find app."), BREAK_CONSOLE_OK);
    ASSERT_TRUE(log_has(&out, "app.label = x"));
    ASSERT_TRUE(log_has(&out, "app.speed = 3"));
    ASSERT_FALSE(log_has(&out, "sv.cheat"));
    out.count = 0u;
    ASSERT_EQ(break_console_execute(c, "help app.speed"), BREAK_CONSOLE_OK);
    ASSERT_TRUE(log_has(&out, "app.speed (int"));
    ASSERT_TRUE(log_has(&out, "[0..10]"));
    ASSERT_TRUE(log_has(&out, "speed"));
    ASSERT_EQ(break_console_execute(c, "help"), BREAK_CONSOLE_OK);
    ASSERT_TRUE(log_has(&out, "exec - "));
    ASSERT_EQ(break_console_execute(c, "help nope"), BREAK_CONSOLE_NOT_FOUND);
    out.count = 0u;
    ASSERT_EQ(break_console_execute(c, "echo  hello   \"big world\""), BREAK_CONSOLE_OK);
    ASSERT_STR_EQ(out.lines[0], "hello big world");
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(find_caps_rows) {
    OutputLog out = {0};
    BreakCVarRegistry *r = break_cvar_create(128u);
    BreakConsole *c;
    char name[32];
    for (u32 i = 0u; i < 70u; ++i) {
        BreakCVarDesc d;
        memset(&d, 0, sizeof(d));
        snprintf(name, sizeof(name), "v%03u", i);
        d.name = name; d.type = BREAK_CVAR_BOOL;
        ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
    }
    c = break_console_create(r, capture, &out);
    ASSERT_EQ(break_console_execute(c, "find v"), BREAK_CONSOLE_OK);
    ASSERT_EQ(out.count, BREAK_CONSOLE_FIND_MAX_ROWS + 1u);
    ASSERT_TRUE(log_has(&out, "... 6 more"));
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(exec_runs_lines_reports_failures_and_detects_cycles) {
    OutputLog out = {0};
    char a[512], b[512], deep[512], line[600];
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    test_tmp(a, sizeof(a), "console_a.cfg");
    test_tmp(b, sizeof(b), "console_b.cfg");
    test_tmp(deep, sizeof(deep), "console_deep.cfg");
    snprintf(line, sizeof(line), "app.speed 5\nnope\napp.speed 6\nexec \"%s\"\n", b);
    write_file(a, line);
    snprintf(line, sizeof(line), "exec \"%s\"\n", a);
    write_file(b, line);
    ASSERT_EQ(break_console_exec_file(c, a), BREAK_CONSOLE_REJECTED);
    ASSERT_EQ(speed(r), 6);
    ASSERT_TRUE(log_has(&out, "first at line 2"));
    ASSERT_TRUE(log_has(&out, "exec cycle"));
    snprintf(line, sizeof(line), "exec \"%s\"\n", deep);
    write_file(deep, line);
    out.count = 0u;
    ASSERT_EQ(break_console_exec_file(c, deep), BREAK_CONSOLE_REJECTED);
    ASSERT_EQ(break_console_exec_file(c, "/nonexistent/x.cfg"), BREAK_CONSOLE_FAILED);
    write_file(a, "app.speed 1\n\xff\xfe\n");
    ASSERT_EQ(break_console_exec_file(c, a), BREAK_CONSOLE_INVALID);
    ASSERT_EQ(speed(r), 6);
    remove(a); remove(b); remove(deep);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

typedef struct DepthCtx { BreakConsole *console; char path[512]; } DepthCtx;

TEST(exec_cycle_through_a_different_spelling_is_detected) {
    OutputLog out = {0};
    CallLog calls = {0};
    char dir[512], path[600], dotted[600], line[700];
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakConsoleCommandDesc d = { "rec", NULL, 0u, record_cmd, &calls };
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OK);
    test_tmp(dir, sizeof(dir), "console_cycle_dir");
    TEST_MKDIR(dir);
    snprintf(path, sizeof(path), "%s/a.cfg", dir);
    snprintf(dotted, sizeof(dotted), "%s/./a.cfg", dir);
    snprintf(line, sizeof(line), "rec\nexec \"%s\"\n", dotted);
    write_file(path, line);
    ASSERT_EQ(break_console_exec_file(c, path), BREAK_CONSOLE_REJECTED);
    ASSERT_EQ(calls.calls, 1u);
    ASSERT_TRUE(log_has(&out, "exec cycle"));
    remove(path);
    TEST_RMDIR(dir);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(exec_rejects_nul_byte_and_skips_leading_bom) {
    OutputLog out = {0};
    char path[512];
    static const char nul_text[] = "app.speed 7\n\0\n";
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    FILE *f;
    test_tmp(path, sizeof(path), "console_nul.cfg");
    f = fopen(path, "wb");
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(fwrite(nul_text, 1u, sizeof(nul_text) - 1u, f), sizeof(nul_text) - 1u);
    fclose(f);
    ASSERT_EQ(break_console_exec_file(c, path), BREAK_CONSOLE_INVALID);
    ASSERT_EQ(speed(r), 3);
    ASSERT_TRUE(log_has(&out, "is not UTF-8 text"));
    write_file(path, "\xEF\xBB\xBF" "app.speed 7\napp.label \xEF\xBB\xBF\n");
    ASSERT_EQ(break_console_exec_file(c, path), BREAK_CONSOLE_OK);
    ASSERT_EQ(speed(r), 7);
    write_file(path, "\xEF\xBB\xBF");
    ASSERT_EQ(break_console_exec_file(c, path), BREAK_CONSOLE_OK);
    write_file(path, "\xEF\xBB");
    ASSERT_EQ(break_console_exec_file(c, path), BREAK_CONSOLE_INVALID);
    remove(path);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(exec_depth_limit_without_cycle) {
    OutputLog out = {0};
    char paths[10][512];
    char line[600];
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    for (u32 i = 0u; i < 10u; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "console_depth_%u.cfg", i);
        test_tmp(paths[i], sizeof(paths[i]), name);
    }
    for (u32 i = 0u; i < 10u; ++i) {
        if (i + 1u < 10u) snprintf(line, sizeof(line), "exec \"%s\"\n", paths[i + 1u]);
        else snprintf(line, sizeof(line), "app.speed 9\n");
        write_file(paths[i], line);
    }
    ASSERT_EQ(break_console_exec_file(c, paths[0]), BREAK_CONSOLE_REJECTED);
    ASSERT_EQ(speed(r), 3);
    ASSERT_EQ(break_console_exec_file(c, paths[2]), BREAK_CONSOLE_OK);
    ASSERT_EQ(speed(r), 9);
    for (u32 i = 0u; i < 10u; ++i) remove(paths[i]);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(exec_rejects_oversized_file) {
    OutputLog out = {0};
    char path[512];
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    FILE *f;
    test_tmp(path, sizeof(path), "console_big.cfg");
    f = fopen(path, "wb");
    ASSERT_NOT_NULL(f);
    for (u32 i = 0u; i < BREAK_CONSOLE_EXEC_MAX_BYTES + 1u; ++i) fputc('#', f);
    fclose(f);
    ASSERT_EQ(break_console_exec_file(c, path), BREAK_CONSOLE_OVERLOAD);
    remove(path);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(completion_sorted_counted_and_common_prefix) {
    OutputLog out = {0};
    CallLog calls = {0};
    const char *items[4];
    char prefix[64];
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakConsoleCommandDesc d = { "app.save", NULL, 0u, record_cmd, &calls };
    ASSERT_EQ(break_console_register(c, &d), BREAK_CONSOLE_OK);
    ASSERT_EQ(break_console_complete(c, "app.", items, 2u), 3u);
    ASSERT_STR_EQ(items[0], "app.label");
    ASSERT_STR_EQ(items[1], "app.save");
    ASSERT_EQ(break_console_complete(c, "app.s", items, 4u), 2u);
    ASSERT_STR_EQ(items[0], "app.save");
    ASSERT_STR_EQ(items[1], "app.speed");
    ASSERT_EQ(break_console_common_prefix(c, "ap", prefix, sizeof(prefix)), 4u);
    ASSERT_STR_EQ(prefix, "app.");
    ASSERT_EQ(break_console_common_prefix(c, "app.sp", prefix, sizeof(prefix)), 9u);
    ASSERT_STR_EQ(prefix, "app.speed");
    ASSERT_EQ(break_console_common_prefix(c, "zz", prefix, sizeof(prefix)), 2u);
    ASSERT_STR_EQ(prefix, "zz");
    ASSERT_EQ(break_console_complete(c, "e", items, 4u), 2u); /* echo, exec */
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(output_lines_truncate_on_utf8_boundary) {
    OutputLog out = {0};
    char text[600];
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    text[0] = '\0';
    for (u32 i = 0u; i < 100u; ++i) strcat(text, "\xe4\xb8\xad"); /* 300 bytes */
    break_console_print(c, "%s", text);
    ASSERT_EQ(out.count, 1u);
    ASSERT_TRUE(strlen(out.lines[0]) <= BREAK_CONSOLE_OUTPUT_CAPACITY - 1u);
    ASSERT_TRUE(strcmp(out.lines[0] + strlen(out.lines[0]) - 3u, "...") == 0);
    ASSERT_EQ((strlen(out.lines[0]) - 3u) % 3u, 0u);
    snprintf(text, sizeof(text), "a");
    for (u32 i = 0u; i < 100u; ++i) strcat(text, "\xe4\xb8\xad"); /* 301 bytes */
    break_console_print(c, "%s", text);
    ASSERT_EQ(out.count, 2u);
    ASSERT_TRUE(strcmp(out.lines[1] + strlen(out.lines[1]) - 3u, "...") == 0);
    ASSERT_EQ(strlen(out.lines[1]), 1u + 83u * 3u + 3u);
    ASSERT_TRUE((u8)out.lines[1][strlen(out.lines[1]) - 4u] == 0xadu);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(apply_args_handles_forms_and_reports_first_failure) {
    OutputLog out = {0};
    char cfg[512];
    char *argv[16];
    bool consumed[16];
    BreakConsoleStatus status = BREAK_CONSOLE_OK;
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    BreakCVarValue v;
    test_tmp(cfg, sizeof(cfg), "console_args.cfg");
    write_file(cfg, "app.label from-file\n");
    argv[0] = "app"; argv[1] = "--keep"; argv[2] = "+app.speed=8";
    argv[3] = "+exec"; argv[4] = cfg; argv[5] = "+app.label"; argv[6] = "late";
    argv[7] = "--also";
    memset(consumed, 0, sizeof(consumed));
    ASSERT_EQ(break_console_apply_args(c, 8, argv, 1, consumed, &status), -1);
    ASSERT_EQ(speed(r), 8);
    ASSERT_EQ(break_cvar_get(r, "app.label", BREAK_CVAR_STRING, &v), BREAK_CVAR_OK);
    ASSERT_STR_EQ(v.string, "late");
    ASSERT_FALSE(consumed[1]);
    ASSERT_TRUE(consumed[2] && consumed[3] && consumed[4] && consumed[5] && consumed[6]);
    ASSERT_FALSE(consumed[7]);

    argv[1] = "+app.speed=2"; argv[2] = "+nope=1"; argv[3] = "+app.speed=3";
    ASSERT_EQ(break_console_apply_args(c, 4, argv, 1, NULL, &status), 2);
    ASSERT_EQ(status, BREAK_CONSOLE_NOT_FOUND);
    ASSERT_EQ(speed(r), 2);
    argv[1] = "+app.speed=99";
    ASSERT_EQ(break_console_apply_args(c, 2, argv, 1, NULL, &status), 1);
    ASSERT_EQ(status, BREAK_CONSOLE_OVERLOAD);
    argv[1] = "+exec";
    ASSERT_EQ(break_console_apply_args(c, 2, argv, 1, NULL, &status), 1);
    ASSERT_EQ(status, BREAK_CONSOLE_INVALID);
    argv[1] = "+app.speed";
    ASSERT_EQ(break_console_apply_args(c, 2, argv, 1, NULL, &status), 1);
    ASSERT_EQ(status, BREAK_CONSOLE_INVALID);
    argv[1] = "+app.label=";
    ASSERT_EQ(break_console_apply_args(c, 2, argv, 1, NULL, &status), -1);
    ASSERT_EQ(break_cvar_get(r, "app.label", BREAK_CVAR_STRING, &v), BREAK_CVAR_OK);
    ASSERT_STR_EQ(v.string, "");
    argv[1] = "+";
    ASSERT_EQ(break_console_apply_args(c, 2, argv, 1, NULL, &status), -1);
    argv[1] = "--keep"; argv[2] = "+app.speed"; argv[3] = "abc"; argv[4] = "+app.speed=1";
    memset(consumed, 0, sizeof(consumed));
    ASSERT_EQ(break_console_apply_args(c, 5, argv, 1, consumed, &status), 2);
    ASSERT_EQ(status, BREAK_CONSOLE_INVALID);
    ASSERT_FALSE(consumed[2] || consumed[3] || consumed[4]);
    ASSERT_EQ(speed(r), 2);
    argv[2] = "+exec"; argv[3] = "/nonexistent/x.cfg";
    ASSERT_EQ(break_console_apply_args(c, 4, argv, 1, NULL, &status), 2);
    ASSERT_EQ(status, BREAK_CONSOLE_FAILED);
    remove(cfg);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST(status_names_and_error_lines_use_upper_case) {
    OutputLog out = {0};
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    ASSERT_STR_EQ(break_console_status_name(BREAK_CONSOLE_NOT_FOUND), "NOT_FOUND");
    ASSERT_STR_EQ(break_console_status_name(BREAK_CONSOLE_OVERLOAD), "OVERLOAD");
    ASSERT_EQ(break_console_execute(c, "nope"), BREAK_CONSOLE_NOT_FOUND);
    ASSERT_TRUE(log_has(&out, "error: NOT_FOUND: unknown command or cvar: nope"));
    break_console_destroy(c);
    break_cvar_destroy(r);
}

typedef struct HookLog {
    BreakCVarRegistry *cvars;
    i64 speeds[16];
    u32 count;
} HookLog;

static void record_statement(BreakConsole *console, void *user) {
    HookLog *log = (HookLog *)user;
    (void)console;
    if (log->count < 16u) log->speeds[log->count] = speed(log->cvars);
    log->count++;
}

/* The statement hook runs after every dispatched statement: each `;` part
 * and each exec file line, in order, before the next one. */
TEST(statement_hook_runs_after_each_statement) {
    OutputLog out = {0};
    HookLog hook = {0};
    char path[256];
    BreakCVarRegistry *r = make_cvars();
    BreakConsole *c = break_console_create(r, capture, &out);
    hook.cvars = r;
    break_console_set_statement_hook(c, record_statement, &hook);
    ASSERT_EQ(break_console_execute(c, "app.speed 4; app.speed 5"), BREAK_CONSOLE_OK);
    ASSERT_EQ(hook.count, 2u);
    ASSERT_EQ(hook.speeds[0], 4);
    ASSERT_EQ(hook.speeds[1], 5);
    /* an empty statement and a comment dispatch nothing */
    hook.count = 0u;
    ASSERT_EQ(break_console_execute(c, ";; # nothing"), BREAK_CONSOLE_OK);
    ASSERT_EQ(hook.count, 0u);
    /* exec: each line, then the exec statement itself */
    test_tmp(path, sizeof(path), "console_hook.cfg");
    write_file(path, "app.speed 6\napp.speed 7\n");
    hook.count = 0u;
    {
        char line[300];
        (void)snprintf(line, sizeof(line), "exec \"%s\"", path);
        ASSERT_EQ(break_console_execute(c, line), BREAK_CONSOLE_OK);
    }
    ASSERT_EQ(hook.count, 3u);
    ASSERT_EQ(hook.speeds[0], 6);
    ASSERT_EQ(hook.speeds[1], 7);
    ASSERT_EQ(hook.speeds[2], 7);
    /* failed statements still run the hook */
    hook.count = 0u;
    ASSERT_EQ(break_console_execute(c, "nope"), BREAK_CONSOLE_NOT_FOUND);
    ASSERT_EQ(hook.count, 1u);
    break_console_set_statement_hook(c, NULL, NULL);
    hook.count = 0u;
    ASSERT_EQ(break_console_execute(c, "app.speed 1"), BREAK_CONSOLE_OK);
    ASSERT_EQ(hook.count, 0u);
    break_console_set_statement_hook(NULL, record_statement, &hook);
    remove(path);
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST_MAIN_BEGIN()
    RUN_TEST(register_rejects_duplicates_cvar_names_and_overflow);
    RUN_TEST(tokenizer_quotes_escapes_comments_and_semicolons);
    RUN_TEST(comments_end_the_whole_line);
    RUN_TEST(nested_execute_keeps_caller_argv);
    RUN_TEST(line_and_argument_limits);
    RUN_TEST(cvar_query_set_and_status_mapping);
    RUN_TEST(cheat_gate_for_cvars_and_commands);
    RUN_TEST(find_help_echo_builtins);
    RUN_TEST(find_caps_rows);
    RUN_TEST(exec_runs_lines_reports_failures_and_detects_cycles);
    RUN_TEST(exec_cycle_through_a_different_spelling_is_detected);
    RUN_TEST(exec_rejects_nul_byte_and_skips_leading_bom);
    RUN_TEST(exec_depth_limit_without_cycle);
    RUN_TEST(exec_rejects_oversized_file);
    RUN_TEST(completion_sorted_counted_and_common_prefix);
    RUN_TEST(output_lines_truncate_on_utf8_boundary);
    RUN_TEST(apply_args_handles_forms_and_reports_first_failure);
    RUN_TEST(status_names_and_error_lines_use_upper_case);
    RUN_TEST(statement_hook_runs_after_each_statement);
TEST_MAIN_END()
