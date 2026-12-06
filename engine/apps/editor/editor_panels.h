#pragma once
/* BreakEditorShell — Stage 4 scene editor Phase 1 shell + panels (Task 4).
 *
 * The shell owns ONE BreakEditorDoc and the myui widget tree that edits it:
 * toolbar (add/remove entity buttons + tool state label), left outliner
 * (virtualized my_list_view over break_editor_doc_entity_*), center 3D
 * viewport panel (Phase 2 Task 3: offscreen RHI render blitted into the
 * layout + pointer routing into the CPU viewport/gizmo core), right inspector
 * (selected entity name edit + editable component f32 fields), bottom row
 * (Phase 3 Task 3: two columns — the bounded 64-entry console log ring on a
 * read-only my_text_area left, the Lua console right), a status bar
 * (entity count / dirty marker / last command description), and a Ctrl+P
 * command palette (my_edit + filtered my_list_view over the registered
 * command names; executes on "activate").
 *
 * Layering rule (plan Global Constraints): widget callbacks NEVER call
 * world_* directly — every document mutation routes through
 * break_editor_doc_* / break_editor_undo/redo so the command stack stays the
 * single mutation path. Pinned by test_editor_shell.c
 * (rename_via_name_edit_then_undo_reverts_displayed_name and
 * inspector_field_edit_routes_through_command_stack).
 *
 * Selection lives on the SHELL (BreakEditorEntityId selected), not on the
 * doc: the doc API surface from Tasks 1-3 has no selection set, and Phase 1
 * keeps it that way (the sidecar stores names only). Outliner row clicks set
 * it via break_editor_shell_select_index; any refresh re-validates it against
 * the doc and clears it when the entity no longer exists.
 *
 * Window binding: break_editor_shell_create(win) builds the panel tree into
 * the window's content widget (BORROWED window — the BreakUI bridge owns it;
 * editor_main.c path). break_editor_shell_create_for_test() instead creates
 * its own dummy-PAL platform + main loop + window manager + 800x480 window
 * (headless, no RHI) and builds into that. Both paths share every panel
 * builder and the shortcut table, so the headless tests exercise the same
 * wiring the real window uses. The shell root is attached with a linear
 * layouter on the window content widget so window resizes reflow the panels
 * (the palette overlay is a floating child, skipped by layouters).
 *
 * Key routing in the real window: the shell listens for "key_down" on its
 * root container; the myui dispatcher bubbles unconsumed key events from the
 * focused widget up to it (my_event_dispatch.c: KEY_DOWN delivers to the
 * focused widget and bubbles to parents), so shortcuts fire only when the
 * focused widget did not consume the key (e.g. typing Q into an edit field
 * does not switch tools). The shell focuses its root container at create so
 * shortcuts work before any widget is clicked. Tests bypass dispatch and call
 * break_editor_shell_dispatch_key directly.
 *
 * Shortcut routing (editor_panels.c; generic letter keys ignore SHIFT,
 * Ctrl/Alt must match exactly):
 *   Q/W/E/R   gizmo mode NONE/TRANSLATE/ROTATE/SCALE + tool label (Phase 2)
 *   F         focus the camera on the selected entity (Phase 2: real
 *             break_editor_camera_focus on the proxy AABB; view state, not
 *             undoable)
 *   Ctrl+Shift+R queue a viewport shader reload (no GPU work in the callback)
 *   Ctrl+Shift+P/D/L show the profiler / show the network page and log the
 *             remote debug state / rebuild the Lua console
 *   F5/F6     enter play mode (F6 only with a current scene path); marks the
 *             undo history (editor_cmd.h break_editor_history_mark)
 *   F7        pause / resume play mode
 *   F8        stop: rewind the history to the mark and return to edit
 *   Ctrl+S    save to the path set via break_editor_shell_set_scene_path
 *   Ctrl+Z/Y  undo/redo via the doc command stack; mid-gizmo-drag they first
 *             END+COMMIT the in-progress drag (Task 3 policy, pinned by
 *             mid_drag_ctrl_z_commits_then_undoes_the_drag) so the undo
 *             reverts exactly that one committed drag command
 *   Z         toggle the viewport wireframe (view state; Ctrl+Z stays undo)
 *   Ctrl+P    toggle the command palette
 *   Escape    close the palette (while open)
 *   Return    execute the first filtered palette command (while open)
 *
 * Phase 2 Task 3 viewport panel: the middle row is outliner w:25% +
 * viewport w:1f h:100% + inspector w:28%. The shell owns the
 * BreakEditorCamera (view state), the BreakEditorGizmo (glued to the
 * selection: attach on select, detach when the selection clears), and the
 * BreakEditorViewport3D (GPU side). The viewport widget routes pointer
 * events into the CPU core: left press = gizmo begin_drag else pick+select
 * (miss clears the selection), left-drag with an active gizmo = gizmo drag,
 * right/alt-left drag = orbit, middle/shift-left drag = pan, wheel = zoom.
 * The widget invalidates itself every frame while visible (live 3D view;
 * see break_editor_shell_tick) so the retained UI repaints it — the plan's
 * documented intended damage exception. The dummy-PAL test path has no RHI
 * device: break_editor_shell_render_viewport is a guarded no-op there and no
 * GPU call ever happens (pinned by
 * viewport_render_without_device_is_bounded_noop).
 *
 * Phase 3 Task 3 panels (design doc: docs/design/editor_panels_phase3.md):
 *   - ASSETS browser under the outliner (bottom of the left column, h:40%):
 *     path label + list_view over the Phase 3 Task 1 BreakEditorAssets
 *     model; row 0 is always ".."; row click activates — dirs navigate,
 *     a .bscn loads confirm-free via break_editor_doc_load (world swap +
 *     undo-stack clear are the Phase 2 documented semantics; the load is
 *     logged to the console ring), other files get a bounded note.
 *   - LUA console at bottom-right: the bottom row became two columns —
 *     console ring left (w:1f), Lua panel right (w:40%, my_edit + Enter
 *     evaluates through the Phase 3 Task 2 BreakEditorLuaConsole; core
 *     output lines land in the SHARED console ring prefixed "lua| ").
 *     my_edit has no history recall, so the panel owns a bounded 32-entry
 *     history with Up/Down set_text recall.
 *   - CONSOLE command field (editor_panel_console.c) under the log on the
 *     Console page: Enter runs break_console_execute ("> <line>" echo, output
 *     unprefixed in the shared ring), Tab completes, Up/Down recall 32
 *     entries. Commands: scene.save (Ctrl+S) and console.clear.
 *   - PROFILER view under the inspector (h:30%): pure view — snapshots
 *     profiler_last_frame() at <= 4 Hz from break_editor_shell_tick into
 *     top-N (N<=16) "<name> <ms> ms" rows; NEVER mutates profiler state.
 *   - NETWORK diagnostics under the profiler (Phase 4 Task 3, h:20%; the
 *     right column is the diagnostics area): pure view of the attached
 *     remote's reactor/session/admission/connection state at <= 4 Hz;
 *     "remote: off" when none is attached.
 *   The panel structs are opaque to the shell (one pointer each);
 *   cross-TU wiring goes through editor_shell_internal.h (the
 *   editor_viewport3d.c precedent).
 *
 * Bounds: console ring 64 entries x 128 bytes; palette filter and name edits
 * capped at 127 codepoints (name cap is the doc's BREAK_EDITOR_NAME_CAPACITY);
 * scene path capped at BREAK_EDITOR_SCENE_PATH_CAPACITY; the row-click
 * context pool is fixed at 64 entries per shell (virtualized lists create
 * only visible+1 rows; on exhaustion rows still render but lose click).
 * Phase 3 Task 3 additions: assets row-click pool 32; Lua history 32 entries
 * x 1024 bytes + 255-codepoint edit cap (an edit-sourced line always fits a
 * history entry); profiler snapshot 16 rows x 80 bytes refreshed at <= 4 Hz;
 * assets/profiler paths and rows bounded by the Task 1 model caps.
 * Phase 4 Task 3: network snapshot 16 rows x 96 bytes refreshed at <= 4 Hz
 * (5 fixed rows + up to 11 connection rows).
 * LOG_* routing: one log sink per shell, staging buffer 64 records (file name
 * 63 bytes, message 127 bytes, both cut on UTF-8).
 *
 * Threading: single-owner-thread convention, same as the document. */

