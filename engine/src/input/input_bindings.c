#include "input_bindings.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Same defaults core_app used to hard-code, expressed in the file syntax. */
static const char k_default_text[] =
    "version 1\n"
    "# Movement\n"
    "forward key w 0 1\n"
    "forward pad_axis 1 0 -1\n"
    "back key s 0 1\n"
    "left key a 0 1\n"
    "right key d 0 1\n"
    "right pad_axis 0 0 1\n"
    "# Actions\n"
    "jump key 32 0 1\n"
    "jump pad_button 0 0 1\n"
    "interact key e 0 1\n"
    "interact pad_button 2 0 1\n"
    "fire mouse_button 300 0 1\n"
    "fire pad_button 5 0 1\n"
    "# Session\n"
    "save key 275 0 1\n"
    "load key 279 0 1\n"
    "# View\n"
    "rotate_yaw mouse_axis 0 0 -1\n"
    "rotate_pitch mouse_axis 1 0 -1\n"
    "# Stance\n"
    "crouch key c 0 1\n"
    "prone key z 0 1\n";

const char *input_bindings_default_text(void) {
    return k_default_text;
}

typedef struct Parser {
    InputBindings *out;
    const char    *err;
    u32            err_line;
} Parser;

static bool fail(Parser *p, u32 line, const char *reason) {
    p->err = reason;
    p->err_line = line;
    return false;
}

static bool parse_source(const char *token, BreakKernelBindSource *out_source) {
    static const struct {
        const char           *name;
        BreakKernelBindSource source;
    } k_sources[] = {
        {"key", BREAK_KERNEL_BIND_KEY},
        {"mouse_button", BREAK_KERNEL_BIND_MOUSE_BUTTON},
        {"mouse_axis", BREAK_KERNEL_BIND_MOUSE_AXIS},
        {"pad_button", BREAK_KERNEL_BIND_PAD_BUTTON},
        {"pad_axis", BREAK_KERNEL_BIND_PAD_AXIS},
    };
    for (usize i = 0; i < sizeof(k_sources) / sizeof(k_sources[0]); i++) {
        if (strcmp(token, k_sources[i].name) == 0) {
            *out_source = k_sources[i].source;
            return true;
        }
    }
    return false;
}

/* pad column: 0 for non-pad sources, 0..INPUT_MAX_PADS-1 for pad sources. */
static bool parse_pad(const char *token, BreakKernelBindSource source, i32 *out_pad) {
    char *end = NULL;
    long value = strtol(token, &end, 10);
    if (!end || end == token || *end || value < 0 || value >= INPUT_MAX_PADS) return false;
    bool is_pad = source == BREAK_KERNEL_BIND_PAD_BUTTON || source == BREAK_KERNEL_BIND_PAD_AXIS;
    if (!is_pad && value != 0) return false;
    *out_pad = (i32)value;
    return true;
}

/* The exclusive code limit break_kernel_bind_actions accepts for `source`. */
static long code_limit(BreakKernelBindSource source) {
    switch (source) {
    case BREAK_KERNEL_BIND_KEY:
    case BREAK_KERNEL_BIND_MOUSE_BUTTON:
        return INPUT_MAX_KEYS;
    case BREAK_KERNEL_BIND_MOUSE_AXIS:
        return 3;
    case BREAK_KERNEL_BIND_PAD_BUTTON:
        return INPUT_MAX_PAD_BUTTONS;
    case BREAK_KERNEL_BIND_PAD_AXIS:
        return INPUT_MAX_AXES;
    default:
        return 0;
    }
}

/* A decimal number is always a code. Only a KEY accepts a non-numeric single
 * character, which names that key ("key w" == "key 119"); every other source
 * needs a number, so a pad axis "1" cannot silently become the letter '1'.
 * Codes outside what break_kernel_bind_actions accepts for the source are
 * rejected here, so a file that parses also binds. */
