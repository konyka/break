#if !defined(_WIN32)
#define _DEFAULT_SOURCE
#endif

#include <system/break_console.h>
#include <system/break_system_internal.h>

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32) && !defined(PATH_MAX)
#define PATH_MAX 4096
#endif

#define BREAK_CONSOLE_KNOWN_FLAGS ((u32)BREAK_CONSOLE_COMMAND_CHEAT)
#define BREAK_CONSOLE_EXECUTE_MAX_DEPTH (BREAK_CONSOLE_EXEC_MAX_DEPTH + 1u)
#define BREAK_CONSOLE_EXEC_PATH_CAPACITY 1024u
#define BREAK_CONSOLE_NAME_LIST_CAPACITY (BREAK_CVAR_HARD_MAX + BREAK_CONSOLE_MAX_COMMANDS)

typedef struct BreakConsoleCommand {
    char name[BREAK_CVAR_NAME_CAPACITY];
    char help[BREAK_CVAR_HELP_CAPACITY];
    u32 flags;
    BreakConsoleCommandFn run;
    void *user;
} BreakConsoleCommand;

struct BreakConsole {
    BreakCVarRegistry *cvars;
    BreakConsoleOutputFn output;
    void *output_user;
    bool allow_cheat;
    u32 command_count;
    BreakConsoleCommand commands[BREAK_CONSOLE_MAX_COMMANDS];
    u32 depth;
    u32 error_lines;
    char lines[BREAK_CONSOLE_EXECUTE_MAX_DEPTH][BREAK_CONSOLE_LINE_CAPACITY];
    char *args[BREAK_CONSOLE_EXECUTE_MAX_DEPTH][BREAK_CONSOLE_MAX_ARGS];
    char exec_stack[BREAK_CONSOLE_EXEC_MAX_DEPTH][BREAK_CONSOLE_EXEC_PATH_CAPACITY];
    u32 exec_depth;
    BreakConsoleStatementHookFn statement_hook;
    void *statement_hook_user;
};

typedef struct BreakConsoleNameList {
    const char **names;
    u32 count;
    u32 capacity;
} BreakConsoleNameList;

static bool console_name_valid(const char *name) {
    usize length;
    if (!name) return false;
    length = strlen(name);
    if (length == 0u || length >= BREAK_CVAR_NAME_CAPACITY) return false;
    if (!((name[0] >= 'A' && name[0] <= 'Z') ||
          (name[0] >= 'a' && name[0] <= 'z') || name[0] == '_')) return false;
    for (usize i = 1u; i < length; i++) {
        char c = name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-'))
            return false;
    }
    return true;
}

static u32 console_status_rank(BreakConsoleStatus status) {
    switch (status) {
    case BREAK_CONSOLE_OK: return 0u;
    case BREAK_CONSOLE_NOT_FOUND: return 1u;
    case BREAK_CONSOLE_INVALID: return 2u;
    case BREAK_CONSOLE_OVERLOAD: return 3u;
    case BREAK_CONSOLE_REJECTED: return 4u;
    case BREAK_CONSOLE_FAILED: return 5u;
    }
    return 5u;
}

static BreakConsoleStatus console_status_worse(BreakConsoleStatus a, BreakConsoleStatus b) {
    return console_status_rank(b) > console_status_rank(a) ? b : a;
}

const char *break_console_status_name(BreakConsoleStatus status) {
    switch (status) {
    case BREAK_CONSOLE_OK: return "OK";
    case BREAK_CONSOLE_INVALID: return "INVALID";
    case BREAK_CONSOLE_OVERLOAD: return "OVERLOAD";
    case BREAK_CONSOLE_REJECTED: return "REJECTED";
    case BREAK_CONSOLE_FAILED: return "FAILED";
    case BREAK_CONSOLE_NOT_FOUND: return "NOT_FOUND";
    }
    return "UNKNOWN";
}