#include "editor_image_preview.h"
#include <core/types.h>

#include <editor/editor_doc.h>
#include <editor/editor_scene_deps.h>
#include <editor/editor_i18n.h>
#include <editor/editor_plugin_cmds.h>
#include <editor/editor_plugin_sections.h>
#include <editor/editor_plugin_panels.h>
#include <editor/editor_gizmo.h>
#include <editor/editor_viewport.h>
#include <rhi/rhi.h>

struct my_window_t;
struct my_widget_t;

typedef struct BreakEditorShell BreakEditorShell;

/* Real-window path: builds the panel tree into win's content widget. The
 * window is borrowed; the doc and the panel tree are shell-owned. NULL on
 * bounded failure (allocation). */
BreakEditorShell *break_editor_shell_create(struct my_window_t *win);

#ifdef BREAK_EDITOR_SHELL_TESTING
/* Headless test path: dummy PAL + own 800x480 window, no RHI. Test builds
 * only, like every *_for_test seam in this header. */
BreakEditorShell *break_editor_shell_create_for_test(void);
#endif

/* NULL returns true. The real-window path detaches the panel tree from the
 * borrowed window; the test path tears down its window/wm/loop/pal. false
 * means shader shutdown timed out: no other teardown ran and the same shell,
 * document, viewport, logger and borrowed device remain alive for retry. */
bool break_editor_shell_destroy(BreakEditorShell *shell);

/* Shortcut router (see the header table). Returns true when the key was
 * consumed by a shortcut (or by the open palette's Escape/Return). */
bool break_editor_shell_dispatch_key(BreakEditorShell *shell, u32 key,
                                     u32 modifiers);

/* Configures the Ctrl+S / palette-save target (bounded copy; false on NULL
 * shell/path or over-cap path, leaving the previous path unchanged). */
/* Opens a scene the way `editor <path>` does: an existing file is loaded
 * (and becomes the save target); a missing file just becomes the save
 * target of a new document; a file that exists but does not load is NOT
 * made the save target (so Ctrl+S cannot overwrite it) and false is
 * returned. The outcome is logged to the console. */
/* Selected entities: the primary (break_editor_shell_selected) plus any
 * added with Ctrl+click in the outliner. 0 when nothing is selected. */
u32 break_editor_shell_selection_count(const BreakEditorShell *shell);
bool break_editor_shell_open_scene(BreakEditorShell *shell, const char *path);
/* The host asks before closing the window. true = close now. With unsaved
 * changes the first request returns false and says so on the console and
 * status bar; a second request with no edit in between returns true
 * (discard). Any document change re-arms the warning. */
bool break_editor_shell_request_close(BreakEditorShell *shell);
/* Window title for the host: "[* ]<scene file name> - Break Scene Editor"
 * ("Untitled" without a save path; "* " while there are unsaved changes),
 * in the UI language. The buffer is shell-owned and recomputed on each
 * call; the revision changes only when the text does, so the host can
 * retitle the OS window only then. */
