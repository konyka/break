# System Console Core Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ship a CVar + command console (`break_console`) that `core_app` and `editor` actually link and use: cfg files, `+name=value` command-line overrides, and an editor command input with completion.

**Architecture:** Move `break_cvar.c` out of the crypto-gated `break_system` into a new crypto-free static library `break_console`, extend the CVar API additively, add a command registry + line executor + completion + argv parser in `break_console.c`, then wire it into `core_app` startup and an editor bottom-row command field. Spec: `docs/superpowers/specs/2026-12-06-system-console-design.md`.

**Tech Stack:** C11, CMake, CTest, repo `tests/test_framework.h`, myui widgets (`my_edit`), CMake `-P` process tests.

## Global Constraints

- C11 for all new library code; `set_property(TARGET <t> PROPERTY C_STANDARD 11)`.
- Naming: `break_console*` / `BreakConsole*`, `break_cvar*` / `BreakCVar*`, Google C style as in surrounding files. Every identifier, string, file name and comment must pass the repository naming contract. Check: `cmake -DREPOSITORY_ROOT=$PWD -DSTAGE=4 -P engine/tests/test_repo_naming_contract.cmake`.
- `break_console` must not depend on crypto, Lua, RHI or myui, and must be built when `BREAK_ENABLE_CRYPTO=OFF`.
- `break_console` must NOT compile `src/platform/platform_fs.c` (engine already owns it; duplicate symbols). Standalone tests compile `platform_fs.c` inline, as `test_break_cvar` does today.
- `engine`, `engine_demo`, `dxx_break` must not link `break_console`.
- Existing `break_cvar.h` API and behaviour stay unchanged (additive only). Existing `test_break_cvar` cases must keep passing unmodified.
- Bounds: 128 commands; line ≤ 1024 bytes; ≤ 32 args; output line ≤ 255 bytes (truncated with `...`); exec file ≤ 64 KiB, UTF-8; exec nesting ≤ 8; `find` prints ≤ 64 rows; help text ≤ 127 bytes.
- Owner-thread only, no locks; no heap allocation on the execute path except the exec file buffer.
- All new editor UI text goes through `break_editor_tr` with en-US and zh-CN entries.
- Full test runs must use a single-config build: `cmake -S engine -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON`. Known-OK skips: `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, `test_core_app_nm_symbol_missing_unsupported`.

## File Structure

- `engine/src/system/break_cvar.h` — modify: add flags, `help` field, `lock_startup`, `enumerate`, `format`, `reset`, `describe`, `save_archived`.
- `engine/src/system/break_cvar.c` — modify: implement the above.
- `engine/src/system/break_console.h` — create: console API.
- `engine/src/system/break_console.c` — create: commands, tokenizer, executor, built-ins, exec, completion, argv.
- `engine/CMakeLists.txt` — modify: new `break_console` target; `break_system` links it; tests; `core_app_runtime` and `editor` link it.
- `engine/tests/test_break_cvar.c` — modify: append new cases.
- `engine/tests/test_break_console.c` — create.
- `engine/tests/test_break_console_target_contract.cmake` — create.
- `engine/tests/test_break_system_target_contract.cmake` — modify: `break_cvar.c` now owned by `break_console`.
- `engine/apps/core_app/main.c` — modify: console bootstrap, `--config`, `+` args, help text.
- `engine/tests/test_core_app_target_contract.cmake` — modify: console CLI cases.
- `engine/apps/editor/editor_panel_console.c` — create: command field panel.
- `engine/apps/editor/editor_shell_internal.h`, `engine/apps/editor/editor_panels.c`, `engine/apps/editor/editor_panels.h` — modify: create/build/destroy the panel, console accessor, test accessor.
- `engine/src/editor/editor_i18n.h`, `engine/src/editor/editor_i18n_tables.c` — modify: new strings.
- `engine/tests/test_editor_shell.c` — modify: console panel tests.
- `docs/design/system_extensions.md`, `docs/cross_engine/missing_capabilities.md`, `docs/Implementation_Status.md` — modify (Task 6).

---

### Task 1: Split `break_console` library and extend CVar API

**Files:**
- Modify: `engine/src/system/break_cvar.h`, `engine/src/system/break_cvar.c`
- Modify: `engine/CMakeLists.txt:736-747` (library block) and `:8553-8558` (test_break_cvar)
- Modify: `engine/tests/test_break_cvar.c`
- Modify: `engine/tests/test_break_system_target_contract.cmake:36-45`
- Create: `engine/tests/test_break_console_target_contract.cmake`

**Interfaces:**
- Produces (in `break_cvar.h`):
  ```c
  enum {
      BREAK_CVAR_READONLY = 1u << 0,
      BREAK_CVAR_CHEAT = 1u << 1,
      BREAK_CVAR_ARCHIVE = 1u << 3,
      BREAK_CVAR_REQUIRE_RESTART = 1u << 4 /* bit 2 stays unknown: an existing test registers flags=4u and expects INVALID */
  };
  #define BREAK_CVAR_HELP_CAPACITY 128u
  #define BREAK_CVAR_FORMAT_CAPACITY 160u
  /* BreakCVarDesc gains, appended at the end: */
  const char *help; /* NULL or <= 127 bytes, copied at register */
  typedef struct BreakCVarInfo {
      const char *name; BreakCVarType type; u32 flags; const char *help;
      i64 min_integer; i64 max_integer; f64 min_number; f64 max_number;
  } BreakCVarInfo;
  typedef bool (*BreakCVarVisitFn)(const char *name, void *user); /* false stops */
  void break_cvar_lock_startup(BreakCVarRegistry *registry);
  bool break_cvar_startup_locked(const BreakCVarRegistry *registry);
  BreakCVarStatus break_cvar_reset(BreakCVarRegistry *registry, const char *name, bool allow_cheat);
  BreakCVarStatus break_cvar_describe(const BreakCVarRegistry *registry, const char *name, BreakCVarInfo *out_info);
  BreakCVarStatus break_cvar_format(const BreakCVarRegistry *registry, const char *name, char *buffer, usize capacity);
  BreakCVarStatus break_cvar_parse_set(BreakCVarRegistry *registry, const char *name, const char *text, bool allow_cheat);
  u32 break_cvar_enumerate(const BreakCVarRegistry *registry, const char *prefix, BreakCVarVisitFn visit, void *user);
  BreakCVarStatus break_cvar_save_archived(const BreakCVarRegistry *registry, const char *path);
  bool break_cvar_exists(const BreakCVarRegistry *registry, const char *name);
  ```
  Semantics:
  - `lock_startup`: irreversible. After it, `set`, `reset`, `parse_set` and `load` of a `REQUIRE_RESTART` entry return `BREAK_CVAR_REJECTED`; `load` stays transactional (no value changes on rejection).
  - `reset`: restores the registered default through the same path as `set` (cheat/readonly/restart checks, changed callback).
  - `format`: bool → `true`/`false` (same words as the cfg format), int → `%lld`, float → shortest of `%.15g`/`%.16g`/`%.17g` that round-trips, string → raw. `BREAK_CVAR_OVERLOAD` if it does not fit `capacity`; `BREAK_CVAR_FAILED` for an unknown name.
  - `parse_set`: parses `text` with exactly the cfg-line rules of `cvar_parse_line` (bool `true|false`; also accept `1|0` for bool; strict `strtoll`/`strtod`; strings verbatim) then behaves like `set`. Unknown name → `BREAK_CVAR_FAILED`; bad text → `BREAK_CVAR_INVALID`.
  - `enumerate`: visits names starting with `prefix` (NULL or "" = all) in ascending `strcmp` order; returns the number of matches (including ones after `visit` returned false).
  - `save_archived`: same file format as `save`, only entries with `BREAK_CVAR_ARCHIVE` and not `READONLY`.
  - `register`: accepts the two new flags; rejects `help` longer than 127 bytes or not valid UTF-8 with `BREAK_CVAR_INVALID`; stores a default copy for `reset`.

- [ ] **Step 1: Write failing CVar tests**

Append to `engine/tests/test_break_cvar.c` before `TEST_MAIN_BEGIN()` and register them with `RUN_TEST` at the end of the list:

```c
TEST(archive_flag_limits_save_archived) {
    char path[512];
    BreakCVarRegistry *r = break_cvar_create(4u);
    BreakCVarDesc d = desc("keep", BREAK_CVAR_INT);
    ASSERT_NOT_NULL(r);
    d.flags = BREAK_CVAR_ARCHIVE;
    d.default_value.integer = 7;
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "skip", 3, 0, 10, 0u, NULL), BREAK_CVAR_OK);
    test_tmp(path, sizeof(path), "cvar_archive.cfg");
    ASSERT_EQ(break_cvar_save_archived(r, path), BREAK_CVAR_OK);
    {
        FILE *f = fopen(path, "rb");
        char text[128] = {0};
        ASSERT_NOT_NULL(f);
        (void)fread(text, 1u, sizeof(text) - 1u, f);
        fclose(f);
        ASSERT_STR_EQ(text, "keep=7\n");
    }
    remove(path);
    break_cvar_destroy(r);
}