void break_console_print(BreakConsole *console, const char *fmt, ...) {
    char buffer[BREAK_CONSOLE_OUTPUT_CAPACITY];
    va_list args;
    int written;
    if (!console || !fmt) return;
    va_start(args, fmt);
    written = vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    if (written < 0) return;
    if ((usize)written >= sizeof(buffer)) {
        usize cut = sizeof(buffer) - 4u;
        while (cut > 0u && ((u8)buffer[cut] & 0xC0u) == 0x80u) cut--;
        memcpy(buffer + cut, "...", 4u);
    }
    if (console->output) console->output(buffer, console->output_user);
}

static BreakConsoleStatus console_error(BreakConsole *console, BreakConsoleStatus status,
                                        const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;

static BreakConsoleStatus console_error(BreakConsole *console, BreakConsoleStatus status,
                                        const char *fmt, ...) {
    char detail[BREAK_CONSOLE_OUTPUT_CAPACITY];
    va_list args;
    va_start(args, fmt);
    if (vsnprintf(detail, sizeof(detail), fmt, args) < 0) detail[0] = '\0';
    va_end(args);
    console->error_lines++;
    break_console_print(console, "error: %s: %s", break_console_status_name(status), detail);
    return status;
}

static BreakConsoleStatus console_cvar_error(BreakConsole *console, BreakCVarStatus status,
                                             const char *name) {
    switch (status) {
    case BREAK_CVAR_OK:
        return BREAK_CONSOLE_OK;
    case BREAK_CVAR_INVALID:
        return console_error(console, BREAK_CONSOLE_INVALID, "invalid name or value: %s", name);
    case BREAK_CVAR_OVERLOAD:
        return console_error(console, BREAK_CONSOLE_OVERLOAD, "%s: value out of range", name);
    case BREAK_CVAR_OOM:
        return console_error(console, BREAK_CONSOLE_FAILED, "%s: out of memory", name);
    case BREAK_CVAR_REJECTED:
        return console_error(console, BREAK_CONSOLE_REJECTED,
                             "%s: change rejected (readonly, cheat or restart)", name);
    case BREAK_CVAR_FAILED:
        return console_error(console, BREAK_CONSOLE_NOT_FOUND, "unknown cvar: %s", name);
    }
    return console_error(console, BREAK_CONSOLE_FAILED, "%s: unexpected cvar status", name);
}

static i32 console_find(const BreakConsole *console, const char *name) {
    for (u32 i = 0u; i < console->command_count; i++) {
        if (strcmp(console->commands[i].name, name) == 0) return (i32)i;
    }
    return -1;
}

static bool console_collect_visit(const char *name, void *user) {
    BreakConsoleNameList *list = (BreakConsoleNameList *)user;
    if (list->count < list->capacity) list->names[list->count++] = name;
    return true;
}

static u32 console_collect_cvars(const BreakConsole *console, const char *prefix,
                                 const char **names) {
    BreakConsoleNameList list = { names, 0u, BREAK_CVAR_HARD_MAX };
    break_cvar_enumerate(console->cvars, prefix, console_collect_visit, &list);
    return list.count;
}

static u32 console_collect_commands(const BreakConsole *console, const char *prefix,
                                    const char **names) {
    usize prefix_length = strlen(prefix);
    u32 count = 0u;
    for (u32 i = 0u; i < console->command_count; i++) {
        const char *name = console->commands[i].name;
        u32 slot;
        if (strncmp(name, prefix, prefix_length) != 0) continue;
        slot = count++;
        while (slot > 0u && strcmp(names[slot - 1u], name) > 0) {
            names[slot] = names[slot - 1u];
            slot--;
        }
        names[slot] = name;
    }
    return count;
}

static u32 console_collect_sorted(const BreakConsole *console, const char *prefix,
                                  const char **out) {
    const char *cvars[BREAK_CVAR_HARD_MAX];
    const char *commands[BREAK_CONSOLE_MAX_COMMANDS];
    u32 cvar_count = console_collect_cvars(console, prefix, cvars);
    u32 command_count = console_collect_commands(console, prefix, commands);
    u32 a = 0u;
    u32 b = 0u;
    u32 count = 0u;
    while (a < cvar_count || b < command_count) {
        if (b == command_count ||
            (a < cvar_count && strcmp(cvars[a], commands[b]) <= 0))
            out[count++] = cvars[a++];
        else
            out[count++] = commands[b++];
    }
    return count;
}

static BreakConsoleStatus console_tokenize(char *buffer, char **argv, u32 *out_argc) {
    char *read = buffer;
    u32 argc = 0u;
    for (;;) {
        char *write;
        bool in_quote = false;
        while (*read == ' ' || *read == '\t' || *read == '\r' || *read == '\n') read++;
        if (*read == '\0') break;
        if (argc == BREAK_CONSOLE_MAX_ARGS) return BREAK_CONSOLE_OVERLOAD;
        argv[argc++] = read;
        write = read;
        for (;;) {
            char c = *read;
            if (c == '\0') {
                if (in_quote) return BREAK_CONSOLE_INVALID;
                break;
            }
            if (in_quote) {
                read++;
                if (c == '"') {
                    in_quote = false;
                } else if (c == '\\' && (*read == '"' || *read == '\\')) {
                    *write++ = *read++;
                } else {
                    *write++ = c;
                }
                continue;
            }
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') break;
            read++;
            if (c == '"') in_quote = true;
            else *write++ = c;
        }
        {
            char stop = *read;
            *write = '\0';
            if (stop != ' ' && stop != '\t' && stop != '\r' && stop != '\n') break;
            read++;
        }
    }
    *out_argc = argc;
    return BREAK_CONSOLE_OK;
}

static const char *console_type_name(BreakCVarType type) {
    switch (type) {
    case BREAK_CVAR_BOOL: return "bool";
    case BREAK_CVAR_INT: return "int";
    case BREAK_CVAR_FLOAT: return "float";
    case BREAK_CVAR_STRING: return "string";
    }
    return "unknown";
}

static void console_flag_list(u32 flags, char *buffer, usize capacity) {
    static const struct { u32 flag; const char *name; } names[] = {
        { BREAK_CVAR_READONLY, "readonly" },
        { BREAK_CVAR_CHEAT, "cheat" },
        { BREAK_CVAR_ARCHIVE, "archive" },
        { BREAK_CVAR_REQUIRE_RESTART, "restart" }
    };
    usize length = 0u;
    buffer[0] = '\0';
    for (usize i = 0u; i < sizeof(names) / sizeof(names[0]); i++) {
        int written;
        if (!(flags & names[i].flag)) continue;
        written = snprintf(buffer + length, capacity - length, ", %s", names[i].name);
        if (written < 0 || (usize)written >= capacity - length) return;
        length += (usize)written;
    }
}

static BreakConsoleStatus console_print_cvar(BreakConsole *console, const char *name) {
    char value[BREAK_CVAR_FORMAT_CAPACITY];
    BreakCVarStatus status = break_cvar_format(console->cvars, name, value, sizeof(value));
    if (status != BREAK_CVAR_OK) return console_cvar_error(console, status, name);
    break_console_print(console, "%s = %s", name, value);
    return BREAK_CONSOLE_OK;
}

static BreakConsoleStatus console_cmd_set(BreakConsole *console, u32 argc,
                                          const char *const *argv, void *user) {
    (void)user;
    if (argc != 3u)
        return console_error(console, BREAK_CONSOLE_INVALID, "usage: set <name> <value>");
    return console_cvar_error(console, break_cvar_parse_set(console->cvars, argv[1], argv[2],
                                                            console->allow_cheat), argv[1]);
}

static BreakConsoleStatus console_cmd_reset(BreakConsole *console, u32 argc,
                                            const char *const *argv, void *user) {
    (void)user;
    if (argc != 2u)
        return console_error(console, BREAK_CONSOLE_INVALID, "usage: reset <name>");
    return console_cvar_error(console, break_cvar_reset(console->cvars, argv[1],
                                                        console->allow_cheat), argv[1]);
}

static BreakConsoleStatus console_cmd_find(BreakConsole *console, u32 argc,
                                           const char *const *argv, void *user) {
    const char *cvars[BREAK_CVAR_HARD_MAX];
    const char *commands[BREAK_CONSOLE_MAX_COMMANDS];
    const char *prefix = argc == 2u ? argv[1] : "";
    u32 cvar_count;
    u32 command_count;
    u32 rows = 0u;
    (void)user;
    if (argc > 2u)
        return console_error(console, BREAK_CONSOLE_INVALID, "usage: find [prefix]");
    cvar_count = console_collect_cvars(console, prefix, cvars);
    command_count = console_collect_commands(console, prefix, commands);
    for (u32 i = 0u; i < cvar_count && rows < BREAK_CONSOLE_FIND_MAX_ROWS; i++, rows++) {
        char value[BREAK_CVAR_FORMAT_CAPACITY];
        if (break_cvar_format(console->cvars, cvars[i], value, sizeof(value)) != BREAK_CVAR_OK)
            value[0] = '\0';
        break_console_print(console, "%s = %s", cvars[i], value);
    }
    for (u32 i = 0u; i < command_count && rows < BREAK_CONSOLE_FIND_MAX_ROWS; i++, rows++)
        break_console_print(console, "%s (command)", commands[i]);
    if (cvar_count + command_count > rows)
        break_console_print(console, "... %u more", cvar_count + command_count - rows);
    return BREAK_CONSOLE_OK;
}

static BreakConsoleStatus console_cmd_help(BreakConsole *console, u32 argc,
                                           const char *const *argv, void *user) {
    BreakCVarInfo info;
    i32 index;
    (void)user;
    if (argc == 1u) {
        for (u32 i = 0u; i < console->command_count; i++)
            break_console_print(console, "%s - %s", console->commands[i].name,
                                console->commands[i].help);
        return BREAK_CONSOLE_OK;
    }
    if (argc != 2u)
        return console_error(console, BREAK_CONSOLE_INVALID, "usage: help [name]");
    if (break_cvar_describe(console->cvars, argv[1], &info) == BREAK_CVAR_OK) {
        char value[BREAK_CVAR_FORMAT_CAPACITY];
        char flags[64];
        if (break_cvar_format(console->cvars, argv[1], value, sizeof(value)) != BREAK_CVAR_OK)
            value[0] = '\0';
        console_flag_list(info.flags, flags, sizeof(flags));
        if (info.type == BREAK_CVAR_INT)
            break_console_print(console, "%s (%s%s) = %s [%lld..%lld]", info.name,
                                console_type_name(info.type), flags, value,
                                (long long)info.min_integer, (long long)info.max_integer);
        else if (info.type == BREAK_CVAR_FLOAT)
            break_console_print(console, "%s (%s%s) = %s [%g..%g]", info.name,
                                console_type_name(info.type), flags, value,
                                info.min_number, info.max_number);
        else
            break_console_print(console, "%s (%s%s) = %s", info.name,
                                console_type_name(info.type), flags, value);
        if (info.help && info.help[0]) break_console_print(console, "%s", info.help);
        return BREAK_CONSOLE_OK;
    }
    index = console_name_valid(argv[1]) ? console_find(console, argv[1]) : -1;
    if (index < 0)
        return console_error(console, BREAK_CONSOLE_NOT_FOUND,
                             "unknown command or cvar: %s", argv[1]);
    break_console_print(console, "%s - %s", console->commands[index].name,
                        console->commands[index].help);
    return BREAK_CONSOLE_OK;
}

static BreakConsoleStatus console_cmd_exec(BreakConsole *console, u32 argc,
                                           const char *const *argv, void *user) {
    (void)user;
    if (argc != 2u)
        return console_error(console, BREAK_CONSOLE_INVALID, "usage: exec <path>");
    return break_console_exec_file(console, argv[1]);
}

static BreakConsoleStatus console_cmd_echo(BreakConsole *console, u32 argc,
                                           const char *const *argv, void *user) {
    char text[BREAK_CONSOLE_LINE_CAPACITY];
    usize length = 0u;
    (void)user;
    text[0] = '\0';
    for (u32 i = 1u; i < argc; i++) {
        usize part = strlen(argv[i]);
        usize separator = i > 1u ? 1u : 0u;
        if (length + separator + part >= sizeof(text)) break;
        if (separator) text[length++] = ' ';
        memcpy(text + length, argv[i], part + 1u);
        length += part;
    }
    break_console_print(console, "%s", text);
    return BREAK_CONSOLE_OK;
}

static BreakConsoleStatus console_dispatch(BreakConsole *console, u32 argc,
                                           const char *const *argv) {
    const char *name = argv[0];
    i32 index = console_name_valid(name) ? console_find(console, name) : -1;
    if (index >= 0) {
        const BreakConsoleCommand *command = &console->commands[index];
        u32 errors_before = console->error_lines;
        BreakConsoleStatus status;
        if ((command->flags & BREAK_CONSOLE_COMMAND_CHEAT) && !console->allow_cheat)
            return console_error(console, BREAK_CONSOLE_REJECTED,
                                 "%s is a cheat command and cheats are disabled", name);
        status = command->run(console, argc, argv, command->user);
        if (status != BREAK_CONSOLE_OK && console->error_lines == errors_before)
            console_error(console, status, "%s failed", name);
        return status;
    }
    if (break_cvar_exists(console->cvars, name)) {
        if (argc == 1u) return console_print_cvar(console, name);
        if (argc == 2u)
            return console_cvar_error(console, break_cvar_parse_set(console->cvars, name,
                                                                    argv[1],
                                                                    console->allow_cheat),
                                      name);
        return console_error(console, BREAK_CONSOLE_INVALID, "usage: %s [value]", name);
    }
    return console_error(console, BREAK_CONSOLE_NOT_FOUND, "unknown command or cvar: %s",
                         name);
}

static char *console_next_statement(char *cursor, char **out_next) {
    bool in_quote = false;
    char *end = cursor;
    while (*end) {
        if (in_quote) {
            if (*end == '\\' && (end[1] == '"' || end[1] == '\\')) end++;
            else if (*end == '"') in_quote = false;
        } else if (*end == '"') {
            in_quote = true;
        } else if (*end == '#' || (end[0] == '/' && end[1] == '/')) {
            *end = '\0';
            break;
        } else if (*end == ';') {
            *end = '\0';
            *out_next = end + 1;
            return cursor;
        }
        end++;
    }
    *out_next = NULL;
    return cursor;
}

static usize console_bounded_length(const char *text, usize limit) {
    usize length = 0u;
    while (length < limit && text[length]) length++;
    return length;
}

void break_console_set_statement_hook(BreakConsole *console, BreakConsoleStatementHookFn fn,
                                      void *user) {
    if (!console) return;
    console->statement_hook = fn;
    console->statement_hook_user = fn ? user : NULL;
}

BreakConsoleStatus break_console_execute(BreakConsole *console, const char *line) {
    BreakConsoleStatus worst = BREAK_CONSOLE_OK;
    usize length;
    char *buffer;
    char **argv;
    char *cursor;
    if (!console) return BREAK_CONSOLE_INVALID;
    if (!line) return console_error(console, BREAK_CONSOLE_INVALID, "missing line");
    length = console_bounded_length(line, BREAK_CONSOLE_LINE_CAPACITY);
    if (length >= BREAK_CONSOLE_LINE_CAPACITY)
        return console_error(console, BREAK_CONSOLE_OVERLOAD, "line is %u bytes or longer",
                             BREAK_CONSOLE_LINE_CAPACITY);
    if (console->depth >= BREAK_CONSOLE_EXECUTE_MAX_DEPTH)
        return console_error(console, BREAK_CONSOLE_REJECTED, "nesting deeper than %u",
                             BREAK_CONSOLE_EXECUTE_MAX_DEPTH);
    buffer = console->lines[console->depth];
    argv = console->args[console->depth];
    console->depth++;
    memmove(buffer, line, length + 1u);
    cursor = buffer;
    while (cursor) {
        char *next = NULL;
        char *statement = console_next_statement(cursor, &next);
        u32 argc = 0u;
        BreakConsoleStatus status = console_tokenize(statement, argv, &argc);
        if (status == BREAK_CONSOLE_INVALID)
            status = console_error(console, status, "unterminated quote");
        else if (status == BREAK_CONSOLE_OVERLOAD)
            status = console_error(console, status, "more than %u arguments",
                                   BREAK_CONSOLE_MAX_ARGS);
        else if (argc > 0u) {
            status = console_dispatch(console, argc, (const char *const *)argv);
            if (console->statement_hook)
                console->statement_hook(console, console->statement_hook_user);
        }
        worst = console_status_worse(worst, status);
        cursor = next;
    }
    console->depth--;
    return worst;
}

static bool console_resolve_path(const char *path, char *out, usize capacity) {
    usize length;
#if defined(_WIN32)
    if (_fullpath(out, path, capacity)) return true;
#else
    char resolved[PATH_MAX];
    if (realpath(path, resolved)) {
        length = strlen(resolved);
        if (length < capacity) {
            memcpy(out, resolved, length + 1u);
            return true;
        }
    }
#endif
    length = strlen(path);
    if (length >= capacity) return false;
    memcpy(out, path, length + 1u);
    return true;
}

static bool console_path_equal(const char *a, const char *b) {
#if defined(_WIN32)
    return _stricmp(a, b) == 0;
#else
    return strcmp(a, b) == 0;
#endif
}

static BreakConsoleStatus console_read_file(BreakConsole *console, const char *path,
                                            char **out_text, usize *out_size) {
    FILE *file = fopen(path, "rb");
    long length;
    usize size;
    char *text;
    bool read_ok;
    if (!file) return console_error(console, BREAK_CONSOLE_FAILED, "cannot open %s", path);
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return console_error(console, BREAK_CONSOLE_FAILED, "cannot read %s", path);
    }
    if ((u64)length > BREAK_CONSOLE_EXEC_MAX_BYTES) {
        fclose(file);
        return console_error(console, BREAK_CONSOLE_OVERLOAD, "%s is larger than %u bytes",
                             path, BREAK_CONSOLE_EXEC_MAX_BYTES);
    }
    size = (usize)length;
    text = (char *)malloc(size + 1u);
    if (!text) {
        fclose(file);
        return console_error(console, BREAK_CONSOLE_FAILED, "out of memory reading %s", path);
    }
    read_ok = size == 0u || fread(text, 1u, size, file) == size;
    if (ferror(file)) read_ok = false;
    if (fclose(file) != 0) read_ok = false;
    if (!read_ok) {
        free(text);
        return console_error(console, BREAK_CONSOLE_FAILED, "cannot read %s", path);
    }
    if (memchr(text, '\0', size) || !break_system_utf8_valid(text, size)) {
        free(text);
        return console_error(console, BREAK_CONSOLE_INVALID, "%s is not UTF-8 text", path);
    }
    text[size] = '\0';
    if (size >= 3u && memcmp(text, "\xEF\xBB\xBF", 3u) == 0) {
        size -= 3u;
        memmove(text, text + 3u, size + 1u);
    }
    *out_text = text;
    *out_size = size;
    return BREAK_CONSOLE_OK;
}

