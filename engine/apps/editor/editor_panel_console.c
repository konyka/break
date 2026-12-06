/* EditorPanelConsole — the myui panel half of the break_console command
 * field (system console editor wiring, Task 5). The command registry,
 * tokenizer, executor and completion live in the crypto-free break_console
 * core (engine/src/system/break_console.h); this file wires a my_edit input
 * to it and owns the panel's CVar registry.
 *
 * CONTRACT:
 *   - Enter ("activate" on the edit) echoes "> <input>" to the SHARED
 *     console ring, pushes the line onto the 32-entry history ring, runs
 *     break_console_execute, clears the field and refreshes the whole shell
 *     (scene.save and future mutating commands change the doc). Console
 *     output lines land in the ring UNPREFIXED.
 *   - Tab (key_down MY_KEY_TAB, no modifiers): break_console_common_prefix
 *     on the current text replaces the field; when more than one candidate
 *     matches, the first 8 of them are logged as "  a  b  c" lines, wrapped
 *     so each line fits the 128-byte console ring entry.
 *
 *     DISPATCH FINDING (verified against engine/src/myui/myui/
 *     my_event_dispatch.c): on the real key route the dispatcher sends Tab
 *     to the focused widget first (deliver), and only walks focus when
 *     NOTHING consumed it. my_edit's edit_on_key returns MY_RET_FAIL for
 *     Tab, so deliver emits the convenience "key_down" event on the edit —
 *     THIS handler runs and completes — but then returns "not consumed",
 *     which would move focus away. So the console SECTION carries a tiny
 *     vtable (console_section_on_event) that consumes an unmodified Tab as
 *     it bubbles up from the focused edit, keeping focus on the field.
 *     Shift+Tab is left alone and still walks focus. The emitter-level test
 *     (emit_key_down) exercises completion directly; a second test drives
 *     the real my_event_dispatch path and asserts focus stays.
 *   - Up/Down history recall mirrors editor_panel_lua.c (per-panel copy, no
 *     shared code — the existing pattern). Up walks newest->oldest, Down
 *     walks back; the in-progress line is stashed on the first Up.
 *   - log.level [name] reads or sets the process-wide stderr level
 *     (log_set_level); log.console_level [name] reads or sets the level of
 *     the shell's LOG_* sink that feeds the console ring. Commands rather
 *     than CVars: a CVar has no validator for the level name. No argument
 *     prints "<command> = <lower-case name>"; an unknown name or extra
 *     arguments is INVALID; log.console_level without routing is FAILED.
 *   - A NULL console (core create failure, e.g. OOM) degrades Enter to a
 *     bounded "console| error: console unavailable" line and leaves Tab to
 *     focus traversal; the panel still builds.
 *
 * Threading: single-owner-thread convention — the shell thread owns the
 * core and registry; destroy runs before the doc is destroyed. */

#include "editor_fonts.h"
#include "editor_shell_internal.h"

#include <editor/editor_i18n.h>
#include <editor/editor_lua.h>
#include <platform/platform_memory.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <system/break_console.h>
#include <system/break_cvar_group.h>

#include "mypal/my_event.h"
#include "myui/my_layout.h"
#include "myui/widgets/my_edit.h"
#include "myui/widgets/my_label.h"

#ifdef BREAK_EDITOR_SHELL_TESTING
static bool g_editor_fail_console_core;
void break_editor_shell_fail_console_core_for_test(void) {
    g_editor_fail_console_core = true;
}
#endif

#define EDITOR_CONSOLE_HISTORY_CAPACITY 32u
#define EDITOR_CONSOLE_HISTORY_BYTES 1024u /* holds any 255-codepoint line */
#define EDITOR_CONSOLE_EDIT_MAX_CODEPOINTS 255u
#define EDITOR_CONSOLE_CVAR_CAPACITY 32u
#define EDITOR_CONSOLE_COMPLETE_MAX 8u
#define EDITOR_CONSOLE_LOG_LINE_BYTES 128u /* console ring line, NUL included */

#define EDITOR_VIEW_PRESET_REL "assets/editor/view.preset.cfg"

