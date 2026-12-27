#pragma once

#include "core_app_network.h"

#include <stdio.h>
#include <core/types.h>

#define CORE_APP_SCENARIO_MAX_BYTES (64u * 1024u)
#define CORE_APP_SCENARIO_MAX_EVENTS 4096u
#define CORE_APP_SCENARIO_MAX_LINE 511u
#define CORE_APP_SCENARIO_PATH_CAPACITY 256u
#define CORE_APP_SCENARIO_MAX_TICK 1048576u

typedef enum CoreAppScenarioKind {
    CORE_APP_SCENARIO_KEY = 1,
    CORE_APP_SCENARIO_TOUCH,
    CORE_APP_SCENARIO_PAD,
    CORE_APP_SCENARIO_FLOW,
    CORE_APP_SCENARIO_SAVE,
    CORE_APP_SCENARIO_SAVE_TO,
    CORE_APP_SCENARIO_LOAD,
    CORE_APP_SCENARIO_LOAD_FROM,
    CORE_APP_SCENARIO_UNLOAD,
    CORE_APP_SCENARIO_SCREENSHOT,
    CORE_APP_SCENARIO_QUIT,
    CORE_APP_SCENARIO_LEVEL,
    /* Switch the playback device: path holds the name, "" for the default. */
    CORE_APP_SCENARIO_AUDIO_DEVICE,
    /* Switch the voice capture device: path holds the name, "" for the
     * default. */
    CORE_APP_SCENARIO_VOICE_CAPTURE_DEVICE,
    CORE_APP_SCENARIO_PAD_BUTTON,
    /* Relative mouse motion this tick: x = dx, y = dy (|d| <= 100000). */
    CORE_APP_SCENARIO_MOUSE_MOVE,
    /* Start / stop the --movie sequence (PlaySequence / StopSequence).
     * movie-play may give the PlaySequence node's blend ports: movie_blend
     * with x = BlendPosSpeed, y = BlendRotSpeed (both in [0, 1000]) and
     * key_down = PerformBlendOut (0 or 1). */
    CORE_APP_SCENARIO_MOVIE_PLAY,
    CORE_APP_SCENARIO_MOVIE_STOP
} CoreAppScenarioKind;

typedef enum CoreAppScenarioKeySource {
    CORE_APP_SCENARIO_KEYBOARD = 0,
    CORE_APP_SCENARIO_MOUSE_BUTTON = 1
} CoreAppScenarioKeySource;

/* The audio layer refuses names of 128 bytes or more. */
#define CORE_APP_SCENARIO_DEVICE_NAME_MAX 127u

typedef enum CoreAppScenarioTouchPhase {
    CORE_APP_SCENARIO_TOUCH_DOWN = 1,
    CORE_APP_SCENARIO_TOUCH_MOVE,
    CORE_APP_SCENARIO_TOUCH_UP,
    CORE_APP_SCENARIO_TOUCH_CANCEL
} CoreAppScenarioTouchPhase;

typedef struct CoreAppScenarioEvent {
    u32 tick;
    CoreAppScenarioKind kind;
    i32 key_code;
    i32 key_down;
    CoreAppScenarioKeySource key_source;
    i64 touch_source;
    CoreAppScenarioTouchPhase touch_phase;
    f32 x;
    f32 y;
    u32 pad;
    u32 axis;
    f32 value;
    u32 flow_key;
    bool movie_blend;
    char path[CORE_APP_SCENARIO_PATH_CAPACITY];
} CoreAppScenarioEvent;

typedef struct CoreAppScenario {
    CoreAppScenarioEvent *events;
    u32 event_count;
    u32 event_capacity;
    u64 seed;
    u64 fixed_dt_ns;
    bool has_quit;
} CoreAppScenario;

typedef enum CoreAppScenarioStatus {
    CORE_APP_SCENARIO_OK = 0,
    CORE_APP_SCENARIO_INVALID,
    CORE_APP_SCENARIO_IO
} CoreAppScenarioStatus;