static bool parse_code(const char *token, BreakKernelBindSource source, i32 *out_code) {
    char *end = NULL;
    long value = strtol(token, &end, 10);
    if (end && end != token && *end == '\0') {
        if (value < 0 || value >= code_limit(source)) return false;
        *out_code = (i32)value;
        return true;
    }
    /* Platform layers report letters lowercase, so "key W" would never fire. */
    if (source == BREAK_KERNEL_BIND_KEY && token[0] != '\0' && token[1] == '\0' &&
        !(token[0] >= 'A' && token[0] <= 'Z')) {
        *out_code = (i32)(unsigned char)token[0];
        return true;
    }
    return false;
}

static bool parse_scale(const char *token, f32 *out) {
    char *end = NULL;
    double value = strtod(token, &end);
    if (!end || *end) return false;
    if (!(value == value) || value < -1.0e6 || value > 1.0e6) return false;
    *out = (f32)value;
    return true;
}

/* Same character rule as break_kernel_copy_name: no control bytes, no '#'. */
static bool action_name_ok(const char *name) {
    for (const unsigned char *c = (const unsigned char *)name; *c; c++) {
        if (*c <= ' ' || *c == '#') return false;
    }
    return true;
}

static InputAction *find_or_add_action(Parser *p, const char *name) {
    for (u32 i = 0; i < p->out->action_count; i++) {
        if (strcmp(p->out->actions[i].name, name) == 0) return &p->out->actions[i];
    }
    if (p->out->action_count >= INPUT_BINDINGS_MAX_ACTIONS) return NULL;
    InputAction *action = &p->out->actions[p->out->action_count++];
    memset(action, 0, sizeof(*action));
    snprintf(action->name, sizeof(action->name), "%s", name);
    return action;
}

bool input_bindings_parse(const char *text, usize length, InputBindings *out, const char **err,
                          u32 *err_line) {
    if (err) *err = NULL;
    if (err_line) *err_line = 0u;
    if (!text || !out) {
        if (err) *err = "missing input";
        return false;
    }
    if (length > INPUT_BINDINGS_MAX_BYTES) {
        if (err) *err = "bindings file too large";
        return false;
    }
    InputBindings parsed;
    memset(&parsed, 0, sizeof(parsed));
    Parser p = {&parsed, NULL, 0u};
    /* 255 visible bytes, a CR of a CRLF ending and the terminator */
    char line[257];
    u32 line_number = 0u;
    bool saw_version = false;
    usize at = 0u;
    while (at < length) {
        usize used = 0u;
        bool has_nul = false;
        while (at < length && text[at] != '\n' && used + 1u < sizeof(line)) {
            if (text[at] == '\0') has_nul = true;
            line[used++] = text[at++];
        }
        /* Skip the rest of an over-long line so the next iteration starts on
         * a real line boundary, then reject it. */
        bool too_long = false;
        while (at < length && text[at] != '\n') {
            at++;
            too_long = true;
        }
        if (at < length && text[at] == '\n') at++;
        line[used] = '\0';
        line_number++;
        if (used && line[used - 1u] == '\r') line[--used] = '\0';
        if (used > 255u) too_long = true;
        if (too_long) {
            fail(&p, line_number, "line too long");
            goto reject;
        }
        /* A NUL would end the C string early and silently drop the rest. */
        if (has_nul) {
            fail(&p, line_number, "NUL byte in line");
            goto reject;
        }
        char *cursor = line;
        while (*cursor == ' ' || *cursor == '\t') cursor++;
        if (*cursor == '\0' || *cursor == '#') continue;
        char *tokens[5];
        u32 token_count = 0u;
        while (*cursor) {
            while (*cursor == ' ' || *cursor == '\t') cursor++;
            if (!*cursor) break;
            if (token_count == 5u) {
                fail(&p, line_number, "too many fields");
                goto reject;
            }
            tokens[token_count++] = cursor;
            while (*cursor && *cursor != ' ' && *cursor != '\t') cursor++;
            if (*cursor) *cursor++ = '\0';
        }
        if (!saw_version) {
            if (token_count != 2u || strcmp(tokens[0], "version") != 0 ||
                strcmp(tokens[1], "1") != 0) {
                fail(&p, line_number, "first line must be 'version 1'");
                goto reject;
            }
            saw_version = true;
            continue;
        }
        if (token_count < 4u || token_count > 5u) {
            fail(&p, line_number, "expected '<action> <source> <code> <pad> [scale]'");
            goto reject;
        }
        if (strlen(tokens[0]) >= INPUT_BINDINGS_MAX_NAME) {
            fail(&p, line_number, "action name too long");
            goto reject;
        }
        if (!action_name_ok(tokens[0])) {
            fail(&p, line_number, "bad action name");
            goto reject;
        }
        BreakKernelBindSource source;
        if (!parse_source(tokens[1], &source)) {
            fail(&p, line_number, "unknown binding source");
            goto reject;
        }
        i32 code = 0;
        if (!parse_code(tokens[2], source, &code)) {
            fail(&p, line_number, "bad key/button code");
            goto reject;
        }
        i32 pad = 0;
        if (!parse_pad(tokens[3], source, &pad)) {
            fail(&p, line_number, "bad pad index");
            goto reject;
        }
        f32 scale = 1.0f;
        if (token_count == 5u && !parse_scale(tokens[4], &scale)) {
            fail(&p, line_number, "bad scale");
            goto reject;
        }
        InputAction *action = find_or_add_action(&p, tokens[0]);
        if (!action) {
            fail(&p, line_number, "too many actions");
            goto reject;
        }
        if (action->binding_count >= INPUT_BINDINGS_MAX_PER_ACTION) {
            fail(&p, line_number, "too many bindings for one action");
            goto reject;
        }
        InputBinding *slot = &action->bindings[action->binding_count++];
        slot->binding.source = source;
        slot->binding.code = code;
        slot->binding.pad = pad;
        slot->binding.scale = scale;
    }
    if (!saw_version) {
        fail(&p, 0u, "missing 'version 1'");
        goto reject;
    }
    if (parsed.action_count == 0u) {
        fail(&p, 0u, "no actions");
        goto reject;
    }
    *out = parsed;
    return true;

reject:
    if (err) *err = p.err;
    if (err_line) *err_line = p.err_line;
    return false;
}