struct EditorPanelConsole {
    BreakEditorShell *shell;  /* borrowed */
    BreakCVarRegistry *cvars; /* owned (NULL = degraded) */
    BreakConsole *console;    /* owned (NULL = degraded) */
    BreakCVarGroupSet *groups; /* owned (NULL = no groups) */
    /* True while sync_view writes the shell state into the view.* CVars, so
     * their changed callbacks do not write it back again. */
    bool syncing_view;
    my_widget_t *edit;        /* weak (owned by the window tree) */
    my_widget_t *title;       /* weak */
    char history[EDITOR_CONSOLE_HISTORY_CAPACITY][EDITOR_CONSOLE_HISTORY_BYTES];
    u32 history_count;
    u32 history_cursor; /* == history_count when not browsing */
    char stash[EDITOR_CONSOLE_HISTORY_BYTES];
};

/* Core output -> shared console ring, unprefixed. */
static void console_panel_output(const char *line, void *user) {
    BreakEditorShell *shell = (BreakEditorShell *)user;
    if (line != NULL) {
        editor_shell_log(shell, "%s", line);
    }
}

/* scene.save -> the shell's Ctrl+S save. Reports the same message Ctrl+S
 * does (break_editor_shell_save routes through shell_do_save), and returns
 * FAILED when the save does not happen (e.g. no scene path). */
static BreakConsoleStatus console_cmd_scene_save(BreakConsole *console, u32 argc,
                                                 const char *const *argv, void *user) {
    BreakEditorShell *shell = (BreakEditorShell *)user;
    (void)console;
    (void)argc;
    (void)argv;
    return break_editor_shell_save(shell) ? BREAK_CONSOLE_OK : BREAK_CONSOLE_FAILED;
}

/* console.clear -> reset the shared console ring. */
static BreakConsoleStatus console_cmd_clear(BreakConsole *console, u32 argc,
                                            const char *const *argv, void *user) {
    BreakEditorShell *shell = (BreakEditorShell *)user;
    (void)console;
    (void)argc;
    (void)argv;
    editor_shell_console_clear(shell);
    return BREAK_CONSOLE_OK;
}

static const char *const k_console_log_level_names[] = {
    "trace", "debug", "info", "warn", "error", "fatal"};

static BreakConsoleStatus console_cmd_log_level(BreakConsole *console, u32 argc,
                                                const char *const *argv, void *user) {
    LogLevel level;
    (void)user;
    if (argc == 1u) {
        break_console_print(console, "log.level = %s",
                            k_console_log_level_names[log_get_level()]);
        return BREAK_CONSOLE_OK;
    }
    if (argc != 2u || !log_parse_level(argv[1], &level)) {
        return BREAK_CONSOLE_INVALID;
    }
    log_set_level(level);
    return BREAK_CONSOLE_OK;
}

static BreakConsoleStatus console_cmd_log_console_level(BreakConsole *console, u32 argc,
                                                        const char *const *argv,
                                                        void *user) {
    BreakEditorShell *shell = (BreakEditorShell *)user;
    LogLevel level;
    if (argc == 1u) {
        break_console_print(console, "log.console_level = %s",
                            k_console_log_level_names[editor_shell_log_console_level(shell)]);
        return BREAK_CONSOLE_OK;
    }
    if (argc != 2u || !log_parse_level(argv[1], &level)) {
        return BREAK_CONSOLE_INVALID;
    }
    return editor_shell_set_log_console_level(shell, level) ? BREAK_CONSOLE_OK
                                                            : BREAK_CONSOLE_FAILED;
}

/* mem -> one process line (rss/peak/virtual, FAILED when the host has no
 * sample) and, when the Lua panel has a core, one "lua <x> in use" line. */
