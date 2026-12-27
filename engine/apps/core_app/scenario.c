#include "scenario.h"

#include <ctype.h>
#include <math.h>
#include <platform/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void scenario_clear(CoreAppScenario *out) {
    if (!out) return;
    free(out->events);
    memset(out, 0, sizeof(*out));
}

static bool decimal_u64(const char *token, u64 limit, u64 *out) {
    u64 value = 0u;
    const char *cursor = token;
    if (!token || token[0] < '0' || token[0] > '9') return false;
    while (*cursor >= '0' && *cursor <= '9') {
        u64 digit = (u64)(*cursor - '0');
        if (digit > limit || value > (limit - digit) / 10u) return false;
        value = value * 10u + digit;
        cursor++;
    }
    if (*cursor != '\0') return false;
    *out = value;
    return true;
}

static bool decimal_i64(const char *token, i64 *out) {
    u64 magnitude = 0u;
    bool negative = false;
    if (token && token[0] == '-') {
        negative = true;
        token++;
    }
    if (!decimal_u64(token, negative ? (u64)INT64_MAX + 1u : (u64)INT64_MAX,
                     &magnitude)) {
        return false;
    }
    if (negative && magnitude == (u64)INT64_MAX + 1u) {
        *out = INT64_MIN;
        return true;
    }
    *out = negative ? -(i64)magnitude : (i64)magnitude;
    return true;
}

static bool header_u64(const char *line, const char *name, bool nonzero, u64 *out) {
    const char *cursor = line;
    usize name_length = strlen(name);
    if (strncmp(cursor, name, name_length) != 0 || cursor[name_length] != ' ') {
        return false;
    }
    cursor += name_length + 1u;
    if (!decimal_u64(cursor, UINT64_MAX, out)) return false;
    return !nonzero || *out != 0u;
}

static bool finite_number(const char *token, f32 minimum, f32 maximum, f32 *out) {
    char *end = NULL;
    double value;
    if (!token || token[0] == '\0' || isspace((unsigned char)token[0])) return false;
    value = strtod(token, &end);
    if (end == token || *end != '\0' || !isfinite(value) ||
        value < (double)minimum || value > (double)maximum) {
        return false;
    }
    *out = (f32)value;
    return true;
}

static bool key_code(const char *token, i32 *out) {
    if (!token) return false;
    if (strcmp(token, "space") == 0) {
        *out = 32;
        return true;
    }
    if (token[1] != '\0') return false;
    if (token[0] >= 'A' && token[0] <= 'Z') {
        *out = (i32)(token[0] - 'A' + 'a');
        return true;
    }
    if ((token[0] >= 'a' && token[0] <= 'z') ||
        (token[0] >= '0' && token[0] <= '9')) {
        *out = (i32)token[0];
        return true;
    }
    return false;
}

static bool touch_phase(const char *token, CoreAppScenarioTouchPhase *out) {
    if (strcmp(token, "down") == 0) *out = CORE_APP_SCENARIO_TOUCH_DOWN;
    else if (strcmp(token, "move") == 0) *out = CORE_APP_SCENARIO_TOUCH_MOVE;
    else if (strcmp(token, "up") == 0) *out = CORE_APP_SCENARIO_TOUCH_UP;
    else if (strcmp(token, "cancel") == 0) *out = CORE_APP_SCENARIO_TOUCH_CANCEL;
    else return false;
    return true;
}

static bool relative_path(char *out, const char *token) {
    usize length = token ? strlen(token) : 0u;
    if (length == 0u || length >= CORE_APP_SCENARIO_PATH_CAPACITY ||
        token[0] == '/' || token[0] == '\\' || strstr(token, "..") != NULL) {
        return false;
    }
    memcpy(out, token, length + 1u);
    return true;
}

static bool asset_root(char *out, const char *token) {
    usize length = token ? strlen(token) : 0u;
    if (length == 0u || length >= CORE_APP_SCENARIO_PATH_CAPACITY) return false;
    memcpy(out, token, length + 1u);
    return true;
}

/* The device name is the rest of the line after one space, so it may hold
 * spaces; it must not start or end with one or hold a control byte. */
static bool device_name(char *out, const char *text) {
    usize length = strlen(text);
    if (length == 0u || length > CORE_APP_SCENARIO_DEVICE_NAME_MAX || text[0] == ' ' ||
        text[length - 1u] == ' ') {
        return false;
    }
    for (usize i = 0u; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x20u || c == 0x7fu) return false;
    }
    memcpy(out, text, length + 1u);
    return true;
}