bool input_bindings_load_file(const char *path, InputBindings *out, const char **err,
                              u32 *err_line) {
    if (err) *err = NULL;
    if (err_line) *err_line = 0u;
    if (!path || !*path || !out) {
        if (err) *err = "missing path";
        return false;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        if (err) *err = "cannot read bindings file";
        return false;
    }
    char *text = (char *)malloc(INPUT_BINDINGS_MAX_BYTES + 1u);
    if (!text) {
        fclose(file);
        if (err) *err = "out of memory";
        return false;
    }
    usize length = fread(text, 1u, INPUT_BINDINGS_MAX_BYTES + 1u, file);
    if (ferror(file)) {
        fclose(file);
        free(text);
        if (err) *err = "cannot read bindings file";
        return false;
    }
    bool extra = false;
    if (length > INPUT_BINDINGS_MAX_BYTES) {
        extra = true;
        length = INPUT_BINDINGS_MAX_BYTES;
    }
    fclose(file);
    if (extra) {
        free(text);
        if (err) *err = "bindings file too large";
        return false;
    }
    bool ok = input_bindings_parse(text, length, out, err, err_line);
    free(text);
    return ok;
}

u32 input_bindings_describe(const InputBindings *bindings, BreakKernelActionDesc *descs,
                            u32 cap) {
    if (!bindings || !descs || cap < bindings->action_count) return 0u;
    for (u32 i = 0; i < bindings->action_count; i++) {
        descs[i].name = bindings->actions[i].name;
        descs[i].bindings = &bindings->actions[i].bindings[0].binding;
        descs[i].binding_count = bindings->actions[i].binding_count;
    }
    return bindings->action_count;
}