const char *break_editor_shell_window_title(BreakEditorShell *shell);
u32 break_editor_shell_window_title_revision(const BreakEditorShell *shell);
bool break_editor_shell_set_scene_path(BreakEditorShell *shell,
                                       const char *path);
/* Ctrl+S equivalent (console/status notes included). true only when a scene
 * path is configured and the BSCN + sidecar were written. */
bool break_editor_shell_save(BreakEditorShell *shell);
/* Reload the configured scene path from disk. Refuses (false, document
 * untouched) without a path, when the file is missing, or while there are
 * unsaved changes: unlike the local Open flow there is no confirm-by-repeat,
 * so this can never discard work. */
bool break_editor_shell_revert(BreakEditorShell *shell);
/* View-state control (remote VIEW message). For each bit set in mask:
 * BREAK_EDITOR_VIEW_GRID / _STATS take their on/off state from the same bit
 * of value; BREAK_EDITOR_VIEW_RESET_CAMERA returns to the starting view.
 * Grid/stats changes persist like the palette toggles. Never edits the
 * document. false (nothing applied) for unknown mask bits. */
#define BREAK_EDITOR_VIEW_GRID 0x01u
#define BREAK_EDITOR_VIEW_STATS 0x02u
#define BREAK_EDITOR_VIEW_RESET_CAMERA 0x04u
#define BREAK_EDITOR_VIEW_WIREFRAME 0x08u
bool break_editor_shell_apply_view(BreakEditorShell *shell, u8 mask, u8 value);
/* Queue a viewport shader reload, the same request as Ctrl+Shift+R (and the
 * remote RENDER action 1). false when there is no viewport or no reload
 * owner; the outcome is reported later through the reload log and the
 * render debugger rows. Never edits the document. */
bool break_editor_shell_request_shader_reload(BreakEditorShell *shell);
/* Replace the viewport camera with `pose` after validating every field
 * (finite; |target| and |yaw| <= 1e6; |pitch| <= BREAK_EDITOR_CAMERA_PITCH_LIMIT;
 * distance within [MIN_DISTANCE, MAX_DISTANCE]; fov_y within [1°, 170°]).
 * false = rejected, camera untouched. View state: no doc edit, no undo. */
bool break_editor_shell_set_camera_pose(BreakEditorShell *shell,
                                        const BreakEditorCamera *pose);

/* Read-only inspection surface (borrowed results; used by the headless tests
 * and by editor_main for status plumbing). */
BreakEditorDoc *break_editor_shell_doc(BreakEditorShell *shell); /* borrowed */
struct my_window_t *break_editor_shell_window(BreakEditorShell *shell);
struct my_widget_t *break_editor_shell_root(BreakEditorShell *shell);
usize break_editor_shell_outliner_count(const BreakEditorShell *shell);
const char *break_editor_shell_tool_text(const BreakEditorShell *shell);

/* Switches the editor UI language (editor_i18n.h) and re-applies it to the
 * shell and every panel at once: toolbar, panel titles, tool label, status
 * bar, inspector, palette rows and filter. Console lines already written keep
 * their language; the switch itself is logged in the new one. The palette
 * also offers "Language: English" / "语言：中文". false for a NULL shell or an
 * unknown language (nothing changes). Shell thread only. */
/* Switches the editor look between JetBrains New UI dark (false) and light
 * (true). The whole window repaints; a sheet that fails to parse keeps the
 * current look and returns false. Also in the command palette
 * ("Theme: Light" / "Theme: Dark"). */
bool break_editor_shell_set_theme(BreakEditorShell *shell, bool light);
/* Tool-window tab areas: 0 = bottom (Console, Lua, Flow, Plugins, Audio), 1 = right
 * diagnostics (Profiler, Network, Render). select_tab shows that page and hides the
 * others (false for an unknown area/index); active_tab returns the shown
 * index (0 for an unknown area). */
bool break_editor_shell_select_tab(BreakEditorShell *shell, u32 area,
                                   u32 index);
u32 break_editor_shell_active_tab(const BreakEditorShell *shell, u32 area);
/* Loads the UI preferences file at `path` (editor_settings.h), applies its
 * theme, active tabs and — unless `keep_current_lang` (the user passed
 * --lang) — its language, then saves every later theme/language/tab change
 * back to `path`. A missing file applies defaults and is created on the
 * first change. false for NULL/empty/over-long paths (nothing applied). */
bool break_editor_shell_use_settings(BreakEditorShell *shell, const char *path,
                                     bool keep_current_lang);
/* Index (within the current matches) of the palette row Up/Down highlight
 * and Enter runs; 0 after open and after every filter change. */
u32 break_editor_shell_palette_cursor(const BreakEditorShell *shell);
bool break_editor_shell_set_language(BreakEditorShell *shell,
                                     BreakEditorLang lang);
const char *break_editor_shell_status_text(const BreakEditorShell *shell);
/* Editor play mode (F5-F8). While not EDIT, Ctrl+S / Ctrl+N (and the palette
 * Save) are refused with "play: stop first"; PLAYING advances the frame
 * counter once per break_editor_shell_tick, PAUSED does not. NULL shell =>
 * EDIT / 0. */
typedef enum {
    BREAK_EDITOR_PLAY_EDIT = 0,
    BREAK_EDITOR_PLAY_PLAYING = 1,
    BREAK_EDITOR_PLAY_PAUSED = 2
} BreakEditorPlayState;
BreakEditorPlayState break_editor_shell_play_state(const BreakEditorShell *shell);
u64 break_editor_shell_play_frames(const BreakEditorShell *shell);
const char *break_editor_shell_console_text(const BreakEditorShell *shell);
const char *break_editor_shell_name_edit_text(const BreakEditorShell *shell);
BreakEditorEntityId break_editor_shell_selected(const BreakEditorShell *shell);