static BreakConsoleStatus console_cmd_mem(BreakConsole *console, u32 argc,
                                          const char *const *argv, void *user) {
    BreakEditorShell *shell = (BreakEditorShell *)user;
    BreakEditorLuaConsole *lua = editor_shell_lua_core(shell);
    PlatformMemoryInfo memory;
    bool sampled;
    (void)console;
    (void)argc;
    (void)argv;
    sampled = platform_memory_query(&memory);
    if (sampled) {
        char rss[24];
        char peak[24];
        char virt[24];
        (void)platform_memory_format_bytes(memory.resident_bytes, rss, sizeof(rss));
        (void)platform_memory_format_bytes(memory.peak_resident_bytes, peak, sizeof(peak));
        (void)platform_memory_format_bytes(memory.virtual_bytes, virt, sizeof(virt));
        editor_shell_log(shell, break_editor_tr(BREAK_EDITOR_TR_LOG_MEM_PROCESS_FMT), rss,
                         peak, virt);
    } else {
        editor_shell_log(shell, "%s",
                         break_editor_tr(BREAK_EDITOR_TR_LOG_MEM_PROCESS_UNAVAILABLE));
    }
    if (lua != NULL) {
        char in_use[24];
        (void)platform_memory_format_bytes((u64)break_editor_lua_memory_in_use(lua), in_use,
                                           sizeof(in_use));
        editor_shell_log(shell, break_editor_tr(BREAK_EDITOR_TR_LOG_MEM_LUA_FMT), in_use);
    }
    return sampled ? BREAK_CONSOLE_OK : BREAK_CONSOLE_FAILED;
}

static void console_history_push(EditorPanelConsole *panel, const char *text) {
    size_t len;
    if (text == NULL || text[0] == '\0') {
        return;
    }
    if (panel->history_count > 0u &&
        strcmp(panel->history[panel->history_count - 1u], text) == 0) {
        return; /* consecutive duplicates are not re-pushed */
    }
    if (panel->history_count == EDITOR_CONSOLE_HISTORY_CAPACITY) {
        memmove(panel->history[0], panel->history[1],
                (EDITOR_CONSOLE_HISTORY_CAPACITY - 1u) *
                    EDITOR_CONSOLE_HISTORY_BYTES);
        panel->history_count--;
    }
    len = strlen(text);
    if (len >= EDITOR_CONSOLE_HISTORY_BYTES) {
        len = EDITOR_CONSOLE_HISTORY_BYTES - 1u; /* unreachable from the edit */
    }
    memcpy(panel->history[panel->history_count], text, len);
    panel->history[panel->history_count][len] = '\0';
    panel->history_count++;
}

static void console_history_reset_browse(EditorPanelConsole *panel) {
    panel->history_cursor = panel->history_count;
    panel->stash[0] = '\0';
}

static void on_console_edit_activate(void *ctx, const char *event, void *data) {
    EditorPanelConsole *panel = (EditorPanelConsole *)ctx;
    const char *text = (const char *)data;
    (void)event;
    if (panel == NULL || text == NULL || text[0] == '\0') {
        return; /* empty line: no run, no history */
    }
    editor_shell_log(panel->shell, "> %s", text);
    console_history_push(panel, text);
    console_history_reset_browse(panel);
    if (panel->console != NULL) {
        (void)break_console_execute(panel->console, text);
    } else {
        editor_shell_log(panel->shell, "%s",
                         break_editor_tr(BREAK_EDITOR_TR_CONSOLE_UNAVAILABLE));
    }
    if (panel->edit != NULL) {
        (void)my_edit_set_text(panel->edit, "");
    }
    /* scene.save and future mutating commands change the doc — republish */
    editor_shell_refresh_all(panel->shell);
}