static bool append_event(CoreAppScenario *parsed, const CoreAppScenarioEvent *event) {
    if (parsed->event_count == parsed->event_capacity) {
        u32 capacity = parsed->event_capacity == 0u ? 16u : parsed->event_capacity * 2u;
        CoreAppScenarioEvent *events;
        if (capacity > CORE_APP_SCENARIO_MAX_EVENTS) {
            capacity = CORE_APP_SCENARIO_MAX_EVENTS;
        }
        if (parsed->event_count == capacity) return false;
        events = (CoreAppScenarioEvent *)realloc(parsed->events,
                                                 capacity * sizeof(*events));
        if (!events) return false;
        parsed->events = events;
        parsed->event_capacity = capacity;
    }
    parsed->events[parsed->event_count++] = *event;
    return true;
}

CoreAppScenarioStatus core_app_scenario_parse(const char *text, usize size,
                                              CoreAppScenario *out) {
    CoreAppScenario parsed;
    const char *cursor;
    const char *end;
    bool saw_header = false;
    bool saw_seed = false;
    bool saw_dt = false;
    bool saw_tick = false;
    u32 last_tick = 0u;
    if (!out) return CORE_APP_SCENARIO_INVALID;
    scenario_clear(out);
    if (!text || size > CORE_APP_SCENARIO_MAX_BYTES ||
        memchr(text, '\0', size) != NULL) {
        return CORE_APP_SCENARIO_INVALID;
    }
    memset(&parsed, 0, sizeof(parsed));
    cursor = text;
    end = text + size;
    while (cursor < end) {
        const char *line = cursor;
        const char *newline = memchr(cursor, '\n', (usize)(end - cursor));
        usize length;
        char buffer[CORE_APP_SCENARIO_MAX_LINE + 1u];
        char tick_token[16];
        const char *tick_end;
        usize tick_length;
        char command[32];
        char fields[6][CORE_APP_SCENARIO_PATH_CAPACITY];
        u64 tick = 0u;
        int count;
        CoreAppScenarioEvent event;
        if (newline) {
            length = (usize)(newline - cursor);
            cursor = newline + 1;
        } else {
            length = (usize)(end - cursor);
            cursor = end;
        }
        if (length > 0u && line[length - 1u] == '\r') length--;
        if (length > CORE_APP_SCENARIO_MAX_LINE) goto invalid;
        if (length == 0u || line[0] == '#') continue;
        memcpy(buffer, line, length);
        buffer[length] = '\0';
        if (!saw_header) {
            if (strcmp(buffer, "core-app-scenario 1") != 0) goto invalid;
            saw_header = true;
            continue;
        }
        if (!saw_seed) {
            if (!header_u64(buffer, "seed", false, &parsed.seed)) goto invalid;
            saw_seed = true;
            continue;
        }
        if (!saw_dt) {
            if (!header_u64(buffer, "fixed-dt-ns", true, &parsed.fixed_dt_ns)) {
                goto invalid;
            }
            saw_dt = true;
            continue;
        }
        tick_end = strchr(buffer, ' ');
        if (!tick_end) goto invalid;
        tick_length = (usize)(tick_end - buffer);
        if (tick_length == 0u || tick_length >= sizeof(tick_token)) goto invalid;
        memcpy(tick_token, buffer, tick_length);
        tick_token[tick_length] = '\0';
        memset(command, 0, sizeof(command));
        memset(fields, 0, sizeof(fields));
        count = sscanf(buffer, "%*s %31s %255s %255s %255s %255s %255s %255s",
                       command, fields[0], fields[1], fields[2], fields[3],
                       fields[4], fields[5]);
        if (count < 1 || parsed.has_quit ||
            !decimal_u64(tick_token, CORE_APP_SCENARIO_MAX_TICK, &tick) ||
            tick == 0u || (saw_tick && (u32)tick < last_tick)) {
            goto invalid;
        }
        memset(&event, 0, sizeof(event));
        event.tick = (u32)tick;
        if (strcmp(command, "key") == 0 && count == 3) {
            if (strcmp(fields[1], "0") != 0 && strcmp(fields[1], "1") != 0) {
                goto invalid;
            }
            if (strcmp(fields[0], "mouse-left") == 0) {
                event.key_code = INPUT_MOUSE_LEFT;
                event.key_source = CORE_APP_SCENARIO_MOUSE_BUTTON;
            } else {
                if (!key_code(fields[0], &event.key_code)) goto invalid;
                event.key_source = CORE_APP_SCENARIO_KEYBOARD;
            }
            event.kind = CORE_APP_SCENARIO_KEY;
            event.key_down = fields[1][0] == '1';
        } else if (strcmp(command, "touch") == 0 && count == 5 &&
                   decimal_i64(fields[0], &event.touch_source) &&
                   touch_phase(fields[1], &event.touch_phase) &&
                   finite_number(fields[2], 0.0f, 1.0f, &event.x) &&
                   finite_number(fields[3], 0.0f, 1.0f, &event.y)) {
            event.kind = CORE_APP_SCENARIO_TOUCH;
        } else if (strcmp(command, "pad") == 0 && count == 4) {
            u64 pad = 0u;
            u64 axis = 0u;
            if (!decimal_u64(fields[0], 3u, &pad) ||
                !decimal_u64(fields[1], 5u, &axis) ||
                !finite_number(fields[2], -1.0f, 1.0f, &event.value)) {
                goto invalid;
            }
            event.kind = CORE_APP_SCENARIO_PAD;
            event.pad = (u32)pad;
            event.axis = (u32)axis;
        } else if (strcmp(command, "pad-button") == 0 && count == 4) {
            u64 pad = 0u;
            u64 button = 0u;
            u64 down = 0u;
            if (!decimal_u64(fields[0], INPUT_MAX_PADS - 1u, &pad) ||
                !decimal_u64(fields[1], INPUT_MAX_PAD_BUTTONS - 1u, &button) ||
                !decimal_u64(fields[2], 1u, &down)) {
                goto invalid;
            }
            event.kind = CORE_APP_SCENARIO_PAD_BUTTON;
            event.pad = (u32)pad;
            event.key_code = (i32)button;
            event.key_down = (i32)down;
        } else if (strcmp(command, "mouse-move") == 0 && count == 3) {
            if (!finite_number(fields[0], -100000.0f, 100000.0f, &event.x) ||
                !finite_number(fields[1], -100000.0f, 100000.0f, &event.y)) {
                goto invalid;
            }
            event.kind = CORE_APP_SCENARIO_MOUSE_MOVE;
        } else if (strcmp(command, "flow") == 0 && count == 3) {
            u64 key = 0u;
            if (!decimal_u64(fields[0], UINT32_MAX, &key) ||
                !finite_number(fields[1], -1.0e6f, 1.0e6f, &event.value)) {
                goto invalid;
            }
            event.kind = CORE_APP_SCENARIO_FLOW;
            event.flow_key = (u32)key;
        } else if (strcmp(command, "save") == 0 && count == 1) {
            event.kind = CORE_APP_SCENARIO_SAVE;
        } else if (strcmp(command, "save-to") == 0 && count == 2 &&
                   relative_path(event.path, fields[0])) {
            event.kind = CORE_APP_SCENARIO_SAVE_TO;
        } else if (strcmp(command, "load") == 0 && count == 1) {
            event.kind = CORE_APP_SCENARIO_LOAD;
        } else if (strcmp(command, "load-from") == 0 && count == 2 &&
                   relative_path(event.path, fields[0])) {
            event.kind = CORE_APP_SCENARIO_LOAD_FROM;
        } else if (strcmp(command, "unload") == 0 && count == 1) {
            event.kind = CORE_APP_SCENARIO_UNLOAD;
        } else if (strcmp(command, "screenshot") == 0 && count == 1) {
            event.kind = CORE_APP_SCENARIO_SCREENSHOT;
        } else if (strcmp(command, "level") == 0 && (count == 1 || count == 2)) {
            if (count == 2 && !asset_root(event.path, fields[0])) goto invalid;
            event.kind = CORE_APP_SCENARIO_LEVEL;
        } else if (strcmp(command, "audio-device") == 0) {
            const char *rest = strstr(tick_end, "audio-device") + strlen("audio-device");
            if (*rest == ' ' && !device_name(event.path, rest + 1)) goto invalid;
            if (*rest != '\0' && *rest != ' ') goto invalid;
            event.kind = CORE_APP_SCENARIO_AUDIO_DEVICE;
        } else if (strcmp(command, "voice-capture-device") == 0) {
            const char *rest =
                strstr(tick_end, "voice-capture-device") + strlen("voice-capture-device");
            if (*rest == ' ' && !device_name(event.path, rest + 1)) goto invalid;
            if (*rest != '\0' && *rest != ' ') goto invalid;
            event.kind = CORE_APP_SCENARIO_VOICE_CAPTURE_DEVICE;
        } else if (strcmp(command, "movie-play") == 0 && (count == 1 || count == 4)) {
            if (count == 4) {
                u64 blend_out = 0u;
                if (!finite_number(fields[0], 0.0f, 1000.0f, &event.x) ||
                    !finite_number(fields[1], 0.0f, 1000.0f, &event.y) ||
                    !decimal_u64(fields[2], 1u, &blend_out)) {
                    goto invalid;
                }
                event.movie_blend = true;
                event.key_down = (i32)blend_out;
            }
            event.kind = CORE_APP_SCENARIO_MOVIE_PLAY;
        } else if (strcmp(command, "movie-stop") == 0 && count == 1) {
            event.kind = CORE_APP_SCENARIO_MOVIE_STOP;
        } else if (strcmp(command, "quit") == 0 && count == 1) {
            event.kind = CORE_APP_SCENARIO_QUIT;
            parsed.has_quit = true;
        } else {
            goto invalid;
        }
        if (!append_event(&parsed, &event)) goto invalid;
        last_tick = event.tick;
        saw_tick = true;
    }
    if (!saw_header || !saw_seed || !saw_dt || !parsed.has_quit) goto invalid;
    *out = parsed;
    return CORE_APP_SCENARIO_OK;

invalid:
    scenario_clear(&parsed);
    return CORE_APP_SCENARIO_INVALID;
}