/* Selects the entity at outliner row i (the row-click handler routes here).
 * Bounded false for i >= entity count; clears nothing on failure. */
bool break_editor_shell_select_index(BreakEditorShell *shell, usize i);

/* Command palette inspection/control (the my_edit "changed" handler routes
 * through break_editor_shell_palette_set_filter). */
bool break_editor_shell_palette_is_open(const BreakEditorShell *shell);
usize break_editor_shell_palette_count(const BreakEditorShell *shell);
bool break_editor_shell_palette_set_filter(BreakEditorShell *shell,
                                           const char *text);
/* Borrowed registry of plugin commands (capacity 64; NULL for a NULL
 * shell). Its commands are listed after the built-in and recent palette
 * rows, match on label or id, and run with the shell's doc; a command that
 * returns false logs "plugin command '<id>' failed". Remove a plugin's
 * commands (break_editor_plugin_cmds_remove_owner) before unloading it. */
BreakEditorPluginCmds *break_editor_shell_plugin_cmds(BreakEditorShell *shell);

/* Borrowed registry of plugin inspector sections (capacity 64; NULL for a
 * NULL shell). After the component rows, the inspector shows each section
 * whose describe callback accepts the selected entity: a title label
 * "editor-plugin-section-title-<id>" and a text label
 * "editor-plugin-section-<id>". Sections are read when the inspector is
 * rebuilt (selection change or any refresh). Remove a plugin's sections
 * (break_editor_plugin_sections_remove_owner) before unloading it. */
BreakEditorPluginSections *break_editor_shell_plugin_sections(BreakEditorShell *shell);

/* Borrowed registry of plugin tool-window panels (capacity 16; NULL for a
 * NULL shell). The "Plugins" page of the bottom tool window
 * ("editor-plugins-panel", tab index 3) shows, in registry order, a title
 * label "editor-plugin-panel-title-<id>", a text label
 * "editor-plugin-panel-<id>", one edit
 * "editor-plugin-panel-input-<id>.<input id>" per input and, when the panel
 * has buttons, a row "editor-plugin-panel-buttons-<id>" of buttons
 * "editor-plugin-panel-button-<id>.<button id>" per panel whose callback
 * returns true, or the hint label "editor-plugins-empty" when none does. A
 * button click, or Enter in an input, runs its callback with the shell doc,
 * logs a false result and rebuilds the views and the page; typing stores
 * the input's draft. The page is rebuilt by
 * break_editor_shell_refresh_plugin_panels and, while it is visible, by
 * break_editor_shell_tick at most every 250 ms while no widget on it has
 * focus. Remove a plugin's panels
 * (break_editor_plugin_panels_remove_owner) before unloading it. */
BreakEditorPluginPanels *break_editor_shell_plugin_panels(BreakEditorShell *shell);
/* Rebuilds the Plugins page now (titles, input hints and button labels in
 * the current language). NULL no-op. */
void break_editor_shell_refresh_plugin_panels(BreakEditorShell *shell);

/* ---------------- Phase 2 Task 3: viewport panel ---------------- */

/* Borrowed viewport panel widget (NULL before the tree is built). */
struct my_widget_t *break_editor_shell_viewport_widget(BreakEditorShell *shell);
/* Borrowed viewport GPU side (shell-owned; never NULL on a live shell). */
struct BreakEditorViewport3D *break_editor_shell_viewport3d(
    BreakEditorShell *shell);
/* Borrowed mutable camera (view state — mutations are NOT undoable by
 * design; the viewport widget's pointer routing drives this). */
BreakEditorCamera *break_editor_shell_camera(BreakEditorShell *shell);
/* Borrowed gizmo (shell-owned; attached to the selection). */
BreakEditorGizmo *break_editor_shell_gizmo(BreakEditorShell *shell);
/* Current gizmo mode == the shell tool state (NONE/TRANSLATE/ROTATE/SCALE). */
BreakEditorGizmoMode break_editor_shell_gizmo_mode(
    const BreakEditorShell *shell);
/* Selection from a viewport pick: valid id selects (+ gizmo attach);
 * BREAK_EDITOR_ENTITY_NULL clears (+ detach). Bounded false only for a NULL
 * shell. Routes the refresh fan-out like a row click. */
bool break_editor_shell_select_id(BreakEditorShell *shell,
                                  BreakEditorEntityId id);
/* Replaces the selection with ids (ids[0] becomes the primary), or with
 * `add` joins them to the current one with ids[0] as the new primary.
 * Duplicates are folded; the extras cap applies. n == 0 without `add`
 * clears. Used by viewport box select. false only for a NULL shell or a
 * NULL ids with n > 0. */
bool break_editor_shell_select_ids(BreakEditorShell *shell,
                                   const BreakEditorEntityId *ids, u32 n,
                                   bool add);
/* Viewport fly. The viewport turns it on while its right button is held
 * (and off on release, which also drops held keys). While on, W/A/S/D/Q/E
 * without Ctrl/Alt are held movement keys (forward/left/back/right/down/up)
 * instead of tool shortcuts; tick() moves the camera by elapsed time at
 * break_editor_camera_fly_step units per second. fly_advance applies
 * `seconds` (0 < s <= 1) of movement now; false when nothing moved. */
void break_editor_shell_set_flying(BreakEditorShell *shell, bool on);
bool break_editor_shell_fly_advance(BreakEditorShell *shell, f32 seconds);
/* Viewport stats overlay (default on; palette "Toggle viewport stats";
 * persisted as stats=on|off). overlay_text is the line the viewport paints
 * at its top-left — entity count, selection count, draw calls and FBO size
 * of the last render, in the UI language — or "" when hidden. The buffer
 * is shell-owned and rewritten on every call. */