/* Tab completion against the console's command + CVar names. */
static void console_complete(EditorPanelConsole *panel) {
    char prefix[EDITOR_CONSOLE_HISTORY_BYTES];
    char completed[EDITOR_CONSOLE_HISTORY_BYTES];
    const char *cur;
    const char *candidates[EDITOR_CONSOLE_COMPLETE_MAX];
    u32 total;
    if (panel == NULL || panel->edit == NULL || panel->console == NULL) {
        return;
    }
    cur = my_edit_get_text(panel->edit);
    (void)snprintf(prefix, sizeof(prefix), "%s", cur != NULL ? cur : "");
    (void)break_console_common_prefix(panel->console, prefix, completed,
                                      sizeof(completed));
    (void)my_edit_set_text(panel->edit, completed);
    total = break_console_complete(panel->console, prefix, candidates,
                                   EDITOR_CONSOLE_COMPLETE_MAX);
    if (total > 1u) {
        char line[EDITOR_CONSOLE_LOG_LINE_BYTES];
        size_t pos = 0u;
        u32 shown = total < EDITOR_CONSOLE_COMPLETE_MAX
                        ? total
                        : EDITOR_CONSOLE_COMPLETE_MAX;
        u32 i;
        for (i = 0u; i < shown; i++) {
            size_t len = strlen(candidates[i]);
            if (pos > 0u && pos + 2u + len >= sizeof(line)) {
                editor_shell_log(panel->shell, "%s", line);
                pos = 0u;
            }
            (void)snprintf(line + pos, sizeof(line) - pos, "  %s", candidates[i]);
            pos += 2u + len;
        }
        editor_shell_log(panel->shell, "%s", line);
    }
}

/* Up/Down history recall + Tab completion. Fires on the edit's "key_down"
 * emitter — my_edit consumes none of these keys (edit_on_key -> MY_RET_FAIL),
 * so the dispatcher emits here before bubbling to the section/shell root. */
static void on_console_edit_key_down(void *ctx, const char *event, void *data) {
    EditorPanelConsole *panel = (EditorPanelConsole *)ctx;
    const my_event_t *e = (const my_event_t *)data;
    (void)event;
    if (panel == NULL || e == NULL || e->type != MY_EVENT_KEY_DOWN ||
        panel->edit == NULL || e->u.key.modifiers != 0u) {
        return;
    }
    if (e->u.key.key == MY_KEY_TAB) {
        console_complete(panel);
    } else if (e->u.key.key == MY_KEY_UP) {
        if (panel->history_count == 0u || panel->history_cursor == 0u) {
            return; /* clamped at the oldest */
        }
        if (panel->history_cursor == panel->history_count) {
            const char *cur = my_edit_get_text(panel->edit);
            (void)snprintf(panel->stash, sizeof(panel->stash), "%s",
                           cur != NULL ? cur : "");
        }
        panel->history_cursor--;
        (void)my_edit_set_text(panel->edit,
                               panel->history[panel->history_cursor]);
    } else if (e->u.key.key == MY_KEY_DOWN) {
        if (panel->history_cursor == panel->history_count) {
            return; /* already at the live line */
        }
        panel->history_cursor++;
        if (panel->history_cursor == panel->history_count) {
            (void)my_edit_set_text(panel->edit, panel->stash);
        } else {
            (void)my_edit_set_text(panel->edit,
                                   panel->history[panel->history_cursor]);
        }
    }
}

/* Section vtable: consume an unmodified Tab bubbling up from the focused
 * edit so the dispatcher does not walk focus away (see the DISPATCH FINDING
 * in the header comment). Without a console core Tab completes nothing, so
 * it bubbles on like everything else. The section's user data is the panel. */
static my_ret_t console_section_on_event(my_widget_t *widget,
                                         const my_event_t *event) {
    const EditorPanelConsole *panel =
        (const EditorPanelConsole *)my_widget_get_user_data(widget);
    if (panel != NULL && panel->console != NULL && event != NULL &&
        event->type == MY_EVENT_KEY_DOWN &&
        event->u.key.key == MY_KEY_TAB && event->u.key.modifiers == 0u) {
        return MY_RET_OK;
    }
    return MY_RET_NOT_SUPPORTED;
}

static const char *const k_view_cvar_names[EDITOR_VIEW_TOGGLE_COUNT] = {
    "view.grid", "view.stats", "view.wireframe", "view.snap"};
static const char *const k_view_cvar_help[EDITOR_VIEW_TOGGLE_COUNT] = {
    "viewport ground grid", "viewport stats overlay", "viewport wireframe proxies",
    "gizmo snapping"};

/* view.* changed: forward to the shell unless sync_view is the writer. The
 * CVar user pointer is the panel; the toggle comes from the name. */