BreakConsoleStatus break_console_exec_file(BreakConsole *console, const char *path) {
    BreakConsoleStatus worst = BREAK_CONSOLE_OK;
    BreakConsoleStatus status;
    char *slot;
    char *text = NULL;
    usize size = 0u;
    usize offset = 0u;
    u32 line_number = 0u;
    u32 failed = 0u;
    u32 first_failed = 0u;
    if (!console) return BREAK_CONSOLE_INVALID;
    if (!path || !path[0]) return console_error(console, BREAK_CONSOLE_INVALID, "missing path");
    if (console->exec_depth >= BREAK_CONSOLE_EXEC_MAX_DEPTH)
        return console_error(console, BREAK_CONSOLE_REJECTED, "exec nesting deeper than %u: %s",
                             BREAK_CONSOLE_EXEC_MAX_DEPTH, path);
    slot = console->exec_stack[console->exec_depth];
    if (!console_resolve_path(path, slot, BREAK_CONSOLE_EXEC_PATH_CAPACITY))
        return console_error(console, BREAK_CONSOLE_INVALID, "exec path too long");
    for (u32 i = 0u; i < console->exec_depth; i++) {
        if (console_path_equal(console->exec_stack[i], slot))
            return console_error(console, BREAK_CONSOLE_REJECTED, "exec cycle: %s", path);
    }
    status = console_read_file(console, path, &text, &size);
    if (status != BREAK_CONSOLE_OK) return status;
    console->exec_depth++;
    while (offset < size) {
        usize end = offset;
        while (end < size && text[end] != '\n') end++;
        text[end] = '\0';
        if (end > offset && text[end - 1u] == '\r') text[end - 1u] = '\0';
        line_number++;
        status = break_console_execute(console, text + offset);
        if (status != BREAK_CONSOLE_OK) {
            failed++;
            if (first_failed == 0u) first_failed = line_number;
            worst = console_status_worse(worst, status);
        }
        offset = end + 1u;
    }
    console->exec_depth--;
    free(text);
    if (failed > 0u)
        break_console_print(console, "exec %s: %u failed line(s), first at line %u", path,
                            failed, first_failed);
    return worst;
}