CoreAppScenarioStatus core_app_scenario_load(const char *path,
                                             CoreAppScenario *out) {
    FILE *file;
    char *bytes;
    usize size;
    CoreAppScenarioStatus status;
    if (!out) return CORE_APP_SCENARIO_INVALID;
    scenario_clear(out);
    if (!path) return CORE_APP_SCENARIO_INVALID;
    file = fopen(path, "rb");
    if (!file) return CORE_APP_SCENARIO_IO;
    bytes = (char *)malloc(CORE_APP_SCENARIO_MAX_BYTES + 1u);
    if (!bytes) {
        fclose(file);
        return CORE_APP_SCENARIO_IO;
    }
    size = fread(bytes, 1u, CORE_APP_SCENARIO_MAX_BYTES + 1u, file);
    if (ferror(file)) {
        free(bytes);
        fclose(file);
        return CORE_APP_SCENARIO_IO;
    }
    fclose(file);
    status = core_app_scenario_parse(bytes, size, out);
    free(bytes);
    return status;
}

void core_app_level_user_log_clear(CoreAppLevelUserLog *log) {
    if (!log) return;
    free(log->entries);
    memset(log, 0, sizeof(*log));
}

static bool level_user_accel(const char *token, i32 *out);

/* The optional eighth field: the held buttons, 0 or
 * CORE_APP_LEVEL_USER_BUTTON_INTERACT. A seven-field line has buttons 0. */