static void console_view_cvar_changed(const char *name, void *user) {
    EditorPanelConsole *panel = (EditorPanelConsole *)user;
    BreakCVarValue value;
    if (panel == NULL || panel->syncing_view || name == NULL) {
        return;
    }
    for (u32 i = 0u; i < (u32)EDITOR_VIEW_TOGGLE_COUNT; ++i) {
        if (strcmp(name, k_view_cvar_names[i]) == 0 &&
            break_cvar_get(panel->cvars, name, BREAK_CVAR_BOOL, &value) == BREAK_CVAR_OK) {
            editor_shell_set_view_toggle(panel->shell, (EditorViewToggle)i, value.boolean);
            return;
        }
    }
}

void editor_panel_console_sync_view(EditorPanelConsole *panel) {
    if (panel == NULL || panel->cvars == NULL || panel->syncing_view) {
        return;
    }
    panel->syncing_view = true;
    for (u32 i = 0u; i < (u32)EDITOR_VIEW_TOGGLE_COUNT; ++i) {
        BreakCVarValue value;
        value.boolean = editor_shell_view_toggle(panel->shell, (EditorViewToggle)i);
        (void)break_cvar_set(panel->cvars, k_view_cvar_names[i], value, false);
    }
    panel->syncing_view = false;
}

static void console_register_view_cvars(EditorPanelConsole *panel) {
    for (u32 i = 0u; i < (u32)EDITOR_VIEW_TOGGLE_COUNT; ++i) {
        BreakCVarDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.name = k_view_cvar_names[i];
        desc.type = BREAK_CVAR_BOOL;
        desc.help = k_view_cvar_help[i];
        desc.default_value.boolean = editor_shell_view_toggle(panel->shell, (EditorViewToggle)i);
        desc.changed = console_view_cvar_changed;
        desc.changed_user = panel;
        (void)break_cvar_register(panel->cvars, &desc);
    }
}

/* The view.preset group: the first bundled location that loads wins. The
 * members keep their current values (KEEP_MEMBERS), so saved settings are
 * never overridden at startup. A missing file only leaves the group out. */
static void console_load_view_preset(EditorPanelConsole *panel) {
    char path[512];
    char error[128];
    if (panel->groups == NULL) {
        return;
    }
    for (usize i = 0u; i < BREAK_EDITOR_BUNDLED_FONT_PATHS; ++i) {
        FILE *probe;
        if (!break_editor_bundled_asset_path(EDITOR_VIEW_PRESET_REL, i, path, sizeof(path))) {
            continue;
        }
        probe = fopen(path, "rb");
        if (probe == NULL) {
            continue;
        }
        fclose(probe);
        if (break_cvar_group_load(panel->groups, "view.preset", path,
                                  BREAK_CVAR_GROUP_KEEP_MEMBERS, error,
                                  sizeof(error)) != BREAK_CVAR_OK) {
            editor_shell_log(panel->shell, "view.preset: %s", error);
        }
        return;
    }
}

/* After every console statement (each `;` part and each exec line), so a
 * later statement on the same line overrides what the group just wrote. */
static void console_after_statement(BreakConsole *console, void *user) {
    EditorPanelConsole *panel = (EditorPanelConsole *)user;
    (void)console;
    if (panel->groups != NULL && break_cvar_group_apply_pending(panel->groups) != BREAK_CVAR_OK) {
        editor_shell_log(panel->shell, "cvar group: a member refused its value");
    }
}

/* group.apply <name> -> rewrite the members for the group's current level
 * (setting a group to the value it already has changes nothing). */
static BreakConsoleStatus console_cmd_group_apply(BreakConsole *console, u32 argc,
                                                  const char *const *argv, void *user) {
    EditorPanelConsole *panel = (EditorPanelConsole *)user;
    BreakCVarStatus status;
    if (argc != 2u) {
        break_console_print(console, "usage: group.apply <group>");
        return BREAK_CONSOLE_INVALID;
    }
    status = panel->groups != NULL ? break_cvar_group_apply(panel->groups, argv[1])
                                   : BREAK_CVAR_FAILED;
    if (status == BREAK_CVAR_FAILED) {
        break_console_print(console, "no cvar group %s", argv[1]);
        return BREAK_CONSOLE_NOT_FOUND;
    }
    if (status != BREAK_CVAR_OK) {
        break_console_print(console, "cvar group: a member refused its value");
        return BREAK_CONSOLE_FAILED;
    }
    return BREAK_CONSOLE_OK;
}