TEST(require_restart_rejected_after_lock_and_load_stays_atomic) {
    char path[512];
    BreakCVarValue v = { .integer = 5 };
    BreakCVarValue out;
    BreakCVarRegistry *r = break_cvar_create(4u);
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "restart", 1, 0, 10, BREAK_CVAR_REQUIRE_RESTART, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "live", 1, 0, 10, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "restart", v, false), BREAK_CVAR_OK);
    ASSERT_FALSE(break_cvar_startup_locked(r));
    break_cvar_lock_startup(r);
    ASSERT_TRUE(break_cvar_startup_locked(r));
    v.integer = 6;
    ASSERT_EQ(break_cvar_set(r, "restart", v, false), BREAK_CVAR_REJECTED);
    ASSERT_EQ(break_cvar_reset(r, "restart", false), BREAK_CVAR_REJECTED);
    ASSERT_EQ(break_cvar_parse_set(r, "restart", "6", false), BREAK_CVAR_REJECTED);
    test_tmp(path, sizeof(path), "cvar_restart.cfg");
    {
        FILE *f = fopen(path, "wb");
        ASSERT_NOT_NULL(f);
        fputs("live=9\nrestart=8\n", f);
        fclose(f);
    }
    ASSERT_EQ(break_cvar_load(r, path, false), BREAK_CVAR_REJECTED);
    ASSERT_EQ(break_cvar_get(r, "live", BREAK_CVAR_INT, &out), BREAK_CVAR_OK);
    ASSERT_EQ(out.integer, 1);
    ASSERT_EQ(break_cvar_get(r, "restart", BREAK_CVAR_INT, &out), BREAK_CVAR_OK);
    ASSERT_EQ(out.integer, 5);
    remove(path);
    break_cvar_destroy(r);
}

TEST(help_describe_reset_and_exists) {
    BreakCVarInfo info;
    BreakCVarValue v = { .integer = 9 };
    BreakCVarValue out;
    char long_help[200];
    BreakCVarRegistry *r = break_cvar_create(4u);
    BreakCVarDesc d = desc("speed", BREAK_CVAR_INT);
    ASSERT_NOT_NULL(r);
    d.default_value.integer = 2;
    d.min_integer = 0;
    d.max_integer = 10;
    d.help = "movement speed";
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
    ASSERT_TRUE(break_cvar_exists(r, "speed"));
    ASSERT_FALSE(break_cvar_exists(r, "nope"));
    ASSERT_EQ(break_cvar_describe(r, "speed", &info), BREAK_CVAR_OK);
    ASSERT_STR_EQ(info.name, "speed");
    ASSERT_STR_EQ(info.help, "movement speed");
    ASSERT_EQ(info.type, BREAK_CVAR_INT);
    ASSERT_EQ(info.max_integer, 10);
    ASSERT_EQ(break_cvar_describe(r, "nope", &info), BREAK_CVAR_FAILED);
    ASSERT_EQ(break_cvar_set(r, "speed", v, false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_reset(r, "speed", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "speed", BREAK_CVAR_INT, &out), BREAK_CVAR_OK);
    ASSERT_EQ(out.integer, 2);
    memset(long_help, 'h', sizeof(long_help) - 1u);
    long_help[sizeof(long_help) - 1u] = '\0';
    d = desc("other", BREAK_CVAR_INT);
    d.help = long_help;
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_INVALID);
    break_cvar_destroy(r);
}