static bool level_user_buttons(const char *token, u32 *out) {
    u64 value = 0u;
    if (!decimal_u64(token, CORE_APP_LEVEL_USER_BUTTON_INTERACT, &value)) return false;
    *out = (u32)value;
    return true;
}

static bool level_user_view(const char *flags_token, const char *x_token, const char *y_token,
                            const char *z_token, CoreAppLevelUserIntent *intent) {
    u64 flags = 0u;
    const char *const direction_tokens[3] = {x_token, y_token, z_token};
    if (!decimal_u64(flags_token, UINT32_MAX, &flags) ||
        (flags != 0u && flags != CORE_APP_LEVEL_USER_VIEW_REQUIRED &&
         flags != (CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID))) {
        return false;
    }
    intent->view_flags = (u32)flags;
    for (u32 axis = 0u; axis < 3u; ++axis) {
        u64 value = 0u;
        u32 bits;
        if (!decimal_u64(direction_tokens[axis], UINT32_MAX, &value)) return false;
        bits = (u32)value;
        memcpy(&intent->view_direction[axis], &bits, sizeof(bits));
    }
    return true;
}

/* One line without its newline, bytes counted rather than strlen'd so an
 * embedded NUL is a hard error. False means malformed input (overlong line,
 * NUL) or a read error; *out_eof is set only when the file ended before any
 * byte of the line. */