/* group.status -> one "<name> = <value> (real <level>)" line per group. */
static BreakConsoleStatus console_cmd_group_status(BreakConsole *console, u32 argc,
                                                   const char *const *argv, void *user) {
    EditorPanelConsole *panel = (EditorPanelConsole *)user;
    (void)argc;
    (void)argv;
    if (panel->groups == NULL || break_cvar_group_count(panel->groups) == 0u) {
        break_console_print(console, "no cvar groups");
        return BREAK_CONSOLE_OK;
    }
    for (u32 i = 0u; i < break_cvar_group_count(panel->groups); ++i) {
        const char *name = break_cvar_group_name(panel->groups, i);
        char value[BREAK_CVAR_FORMAT_CAPACITY];
        if (break_cvar_format(panel->cvars, name, value, sizeof(value)) != BREAK_CVAR_OK) {
            value[0] = '?';
            value[1] = '\0';
        }
        break_console_print(console, "%s = %s (real %d)", name, value,
                            (int)break_cvar_group_real_level(panel->groups, name));
    }
    return BREAK_CONSOLE_OK;
}

static void console_register_builtins(EditorPanelConsole *panel) {
    BreakConsoleCommandDesc desc;
    if (panel->console == NULL) {
        return;
    }
    memset(&desc, 0, sizeof(desc));
    desc.name = "scene.save";
    desc.help = "save the scene to its current path";
    desc.run = console_cmd_scene_save;
    desc.user = panel->shell;
    (void)break_console_register(panel->console, &desc);
    memset(&desc, 0, sizeof(desc));
    desc.name = "console.clear";
    desc.help = "clear the console log";
    desc.run = console_cmd_clear;
    desc.user = panel->shell;
    (void)break_console_register(panel->console, &desc);
    memset(&desc, 0, sizeof(desc));
    desc.name = "log.level";
    desc.help = "show or set the stderr log level: trace|debug|info|warn|error|fatal";
    desc.run = console_cmd_log_level;
    desc.user = panel->shell;
    (void)break_console_register(panel->console, &desc);
    memset(&desc, 0, sizeof(desc));
    desc.name = "log.console_level";
    desc.help = "show or set the level of log lines shown in this console";
    desc.run = console_cmd_log_console_level;
    desc.user = panel->shell;
    (void)break_console_register(panel->console, &desc);
    memset(&desc, 0, sizeof(desc));
    desc.name = "mem";
    desc.help = "show process and Lua memory";
    desc.run = console_cmd_mem;
    desc.user = panel->shell;
    (void)break_console_register(panel->console, &desc);
    memset(&desc, 0, sizeof(desc));
    desc.name = "group.status";
    desc.help = "show each cvar group's value and the level the cvars match";
    desc.run = console_cmd_group_status;
    desc.user = panel;
    (void)break_console_register(panel->console, &desc);
    memset(&desc, 0, sizeof(desc));
    desc.name = "group.apply";
    desc.help = "rewrite a cvar group's members for its current level";
    desc.run = console_cmd_group_apply;
    desc.user = panel;
    (void)break_console_register(panel->console, &desc);
    break_console_set_statement_hook(panel->console, console_after_statement, panel);
    console_register_view_cvars(panel);
    panel->groups = break_cvar_group_set_create(panel->cvars);
    console_load_view_preset(panel);
}

EditorPanelConsole *editor_panel_console_create(BreakEditorShell *shell) {
    EditorPanelConsole *panel;
    if (shell == NULL) {
        return NULL;
    }
    panel = (EditorPanelConsole *)calloc(1u, sizeof(EditorPanelConsole));
    if (panel == NULL) {
        return NULL;
    }
    panel->shell = shell;
    /* own the CVar registry and console core; NULL = degraded (bounded error
     * line per Enter), the panel still builds */
    panel->cvars = break_cvar_create(EDITOR_CONSOLE_CVAR_CAPACITY);
    panel->console = break_console_create(panel->cvars, console_panel_output, shell);
#ifdef BREAK_EDITOR_SHELL_TESTING
    if (g_editor_fail_console_core) {
        g_editor_fail_console_core = false;
        break_console_destroy(panel->console);
        panel->console = NULL;
    }
#endif
    console_register_builtins(panel);
    panel->history_cursor = 0u;
    return panel;
}