CoreAppScenarioStatus core_app_scenario_parse(const char *text, usize size,
                                              CoreAppScenario *out);
CoreAppScenarioStatus core_app_scenario_load(const char *path,
                                             CoreAppScenario *out);

/* Level user input log (--level-users-record / --level-users-replay). Text:
 * the first line is exactly "core-app-level-users 1", then one line per
 * present slot per tick, "<generation> <tick> <slot> <session> <has_input>
 * <ax> <ay> [<buttons> [<view_flags> <view_x_bits> <view_y_bits>
 * <view_z_bits>]]", with exactly 7, 8 or 12 fields, single spaces, optional
 * CR before LF, no blank or comment lines. generation and session are
 * non-zero u64, tick is a non-zero u32, slot is below
 * CORE_APP_LEVEL_USERS_MAX, has_input is 0 or 1 and ax, ay are within
 * +-CORE_APP_PREDICTION_MAX_ACCEL. buttons is 0 or 1. view_flags is 0, 1 or
 * 3 and each direction component is its f32 bit pattern as a decimal u32;
 * legacy 7/8-field lines have zero view flags and direction. (generation,
 * tick) never decreases and slots strictly ascend within one (generation,
 * tick). */
#define CORE_APP_LEVEL_USER_LOG_MAX_BYTES (64u * 1024u)
#define CORE_APP_LEVEL_USER_LOG_MAX_ENTRIES 4096u

typedef struct CoreAppLevelUserLogEntry {
    u64 generation;
    u32 tick;
    CoreAppLevelUserIntent intent; /* flags has PRESENT, plus HAS_INPUT */
} CoreAppLevelUserLogEntry;

typedef struct CoreAppLevelUserLog {
    CoreAppLevelUserLogEntry *entries;
    u32 entry_count;
} CoreAppLevelUserLog;

/* Both clear *out first (freeing what it held, so it must be zeroed or a
 * previous result) and fill it only on OK; on failure it holds no entries.
 * More than the byte or entry cap is INVALID. */
CoreAppScenarioStatus core_app_level_user_log_parse(const char *text, usize size,
                                                    CoreAppLevelUserLog *out);
CoreAppScenarioStatus core_app_level_user_log_load(const char *path,
                                                   CoreAppLevelUserLog *out);
void core_app_level_user_log_clear(CoreAppLevelUserLog *log);

/* Streaming reader for the same format, for --level-users-replay. Unlike
 * the whole-file parser it has no byte or entry cap: a long run records more
 * than 4096 entries and must still replay. Every line is validated exactly
 * as core_app_level_user_log_parse does, including the ordering rules. */
typedef struct CoreAppLevelUserLogStream {
    FILE *file;
    bool saw_header;
    bool eof;
    bool failed;
    u64 last_generation;
    u32 last_tick;
    u32 last_slot;
    u64 entry_count;
} CoreAppLevelUserLogStream;

/* Opens the file and validates the header line. NULL path or a missing file
 * is INVALID. close is idempotent and also closes a stream whose open
 * failed; it must not be used before open. */
CoreAppScenarioStatus core_app_level_user_log_stream_open(const char *path,
                                                          CoreAppLevelUserLogStream *stream);
void core_app_level_user_log_stream_close(CoreAppLevelUserLogStream *stream);
/* The next entry, in file order. On OK, *has_entry tells whether one was
 * produced; at end of file it is false and later calls keep returning it.
 * A malformed line, a line over CORE_APP_SCENARIO_MAX_LINE, a missing
 * header or a read error is INVALID, and the stream then only yields
 * INVALID. */
CoreAppScenarioStatus core_app_level_user_log_stream_next(CoreAppLevelUserLogStream *stream,
                                                          CoreAppLevelUserLogEntry *out,
                                                          bool *has_entry);
