#pragma once

#include <core/types.h>
#include <kernel/break_kernel.h>

/* Text action bindings (the reference engine's "<action> = <binding>" blocks,
 * kept deliberately small). One line per binding:
 *
 *   # comment
 *   version 1
 *   <action> <source>[:<pad>] <code> [scale]
 *
 * <source> is key | mouse_button | mouse_axis | pad_button | pad_axis.
 * <code> is a key/mouse/pad code (a single printable character is accepted as
 * its ASCII code, so "key w" and "key 119" are the same binding). <scale> is a
 * decimal number, default 1. Blank lines and "#" comments are ignored. The
 * first "version" line must be "version 1".
 *
 * Parsing is all-or-nothing: a file with any bad line is rejected and the
 * caller keeps whatever it had. Actions appear in first-seen order and each
 * action's bindings keep file order; a repeated action appends. */

#define INPUT_BINDINGS_MAX_ACTIONS 32u
#define INPUT_BINDINGS_MAX_PER_ACTION 8u  /* break_kernel_bind_actions hard cap */
#define INPUT_BINDINGS_MAX_NAME 32u
#define INPUT_BINDINGS_MAX_BYTES (64u * 1024u)

typedef struct InputBinding {
    BreakKernelBinding binding;
} InputBinding;

typedef struct InputAction {
    char             name[INPUT_BINDINGS_MAX_NAME];
    InputBinding     bindings[INPUT_BINDINGS_MAX_PER_ACTION];
    u32              binding_count;
} InputAction;

typedef struct InputBindings {
    InputAction actions[INPUT_BINDINGS_MAX_ACTIONS];
    u32         action_count;
} InputBindings;

/* Parses `text` into `out`. Returns false and leaves `out` untouched on any
 * error; on false, `err` receives a short human-readable reason and
 * `err_line` the 1-based line number (0 when the error is not line-specific). */
bool input_bindings_parse(const char *text, usize length, InputBindings *out, const char **err,
                          u32 *err_line);

/* Reads and parses `path`. Same contract as input_bindings_parse; a missing or
 * oversized file is a false with a reason. */
bool input_bindings_load_file(const char *path, InputBindings *out, const char **err,
                              u32 *err_line);

/* Fills `descs` with one BreakKernelActionDesc per parsed action, pointing into
 * `bindings` itself, so the pair can be handed to break_kernel_bind_actions
 * without copying. Returns the number of actions written, or 0 when `cap` is
 * too small (all-or-nothing: nothing is written then). */
u32 input_bindings_describe(const InputBindings *bindings, BreakKernelActionDesc *descs,
                            u32 cap);

/* The bindings core_app ships with, as text (same syntax as a file). */
const char *input_bindings_default_text(void);