void editor_panel_console_destroy(EditorPanelConsole *panel) {
    if (panel == NULL) {
        return;
    }
    /* CPU-side state only — the edit widget belongs to the window tree.
     * Groups borrow the registry, so they go first. */
    break_cvar_group_set_destroy(panel->groups);
    break_console_destroy(panel->console);
    break_cvar_destroy(panel->cvars);
    free(panel);
}

bool editor_panel_console_build(EditorPanelConsole *panel, my_widget_t *parent) {
    static const my_widget_vtable_t k_console_section_vtable = {
        NULL, console_section_on_event, NULL, NULL};
    my_widget_t *section;
    my_widget_t *label;
    if (panel == NULL || parent == NULL) {
        return false;
    }
    section = my_widget_create(NULL, "editor-console-panel");
    if (section == NULL) {
        return false;
    }
    (void)my_widget_subclass_init(section, &k_console_section_vtable);
    (void)my_widget_set_user_data(section, panel);
    (void)my_widget_set_layouter(section,
                                 my_layouter_linear_create(NULL, false, 2));
    label = my_label_create(NULL, break_editor_tr(BREAK_EDITOR_TR_CONSOLE_TITLE));
    if (label == NULL) {
        my_widget_unref(section);
        return false;
    }
    (void)my_widget_set_name(label, "editor-console-label");
    panel->title = label;
    (void)my_widget_set_layout_params(label, "w:100% h:22");
    if (my_widget_add_child(section, label) == MY_RET_OK) {
        my_widget_unref(label);
    } else {
        my_widget_unref(label);
        my_widget_unref(section);
        return false;
    }
    panel->edit = my_edit_create(NULL);
    if (panel->edit == NULL) {
        my_widget_unref(section);
        return false;
    }
    (void)my_widget_set_name(panel->edit, "editor-console-edit");
    (void)my_edit_set_hint(panel->edit,
                           break_editor_tr(BREAK_EDITOR_TR_CONSOLE_HINT));
    (void)my_edit_set_max_len(panel->edit, EDITOR_CONSOLE_EDIT_MAX_CODEPOINTS);
    (void)my_widget_on(panel->edit, "activate", on_console_edit_activate, panel);
    (void)my_widget_on(panel->edit, "key_down", on_console_edit_key_down, panel);
    (void)my_widget_set_layout_params(panel->edit, "w:100% h:26");
    if (my_widget_add_child(section, panel->edit) == MY_RET_OK) {
        my_widget_unref(panel->edit);
    } else {
        my_widget_unref(panel->edit);
        my_widget_unref(section);
        return false;
    }
    (void)my_widget_set_layout_params(section, "w:100% h:52");
    if (my_widget_add_child(parent, section) == MY_RET_OK) {
        my_widget_unref(section);
    } else {
        my_widget_unref(section);
        return false;
    }
    return true;
}

usize editor_panel_console_history_count(const EditorPanelConsole *panel) {
    return panel != NULL ? (usize)panel->history_count : 0u;
}

BreakConsole *editor_panel_console_core(EditorPanelConsole *panel) {
    return panel != NULL ? panel->console : NULL;
}

void editor_panel_console_retranslate(EditorPanelConsole *panel) {
    if (panel == NULL) {
        return;
    }
    if (panel->title != NULL) {
        (void)my_label_set_text(panel->title,
                                break_editor_tr(BREAK_EDITOR_TR_CONSOLE_TITLE));
    }
    if (panel->edit != NULL) {
        (void)my_edit_set_hint(panel->edit,
                               break_editor_tr(BREAK_EDITOR_TR_CONSOLE_HINT));
    }
}
