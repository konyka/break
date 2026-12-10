#pragma once

#include <core/types.h>
#include <kernel/break_kernel.h>

/* Text action bindings (the reference engine's "<action> = <binding>" blocks,
 * kept deliberately small). One line per binding:
 *
 *   # comment
 *   version 1
 *   <action> <source> <code> <pad> [scale]
 *
 * <source> is key | mouse_button | mouse_axis | pad_button | pad_axis.
 * <code> is a decimal code, range-checked per source exactly as
 * break_kernel_bind_actions does (key/mouse_button < INPUT_MAX_KEYS,
 * mouse_axis 0..2, pad_button < INPUT_MAX_PAD_BUTTONS, pad_axis <
 * INPUT_MAX_AXES). For key only, a single non-digit character is its ASCII
 * code ("key w" == "key 119"); a digit is always a number, so the "1" key is
 * "key 49". <pad> is 0 for non-pad sources and < INPUT_MAX_PADS for pad
 * sources. <scale> is a decimal number, default 1. <action> is at most 31
 * bytes and must not contain '#' or bytes <= 0x20 (the kernel's name rule).
 * Blank lines and "#" comments are ignored; any line over 255 bytes (not
 * counting a CRLF or LF ending), a comment included, rejects the file. The first non-comment line must be "version 1".
 * Mouse buttons use their key slots (INPUT_MOUSE_LEFT == 300). Letters must be
 * lowercase, as the platform layers report them: "key W" is an error. A NUL
 * byte anywhere in a line is an error. core_app additionally
 * rejects an action name it does not know.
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
/* input_bindings_describe and core_app hand &bindings[0].binding to the kernel
 * as a BreakKernelBinding array, which needs the wrapper to add no padding. */
BREAK_STATIC_ASSERT(sizeof(InputBinding) == sizeof(BreakKernelBinding),
                    "InputBinding must be layout-identical to BreakKernelBinding");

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