static bool level_user_stream_read_line(FILE *file, char *buffer, usize capacity,
                                        usize *out_length, bool *out_eof) {
    usize length = 0u;
    *out_eof = false;
    for (;;) {
        int c = fgetc(file);
        if (c == EOF) {
            if (ferror(file)) return false;
            *out_eof = length == 0u;
            break;
        }
        if (c == '\n') break;
        if (c == 0 || length + 1u >= capacity) return false;
        buffer[length++] = (char)c;
    }
    buffer[length] = '\0';
    *out_length = length;
    return true;
}

CoreAppScenarioStatus core_app_level_user_log_stream_open(const char *path,
                                                          CoreAppLevelUserLogStream *stream) {
    char header[64];
    usize length = 0u;
    bool eof = false;
    if (!stream) return CORE_APP_SCENARIO_INVALID;
    memset(stream, 0, sizeof(*stream));
    if (!path) return CORE_APP_SCENARIO_INVALID;
    stream->file = fopen(path, "rb");
    if (!stream->file) return CORE_APP_SCENARIO_INVALID;
    /* the header is validated here, so a bad file fails at startup */
    if (!level_user_stream_read_line(stream->file, header, sizeof(header), &length, &eof) ||
        eof) {
        core_app_level_user_log_stream_close(stream);
        return CORE_APP_SCENARIO_INVALID;
    }
    if (length > 0u && header[length - 1u] == '\r') header[length - 1u] = '\0';
    if (strcmp(header, "core-app-level-users 1") != 0) {
        core_app_level_user_log_stream_close(stream);
        return CORE_APP_SCENARIO_INVALID;
    }
    stream->saw_header = true;
    return CORE_APP_SCENARIO_OK;
}

void core_app_level_user_log_stream_close(CoreAppLevelUserLogStream *stream) {
    if (!stream) return;
    if (stream->file) fclose(stream->file);
    memset(stream, 0, sizeof(*stream));
}

static CoreAppScenarioStatus level_user_stream_next_inner(CoreAppLevelUserLogStream *stream,
                                                          CoreAppLevelUserLogEntry *out,
                                                          bool *has_entry) {
    if (!stream || !out || !has_entry || !stream->file) return CORE_APP_SCENARIO_INVALID;
    *has_entry = false;
    if (stream->eof) return CORE_APP_SCENARIO_OK;
    for (;;) {
        char buffer[CORE_APP_SCENARIO_MAX_LINE + 2u];
        char *tokens[12];
        char *token;
        u32 token_count = 0u;
        u64 generation = 0u;
        u64 tick = 0u;
        u64 slot = 0u;
        u64 has_input = 0u;
        usize length;
        CoreAppLevelUserLogEntry entry;
        {
            bool eof = false;
            if (!level_user_stream_read_line(stream->file, buffer, sizeof(buffer), &length,
                                             &eof)) {
                return CORE_APP_SCENARIO_INVALID;
            }
            if (eof) {
                stream->eof = true;
                return stream->saw_header ? CORE_APP_SCENARIO_OK : CORE_APP_SCENARIO_INVALID;
            }
        }
        if (length > 0u && buffer[length - 1u] == '\r') buffer[--length] = '\0';
        if (length == 0u || length > CORE_APP_SCENARIO_MAX_LINE) {
            return CORE_APP_SCENARIO_INVALID;
        }
        if (!stream->saw_header) {
            if (strcmp(buffer, "core-app-level-users 1") != 0) return CORE_APP_SCENARIO_INVALID;
            stream->saw_header = true;
            continue;
        }
        token = buffer;
        for (;;) {
            char *space = strchr(token, ' ');
            if (token_count == 12u) return CORE_APP_SCENARIO_INVALID;
            tokens[token_count++] = token;
            if (!space) break;
            *space = '\0';
            token = space + 1;
        }
        memset(&entry, 0, sizeof(entry));
        if ((token_count != 7u && token_count != 8u && token_count != 12u) ||
            !decimal_u64(tokens[0], UINT64_MAX, &generation) ||
            generation == 0u || !decimal_u64(tokens[1], UINT32_MAX, &tick) || tick == 0u ||
            !decimal_u64(tokens[2], CORE_APP_LEVEL_USERS_MAX - 1u, &slot) ||
            !decimal_u64(tokens[3], UINT64_MAX, &entry.intent.session) ||
            entry.intent.session == 0u || !decimal_u64(tokens[4], 1u, &has_input) ||
            !level_user_accel(tokens[5], &entry.intent.ax) ||
            !level_user_accel(tokens[6], &entry.intent.ay) ||
            (token_count >= 8u && !level_user_buttons(tokens[7], &entry.intent.buttons)) ||
            (token_count == 12u &&
             !level_user_view(tokens[8], tokens[9], tokens[10], tokens[11], &entry.intent))) {
            return CORE_APP_SCENARIO_INVALID;
        }
        if (stream->entry_count > 0u &&
            (generation < stream->last_generation ||
             (generation == stream->last_generation && (u32)tick < stream->last_tick) ||
             (generation == stream->last_generation && (u32)tick == stream->last_tick &&
              (u32)slot <= stream->last_slot))) {
            return CORE_APP_SCENARIO_INVALID;
        }
        entry.generation = generation;
        entry.tick = (u32)tick;
        entry.intent.slot = (u32)slot;
        entry.intent.flags = CORE_APP_LEVEL_USER_PRESENT |
                             (has_input != 0u ? CORE_APP_LEVEL_USER_HAS_INPUT : 0u);
        stream->last_generation = generation;
        stream->last_tick = entry.tick;
        stream->last_slot = entry.intent.slot;
        stream->entry_count++;
        *out = entry;
        *has_entry = true;
        return CORE_APP_SCENARIO_OK;
    }
}