bool break_editor_shell_viewport_stats_visible(const BreakEditorShell *shell);
/* Viewport ground grid (default on; palette "Toggle ground grid";
 * persisted as grid=on|off). */
bool break_editor_shell_grid_visible(const BreakEditorShell *shell);
/* Viewport wireframe proxies (default off; palette "Toggle wireframe";
 * persisted as wireframe=on|off; remote VIEW bit 3). */
bool break_editor_shell_wireframe(const BreakEditorShell *shell);
/* Gizmo snapping (default off; S / palette; persisted as snap=on|off). */
bool break_editor_shell_snap_enabled(const BreakEditorShell *shell);
/* H hides the selected entities in the viewport (not drawn, not pickable,
 * skipped by F on the whole scene) and clears the selection; Alt+H shows
 * everything again. View state: no undo, never saved, removed entities
 * drop out. At most 256 hidden. */
bool break_editor_shell_entity_hidden(const BreakEditorShell *shell,
                                      BreakEditorEntityId id);
u32 break_editor_shell_hidden_count(const BreakEditorShell *shell);
const char *break_editor_shell_viewport_overlay_text(BreakEditorShell *shell);
/* True while a viewport box (marquee) drag is in progress. */
bool break_editor_shell_viewport_box_active(BreakEditorShell *shell);
/* Republish the status/inspector/outliner (viewport gizmo drags end here so
 * the status bar's last-command text tracks them). */
void break_editor_shell_refresh(BreakEditorShell *shell);
/* Per-frame housekeeping from the editor main loop: invalidates the viewport
 * widget while visible (live-view damage) and reconciles the gizmo attach
 * with the selection; ends by draining staged LOG_* records into the console
 * (break_editor_shell_drain_log). Safe no-op on NULL. */
void break_editor_shell_tick(BreakEditorShell *shell);
/* LOG_* routing: the shell registers a log sink (level INFO; console command
 * log.console_level changes it) whose callback, on any thread, only copies
 * the record into a 64-entry staging buffer (dropping the oldest when full).
 * break_editor_shell_tick, or this call, moves the staged records into the
 * console ring as "[LEVEL] file:line message", followed by one
 * "[log] dropped N line(s)" note after an overflow. Owner thread only; NULL
 * is a no-op. When the sink table was full at create the shell routes
 * nothing and logs one "[log] console routing unavailable" note. */
void break_editor_shell_drain_log(BreakEditorShell *shell);
/* Records staged and not yet drained (0 for NULL). */
usize break_editor_shell_log_pending(const BreakEditorShell *shell);
/* Renders the 3D viewport pass into cmd (between break_ui_frame_begin and
 * break_ui_render). Guarded no-op without a live device/cmd or before the
 * panel tree exists — the dummy-PAL test path never touches the GPU. */
void break_editor_shell_render_viewport(BreakEditorShell *shell,
                                        void *rhi_device, void *rhi_cmd,
                                        int drawable_w, int drawable_h,
                                        int logical_w, int logical_h);

/* ---------------- Phase 3 Task 3: assets / lua / profiler panels --------- */

/* Re-roots the assets browser model (BreakEditorAssets, Task 1) at an
 * existing directory; the assets panel refreshes to the new root. Bounded
 * false for NULL shell/path, an over-cap path, or an unlistable root (the
 * previous model is kept). The default root at shell create is "." (the
 * process cwd). */
bool break_editor_shell_set_assets_root(BreakEditorShell *shell,
                                        const char *root_path);
#ifdef BREAK_EDITOR_SHELL_TESTING
/* Test seam: injects the monotonic clock behind the Plugins page's 250 ms
 * refresh throttle (NULL = time_microseconds). */
void break_editor_shell_set_plugin_panels_clock_for_test(BreakEditorShell *shell,
                                                         u64 (*clock)(void *user),
                                                         void *user);
/* Test seam: injects the monotonic clock behind the browser's 1 s live
 * refresh throttle (NULL = time_microseconds). */
void break_editor_shell_set_assets_clock_for_test(BreakEditorShell *shell,
                                                  u64 (*clock)(void *user),
                                                  void *user);
#endif
/* Assets panel row count INCLUDING the always-present ".." top row. */
usize break_editor_shell_assets_row_count(const BreakEditorShell *shell);
/* Borrowed assets path label text ("assets: /<rel>"). */
const char *break_editor_shell_assets_path_text(const BreakEditorShell *shell);
/* Image preview under the asset list: clicking an image row loads it, and
 * external edits of that file reload it (editor_image_preview.h). */
bool break_editor_shell_image_preview_stats(const BreakEditorShell *shell,
                                            BreakEditorImagePreviewStats *out);

/* Lua console history depth (bounded at 32 entries; my_edit has no history
 * recall, so the panel owns it — Up/Down set_text). */
usize break_editor_shell_lua_history_count(const BreakEditorShell *shell);

/* Console command field (break_console). NULL when the console could not be
 * created. */
struct BreakConsole *break_editor_shell_console(BreakEditorShell *shell);
usize break_editor_shell_console_history_count(const BreakEditorShell *shell);

/* Flow Graph node rows, refreshed from the shared command-stack revision. */
usize break_editor_shell_flow_row_count(const BreakEditorShell *shell);
const char *break_editor_shell_flow_row_text(const BreakEditorShell *shell,
                                             usize i);
/* Audio page: the info line ("No audio..." or "<rate> Hz, <ch> ch, <s> s"),
 * the number of waveform columns of the last refresh (0 without audio) and
 * column i's min/max sample (false out of range). */
const char *break_editor_shell_audio_info_text(const BreakEditorShell *shell);
u32 break_editor_shell_audio_column_count(const BreakEditorShell *shell);
bool break_editor_shell_audio_column(const BreakEditorShell *shell, u32 i,
                                     i16 *out_min, i16 *out_max);