u32 break_console_complete(const BreakConsole *console, const char *prefix,
                           const char **out, u32 capacity) {
    const char *names[BREAK_CONSOLE_NAME_LIST_CAPACITY];
    u32 count;
    if (!console) return 0u;
    count = console_collect_sorted(console, prefix ? prefix : "", names);
    if (out) {
        for (u32 i = 0u; i < count && i < capacity; i++) out[i] = names[i];
    }
    return count;
}

usize break_console_common_prefix(const BreakConsole *console, const char *prefix,
                                  char *out, usize capacity) {
    const char *names[BREAK_CONSOLE_NAME_LIST_CAPACITY];
    const char *source = prefix ? prefix : "";
    usize length;
    u32 count;
    if (!out || capacity == 0u) return 0u;
    count = console ? console_collect_sorted(console, source, names) : 0u;
    if (count == 0u) {
        length = strlen(source);
    } else {
        const char *first = names[0];
        const char *last = names[count - 1u];
        source = first;
        length = 0u;
        while (first[length] && first[length] == last[length]) length++;
    }
    if (length >= capacity) length = capacity - 1u;
    memmove(out, source, length);
    out[length] = '\0';
    return length;
}

static const BreakConsoleCommandDesc console_builtins[] = {
    { "set", "set <name> <value>: parse and assign a cvar", 0u, console_cmd_set, NULL },
    { "reset", "reset <name>: restore a cvar default", 0u, console_cmd_reset, NULL },
    { "find", "find [prefix]: list matching cvars and commands", 0u, console_cmd_find, NULL },
    { "help", "help [name]: list commands or describe one name", 0u, console_cmd_help, NULL },
    { "exec", "exec <path>: run a console file line by line", 0u, console_cmd_exec, NULL },
    { "echo", "echo <text...>: print the arguments", 0u, console_cmd_echo, NULL }
};