CoreAppScenarioStatus core_app_level_user_log_stream_next(CoreAppLevelUserLogStream *stream,
                                                          CoreAppLevelUserLogEntry *out,
                                                          bool *has_entry) {
    CoreAppScenarioStatus status;
    if (!stream || !out || !has_entry) return CORE_APP_SCENARIO_INVALID;
    if (stream->failed) return CORE_APP_SCENARIO_INVALID;
    status = level_user_stream_next_inner(stream, out, has_entry);
    if (status != CORE_APP_SCENARIO_OK) stream->failed = true;
    return status;
}

static bool level_user_log_append(CoreAppLevelUserLog *log, u32 *capacity,
                                  const CoreAppLevelUserLogEntry *entry) {
    if (log->entry_count == *capacity) {
        u32 next = *capacity == 0u ? 16u : *capacity * 2u;
        CoreAppLevelUserLogEntry *entries;
        if (next > CORE_APP_LEVEL_USER_LOG_MAX_ENTRIES) next = CORE_APP_LEVEL_USER_LOG_MAX_ENTRIES;
        if (log->entry_count == next) return false;
        entries = (CoreAppLevelUserLogEntry *)realloc(log->entries, next * sizeof(*entries));
        if (!entries) return false;
        log->entries = entries;
        *capacity = next;
    }
    log->entries[log->entry_count++] = *entry;
    return true;
}

static bool level_user_accel(const char *token, i32 *out) {
    i64 value = 0;
    if (!decimal_i64(token, &value) || value < -CORE_APP_PREDICTION_MAX_ACCEL ||
        value > CORE_APP_PREDICTION_MAX_ACCEL) {
        return false;
    }
    *out = (i32)value;
    return true;
}