/* Preview playback (design 2026-11-19-editor-audio-preview): `sink`
 * (borrowed, NULL = none) receives the PCM; setting it stops a running
 * preview. audio_play is the page's Play/Stop button: it starts the preview
 * (the selection only when there is one, else from the cursor)
 * (false and a console line without a sink, an attachment or when the sink
 * fails) or stops it; it returns whether it plays afterwards. */
struct BreakEditorAudioSink;
void break_editor_shell_set_audio_sink(BreakEditorShell *shell,
                                       const struct BreakEditorAudioSink *sink, void *user);
bool break_editor_shell_audio_play(BreakEditorShell *shell);
bool break_editor_shell_audio_playing(const BreakEditorShell *shell);
/* Seek on the Audio page (design 2026-11-19-editor-audio-seek), the same as
 * a click on the waveform: restarts playback at `frame`, or sets where the
 * next Play starts. cursor_frames is that start point. */
bool break_editor_shell_audio_seek(BreakEditorShell *shell, u32 frame);
u32 break_editor_shell_audio_cursor_frames(const BreakEditorShell *shell);
/* Waveform selection (design 2026-11-19-editor-audio-selection): Shift+press
 * selects from the cursor to the pressed frame; select sets [begin, end)
 * directly (clamped; false and empty when nothing is attached or the range
 * is empty). selection is false when empty. trim/cut run the document's
 * undoable trim/cut on it and clear it; without one they log and fail. */
bool break_editor_shell_audio_select(BreakEditorShell *shell, u32 begin, u32 end);
bool break_editor_shell_audio_selection(const BreakEditorShell *shell, u32 *out_begin,
                                        u32 *out_end);
bool break_editor_shell_audio_trim(BreakEditorShell *shell);
bool break_editor_shell_audio_cut(BreakEditorShell *shell);
/* Fade (10 ms in and out) and Normalize (-1 dBFS) on the selection, or on
 * the whole clip without one; undoable. False without an attachment. */
bool break_editor_shell_audio_fade(BreakEditorShell *shell);
bool break_editor_shell_audio_normalize(BreakEditorShell *shell);
/* Zoom and scroll of the Audio page's view (design
 * 2026-11-19-editor-audio-zoom): zoom halves or doubles the view length
 * around its centre (at least 16 frames, clamped to the clip); scroll moves
 * it by a quarter of its length. Both return whether the view changed.
 * view reports it (false without an attachment). */
bool break_editor_shell_audio_zoom(BreakEditorShell *shell, bool in);
bool break_editor_shell_audio_scroll(BreakEditorShell *shell, bool forward);
bool break_editor_shell_audio_view(const BreakEditorShell *shell, u32 *out_begin, u32 *out_end);
/* Follow toggle of the Audio page (the "Follow" checkbox, design
 * 2026-11-19-editor-audio-wheel): while playing, a view shorter than the
 * clip jumps forward or back by its own length to keep the playing position
 * inside it. Returns the state afterwards. */
bool break_editor_shell_audio_set_follow(BreakEditorShell *shell, bool follow);
bool break_editor_shell_audio_follow(const BreakEditorShell *shell);
/* Amplitude zoom of the Audio page (design 2026-11-19-editor-audio-gain):
 * a display-only multiplier on the drawn columns, a power of two in
 * [1, 32]. set_gain snaps to the nearest allowed value and returns the one
 * in effect; an attachment change resets it to 1. */
/* Per-lane amplitude zoom (design 2026-11-20-editor-audio-lane-gain): the
 * page-wide calls address every lane, these one lane. An out-of-range lane
 * returns 0 and changes nothing. */
u32 break_editor_shell_audio_set_lane_gain(BreakEditorShell *shell, u32 lane, u32 gain);
u32 break_editor_shell_audio_lane_gain(const BreakEditorShell *shell, u32 lane);
u32 break_editor_shell_audio_fit_lane_gain(BreakEditorShell *shell, u32 lane);
u32 break_editor_shell_audio_set_gain(BreakEditorShell *shell, u32 gain);
u32 break_editor_shell_audio_gain(const BreakEditorShell *shell);
/* Per-channel lanes of the Audio page (design
 * 2026-11-19-editor-audio-channels): one lane per channel, stacked, each
 * with its own columns. lane_count is 0 without an attachment;
 * audio_column reads lane 0. */
/* Picks the largest allowed gain whose scaled peak still fits the lane,
 * using the columns of the current view; 0 without an attachment, and a
 * silent view leaves the gain alone. Returns the gain in effect. */
u32 break_editor_shell_audio_fit_gain(BreakEditorShell *shell);
/* Solo of the Audio page's preview (design 2026-11-19-editor-audio-solo):
 * BREAK_EDITOR_AUDIO_SOLO_NONE plays every channel. Returns the state
 * afterwards; takes effect at the next Play, and an attachment change
 * resets it. */
u32 break_editor_shell_audio_set_solo(BreakEditorShell *shell, u32 channel);
u32 break_editor_shell_audio_solo(const BreakEditorShell *shell);
/* Mute of the Audio page's preview (design 2026-11-19-editor-audio-mute):
 * that channel is silent and the others stay put. A solo in effect wins. */
/* Peak and RMS of the current view in dBFS (design
 * 2026-11-19-editor-audio-db); digital silence and no attachment both
 * report this floor. */
#define BREAK_EDITOR_AUDIO_DB_FLOOR (-120.0)
/* The dB grid the last paint used (design 2026-11-20-editor-audio-db-grid):
 * one entry per drawn line, both halves, in lane 0's coordinates. 0 without
 * an attachment. */