TEST(format_and_parse_set_roundtrip_every_type) {
    char text[BREAK_CVAR_FORMAT_CAPACITY];
    char tiny[3];
    BreakCVarValue out;
    BreakCVarRegistry *r = break_cvar_create(8u);
    BreakCVarDesc b = desc("flag", BREAK_CVAR_BOOL);
    BreakCVarDesc s = desc("label", BREAK_CVAR_STRING);
    ASSERT_NOT_NULL(r);
    s.default_value.string = "two words";
    ASSERT_EQ(break_cvar_register(r, &b), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_register(r, &s), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "count", 3, -5, 500, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_float(r, "ratio", 0.1), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_format(r, "flag", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "false");
    ASSERT_EQ(break_cvar_parse_set(r, "flag", "1", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_format(r, "flag", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "true");
    ASSERT_EQ(break_cvar_parse_set(r, "count", "-4", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_format(r, "count", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "-4");
    ASSERT_EQ(break_cvar_format(r, "ratio", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "0.1");
    ASSERT_EQ(break_cvar_parse_set(r, "ratio", text, false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "ratio", BREAK_CVAR_FLOAT, &out), BREAK_CVAR_OK);
    ASSERT_TRUE(out.number == 0.1);
    ASSERT_EQ(break_cvar_format(r, "label", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "two words");
    ASSERT_EQ(break_cvar_format(r, "label", tiny, sizeof(tiny)), BREAK_CVAR_OVERLOAD);
    ASSERT_EQ(break_cvar_format(r, "missing", text, sizeof(text)), BREAK_CVAR_FAILED);
    ASSERT_EQ(break_cvar_parse_set(r, "count", "4x", false), BREAK_CVAR_INVALID);
    ASSERT_EQ(break_cvar_parse_set(r, "count", "501", false), BREAK_CVAR_OVERLOAD);
    ASSERT_EQ(break_cvar_parse_set(r, "flag", "yes", false), BREAK_CVAR_INVALID);
    ASSERT_EQ(break_cvar_parse_set(r, "missing", "1", false), BREAK_CVAR_FAILED);
    break_cvar_destroy(r);
}

typedef struct VisitLog { char names[8][BREAK_CVAR_NAME_CAPACITY]; u32 count; u32 stop_after; } VisitLog;
static bool visit_record(const char *name, void *user) {
    VisitLog *log = (VisitLog *)user;
    if (log->count < 8u) snprintf(log->names[log->count], BREAK_CVAR_NAME_CAPACITY, "%s", name);
    log->count++;
    return log->stop_after == 0u || log->count < log->stop_after;
}

TEST(enumerate_is_sorted_filtered_and_counts_all_matches) {
    VisitLog log;
    BreakCVarRegistry *r = break_cvar_create(8u);
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "net.b", 0, 0, 1, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "app.z", 0, 0, 1, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "net.a", 0, 0, 1, 0u, NULL), BREAK_CVAR_OK);
    memset(&log, 0, sizeof(log));
    ASSERT_EQ(break_cvar_enumerate(r, "net.", visit_record, &log), 2u);
    ASSERT_EQ(log.count, 2u);
    ASSERT_STR_EQ(log.names[0], "net.a");
    ASSERT_STR_EQ(log.names[1], "net.b");
    memset(&log, 0, sizeof(log));
    log.stop_after = 1u;
    ASSERT_EQ(break_cvar_enumerate(r, NULL, visit_record, &log), 3u);
    ASSERT_EQ(log.count, 1u);
    ASSERT_STR_EQ(log.names[0], "app.z");
    break_cvar_destroy(r);
}
```

Note: the existing `add_float(r, name, initial)` helper registers range −2..2, so 0.1 is valid.

- [ ] **Step 2: Run to confirm RED**

```bash
cd /home/timeshift/opensource/break/.worktrees/system-console
cmake -S engine -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON > /tmp/sc_cfg.log
cmake --build build -j16 --target test_break_cvar 2>&1 | grep -m5 error
```
Expected: compile errors (`BREAK_CVAR_ARCHIVE` undeclared, `break_cvar_save_archived` implicit declaration, no member `help`).

- [ ] **Step 3: Implement the CVar extensions**

In `break_cvar.h`: add the enum values, capacity macros, `help` member at the end of `BreakCVarDesc`, `BreakCVarInfo`, `BreakCVarVisitFn` and the prototypes listed under Interfaces.

In `break_cvar.c`:
- `BreakCVarEntry` gains `char help[BREAK_CVAR_HELP_CAPACITY]; BreakCVarValue default_value; char default_string[BREAK_CVAR_STRING_CAPACITY];`.
- `BreakCVarRegistry` gains `bool startup_locked;`.
- `break_cvar_register`: widen the flag mask to all four flags; validate `help` (`strlen < BREAK_CVAR_HELP_CAPACITY` and `break_system_utf8_valid`); copy help; store the default (strings copied into `default_string`, `default_value.string` pointing at it).
- `cvar_apply`: add `bool locked` handling — add a parameter `const BreakCVarRegistry *registry` or read the flag through the caller. Concretely change the signature to `static BreakCVarStatus cvar_apply(BreakCVarEntry *entry, BreakCVarValue value, bool allow_cheat, bool from_config, bool locked)` and at the top:
  ```c
  if (locked && (entry->flags & BREAK_CVAR_REQUIRE_RESTART)) {
      BreakCVarEntry probe = *entry;
      if (entry->type == BREAK_CVAR_STRING) {
          if (!value.string || strcmp(entry->string, value.string) != 0) return BREAK_CVAR_REJECTED;
      } else {
          probe.value = value;
          if (!cvar_values_equal(entry, &probe)) return BREAK_CVAR_REJECTED;
      }
  }
  ```
  (Setting a restart CVar to its current value is a no-op, not an error.) Pass `registry->startup_locked` from `break_cvar_set` and `cvar_parse_line`.
- Factor the value parser out of `cvar_parse_line` into `static BreakCVarStatus cvar_parse_text(const BreakCVarEntry *entry, const char *text, BreakCVarValue *out)` (bool additionally accepts `"1"`/`"0"`), and use it from both `cvar_parse_line` and the new `break_cvar_parse_set`.
- `break_cvar_parse_set`: validate args like `set`, find the entry (`BREAK_CVAR_FAILED` if missing), `cvar_parse_text`, then the same notify logic as `break_cvar_set` (extract the post-apply notify block of `break_cvar_set` into `static BreakCVarStatus cvar_set_entry(BreakCVarRegistry *, i32 index, BreakCVarValue, bool allow_cheat)` and call it from `set`, `parse_set` and `reset`).
- `break_cvar_reset`: `cvar_set_entry(registry, index, entry->default_value, allow_cheat)`; for strings pass `default_string`.
- `break_cvar_format`:
  ```c
  case BREAK_CVAR_FLOAT:
      for (int precision = 15; precision <= 17; ++precision) {
          written = snprintf(buffer, capacity, "%.*g", precision, entry->value.number);
          if (written < 0 || (usize)written >= capacity) return BREAK_CVAR_OVERLOAD;
          if (strtod(buffer, NULL) == entry->value.number) break;
      }
      break;
  ```
- `break_cvar_enumerate`: collect matching entry indices into a local `u32 order[BREAK_CVAR_HARD_MAX]`, insertion-sort by `strcmp`, call `visit` until it returns false, return the match count.
- `break_cvar_save_archived`: factor the body of `break_cvar_save` into `static BreakCVarStatus cvar_save_filtered(const BreakCVarRegistry *, const char *path, u32 required_flags)`; `save` passes 0, `save_archived` passes `BREAK_CVAR_ARCHIVE`.
- `break_cvar_lock_startup` sets the flag; `break_cvar_startup_locked` reads it; `break_cvar_exists` is `cvar_find(...) >= 0`; `break_cvar_describe` fills `BreakCVarInfo` with pointers into the entry.

- [ ] **Step 4: Split the CMake target**

Replace the block at `engine/CMakeLists.txt:736-747` with:

```cmake
# System console core: CVar registry + command console. Crypto-free; linked by
# core_app_runtime and editor. engine, engine_demo and dxx_break never link it
# (test_break_console_target_contract). platform_fs symbols come from the
# consumer's engine link (or the test's inline platform_fs.c).
add_library(break_console STATIC
    src/system/break_cvar.c
    src/system/break_console.c)
set_property(TARGET break_console PROPERTY C_STANDARD 11)
target_include_directories(break_console PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(NOT WIN32)
    target_link_libraries(break_console PUBLIC m)
endif()

# P11 system extensions remain an opt-in library; the engine never links it.
if(TARGET break_integrity)
    add_library(break_system STATIC
        src/system/break_xml.c
        src/system/break_plugin.c
        src/platform/platform_dynamic.c)
    set_property(TARGET break_system PROPERTY C_STANDARD 11)
    target_include_directories(break_system PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_system PUBLIC break_crypto ${CMAKE_DL_LIBS})
    target_link_libraries(break_system PUBLIC break_console)
endif()
```

Create an empty-but-compilable `engine/src/system/break_console.c` in this task:

```c
#include <system/break_console.h>
```

and a minimal `engine/src/system/break_console.h`:

```c
#pragma once

#include <system/break_cvar.h>
```

(Task 2 fills both.)

Move `test_break_cvar` out of the `if(TARGET break_system)` block so it runs without crypto: delete it at `:8553-8558` and add, inside `if(ENGINE_BUILD_TESTS)` next to `test_platform_fs_write` (`~:8531`):

```cmake
    add_executable(test_break_cvar tests/test_break_cvar.c
        src/platform/platform_fs.c)
    target_include_directories(test_break_cvar PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_cvar PRIVATE break_console)
    add_test(NAME test_break_cvar COMMAND test_break_cvar)
    set_tests_properties(test_break_cvar PROPERTIES LABELS "headless;system")

    add_test(NAME test_break_console_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_console_target_contract.cmake)
    set_tests_properties(test_break_console_target_contract PROPERTIES
        LABELS "headless;system;platform_contract")
```

- [ ] **Step 5: Update the system contract and add the console contract**

In `test_break_system_target_contract.cmake`, change the ownership loop so `src/system/break_cvar.c` is checked against the `break_console` block and the other three against `break_system`:

```cmake
string(FIND "${cmake_text}" "add_library(break_console STATIC" console_pos)
if(console_pos LESS 0 OR console_pos GREATER system_pos)
    message(FATAL_ERROR "break_console must be defined before break_system")
endif()
string(FIND "${cmake_text}" "src/system/break_cvar.c" cvar_pos)
if(cvar_pos LESS console_pos OR cvar_pos GREATER system_pos)
    message(FATAL_ERROR "src/system/break_cvar.c is not owned by break_console")
endif()
foreach(src IN ITEMS
        src/system/break_xml.c
        src/system/break_plugin.c
        src/platform/platform_dynamic.c)
    string(FIND "${cmake_text}" "${src}" src_pos)
    if(src_pos LESS 0 OR src_pos LESS system_pos)
        message(FATAL_ERROR "${src} is not owned by break_system")
    endif()
endforeach()
if(NOT cmake_text MATCHES "target_link_libraries\\(break_system PUBLIC break_console\\)")
    message(FATAL_ERROR "break_system must keep exporting the CVar API through break_console")
endif()
```

(Leave the rest of the file unchanged.)

Create `engine/tests/test_break_console_target_contract.cmake`:

```cmake
if(NOT DEFINED ENGINE_CMAKE)
    message(FATAL_ERROR "ENGINE_CMAKE is required")
endif()
file(READ "${ENGINE_CMAKE}" cmake_text)

string(FIND "${cmake_text}" "add_library(break_console STATIC" console_pos)
string(FIND "${cmake_text}" "if(TARGET break_integrity)" crypto_gate_pos)
string(FIND "${cmake_text}" "if(ENGINE_BUILD_TESTS)" tests_pos)
if(console_pos LESS 0)
    message(FATAL_ERROR "missing formal target break_console")
endif()
if(tests_pos GREATER_EQUAL 0 AND console_pos GREATER tests_pos)
    message(FATAL_ERROR "break_console must exist independently of ENGINE_BUILD_TESTS")
endif()
string(SUBSTRING "${cmake_text}" ${console_pos} 600 console_block)
if(console_block MATCHES "platform_fs\\.c")
    message(FATAL_ERROR "break_console must not compile platform_fs.c (engine owns it)")
endif()
if(console_block MATCHES "break_crypto|break_lua|myui|engine_rhi")
    message(FATAL_ERROR "break_console must stay free of crypto/Lua/myui/RHI")
endif()
if(NOT cmake_text MATCHES "set_property\\(TARGET break_console PROPERTY C_STANDARD 11\\)")
    message(FATAL_ERROR "break_console does not pin C11")
endif()
# Defined at top level, not inside the crypto gate.
string(SUBSTRING "${cmake_text}" 0 ${console_pos} before_console)
string(REGEX MATCHALL "\nif\\(" opens "${before_console}")
string(REGEX MATCHALL "\nendif\\(" closes "${before_console}")
list(LENGTH opens open_count)
list(LENGTH closes close_count)
if(NOT open_count EQUAL close_count)
    message(FATAL_ERROR "break_console must be defined at top level (not inside an if block)")
endif()

string(REGEX MATCHALL "target_link_libraries\\((engine|engine_demo|dxx_break)[ \t\n][^)]*\\)" core_links "${cmake_text}")
foreach(line IN LISTS core_links)
    if(line MATCHES "break_console")
        message(FATAL_ERROR "break_console leaked into a core consumer: ${line}")
    endif()
endforeach()

if(DEFINED REQUIRE_CONSUMERS AND REQUIRE_CONSUMERS)
    if(NOT cmake_text MATCHES "target_link_libraries\\(core_app_runtime PUBLIC[^)]*break_console")
        message(FATAL_ERROR "core_app_runtime must link break_console")
    endif()
    if(NOT cmake_text MATCHES "target_link_libraries\\(editor PRIVATE[^)]*break_console")
        message(FATAL_ERROR "editor must link break_console")
    endif()
endif()
```

(`REQUIRE_CONSUMERS` is switched on in Task 4 once both consumers link it.)

- [ ] **Step 6: Build and run GREEN**

```bash
cmake -S engine -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON > /tmp/sc_cfg.log
cmake --build build -j16 --target test_break_cvar test_break_xml test_break_plugin 2>&1 | grep -E " error|warning:" | head
ctest --test-dir build -R "test_break_cvar|test_break_console_target_contract|test_break_system_target_contract|test_break_plugin|test_break_xml" --output-on-failure
```
Expected: all selected tests PASS; `test_break_cvar` shows `17 passed, 0 failed`.

Also confirm crypto-free build:
```bash
cmake -S engine -B /tmp/sc-nocrypto -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON -DBREAK_ENABLE_CRYPTO=OFF > /tmp/sc_nc.log && cmake --build /tmp/sc-nocrypto -j16 --target test_break_cvar && ctest --test-dir /tmp/sc-nocrypto -R "^test_break_cvar$"
```
Expected: PASS.

- [ ] **Step 7: Commit**

```bash
git add engine/src/system engine/CMakeLists.txt engine/tests/test_break_cvar.c engine/tests/test_break_system_target_contract.cmake engine/tests/test_break_console_target_contract.cmake
git commit -m "system: split crypto-free break_console and extend the CVar API"
```

---

### Task 2: Console commands, tokenizer, executor, built-ins and completion

**Files:**
- Modify: `engine/src/system/break_console.h`, `engine/src/system/break_console.c`
- Create: `engine/tests/test_break_console.c`
- Modify: `engine/CMakeLists.txt` (register test next to `test_break_cvar`)

**Interfaces:**
- Consumes: Task 1 CVar API.
- Produces (`break_console.h`):
  ```c
  #define BREAK_CONSOLE_MAX_COMMANDS 128u
  #define BREAK_CONSOLE_LINE_CAPACITY 1024u
  #define BREAK_CONSOLE_MAX_ARGS 32u
  #define BREAK_CONSOLE_OUTPUT_CAPACITY 256u
  #define BREAK_CONSOLE_EXEC_MAX_BYTES (64u * 1024u)
  #define BREAK_CONSOLE_EXEC_MAX_DEPTH 8u
  #define BREAK_CONSOLE_FIND_MAX_ROWS 64u
  typedef enum BreakConsoleStatus {
      BREAK_CONSOLE_OK = 0, BREAK_CONSOLE_INVALID, BREAK_CONSOLE_OVERLOAD,
      BREAK_CONSOLE_REJECTED, BREAK_CONSOLE_FAILED, BREAK_CONSOLE_NOT_FOUND
  } BreakConsoleStatus;
  enum { BREAK_CONSOLE_COMMAND_CHEAT = 1u << 0 };
  typedef struct BreakConsole BreakConsole;
  typedef void (*BreakConsoleOutputFn)(const char *line, void *user);
  typedef BreakConsoleStatus (*BreakConsoleCommandFn)(BreakConsole *console, u32 argc,
                                                      const char *const *argv, void *user);
  typedef struct BreakConsoleCommandDesc {
      const char *name; const char *help; u32 flags;
      BreakConsoleCommandFn run; void *user;
  } BreakConsoleCommandDesc;
  BreakConsole *break_console_create(BreakCVarRegistry *cvars, BreakConsoleOutputFn output, void *output_user);
  void break_console_destroy(BreakConsole *console);
  BreakCVarRegistry *break_console_cvars(BreakConsole *console);
  void break_console_set_allow_cheat(BreakConsole *console, bool allow);
  BreakConsoleStatus break_console_register(BreakConsole *console, const BreakConsoleCommandDesc *desc);
  BreakConsoleStatus break_console_execute(BreakConsole *console, const char *line);
  BreakConsoleStatus break_console_exec_file(BreakConsole *console, const char *path);
  void break_console_print(BreakConsole *console, const char *fmt, ...);
  u32 break_console_complete(const BreakConsole *console, const char *prefix,
                             const char **out, u32 capacity);
  usize break_console_common_prefix(const BreakConsole *console, const char *prefix,
                                    char *out, usize capacity);
  const char *break_console_status_name(BreakConsoleStatus status);
  ```
  Semantics:
  - `create`: `cvars` borrowed (must outlive the console); built-in commands registered at create (they count toward the 128 limit): `set`, `reset`, `find`, `help`, `exec`, `echo`. NULL `cvars` → NULL.
  - Name rules equal CVar names; a command named like an existing CVar or command → `REJECTED`; bad name/NULL run → `INVALID`; full → `OVERLOAD`. Registering a CVar later with a command's name is not checked by the CVar layer (documented; the console checks only its own side).
  - Output: `print` formats into a `BREAK_CONSOLE_OUTPUT_CAPACITY` buffer; if truncated, the last 3 bytes before NUL become `...` (cut on a UTF-8 boundary: back off continuation bytes `0x80..0xBF`). NULL output fn drops lines.
  - `execute(line)`: length ≥ 1024 → `OVERLOAD` (nothing executed). Splits on unquoted `;` into statements, tokenizes each, runs each; returns the worst status by rank `OK < NOT_FOUND < INVALID < OVERLOAD < REJECTED < FAILED`. Empty/comment-only statements are skipped.
  - Tokenizer: whitespace (space, tab, CR, LF) separates; `"..."` groups, inside quotes `\"`→`"` and `\\`→`\`, other backslashes kept literally; unterminated quote → `INVALID`; unquoted `//` or `#` ends the statement; more than 32 tokens → `OVERLOAD`.
  - Dispatch of `argv[0]`: if a command → check `CHEAT` flag against allow_cheat (`REJECTED` + message), then call. Else if a CVar: argc==1 → print `name = <format>`; argc==2 → `break_cvar_parse_set`; argc>2 → `INVALID` with usage. Else → `NOT_FOUND`, prints `unknown command or cvar: <name>`.
  - Every non-OK status prints one line `error: <status_name>: <detail>`.
  - CVar status map: OK→OK, INVALID→INVALID, OVERLOAD→OVERLOAD (out of range), OOM→FAILED, REJECTED→REJECTED, FAILED→NOT_FOUND (unknown cvar).
  - Built-ins: `set <name> <value>`; `reset <name>`; `find [prefix]` prints matching CVars as `name = value` then commands as `name (command)`, sorted within each group, at most 64 rows then `... N more`; `help` with no args lists commands `name - help`; `help <name>` prints for a CVar `name (<type>, flags) = value [min..max]` plus help, for a command its help; unknown → `NOT_FOUND`; `echo <args...>` prints args joined by one space; `exec <path>`.
  - `exec_file`: reads ≤ 64 KiB (`OVERLOAD` if larger, `FAILED` if unreadable, `INVALID` if NUL byte or invalid UTF-8); depth > 8 → `REJECTED`; a path already on the exec stack (compared after `realpath`/`_fullpath`; if that fails, compare the raw string) → `REJECTED` "exec cycle"; executes each line via `execute`; a line ≥ 1024 bytes counts as failed `OVERLOAD`; continues after failures; at the end, if any failed, prints `exec <path>: <n> failed line(s), first at line <k>`; returns the worst status.
  - `complete`: candidates = CVar names + command names with `prefix`, ascending `strcmp`, writes up to `capacity` pointers (stable until the next mutating call), returns the total match count.
  - `common_prefix`: longest common prefix of all candidates (≥ the input prefix); writes it NUL-terminated (truncated to capacity−1); returns its length; 0 matches → writes `prefix` unchanged and returns its length.
  - Not thread-safe; no heap allocation in `execute` (fixed buffers in the console object: one line buffer per exec depth level, i.e. `char lines[BREAK_CONSOLE_EXEC_MAX_DEPTH + 1][BREAK_CONSOLE_LINE_CAPACITY]`, plus a token array). `exec_file` mallocs its file buffer and frees it before returning. Reentrancy: a command callback may call `execute`/`exec_file` (exec nesting uses this); depth counts both.

- [ ] **Step 1: Write the failing test file**

Create `engine/tests/test_break_console.c`:

```c
#include "test_framework.h"

#include <system/break_console.h>

#include <stdio.h>
#include <string.h>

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
    break_console_destroy(c);
    break_cvar_destroy(r);
}

TEST_MAIN_BEGIN()
    RUN_TEST(register_rejects_duplicates_cvar_names_and_overflow);
    RUN_TEST(tokenizer_quotes_escapes_comments_and_semicolons);
    RUN_TEST(line_and_argument_limits);
    RUN_TEST(cvar_query_set_and_status_mapping);
    RUN_TEST(cheat_gate_for_cvars_and_commands);
    RUN_TEST(find_help_echo_builtins);
    RUN_TEST(find_caps_rows);
    RUN_TEST(exec_runs_lines_reports_failures_and_detects_cycles);
    RUN_TEST(exec_depth_limit_without_cycle);
    RUN_TEST(exec_rejects_oversized_file);
    RUN_TEST(completion_sorted_counted_and_common_prefix);
    RUN_TEST(output_lines_truncate_on_utf8_boundary);
TEST_MAIN_END()
```

Notes for the implementer:
- In `exec_depth_limit_without_cycle`, `paths[0]` chains 10 files (depth 10 > 8) → `REJECTED` and no value changes past the cut because the innermost file never runs; `paths[2]` chains 8 files → OK.
- `exec_runs_lines_reports_failures_and_detects_cycles`: a → b → a is a cycle. The innermost `exec a` is rejected; b's single line fails; a continues and reports line 2 (`nope`) as the first failure (line 4 `exec b` also fails); worst status is `REJECTED`. `deep` execs itself → cycle → `REJECTED`.

Register the test in `engine/CMakeLists.txt` next to `test_break_cvar`:

```cmake
    add_executable(test_break_console tests/test_break_console.c
        src/platform/platform_fs.c)
    target_include_directories(test_break_console PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_console PRIVATE break_console)
    add_test(NAME test_break_console COMMAND test_break_console)
    set_tests_properties(test_break_console PROPERTIES LABELS "headless;system")
```

- [ ] **Step 2: Run to confirm RED**

```bash
cmake -S engine -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON > /tmp/sc_cfg.log
cmake --build build -j16 --target test_break_console 2>&1 | grep -m5 -E "error|undefined"
```
Expected: compile errors (unknown type `BreakConsole`, undeclared `break_console_create`).

- [ ] **Step 3: Implement `break_console.h` and `break_console.c`**

Write the header exactly as in Interfaces (with brief contract comments matching the Semantics list). Implement `break_console.c` with these internal pieces:

```c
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
    u32 depth;                                   /* execute + exec nesting */
    char lines[BREAK_CONSOLE_EXEC_MAX_DEPTH + 2u][BREAK_CONSOLE_LINE_CAPACITY];
    char exec_stack[BREAK_CONSOLE_EXEC_MAX_DEPTH][1024];
    u32 exec_depth;
    const char *completion[BREAK_CVAR_HARD_MAX + BREAK_CONSOLE_MAX_COMMANDS];
};
```

- Name validation: reuse the CVar rule (copy `cvar_name_valid` as a static `console_name_valid`; first char letter or `_`, rest alnum `_ . -`, length < 64).
- `console_tokenize(char *buffer, char **argv, u32 *argc)` works in place on a copy of one statement in `lines[depth]`; returns `BREAK_CONSOLE_OK / INVALID / OVERLOAD`.
- `console_split_statements`: scan the copied line, tracking `in_quote` and backslash escape inside quotes, replace unquoted `;` with `\0`, and stop at unquoted `#` or `//` only per statement (handled in tokenizer, which stops at those).
- Depth guard: `execute` increments `depth` and returns `REJECTED` if `depth > BREAK_CONSOLE_EXEC_MAX_DEPTH + 1`.
- `status_worse(a, b)` using the rank order above.
- `exec_file`: `fopen`/`fseek`/`ftell` size check, `malloc(size+1)`, read, NUL check (`memchr`), UTF-8 check (write a static `console_utf8_valid` with the same rules as `break_system_utf8_valid` — include `<system/break_system_internal.h>` instead, which is header-only), resolve the path with `realpath` (POSIX, `#include <stdlib.h>`, define `_DEFAULT_SOURCE` at the top of the file under `#if !defined(_WIN32)`) or `_fullpath` (Windows), compare against `exec_stack`, push, iterate lines (strip a trailing `\r`), call `break_console_execute`, record failures, pop, free.
- `print`: `vsnprintf` into a local `char buf[BREAK_CONSOLE_OUTPUT_CAPACITY]`; if the result was truncated, compute `cut = capacity - 4`, move `cut` back while `(buf[cut] & 0xC0) == 0x80`, then write `"..."` at `cut`.
- `complete`: fill `completion` with CVar names (via `break_cvar_enumerate` with a collector) and matching command names, insertion-sort by `strcmp`, copy up to `capacity` to `out`.
- Built-in `help <cvar>` line format: `"%s (%s%s) = %s [%lld..%lld]"` for ints, `[%g..%g]` for floats, no range for bool/string; the flags part is a comma list of `readonly`, `cheat`, `archive`, `restart`, prefixed with `, ` when non-empty; then a second line with the help text when present.
- Built-in `help` (no args): one line per command in registration order: `"%s - %s"` (help or empty).

- [ ] **Step 4: Run GREEN**

```bash
cmake --build build -j16 --target test_break_console test_break_cvar 2>&1 | grep -E " error|warning:" | head
ctest --test-dir build -R "^test_break_(console|cvar)$" --output-on-failure
```
Expected: both PASS; `test_break_console` shows `12 passed, 0 failed`.

- [ ] **Step 5: Commit**

```bash
git add engine/src/system/break_console.h engine/src/system/break_console.c engine/tests/test_break_console.c engine/CMakeLists.txt
git commit -m "system: console command registry, executor, exec files and completion"
```

---

### Task 3: Command-line `+` arguments

**Files:**
- Modify: `engine/src/system/break_console.h`, `engine/src/system/break_console.c`
- Modify: `engine/tests/test_break_console.c`

**Interfaces:**
- Consumes: Task 2 console.
- Produces:
  ```c
  /* Applies "+name=value", "+name value", "+exec path" and "+cmd args..." is NOT
   * supported (only cvars and exec). Scans argv[first..argc). consumed[i] is
   * set to true for every argv entry it used (may be NULL). Returns -1 on
   * success, otherwise the index of the first argument that failed; *out_status
   * (may be NULL) gets that failure's status. Stops at the first failure. */
  int break_console_apply_args(BreakConsole *console, int argc, char **argv, int first,
                               bool *consumed, BreakConsoleStatus *out_status);
  ```
  Rules: an argument starting with `+` and length > 1 is a console argument. `+exec` takes the next argv entry as the path (missing → fail at that index, `INVALID`). `+name=value` splits at the first `=`; empty value allowed only for string CVars (passes `""`). `+name` without `=` takes the next argv entry as value (missing → `INVALID`). Unknown CVar → `NOT_FOUND`. Other arguments are left untouched (consumed false). Applies via `break_cvar_parse_set` with the console's `allow_cheat`.

- [ ] **Step 1: Write failing tests**

Append before `TEST_MAIN_BEGIN()` and add `RUN_TEST`s:

```c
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
    remove(cfg);
    break_console_destroy(c);
    break_cvar_destroy(r);
}
```

(`"+"` alone is not a console argument and is left for the caller.)

- [ ] **Step 2: RED**: build `test_break_console`; expected: implicit declaration of `break_console_apply_args`.

- [ ] **Step 3: Implement** `break_console_apply_args` per the rules. For `+name=value`, copy the name part into a local `char name[BREAK_CVAR_NAME_CAPACITY]` (too long → `INVALID`); check `break_cvar_exists` first to return `NOT_FOUND` for unknown names; map the CVar status as in Task 2.

- [ ] **Step 4: GREEN**: `ctest --test-dir build -R "^test_break_console$" --output-on-failure` → `13 passed`.

- [ ] **Step 5: Commit**

```bash
git add engine/src/system/break_console.h engine/src/system/break_console.c engine/tests/test_break_console.c
git commit -m "system: apply +cvar and +exec command-line arguments"
```

---

### Task 4: `core_app` wiring

**Files:**
- Modify: `engine/apps/core_app/main.c`
- Modify: `engine/CMakeLists.txt:1943-1944` (`core_app_runtime` link line)
- Modify: `engine/tests/test_core_app_target_contract.cmake` (append cases before the `if(NOT DEFINED NM ...)` line near `:520`)

**Interfaces:**
- Consumes: Tasks 1–3.
- Produces: `core_app` CLI: `--config PATH`, `+name=value`, `+name value`, `+exec PATH`. CVars: `app.max_frames` (int, 0..4294967295, default 0 = unlimited, help "stop after N ticks; 0 = no limit"), `app.fixed_step` (bool, `REQUIRE_RESTART`, default false), `net.poll_ms` (int 0..100, default 0; only registered when `CORE_APP_NET_TRANSPORT`). Startup trace line on stderr: `core_app: event=console cvars=<n> commands=<m> config=<path|none>`.

Design notes for `main.c`:
- Order inside `core_app_main` before the existing `for` loop:
  1. Create `BreakCVarRegistry *cvars = break_cvar_create(32u)` and `BreakConsole *console = break_console_create(cvars, console_output, NULL)` where `console_output` writes `core_app: <line>` to stderr.
  2. Register the CVars above with defaults taken from the initialized `config` (and `net_config`).
  3. First pass over argv: find `--config PATH` / `--config=PATH` (use `take_value`); if present, `break_console_exec_file`; failure → `cli_error("could not apply --config")` (return 2).
- Then the existing parse loop; add a leading branch:
  ```c
  if (argv[i][0] == '+' && argv[i][1] != '\0') {
      BreakConsoleStatus st;
      int failed = break_console_apply_args(console, i + 1 + (needs_value ? 1 : 0), argv, i, NULL, &st);
  ```
  Simpler and required: handle one console argument per iteration with a helper `static int apply_console_arg(BreakConsole *, int argc, char **argv, int *index)` that calls `break_console_apply_args(console, end, argv, *index, NULL, &st)` where `end = *index + 1` for `+name=value` and `*index + 2` (bounded by `argc`) for `+exec` and `+name` without `=`; on success advance `*index` past the consumed value. On failure print `core_app: console argument %d (%s) failed: %s` with `break_console_status_name(st)` and return 2.
  Also a branch for `--config` that just skips it (already applied) — `take_value` with name `"--config"`; `matched < 0` → `cli_error("--config requires a nonempty path")`.
- Position semantics for `--frames` vs `+app.max_frames`: when `--frames N` is parsed, call `break_cvar_parse_set(cvars, "app.max_frames", value, false)` after the existing validation (so a later `+app.max_frames` overrides it and vice versa). `--fixed-step` sets `app.fixed_step` to true the same way; `--net-poll-ms` sets `net.poll_ms`.
- After the loop (before the existing cross-option validation): `break_cvar_lock_startup(cvars)`; read the CVars back into `config.max_frames`, `config.fixed_step`, `net_config.poll_ms`; print the `event=console` line; destroy console and registry (no runtime console yet).
- Help text: add lines `  --config PATH` and `  +name=value | +name value | +exec PATH  set console variables`.
- Every early `return` added after console creation must destroy the console and registry (use a small `goto cleanup` or a wrapper `core_app_main` → `core_app_main_inner`).

- [ ] **Step 1: Write failing process cases**

Append to `test_core_app_target_contract.cmake` right before `if(NOT DEFINED NM OR "${NM}" STREQUAL "")`:

```cmake
# System console: cfg file and +cvar arguments (docs/superpowers/specs/2026-12-06-system-console-design.md).
set(console_work "${CONTRACT_BUILD_ROOT}/console")
file(MAKE_DIRECTORY "${console_work}")
set(console_scenario "${console_work}/long.scenario")
file(WRITE "${console_scenario}"
    "core-app-scenario 1\n"
    "seed 1\n"
    "fixed-dt-ns 16666667\n"
    "1 level\n"
    "500 quit\n")
set(console_common --render=record --audio=record --fixed-step --scenario "${console_scenario}")

function(expect_console_run name expected_ticks)
    set(trace "${console_work}/${name}.trace")
    expect_exit(${name} 0 ${console_common} --trace "${trace}" ${ARGN})
    get_property(err GLOBAL PROPERTY CORE_APP_LAST_ERR)
    if(NOT err MATCHES "event=console cvars=[0-9]+ commands=[0-9]+ config=")
        record_error("${name}: missing event=console line: ${err}")
    endif()
    file(READ "${trace}" trace_text)
    string(REGEX MATCHALL "event=actors tick=[0-9]+" ticks "${trace_text}")
    list(GET ticks -1 last)
    if(NOT last STREQUAL "event=actors tick=${expected_ticks}")
        record_error("${name}: last tick '${last}', want ${expected_ticks}")
    endif()
endfunction()

expect_console_run(console_plus_frames 3 +app.max_frames=3)
expect_console_run(console_plus_space_frames 4 +app.max_frames 4)
file(WRITE "${console_work}/frames.cfg" "app.max_frames 5 // from cfg\n")
expect_console_run(console_config_file 5 --config "${console_work}/frames.cfg")
expect_console_run(console_exec_arg 5 +exec "${console_work}/frames.cfg")
expect_console_run(console_flag_then_plus 6 --frames 2 +app.max_frames=6)
expect_console_run(console_plus_then_flag 2 +app.max_frames=6 --frames 2)
expect_console_run(console_cfg_then_plus 7 --config "${console_work}/frames.cfg" +app.max_frames=7)

expect_exit(console_unknown_cvar 2 ${console_common} --trace "${console_work}/u.trace" +no.such=1)
expect_last_error(console_unknown_cvar "console argument [0-9]+ \\(\\+no.such=1\\) failed: NOT_FOUND")
expect_exit(console_out_of_range 2 ${console_common} --trace "${console_work}/r.trace" +app.max_frames=-1)
expect_last_error(console_out_of_range "failed: OVERLOAD")
expect_exit(console_bad_value 2 ${console_common} --trace "${console_work}/b.trace" +app.max_frames=abc)
expect_last_error(console_bad_value "failed: INVALID")
expect_exit(console_missing_config 2 --config "${console_work}/missing.cfg")
expect_last_error(console_missing_config "could not apply --config")
expect_exit(console_config_no_value 2 --config)
expect_last_error(console_config_no_value "--config requires a nonempty path")
```

Before writing these, open `engine/apps/core_app/core_app.c` around the `event=actors` trace (`~:3187`) and confirm one `event=actors tick=N` line is written per tick while a level is loaded; if it is not per tick, switch the assertion to the per-tick event the trace does emit (search the trace of a manual run: `build/core_app --render=record --audio=record --fixed-step --scenario <file> --trace /tmp/t.trace --frames 3`), and keep the expectation "last tick == N".

Also flip the console contract to require consumers: in `engine/CMakeLists.txt` add `-DREQUIRE_CONSUMERS=ON` to the `test_break_console_target_contract` command (only after Step 3 links both consumers; editor is linked in Task 5, so in this task add `break_console` to the `editor` link line too — see Step 3).

- [ ] **Step 2: RED**

```bash
cmake --build build -j16 --target core_app 2>&1 | grep -m3 error
ctest --test-dir build -R "^test_core_app_target_contract$" --output-on-failure | grep -E "console_|Passed|Failed" | head -20
```
Expected: the new `console_*` cases fail (`unknown or malformed argument`).

- [ ] **Step 3: Implement**

- `engine/CMakeLists.txt`: change `:1943-1944` to
  ```cmake
  target_link_libraries(core_app_runtime PUBLIC
      engine break_kernel break_ai break_flow break_lua break_kernel_lua runtime_core break_console)
  ```
  and the editor line `:2505` to `target_link_libraries(editor PRIVATE break_editor break_lua break_myui break_console engine m)`; add `-DREQUIRE_CONSUMERS=ON` to `test_break_console_target_contract`.
- `engine/apps/core_app/main.c`: implement per the design notes (`#include <system/break_console.h>`).

- [ ] **Step 4: GREEN**

```bash
cmake --build build -j16 --target core_app editor 2>&1 | grep -E " error|warning:" | head
ctest --test-dir build -R "^test_core_app_target_contract$|^test_break_console_target_contract$|^test_core_app_lifecycle_load_unload$" --output-on-failure | tail -5
```
Expected: all PASS.

- [ ] **Step 5: Commit**

```bash
git add engine/apps/core_app/main.c engine/CMakeLists.txt engine/tests/test_core_app_target_contract.cmake
git commit -m "core_app: --config and +cvar arguments through break_console"
```

---

### Task 5: Editor command field

**Files:**
- Create: `engine/apps/editor/editor_panel_console.c`
- Modify: `engine/apps/editor/editor_shell_internal.h` (declarations next to the Lua panel ones)
- Modify: `engine/apps/editor/editor_panels.c` (struct field next to `lua_panel` `~:186`; create `~:3124`; failure/destroy paths `~:3139-3186`; build after `editor_panel_lua_build` `~:2979`; retranslate `~:2405`; public accessors at the end near `break_editor_shell_lua_history_count` `~:4356`)
- Modify: `engine/apps/editor/editor_panels.h` (accessor prototypes near `:425`)
- Modify: `engine/src/editor/editor_i18n.h`, `engine/src/editor/editor_i18n_tables.c`
- Modify: `engine/CMakeLists.txt` (add `apps/editor/editor_panel_console.c` to `editor` sources `:2477-2485` and `test_editor_shell` sources `:7663-7672`; `test_editor_shell` links `break_console`)
- Modify: `engine/tests/test_editor_shell.c`

**Interfaces:**
- Consumes: Tasks 1–3.
- Produces (internal, `editor_shell_internal.h`):
  ```c
  typedef struct EditorPanelConsole EditorPanelConsole;
  EditorPanelConsole *editor_panel_console_create(BreakEditorShell *shell);
  void editor_panel_console_destroy(EditorPanelConsole *panel);
  bool editor_panel_console_build(EditorPanelConsole *panel, my_widget_t *parent);
  void editor_panel_console_retranslate(EditorPanelConsole *panel);
  usize editor_panel_console_history_count(const EditorPanelConsole *panel);
  struct BreakConsole *editor_panel_console_core(EditorPanelConsole *panel);
  ```
  Public (`editor_panels.h`):
  ```c
  /* Console command field (break_console). NULL when the console could not be created. */
  struct BreakConsole *break_editor_shell_console(BreakEditorShell *shell);
  usize break_editor_shell_console_history_count(const BreakEditorShell *shell);
  ```
- Widget names: section `editor-console-panel`, label `editor-console-label`, edit `editor-console-edit`.
- Registered at create: CVar `editor.console.allow_cheat`-free set (keep it small): `editor.ui.language` is NOT registered (I18N has its own path). Register exactly: command `scene.save` ("save the scene to its current path") calling the shell's existing Ctrl+S save function (`break_editor_shell_save` declared in `editor_panels.h:189` — verify the exact name there and use it), and command `console.clear` ("clear the console log") that resets `console_ring` via a new internal `editor_shell_console_clear(BreakEditorShell *)` implemented in `editor_panels.c`. No editor CVars in this task (spec allows ≤ 5; none is required, and adding CVars that mirror settings would need two-way sync — out of scope).
- Behaviour:
  - Enter: echo `> <text>` to the shared ring, push history (32 entries, same rules as the Lua panel), `break_console_execute`, clear the field, `editor_shell_refresh_all`.
  - Console output lines go to the ring unprefixed.
  - Tab (key_down `MY_KEY_TAB` with no modifiers): `break_console_common_prefix` on the current text; set the field to it; if more than one candidate, log up to 8 candidates as one line `  a  b  c ...`.
  - Up/Down history identical to `editor_panel_lua.c` (copy the logic; do not share code across panels — follow the existing per-panel pattern).
  - The console core uses its own `BreakCVarRegistry` (capacity 32) owned by the panel.
- Layout: the Lua panel takes `w:40%`; build the console section with `w:30% h:100%` and change the Lua section to `w:30%` so the console log column (`w:1f`) keeps the remaining 40%.

- [ ] **Step 1: Add i18n keys and failing tests**

`editor_i18n.h`: add after `BREAK_EDITOR_TR_LUA_HINT,`:
```c
    BREAK_EDITOR_TR_CONSOLE_TITLE,
    BREAK_EDITOR_TR_CONSOLE_HINT,
    BREAK_EDITOR_TR_CONSOLE_UNAVAILABLE,
```
`editor_i18n_tables.c` en-US after `T(LUA_HINT, ...)`:
```c
        T(CONSOLE_TITLE, "Console"),
        T(CONSOLE_HINT, "command — Enter runs, Tab completes"),
        T(CONSOLE_UNAVAILABLE, "console| error: console unavailable"),
```
zh-CN after its `T(LUA_HINT, ...)`:
```c
        T(CONSOLE_TITLE, "控制台"),
        T(CONSOLE_HINT, "命令 — 回车执行，Tab 补全"),
        T(CONSOLE_UNAVAILABLE, "console| 错误：控制台不可用"),
```
(If the tables are positional arrays rather than designated by key, keep the same order in both tables; check the `T()` macro definition at the top of `editor_i18n_tables.c`.)

Append to `test_editor_shell.c` (near the Lua panel tests, and add `RUN_TEST` entries next to the Lua ones):

```c
TEST(console_panel_runs_commands_into_console_ring)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    ASSERT_NOT_NULL(break_editor_shell_console(shell));
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "echo hello console"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "> echo hello console") != NULL);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "hello console\n") != NULL);
    ASSERT_STR_EQ(my_edit_get_text(edit), "");
    ASSERT_EQ(break_editor_shell_console_history_count(shell), 1u);
    ASSERT_EQ(my_edit_set_text(edit, "nope"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "unknown command or cvar: nope") != NULL);
    ASSERT_EQ(my_edit_set_text(edit, "console.clear"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "hello console") == NULL);
    break_editor_shell_destroy(shell);
}

TEST(console_panel_tab_completes_and_history_recalls)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "scene.s"), MY_RET_OK);
    emit_key_down(edit, MY_KEY_TAB);
    ASSERT_STR_EQ(my_edit_get_text(edit), "scene.save");
    ASSERT_EQ(my_edit_set_text(edit, "e"), MY_RET_OK);
    emit_key_down(edit, MY_KEY_TAB);
    ASSERT_STR_EQ(my_edit_get_text(edit), "e");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "echo") != NULL);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "exec") != NULL);
    ASSERT_EQ(my_edit_set_text(edit, "echo one"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(my_edit_set_text(edit, "echo two"), MY_RET_OK);
    emit_activate(edit);
    emit_key_down(edit, MY_KEY_UP);
    ASSERT_STR_EQ(my_edit_get_text(edit), "echo two");
    emit_key_down(edit, MY_KEY_UP);
    ASSERT_STR_EQ(my_edit_get_text(edit), "echo one");
    emit_key_down(edit, MY_KEY_DOWN);
    emit_key_down(edit, MY_KEY_DOWN);
    ASSERT_STR_EQ(my_edit_get_text(edit), "");
    break_editor_shell_destroy(shell);
}

```

Retranslation: in the existing `TEST(i18n_palette_switches_language_at_runtime)` (`test_editor_shell.c` ~:14152), add right after the `editor-lua-label` assertion:

```c
    ASSERT_STR_EQ(label_text(shell, "editor-console-label"), "控制台");
```

(`label_text` reads `((const my_label_t *)w)->text`; `emit_key_down(w, key)` exists at ~:2777 and sends modifiers 0; `MY_KEY_TAB` is defined in `mypal/my_event.h`.)

Also check whether Tab is consumed by the shell's focus traversal before the edit sees it; if `key_down` on the edit for Tab is intercepted, handle completion in the edit's emitter the same way the Lua panel handles Up/Down and document the result in the panel header comment.

- [ ] **Step 2: RED**: `cmake --build build -j16 --target test_editor_shell 2>&1 | grep -m3 error` → undeclared `break_editor_shell_console`.

- [ ] **Step 3: Implement** `editor_panel_console.c` modelled on `editor_panel_lua.c` (same section/label/edit construction, same history ring) and the shell wiring listed under Files. In `editor_panels.c` the console is created in `shell_create_common` right after `lua_panel`, added to the same NULL-check/destroy paths, built right after `editor_panel_lua_build` with the layout change, and retranslated next to `editor_panel_lua_retranslate`. Add `editor_shell_console_clear` (resets `console_head`, `console_count`, `console_text[0]`).

- [ ] **Step 4: GREEN**

```bash
cmake --build build -j16 --target test_editor_shell editor 2>&1 | grep -E " error|warning:" | head
ctest --test-dir build -R "^test_editor_shell$|^test_break_editor_target_contract$" --output-on-failure | tail -4
```
Expected: PASS (all previous `test_editor_shell` cases still pass).

- [ ] **Step 5: Commit**

```bash
git add engine/apps/editor engine/src/editor/editor_i18n.h engine/src/editor/editor_i18n_tables.c engine/CMakeLists.txt engine/tests/test_editor_shell.c
git commit -m "editor: console command field with completion and history"
```

---

### Task 6: Verification, docs, review, CI, merge

**Files:**
- Modify: `docs/design/system_extensions.md` (new section "控制台核心（break_console）"), `docs/cross_engine/missing_capabilities.md` (§1 模块系统 and the cross-module "已交付库没有生产使用方" bullet: CVar is now production), `docs/Implementation_Status.md` (new entry at top).

- [ ] **Step 1: Full verification**

```bash
cd /home/timeshift/opensource/break/.worktrees/system-console
cmake --build build -j16 > /tmp/sc_build.log 2>&1; tail -2 /tmp/sc_build.log
ctest --test-dir build -j8 --timeout 900 > /tmp/sc_ctest.log 2>&1; grep -E "tests passed|\(Failed\)|Not Run" /tmp/sc_ctest.log
cmake -S engine -B build-asan -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" > /dev/null
cmake --build build-asan -j16 --target test_break_console test_break_cvar test_editor_shell core_app > /dev/null 2>&1
ctest --test-dir build-asan -R "^test_break_(console|cvar)$|^test_editor_shell$|^test_core_app_target_contract$" --output-on-failure | tail -4
cmake -S engine -B build-tsan -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Debug -DENGINE_BUILD_TESTS=ON -DCMAKE_C_FLAGS="-fsanitize=thread" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread" > /dev/null
cmake --build build-tsan -j16 --target test_break_console test_break_cvar > /dev/null 2>&1
ctest --test-dir build-tsan -R "^test_break_(console|cvar)$" --output-on-failure | tail -3
for f in src/system/break_cvar.c src/system/break_console.c; do zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Werror -U_WIN32_WINNT -D_WIN32_WINNT=0x0601 -Iengine/src -c engine/$f -o /tmp/zc.o && echo "OK $f"; done
cmake -DREPOSITORY_ROOT=$PWD -DSTAGE=4 -P engine/tests/test_repo_naming_contract.cmake | tail -1
```
Expected: full suite 0 failures except the 4 known skips; sanitizer/TSan focused PASS; both zig compiles OK; naming clean.

- [ ] **Step 2: Docs**

- `system_extensions.md`: add a section describing `break_console` (target, crypto-free, consumers), the new CVar flags/APIs, command syntax (quotes, `;`, comments), built-ins, `exec` limits and cycle detection, `+` argument forms, `core_app --config` and its three CVars with precedence rule, the editor command field (Enter/Tab/Up/Down, `scene.save`, `console.clear`), tests and their counts, and limits (no runtime terminal console in `core_app`, no remote console, no CVar groups).
- `missing_capabilities.md` §1: change the `break_system` bullet to say CVar moved to `break_console`, linked by `core_app` and `editor`; remove CVar from the "no production consumer" list (it was not listed by name; adjust the `break_system` mention accordingly).
- `Implementation_Status.md`: top entry with scope, behaviour, verification numbers from Step 1, and boundaries.

- [ ] **Step 3: Independent review** — dispatch a read-only `coder` Agent to review `git diff origin/master...HEAD` against the spec and this plan; fix findings (each fix test-first where behaviour changes); re-run Step 1's focused commands.

- [ ] **Step 4: Native CI** — create `system-console-validation` from the branch, apply the one-line workflow trigger (`sed -i '0,/    branches: \[master\]/s//    branches: [master, system-console-validation]/' .github/workflows/ci.yml`), push, wait for the run, require 25 success / 3 known skipped (macOS lanes cancelled with 0 steps must be re-triggered with an empty commit, not counted as passes). Record the run id in the docs.

- [ ] **Step 5: Merge** from the main worktree with `set -e`: `git merge --ff-only origin/master`, `git merge --no-ff -m "Merge branch 'system-console'" origin/system-console`, check `git diff --name-only origin/master..HEAD -- .github` is empty, `git push origin HEAD:master`; delete local/remote `system-console` and `system-console-validation` and the worktree.
