#pragma once

#include <core/types.h>
#include <system/break_cvar.h>

/* Command console over a borrowed CVar registry. Owner-thread only, no locks.
 * break_console_execute allocates nothing; break_console_exec_file allocates
 * only the file buffer and frees it before returning. Command callbacks may
 * call execute and exec_file again; they must not destroy the console. */

#define BREAK_CONSOLE_MAX_COMMANDS 128u
#define BREAK_CONSOLE_LINE_CAPACITY 1024u
#define BREAK_CONSOLE_MAX_ARGS 32u
#define BREAK_CONSOLE_OUTPUT_CAPACITY 256u
#define BREAK_CONSOLE_EXEC_MAX_BYTES (64u * 1024u)
#define BREAK_CONSOLE_EXEC_MAX_DEPTH 8u
#define BREAK_CONSOLE_FIND_MAX_ROWS 64u

/* Severity rank used when several statements or lines run:
 * OK < NOT_FOUND < INVALID < OVERLOAD < REJECTED < FAILED. */
typedef enum BreakConsoleStatus {
    BREAK_CONSOLE_OK = 0,
    BREAK_CONSOLE_INVALID,
    BREAK_CONSOLE_OVERLOAD,
    BREAK_CONSOLE_REJECTED,
    BREAK_CONSOLE_FAILED,
    BREAK_CONSOLE_NOT_FOUND
} BreakConsoleStatus;

enum { BREAK_CONSOLE_COMMAND_CHEAT = 1u << 0 };

typedef struct BreakConsole BreakConsole;
typedef void (*BreakConsoleOutputFn)(const char *line, void *user);
typedef BreakConsoleStatus (*BreakConsoleCommandFn)(BreakConsole *console, u32 argc,
                                                    const char *const *argv, void *user);

typedef struct BreakConsoleCommandDesc {
    const char *name;
    const char *help;
    u32 flags;
    BreakConsoleCommandFn run;
    void *user;
} BreakConsoleCommandDesc;

/* cvars is borrowed and must outlive the console; NULL cvars returns NULL.
 * Registers the built-ins set, reset, find, help, exec and echo (they count
 * toward BREAK_CONSOLE_MAX_COMMANDS); returns NULL when a CVar already uses
 * one of those names. A NULL output drops every line. */
BreakConsole *break_console_create(BreakCVarRegistry *cvars, BreakConsoleOutputFn output,
                                   void *output_user);
void break_console_destroy(BreakConsole *console);
BreakCVarRegistry *break_console_cvars(BreakConsole *console);
/* Registered commands, built-ins included; 0 for NULL. */
u32 break_console_command_count(const BreakConsole *console);
/* Default false. Gates CHEAT commands and CHEAT CVars. */
void break_console_set_allow_cheat(BreakConsole *console, bool allow);

/* Names follow the CVar rule. INVALID: bad name, NULL run, unknown flags or
 * help of 128 bytes or more / not UTF-8. REJECTED: a command or CVar already
 * has the name. OVERLOAD: table full. CVars registered later with a command's
 * name are not checked by the CVar layer. */
BreakConsoleStatus break_console_register(BreakConsole *console,
                                          const BreakConsoleCommandDesc *desc);

/* Runs one line of up to 1023 bytes (OVERLOAD, nothing runs, otherwise).
 * Unquoted ';' separates statements; whitespace separates tokens; "..."
 * groups, with \" and \\ as the only escapes inside quotes; an unquoted // or
 * # ends the whole line, later statements included, even inside a token
 * ("a//b" is the token "a"; quote it to keep the text); more than 32 tokens is
 * OVERLOAD. A command name runs the
 * command; a CVar name alone prints "name = value", a CVar name with one value
 * sets it; anything else is NOT_FOUND. Every failure prints one
 * "error: <status>: <detail>" line. Returns the worst statement status.
 * Nesting deeper than BREAK_CONSOLE_EXEC_MAX_DEPTH + 1 is REJECTED. */
BreakConsoleStatus break_console_execute(BreakConsole *console, const char *line);

/* Called after every dispatched statement (each `;`-separated part of a
 * line and each line of an exec file, whatever its status), before the next
 * one runs. The hook may set CVars (e.g. break_cvar_group_apply_pending) and
 * execute again; it must not destroy the console. NULL fn removes it. */
typedef void (*BreakConsoleStatementHookFn)(BreakConsole *console, void *user);
void break_console_set_statement_hook(BreakConsole *console, BreakConsoleStatementHookFn fn,
                                      void *user);

/* Executes a UTF-8 text file of at most 64 KiB line by line; a leading UTF-8
 * BOM is skipped. FAILED when unreadable, OVERLOAD when larger, INVALID on a
 * NUL byte or invalid UTF-8 (nothing runs). REJECTED when nesting exceeds 8
 * files or the path, after realpath/_fullpath (raw path if that fails), is
 * already executing (compared case-insensitively on Windows). Keeps
 * going after a failed line, then prints the failed line count and the first
 * failed line number. Returns the worst line status. */
BreakConsoleStatus break_console_exec_file(BreakConsole *console, const char *path);

/* Formats one output line; longer than 255 bytes is cut on a UTF-8 boundary
 * and ends with "...". */
void break_console_print(BreakConsole *console, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

/* CVar and command names starting with prefix, ascending strcmp order. Writes
 * up to capacity pointers (valid until the next mutating call) and returns the
 * total match count. */
u32 break_console_complete(const BreakConsole *console, const char *prefix,
                           const char **out, u32 capacity);
/* Writes the longest common prefix of every candidate (the prefix itself when
 * nothing matches), truncated to capacity - 1 bytes; returns the bytes written. */
usize break_console_common_prefix(const BreakConsole *console, const char *prefix,
                                  char *out, usize capacity);
const char *break_console_status_name(BreakConsoleStatus status);

/* Scans argv[first..argc) left to right. Only two forms are console
 * arguments: CVar assignments ("+name=value", or "+name value" with the value
 * in the next entry) and "+exec path". A lone "+" and every argument that does
 * not start with '+' are left to the caller. "+name=" sets an empty value,
 * which only string CVars accept. Assignments honour the console's allow_cheat.
 * consumed (may be NULL) must hold argc entries; consumed[i] becomes true for
 * every entry used. Stops at the first failure and returns the index of the
 * argument starting with '+' (also for a bad value in the "+name value" form,
 * whose value sits at index + 1) (*out_status,
 * may be NULL, gets its status: INVALID for a missing value or path or a bad
 * name, NOT_FOUND for an unknown CVar, otherwise the set or exec status);
 * returns -1 when everything applied. A NULL console or argv, or a negative
 * first, is INVALID and returns max(first, 0). */
int break_console_apply_args(BreakConsole *console, int argc, char **argv, int first,
                             bool *consumed, BreakConsoleStatus *out_status);