u32 break_editor_shell_audio_grid_count(const BreakEditorShell *shell);
bool break_editor_shell_audio_grid(const BreakEditorShell *shell, u32 i, double *out_db,
                                   i32 *out_y);
/* The label drawn for grid entry i: the level without a unit for the upper
 * line of each pair, "" for the mirrored lower one or one too close to the
 * lane's edge, NULL for an out-of-range index. */
const char *break_editor_shell_audio_grid_label(const BreakEditorShell *shell, u32 i);
/* The lane grid entry i belongs to (UINT32_MAX when out of range). */
u32 break_editor_shell_audio_grid_lane(const BreakEditorShell *shell, u32 i);
/* The loudness curve the last paint drew over lane 0 (design
 * 2026-11-20-editor-audio-loudness-curve): one point per 8 px, in the
 * waveform's coordinates. 0 points when the view is too short to measure. */
u32 break_editor_shell_audio_curve_count(const BreakEditorShell *shell);
bool break_editor_shell_audio_curve(const BreakEditorShell *shell, u32 i, double *out_lufs,
                                    i32 *out_x, i32 *out_y);
double break_editor_shell_audio_peak_db(const BreakEditorShell *shell);
/* True peak of the view in dBTP (design 2026-11-20-editor-audio-true-peak):
 * the signal reconstructed at 4x, so an intersample peak above full scale
 * reads as a positive number and is deliberately not clamped. */
double break_editor_shell_audio_true_peak_db(const BreakEditorShell *shell);
/* The view's integrated loudness in LUFS (design
 * 2026-11-20-editor-audio-lufs); the -70 floor when the view is shorter
 * than one 400 ms block or silent. */
double break_editor_shell_audio_lufs(const BreakEditorShell *shell);
/* The view's short-term loudness and loudness range (design
 * 2026-11-20-editor-audio-lra): the -70 LUFS and 0 LU floors when the view
 * cannot hold the 3-second window(s) each needs. */
double break_editor_shell_audio_short_term_lufs(const BreakEditorShell *shell);
double break_editor_shell_audio_lra(const BreakEditorShell *shell);
/* Normalizes the document's audio to `target` LUFS (design
 * 2026-11-20-editor-audio-lufs-normalize), as one undoable edit; false logs
 * the edit-failed line and changes nothing. */
bool break_editor_shell_audio_normalize_lufs(BreakEditorShell *shell, double target);
/* Brings the document's audio under `ceiling` dBTP (design
 * 2026-11-20-editor-audio-tp-limit) by scaling the clip, as one undoable
 * edit; false logs the edit-failed line and changes nothing. */
bool break_editor_shell_audio_limit_true_peak(BreakEditorShell *shell, double ceiling);
/* Look-ahead dynamic limiter (design
 * 2026-11-20-editor-audio-lookahead-limiter): keeps the sample peak under
 * `ceiling` dBFS with a per-sample gain, so a single transient does not
 * cost the whole clip its level. One undoable edit; false logs the
 * edit-failed line. */
bool break_editor_shell_audio_limit_dynamic(BreakEditorShell *shell, double ceiling,
                                            double lookahead_ms, double release_ms);
/* The same against a true-peak ceiling (design
 * 2026-11-20-editor-audio-tp-dynamic): bounds intersample peaks, which the
 * sample-domain limiter leaves above the ceiling. */
bool break_editor_shell_audio_limit_dynamic_true_peak(BreakEditorShell *shell,
                                                      double ceiling,
                                                      double lookahead_ms,
                                                      double release_ms);
double break_editor_shell_audio_rms_db(const BreakEditorShell *shell);
u32 break_editor_shell_audio_set_mute(BreakEditorShell *shell, u32 channel);
u32 break_editor_shell_audio_mute(const BreakEditorShell *shell);
u32 break_editor_shell_audio_lane_count(const BreakEditorShell *shell);
bool break_editor_shell_audio_lane_column(const BreakEditorShell *shell, u32 lane, u32 i,
                                          i16 *out_min, i16 *out_max);
/* Loop toggle of the Audio page (the "Loop" checkbox): at the end of the
 * played range playback starts it again. Returns the state afterwards. */
bool break_editor_shell_audio_set_loop(BreakEditorShell *shell, bool loop);
bool break_editor_shell_audio_loop(const BreakEditorShell *shell);
/* Timeline ruler ticks of the Audio page (0 without an attachment). */
u32 break_editor_shell_audio_tick_count(const BreakEditorShell *shell);
bool break_editor_shell_audio_tick(const BreakEditorShell *shell, u32 index, u32 *out_frame,
                                   i32 *out_x, const char **out_label);

/* Profiler panel snapshot rows (top-N by duration, N <= 16, refreshed from
 * profiler_last_frame at <= 4 Hz from break_editor_shell_tick; the panel is
 * a pure view and NEVER mutates profiler state). row_text returns a borrowed
 * "<name> <ms> ms" line, NULL out of range. */
usize break_editor_shell_profiler_row_count(const BreakEditorShell *shell);
const char *break_editor_shell_profiler_row_text(const BreakEditorShell *shell,
                                                 usize i);

/* ---------------- Phase 4 Task 1: remote session host wiring -------------- */

struct BreakEditorRemote;
/* Attaches the host-owned remote session the shell tick drives once per
 * frame (DEFAULT OFF: NULL remote = the pre-remote behavior, byte-identical
 * — pinned by remote_disabled_leaves_shell_untouched). The shell BORROWS
 * the remote: the host (editor_main --remote / tests) owns its lifetime and
 * destroys it. NULL shell is a no-op; NULL remote detaches. */
void break_editor_shell_set_remote(BreakEditorShell *shell,
                                   struct BreakEditorRemote *remote);
/* Borrowed remote the shell tick drives (NULL when unattached — the
 * default). */