CoreAppScenarioStatus core_app_level_user_log_parse(const char *text, usize size,
                                                    CoreAppLevelUserLog *out) {
    CoreAppLevelUserLog parsed;
    u32 capacity = 0u;
    const char *cursor;
    const char *end;
    bool saw_header = false;
    u64 last_generation = 0u;
    u32 last_tick = 0u;
    u32 last_slot = 0u;
    if (!out) return CORE_APP_SCENARIO_INVALID;
    core_app_level_user_log_clear(out);
    if (!text || size > CORE_APP_LEVEL_USER_LOG_MAX_BYTES ||
        memchr(text, '\0', size) != NULL) {
        return CORE_APP_SCENARIO_INVALID;
    }
    memset(&parsed, 0, sizeof(parsed));
    cursor = text;
    end = text + size;
    while (cursor < end) {
        const char *line = cursor;
        const char *newline = memchr(cursor, '\n', (usize)(end - cursor));
        usize length;
        char buffer[CORE_APP_SCENARIO_MAX_LINE + 1u];
        char *tokens[12];
        char *token;
        u32 token_count = 0u;
        u64 generation = 0u;
        u64 tick = 0u;
        u64 slot = 0u;
        u64 has_input = 0u;
        CoreAppLevelUserLogEntry entry;
        if (newline) {
            length = (usize)(newline - cursor);
            cursor = newline + 1;
        } else {
            length = (usize)(end - cursor);
            cursor = end;
        }
        if (length > 0u && line[length - 1u] == '\r') length--;
        if (length == 0u || length > CORE_APP_SCENARIO_MAX_LINE) goto invalid;
        memcpy(buffer, line, length);
        buffer[length] = '\0';
        if (!saw_header) {
            if (strcmp(buffer, "core-app-level-users 1") != 0) goto invalid;
            saw_header = true;
            continue;
        }
        token = buffer;
        for (;;) {
            char *space = strchr(token, ' ');
            if (token_count == 12u) goto invalid;
            tokens[token_count++] = token;
            if (!space) break;
            *space = '\0';
            token = space + 1;
        }
        memset(&entry, 0, sizeof(entry));
        if ((token_count != 7u && token_count != 8u && token_count != 12u) ||
            !decimal_u64(tokens[0], UINT64_MAX, &generation) ||
            generation == 0u || !decimal_u64(tokens[1], UINT32_MAX, &tick) || tick == 0u ||
            !decimal_u64(tokens[2], CORE_APP_LEVEL_USERS_MAX - 1u, &slot) ||
            !decimal_u64(tokens[3], UINT64_MAX, &entry.intent.session) ||
            entry.intent.session == 0u || !decimal_u64(tokens[4], 1u, &has_input) ||
            !level_user_accel(tokens[5], &entry.intent.ax) ||
            !level_user_accel(tokens[6], &entry.intent.ay) ||
            (token_count >= 8u && !level_user_buttons(tokens[7], &entry.intent.buttons)) ||
            (token_count == 12u &&
             !level_user_view(tokens[8], tokens[9], tokens[10], tokens[11], &entry.intent))) {
            goto invalid;
        }
        if (parsed.entry_count > 0u &&
            (generation < last_generation ||
             (generation == last_generation && (u32)tick < last_tick) ||
             (generation == last_generation && (u32)tick == last_tick &&
              (u32)slot <= last_slot))) {
            goto invalid;
        }
        entry.generation = generation;
        entry.tick = (u32)tick;
        entry.intent.slot = (u32)slot;
        entry.intent.flags = CORE_APP_LEVEL_USER_PRESENT |
                             (has_input != 0u ? CORE_APP_LEVEL_USER_HAS_INPUT : 0u);
        if (!level_user_log_append(&parsed, &capacity, &entry)) goto invalid;
        last_generation = generation;
        last_tick = entry.tick;
        last_slot = entry.intent.slot;
    }
    if (!saw_header) goto invalid;
    *out = parsed;
    return CORE_APP_SCENARIO_OK;

invalid:
    core_app_level_user_log_clear(&parsed);
    return CORE_APP_SCENARIO_INVALID;
}

CoreAppScenarioStatus core_app_level_user_log_load(const char *path,
                                                   CoreAppLevelUserLog *out) {
    FILE *file;
    char *bytes;
    usize size;
    CoreAppScenarioStatus status;
    if (!out) return CORE_APP_SCENARIO_INVALID;
    core_app_level_user_log_clear(out);
    if (!path) return CORE_APP_SCENARIO_INVALID;
    file = fopen(path, "rb");
    if (!file) return CORE_APP_SCENARIO_IO;
    bytes = (char *)malloc(CORE_APP_LEVEL_USER_LOG_MAX_BYTES + 1u);
    if (!bytes) {
        fclose(file);
        return CORE_APP_SCENARIO_IO;
    }
    size = fread(bytes, 1u, CORE_APP_LEVEL_USER_LOG_MAX_BYTES + 1u, file);
    if (ferror(file)) {
        free(bytes);
        fclose(file);
        return CORE_APP_SCENARIO_IO;
    }
    fclose(file);
    status = core_app_level_user_log_parse(bytes, size, out);
    free(bytes);
    return status;
}