BreakConsole *break_console_create(BreakCVarRegistry *cvars, BreakConsoleOutputFn output,
                                   void *output_user) {
    BreakConsole *console;
    if (!cvars) return NULL;
    console = (BreakConsole *)calloc(1u, sizeof(*console));
    if (!console) return NULL;
    console->cvars = cvars;
    console->output = output;
    console->output_user = output_user;
    for (usize i = 0u; i < sizeof(console_builtins) / sizeof(console_builtins[0]); i++) {
        if (break_console_register(console, &console_builtins[i]) != BREAK_CONSOLE_OK) {
            free(console);
            return NULL;
        }
    }
    return console;
}

void break_console_destroy(BreakConsole *console) {
    free(console);
}

BreakCVarRegistry *break_console_cvars(BreakConsole *console) {
    return console ? console->cvars : NULL;
}

u32 break_console_command_count(const BreakConsole *console) {
    return console ? console->command_count : 0u;
}

void break_console_set_allow_cheat(BreakConsole *console, bool allow) {
    if (console) console->allow_cheat = allow;
}

BreakConsoleStatus break_console_register(BreakConsole *console,
                                          const BreakConsoleCommandDesc *desc) {
    BreakConsoleCommand *command;
    usize help_length = 0u;
    if (!console || !desc || !console_name_valid(desc->name) || !desc->run ||
        (desc->flags & ~BREAK_CONSOLE_KNOWN_FLAGS) != 0u) return BREAK_CONSOLE_INVALID;
    if (desc->help) {
        help_length = strlen(desc->help);
        if (help_length >= BREAK_CVAR_HELP_CAPACITY ||
            !break_system_utf8_valid(desc->help, help_length)) return BREAK_CONSOLE_INVALID;
    }
    if (console_find(console, desc->name) >= 0 || break_cvar_exists(console->cvars, desc->name))
        return BREAK_CONSOLE_REJECTED;
    if (console->command_count == BREAK_CONSOLE_MAX_COMMANDS) return BREAK_CONSOLE_OVERLOAD;
    command = &console->commands[console->command_count];
    memset(command, 0, sizeof(*command));
    memcpy(command->name, desc->name, strlen(desc->name) + 1u);
    if (desc->help) memcpy(command->help, desc->help, help_length + 1u);
    command->flags = desc->flags;
    command->run = desc->run;
    command->user = desc->user;
    console->command_count++;
    return BREAK_CONSOLE_OK;
}