struct BreakEditorRemote *break_editor_shell_remote(BreakEditorShell *shell);

/* ---------------- editor asset hot reload host wiring --------------- */

struct BreakEditorHotReload;
/* Attaches the host-owned hot-reload object the shell tick drives once per
 * frame. The shell BORROWS it; the host creates and destroys it
 * (break_editor_hot_reload_destroy detaches itself). Attaching points the
 * object at the current scene path; NULL shell is a no-op, NULL detaches. */
void break_editor_shell_set_hot_reload(BreakEditorShell *shell,
                                       struct BreakEditorHotReload *hr);
struct BreakEditorHotReload *break_editor_shell_hot_reload(
    BreakEditorShell *shell);
/* Configured scene path (Ctrl+S target); "" when none is set. */
const char *break_editor_shell_scene_path(const BreakEditorShell *shell);
/* Dependency graph of the loaded scene's RESOURCES manifest
 * (editor_scene_deps.h), rebuilt whenever the scene textures follow a new
 * or reloaded scene; graph is NULL before a scene with a path is loaded or
 * after a rejected manifest. Borrowed until the next scene change. NULL
 * shell: NULL. */
const BreakEditorSceneDeps *break_editor_shell_scene_deps(const BreakEditorShell *shell);

/* ---------------- Phase 4 Task 3: network diagnostics panel --------------- */

/* Network panel snapshot rows (<= 16 rows x 96 bytes, refreshed at <= 4 Hz
 * from break_editor_shell_tick; pure view over the attached remote — NEVER
 * steps, sends, closes, or transitions). No remote attached => exactly one
 * "remote: off" row. Row layout: editor_panel_network.c header. row_text
 * returns a borrowed line, NULL out of range. */
uint32_t break_editor_shell_network_row_count(const BreakEditorShell *shell);
const char *break_editor_shell_network_row_text(const BreakEditorShell *shell,
                                                uint32_t index);
/* Test seams: inject the panel's monotonic clock (NULL = the platform
 * clock) to pin the 250,000 us throttle deterministically, and tick ONLY
 * the network panel (no remote step — stable sources for comparisons). */
#ifdef BREAK_EDITOR_SHELL_TESTING
void break_editor_shell_set_network_clock_for_test(BreakEditorShell *shell,
                                                   u64 (*clock)(void *user),
                                                   void *user);
void break_editor_shell_network_tick_for_test(BreakEditorShell *shell);
/* One-shot failure of the shared diagnostics row attachment, for the
 * lifetime regression test. Never compiled into the production editor. */
void break_editor_shell_fail_diag_attach_for_test(void);
/* One-shot failure of the next console command core creation, so the next
 * shell's console panel builds degraded (break_editor_shell_console NULL). */
void break_editor_shell_fail_console_core_for_test(void);
void break_editor_shell_fail_lua_core_for_test(void);
#endif

/* ---------------- main loop window notices ----------------
 * The host's main loop publishes window facts on a runtime bus
 * (runtime/runtime_mainloop.h). attach subscribes the shell once (false
 * when one is attached already, or for a NULL shell/bus registration
 * failure); break_editor_shell_tick drains the queue and the render
 * debugger shows the latest state as a "window:" row. Each attachment has
 * its own state: fields not received since that attachment display as "?".
 * NULL detaches; detach before the bus is destroyed
 * (break_editor_shell_destroy detaches too). */
struct BreakRuntimeBus;
bool break_editor_shell_attach_mainloop_bus(BreakEditorShell *shell,
                                            struct BreakRuntimeBus *bus);
typedef struct BreakEditorMainLoopStats {
    u64 received;   /* notices drained */
    u64 last_frame; /* frame of the newest notice */
} BreakEditorMainLoopStats;
bool break_editor_shell_mainloop_stats(const BreakEditorShell *shell,
                                       BreakEditorMainLoopStats *out);

/* ---------------- render debugger panel ----------------
 * Pure view (docs/design/editor_render_debugger.md): backend / GPU / caps /
 * status / resource slots of the BORROWED render device plus the viewport's
 * last-render/shader-reload stats, <= 16 rows x 96 bytes refreshed at <= 4 Hz
 * from break_editor_shell_tick. NULL device renders one "render: no device" row.
 * The host attaches the device after creating the shell and detaches it
 * (NULL) before destroying the device. */
void break_editor_shell_set_render_device(BreakEditorShell *shell,
                                          RHIDevice *device);
uint32_t break_editor_shell_render_row_count(const BreakEditorShell *shell);
const char *break_editor_shell_render_row_text(const BreakEditorShell *shell,
                                               uint32_t index);

/* Read-only data sources the panel queries (production = the RHI and rollout
 * queries; tests inject fakes so no GPU is needed). */
typedef struct BreakEditorRenderSource {
    bool (*device_info)(const void *dev, RHIDeviceInfo *out);
    bool (*capabilities)(const void *dev, RHICapabilities *out);
    RHIDeviceStatus (*status)(const void *dev);
    u32 (*frame_index)(const void *dev);
    bool (*resource_usage)(const void *dev, u32 *used, u32 *capacity);
    const char *(*backend_name)(void);
    const char *(*selection_reason)(void);
} BreakEditorRenderSource;
/* Test seams: NULL source = production RHI queries; NULL clock =
 * time_microseconds (250,000 us throttle, first tick after create or after
 * any device attach/detach always refreshes). */
#ifdef BREAK_EDITOR_SHELL_TESTING
void break_editor_shell_set_render_source_for_test(
    BreakEditorShell *shell, const BreakEditorRenderSource *source);
void break_editor_shell_set_render_clock_for_test(BreakEditorShell *shell,
                                                  u64 (*clock)(void *user),
                                                  void *user);
#endif