static BreakConsoleStatus console_apply_cvar(BreakConsole *console, const char *name,
                                             const char *value) {
    if (!console_name_valid(name))
        return console_error(console, BREAK_CONSOLE_INVALID, "invalid cvar name: %s", name);
    if (!break_cvar_exists(console->cvars, name))
        return console_error(console, BREAK_CONSOLE_NOT_FOUND, "unknown cvar: %s", name);
    return console_cvar_error(console, break_cvar_parse_set(console->cvars, name, value,
                                                            console->allow_cheat), name);
}

int break_console_apply_args(BreakConsole *console, int argc, char **argv, int first,
                             bool *consumed, BreakConsoleStatus *out_status) {
    if (out_status) *out_status = BREAK_CONSOLE_OK;
    if (!console || !argv || argc < 0 || first < 0) {
        if (out_status) *out_status = BREAK_CONSOLE_INVALID;
        return first < 0 ? 0 : first;
    }
    for (int i = first; i < argc; i++) {
        const char *arg = argv[i];
        const char *equals;
        int used = 1;
        BreakConsoleStatus status;
        if (!arg || arg[0] != '+' || arg[1] == '\0') continue;
        equals = strchr(arg + 1, '=');
        if (equals) {
            char name[BREAK_CVAR_NAME_CAPACITY];
            usize length = (usize)(equals - (arg + 1));
            if (length >= sizeof(name)) {
                status = console_error(console, BREAK_CONSOLE_INVALID, "cvar name too long: %s",
                                       arg);
            } else {
                memcpy(name, arg + 1, length);
                name[length] = '\0';
                status = console_apply_cvar(console, name, equals + 1);
            }
        } else if (i + 1 >= argc || !argv[i + 1]) {
            status = strcmp(arg + 1, "exec") == 0
                         ? console_error(console, BREAK_CONSOLE_INVALID, "+exec needs a path")
                         : console_error(console, BREAK_CONSOLE_INVALID, "%s needs a value",
                                         arg);
        } else {
            used = 2;
            status = strcmp(arg + 1, "exec") == 0
                         ? break_console_exec_file(console, argv[i + 1])
                         : console_apply_cvar(console, arg + 1, argv[i + 1]);
        }
        if (status != BREAK_CONSOLE_OK) {
            if (out_status) *out_status = status;
            return i;
        }
        if (consumed) {
            consumed[i] = true;
            if (used == 2) consumed[i + 1] = true;
        }
        i += used - 1;
    }
    return -1;
}
