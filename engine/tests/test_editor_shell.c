/* Headless tests for the Stage 4 scene editor Phase 1 shell (Task 4):
 * panel wiring, shortcut routing, command palette, selection, and a PPM
 * pixel smoke — all on the dummy PAL via break_editor_shell_create_for_test
 * (no RHI). Widget callbacks are exercised through the real emitters
 * ("click"/"activate") so a UI bypass of the command stack would fail the
 * undo pins. */
#include "test_framework.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#if defined(_WIN32)
#include <sys/utime.h>
#define utime _utime
#define utimbuf _utimbuf
#else
#include <utime.h>
#endif

#include "editor_audio_preview.h"
#include "editor_shell_internal.h"
#include "editor_hot_reload.h"
#include "editor_image_preview.h"
#include <runtime/runtime_reload_deps.h>
#include "editor_scene_textures.h"
#include <editor/editor_scene_deps.h>
#include <asset/asset.h>
#include <ecs/ecs.h>
#include <scene/scene_serial.h>
#include "editor_theme.h"
#include <editor/editor_i18n.h>
#include <system/break_console.h>
#include "editor_panels.h"
#include "editor_shader_reload.h"
#include "editor_shader_source.h"
#include "editor_viewport3d.h"
#include "rhi_editor_fake.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stb_image_write.h>
#define BREAK_RUNTIME_TESTING 1
#include <runtime/runtime_test_hooks.h>
#include <runtime/runtime_bus.h>
#include <runtime/runtime_mainloop.h>
#undef BREAK_RUNTIME_TESTING

#include <core/log.h>
#include <core/profiler.h>
#include <platform/time.h>
#ifdef BREAK_EDITOR_SHELL_THREAD_TESTS
#include <pthread.h>
#endif
#include <audio/audio_wav.h>
#include <editor/editor_audio.h>
#include <editor/editor_cmd.h>
#include <editor/editor_components.h>
#include <editor/editor_gizmo.h>
#include <editor/editor_plugin_cmds.h>
#include <editor/editor_flow.h>
#include <editor/editor_scene.h>
#include <editor/editor_viewport.h>

#include "myc/my_emitter.h"
#include "mypal/my_event.h"
#include "mypal/my_pal.h"
#include "myr/my_lcd_mem.h"
#include "myui/my_event_dispatch.h"
#include "myui/my_widget.h"
#include "myui/my_window.h"
#include "myui/widgets/my_button.h"
#include "myui/widgets/my_label.h"
#include "myui/widgets/my_list_view.h"
#include "myui/widgets/my_edit.h"
#include "myui/widgets/my_checkbox.h"
#include "myui/widgets/my_scroll_bar.h"
#include <asset/vfs.h>

static void emit_click(my_widget_t *w) {
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_emitter_emit(w->emitter, "click", NULL), MY_RET_OK);
}

static void emit_activate(my_widget_t *edit) {
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_emitter_emit(edit->emitter, "activate",
                              (void *)my_edit_get_text(edit)),
              MY_RET_OK);
}

static my_widget_t *find(BreakEditorShell *shell, const char *name) {
    return my_widget_find_descendant(break_editor_shell_root(shell), name);
}

static void shell_paint(BreakEditorShell *shell) {
    my_window_t *win = break_editor_shell_window(shell);
    ASSERT_NOT_NULL(win);
    my_widget_invalidate((my_widget_t *)win, NULL);
    my_window_paint(win);
}

static bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    fclose(f);
    return true;
}

/* Start of the last line in the console's joined text (each line, including
 * the final one, is '\n'-terminated by shell_log). */
static const char *last_console_line(const char *console) {
    const char *last = console;
    const char *p;
    for (p = console; *p != '\0'; p++) {
        if (*p == '\n' && p[1] != '\0') {
            last = p + 1;
        }
    }
    return last;
}

TEST(shell_create_and_destroy)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_NOT_NULL(break_editor_shell_doc(shell));
    ASSERT_NOT_NULL(break_editor_shell_root(shell));
    ASSERT_NOT_NULL(break_editor_shell_window(shell));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 0u);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Select");
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    break_editor_shell_destroy(shell);
    break_editor_shell_destroy(NULL); /* NULL no-op */
}

TEST(add_entity_via_panel_button_increments_outliner)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    const char *name = NULL;
    ASSERT_NOT_NULL(shell);
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 0u);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &name));
    ASSERT_TRUE(strstr(name, "entity_") == name);
    ASSERT_TRUE(break_editor_doc_is_dirty(doc));
    break_editor_shell_destroy(shell);
}

TEST(add_entity_via_palette_and_ctrl_z_removes_row)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_is_open(shell));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "add"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    /* Ctrl+Z removes the row; Ctrl+Y restores it. */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 0u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'y', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    break_editor_shell_destroy(shell);
}

TEST(remove_selected_via_panel_button)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    emit_click(find(shell, "editor-add-button"));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 2u);
    ASSERT_TRUE(break_editor_shell_select_index(shell, 1));
    emit_click(find(shell, "editor-remove-button"));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    /* Selection tracked the removed entity: it must be cleared. */
    ASSERT_FALSE(break_editor_entity_id_valid(
        break_editor_shell_selected(shell)));
    /* Undo restores the removed entity (Task 1 remove command revert). */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 2u);
    break_editor_shell_destroy(shell);
}

TEST(remove_selected_console_line_names_removed_entity)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    const char *name = NULL;
    const char *last;
    char saved_name[BREAK_EDITOR_NAME_CAPACITY];
    char expected[BREAK_EDITOR_NAME_CAPACITY + 32u];
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &name));
    snprintf(saved_name, sizeof(saved_name), "%s", name);
    emit_click(find(shell, "editor-remove-button"));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 0u);
    /* Regression pin: shell_do_remove_selected must copy the borrowed
     * entity_at name BEFORE break_editor_doc_remove_entity clears the slot
     * (slot_clear zeroes name[0], editor_doc.c) — the console's latest line
     * names the removed entity, never "remove entity ''". */
    last = last_console_line(break_editor_shell_console_text(shell));
    snprintf(expected, sizeof(expected), "remove entity '%s'", saved_name);
    ASSERT_TRUE(strstr(last, expected) == last);
    break_editor_shell_destroy(shell);
}

TEST(rename_via_name_edit_then_undo_reverts_displayed_name)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    const char *name = NULL;
    my_widget_t *edit;
    char old_name[BREAK_EDITOR_NAME_CAPACITY];
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &name));
    snprintf(old_name, sizeof(old_name), "%s", name);
    edit = find(shell, "editor-name-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_STR_EQ(my_edit_get_text(edit), old_name);
    ASSERT_EQ(my_edit_set_text(edit, "hero"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &name));
    ASSERT_STR_EQ(name, "hero");
    /* The inspector displays the committed name... */
    ASSERT_STR_EQ(break_editor_shell_name_edit_text(shell), "hero");
    /* ...and undo reverts both the doc name and the displayed name —
     * proof the edit routed through the command stack, not world_*. */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &name));
    ASSERT_STR_EQ(name, old_name);
    ASSERT_STR_EQ(break_editor_shell_name_edit_text(shell), old_name);
    /* Redo re-applies the rename. */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'y', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &name));
    ASSERT_STR_EQ(name, "hero");
    ASSERT_STR_EQ(break_editor_shell_name_edit_text(shell), "hero");
    break_editor_shell_destroy(shell);
}

TEST(tool_keys_update_tool_label)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'w', 0u));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Translate");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'e', 0u));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Rotate");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'r', 0u));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Scale");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'q', 0u));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Select");
    /* SHIFT ignored for letter tools; ALT blocks the shortcut. */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'W', MY_KEYMOD_SHIFT));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Translate");
    ASSERT_FALSE(break_editor_shell_dispatch_key(shell, 'q', MY_KEYMOD_ALT));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Translate");
    /* Unbound keys are not consumed. */
    ASSERT_FALSE(break_editor_shell_dispatch_key(shell, 'x', 0u));
    break_editor_shell_destroy(shell);
}

TEST(focus_key_records_intent_note)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'f', 0u));
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "focus") !=
                NULL);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "focus") !=
                NULL);
    break_editor_shell_destroy(shell);
}

TEST(palette_opens_filters_and_escape_closes)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_is_open(shell));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 21u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "tool"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 4u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "save"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "zzz-no-match"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 0u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_ESCAPE, 0u));
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    /* Ctrl+P toggles open again. */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_is_open(shell));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    break_editor_shell_destroy(shell);
}

/* Up/Down move a highlighted row in the open palette; Enter (and the edit's
 * activate) runs the highlighted command instead of always the first. The
 * highlight is the "selected" row class (themed like the outliner's), wraps
 * at both ends, resets to the first match on every filter change. Keys go
 * through the real dispatcher with the palette edit focused. */
static my_widget_t *palette_selected_row(BreakEditorShell *shell) {
    my_widget_t *list = find(shell, "editor-palette-list");
    usize i, n = list != NULL ? my_widget_child_count(list) : 0u;
    my_widget_t *hit = NULL;
    usize hits = 0u;
    for (i = 0u; i < n; i++) {
        my_widget_t *row = my_widget_get_child(list, i);
        const char *cls = my_widget_get_style_class(row);
        if (cls != NULL && strcmp(cls, "selected") == 0) {
            hit = row;
            hits++;
        }
    }
    return hits == 1u ? hit : NULL;
}

static void dispatch_key_event(BreakEditorShell *shell, u32 key) {
    my_window_t *win = break_editor_shell_window(shell);
    my_event_t ev = my_event_init(MY_EVENT_KEY_DOWN);
    ev.u.key.key = key;
    (void)my_event_dispatch(&win->dispatcher, &ev);
}

typedef struct PluginCall {
    u32 calls;
    BreakEditorDoc *doc;
    bool result;
} PluginCall;

static bool plugin_cmd_record(void *user, BreakEditorDoc *doc)
{
    PluginCall *call = (PluginCall *)user;
    call->calls++;
    call->doc = doc;
    return call->result;
}

typedef struct SectionCall {
    u32 calls;
    const BreakEditorDoc *doc;
    BreakEditorEntityId entity;
    const char *text; /* NULL: the section does not apply */
} SectionCall;

static bool plugin_section_record(void *user, const BreakEditorDoc *doc,
                                  BreakEditorEntityId entity, char *out, usize cap)
{
    SectionCall *call = (SectionCall *)user;
    call->calls++;
    call->doc = doc;
    call->entity = entity;
    if (call->text == NULL) return false;
    (void)snprintf(out, cap, "%s", call->text);
    return true;
}

/* Plugin sections show in the inspector for the selected entity, after the
 * component rows; a section that declines the entity shows nothing, and
 * removing the owner drops the section at the next rebuild. */
TEST(inspector_shows_plugin_sections)
{
    SectionCall stats = {0u, NULL, {0u, 0u}, "hp=10 armor=2"};
    SectionCall never = {0u, NULL, {0u, 0u}, NULL};
    SectionCall tags = {0u, NULL, {0u, 0u}, "tags=blue"};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *root;
    my_widget_t *w;
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_plugin_sections(NULL) == NULL);
    BreakEditorPluginSections *reg = break_editor_shell_plugin_sections(shell);
    ASSERT_NOT_NULL(reg);
    ASSERT_EQ(break_editor_plugin_sections_add(reg, 1u, "unit.stats", "Unit Stats",
                                               plugin_section_record, &stats),
              BREAK_EDITOR_PLUGIN_SECTION_OK);
    ASSERT_EQ(break_editor_plugin_sections_add(reg, 2u, "never.shown", "Never",
                                               plugin_section_record, &never),
              BREAK_EDITOR_PLUGIN_SECTION_OK);
    ASSERT_EQ(break_editor_plugin_sections_add(reg, 2u, "unit.tags", "Unit Tags",
                                               plugin_section_record, &tags),
              BREAK_EDITOR_PLUGIN_SECTION_OK);
    root = break_editor_shell_root(shell);

    /* nothing selected: no section is asked */
    ASSERT_TRUE(my_widget_find_descendant(root, "editor-plugin-section-unit.stats") == NULL);
    ASSERT_EQ(stats.calls, 0u);

    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    ASSERT_TRUE(stats.calls > 0u);
    ASSERT_TRUE(stats.doc == break_editor_shell_doc(shell));
    ASSERT_TRUE(break_editor_entity_id_eq(stats.entity, break_editor_shell_selected(shell)));
    ASSERT_TRUE(never.calls > 0u);
    w = my_widget_find_descendant(root, "editor-plugin-section-title-unit.stats");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(((const my_label_t *)w)->text, "Unit Stats");
    w = my_widget_find_descendant(root, "editor-plugin-section-unit.stats");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(((const my_label_t *)w)->text, "hp=10 armor=2");
    ASSERT_TRUE(my_widget_find_descendant(root, "editor-plugin-section-title-never.shown") ==
                NULL);
    ASSERT_TRUE(my_widget_find_descendant(root, "editor-plugin-section-never.shown") == NULL);
    /* a later section keeps its own title */
    w = my_widget_find_descendant(root, "editor-plugin-section-title-unit.tags");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(((const my_label_t *)w)->text, "Unit Tags");
    w = my_widget_find_descendant(root, "editor-plugin-section-unit.tags");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(((const my_label_t *)w)->text, "tags=blue");
    /* the section blocks come after the built-in rows, in registry order */
    {
        my_widget_t *insp = my_widget_find_descendant(root, "editor-inspector");
        my_widget_t *title =
            my_widget_find_descendant(root, "editor-plugin-section-title-unit.stats");
        my_widget_t *tags_title =
            my_widget_find_descendant(root, "editor-plugin-section-title-unit.tags");
        usize n;
        ASSERT_NOT_NULL(insp);
        n = my_widget_child_count(insp);
        ASSERT_TRUE(n >= 4u);
        ASSERT_TRUE(my_widget_get_child(insp, n - 4u) == title);
        ASSERT_TRUE(my_widget_get_child(insp, n - 2u) == tags_title);
    }

    /* text follows the plugin on the next rebuild */
    stats.text = "hp=4 armor=2";
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    w = my_widget_find_descendant(root, "editor-plugin-section-unit.stats");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(((const my_label_t *)w)->text, "hp=4 armor=2");

    ASSERT_EQ(break_editor_plugin_sections_remove_owner(reg, 1u), 1u);
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    ASSERT_TRUE(my_widget_find_descendant(root, "editor-plugin-section-unit.stats") == NULL);
    break_editor_shell_destroy(shell);
}

#define ZH_UNIT_STATS "\xe5\x8d\x95\xe4\xbd\x8d\xe7\xbb\x9f\xe8\xae\xa1"
#define ZH_RAISE_TERRAIN "\xe6\x8a\xac\xe9\xab\x98\xe5\x9c\xb0\xe5\xbd\xa2"

/* Translated plugin text follows break_editor_shell_set_language: the
 * inspector section title and the palette row switch, and the palette
 * filter matches the label shown in the current language. */
TEST(plugin_text_follows_the_language)
{
    SectionCall stats = {0u, NULL, {0u, 0u}, "hp=10"};
    PluginCall ok = {0u, NULL, true};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *root;
    my_widget_t *w;
    my_widget_t *row;
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    BreakEditorPluginSections *sections = break_editor_shell_plugin_sections(shell);
    BreakEditorPluginCmds *cmds = break_editor_shell_plugin_cmds(shell);
    ASSERT_EQ(break_editor_plugin_sections_add(sections, 1u, "unit.stats", "Unit Stats",
                                               plugin_section_record, &stats),
              BREAK_EDITOR_PLUGIN_SECTION_OK);
    ASSERT_EQ(break_editor_plugin_sections_set_title(sections, 1u, "unit.stats",
                                                     BREAK_EDITOR_LANG_ZH_CN, ZH_UNIT_STATS),
              BREAK_EDITOR_PLUGIN_SECTION_OK);
    ASSERT_EQ(break_editor_plugin_cmds_add(cmds, 1u, "terrain.raise", "Raise Terrain",
                                           plugin_cmd_record, &ok),
              BREAK_EDITOR_PLUGIN_CMD_OK);
    ASSERT_EQ(break_editor_plugin_cmds_set_label(cmds, 1u, "terrain.raise",
                                                 BREAK_EDITOR_LANG_ZH_CN, ZH_RAISE_TERRAIN),
              BREAK_EDITOR_PLUGIN_CMD_OK);
    root = break_editor_shell_root(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    w = my_widget_find_descendant(root, "editor-plugin-section-title-unit.stats");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(((const my_label_t *)w)->text, "Unit Stats");

    /* the language switch rebuilds the inspector with the zh-CN title */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    w = my_widget_find_descendant(root, "editor-plugin-section-title-unit.stats");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(((const my_label_t *)w)->text, ZH_UNIT_STATS);

    /* palette: the zh-CN label is the row text and what the filter matches */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "Raise Terrain"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 0u);
    /* the language switch re-filters with the edit's text, so type there */
    ASSERT_EQ(my_edit_set_text(find(shell, "editor-palette-edit"), ZH_RAISE_TERRAIN),
              MY_RET_OK);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, ZH_RAISE_TERRAIN));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    shell_paint(shell);
    row = palette_selected_row(shell);
    ASSERT_NOT_NULL(row);
    ASSERT_STR_EQ(((const my_button_t *)row)->text, ZH_RAISE_TERRAIN);

    /* switching back while the palette is open re-filters in en-US: the
     * zh-CN text no longer matches the en-US label */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    ASSERT_TRUE(break_editor_shell_palette_is_open(shell));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 0u);
    ASSERT_EQ(my_edit_set_text(find(shell, "editor-palette-edit"), "raise t"), MY_RET_OK);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "raise t"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    shell_paint(shell);
    row = palette_selected_row(shell);
    ASSERT_NOT_NULL(row);
    ASSERT_STR_EQ(((const my_button_t *)row)->text, "Raise Terrain");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_EQ(ok.calls, 1u);
    w = my_widget_find_descendant(root, "editor-plugin-section-title-unit.stats");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(((const my_label_t *)w)->text, "Unit Stats");
    break_editor_shell_destroy(shell);
}

typedef struct PanelCall {
    u32 calls;
    const BreakEditorDoc *doc;
    const char *text; /* NULL: hidden */
} PanelCall;

static bool plugin_panel_record(void *user, const BreakEditorDoc *doc, char *out, usize cap)
{
    PanelCall *call = (PanelCall *)user;
    call->calls++;
    call->doc = doc;
    if (call->text == NULL) return false;
    (void)snprintf(out, cap, "%s", call->text);
    return true;
}

static const char *panel_label(BreakEditorShell *shell, const char *name)
{
    my_widget_t *w = find(shell, name);
    return w != NULL ? ((const my_label_t *)w)->text : NULL;
}

/* The bottom tool window's fourth tab is the Plugins page: one title and
 * one text label per shown panel in registry order, a hint when none is
 * shown, refreshed on demand and by the tick while visible, titles in the
 * current language. */
TEST(plugins_page_lists_plugin_panels)
{
    PanelCall report = {0u, NULL, "errors: 0"};
    PanelCall hidden = {0u, NULL, NULL};
    PanelCall stats = {0u, NULL, "entities: 0"};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *page;
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_plugin_panels(NULL) == NULL);
    break_editor_shell_refresh_plugin_panels(NULL);
    BreakEditorPluginPanels *panels = break_editor_shell_plugin_panels(shell);
    ASSERT_NOT_NULL(panels);
    page = find(shell, "editor-plugins-panel");
    ASSERT_NOT_NULL(page);
    /* hidden until its tab is chosen; empty: the hint */
    ASSERT_FALSE(page->visible);
    ASSERT_STR_EQ(panel_label(shell, "editor-plugins-empty"), "No plugin panels");

    ASSERT_EQ(break_editor_plugin_panels_add(panels, 1u, "build.report", "Build Report",
                                             plugin_panel_record, &report),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add(panels, 1u, "never", "Never",
                                             plugin_panel_record, &hidden),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add(panels, 2u, "scene.stats", "Scene Stats",
                                             plugin_panel_record, &stats),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_set_title(panels, 2u, "scene.stats",
                                                   BREAK_EDITOR_LANG_ZH_CN, ZH_UNIT_STATS),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    /* the page is not visible: the tick leaves it alone */
    break_editor_shell_tick(shell);
    ASSERT_EQ(report.calls, 0u);

    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 3u));
    ASSERT_TRUE(page->visible);
    ASSERT_FALSE(find(shell, "editor-console")->visible);
    /* selecting the page builds it right away */
    ASSERT_TRUE(report.calls > 0u);
    ASSERT_TRUE(report.doc == break_editor_shell_doc(shell));
    ASSERT_TRUE(hidden.calls > 0u);
    ASSERT_TRUE(find(shell, "editor-plugins-empty") == NULL);
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-title-build.report"), "Build Report");
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-build.report"), "errors: 0");
    ASSERT_TRUE(find(shell, "editor-plugin-panel-title-never") == NULL);
    ASSERT_TRUE(find(shell, "editor-plugin-panel-never") == NULL);
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-title-scene.stats"), "Scene Stats");
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-scene.stats"), "entities: 0");
    /* registry order: report block before the stats block */
    ASSERT_EQ(my_widget_child_count(page), 4u);
    ASSERT_TRUE(my_widget_get_child(page, 0u) ==
                find(shell, "editor-plugin-panel-title-build.report"));
    ASSERT_TRUE(my_widget_get_child(page, 2u) ==
                find(shell, "editor-plugin-panel-title-scene.stats"));

    /* an explicit refresh picks up new text at once */
    stats.text = "entities: 1";
    break_editor_shell_refresh_plugin_panels(shell);
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-scene.stats"), "entities: 1");
    /* the language switch rebuilds the page with the zh-CN title */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-title-scene.stats"), ZH_UNIT_STATS);
    ASSERT_STR_EQ(((const my_button_t *)my_widget_get_child(find(shell, "editor-bottom-tabs"),
                                                            3u))->text,
                  "\xe6\x8f\x92\xe4\xbb\xb6"); /* 插件 */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));

    /* removing every shown panel brings the hint back */
    ASSERT_EQ(break_editor_plugin_panels_remove_owner(panels, 1u), 2u);
    ASSERT_EQ(break_editor_plugin_panels_remove_owner(panels, 2u), 1u);
    break_editor_shell_refresh_plugin_panels(shell);
    ASSERT_EQ(my_widget_child_count(page), 1u);
    ASSERT_STR_EQ(panel_label(shell, "editor-plugins-empty"), "No plugin panels");
    break_editor_shell_destroy(shell);
}

typedef struct ButtonCall {
    u32 calls;
    BreakEditorDoc *doc;
    bool result;
    PanelCall *panel; /* its text changes on a press */
} ButtonCall;

static bool plugin_button_record(void *user, BreakEditorDoc *doc)
{
    ButtonCall *call = (ButtonCall *)user;
    call->calls++;
    call->doc = doc;
    if (call->panel != NULL) call->panel->text = "pressed";
    return call->result;
}

/* A shown panel with buttons gets one row of them under its text, labels in
 * the current language; a click runs the callback with the shell doc and
 * rebuilds the page; a false result is logged. Panels without buttons and
 * hidden panels get no row. */
TEST(plugins_page_panel_buttons_press_and_log)
{
    PanelCall report = {0u, NULL, "errors: 0"};
    PanelCall stats = {0u, NULL, "entities: 0"};
    PanelCall hidden = {0u, NULL, NULL};
    PanelCall plain = {0u, NULL, "plain"};
    ButtonCall go = {0u, NULL, true, &report};
    ButtonCall count = {0u, NULL, true, &stats};
    ButtonCall bad = {0u, NULL, false, NULL};
    ButtonCall never = {0u, NULL, true, NULL};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *page;
    my_widget_t *row;
    my_widget_t *btn;
    ASSERT_NOT_NULL(shell);
    BreakEditorPluginPanels *panels = break_editor_shell_plugin_panels(shell);
    ASSERT_EQ(break_editor_plugin_panels_add(panels, 1u, "build.report", "Build Report",
                                             plugin_panel_record, &report),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add(panels, 1u, "never", "Never",
                                             plugin_panel_record, &hidden),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add(panels, 2u, "scene.stats", "Scene Stats",
                                             plugin_panel_record, &stats),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add_button(panels, 1u, "build.report", "go", "Rebuild",
                                                    plugin_button_record, &go),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add_button(panels, 1u, "build.report", "bad", "Fail",
                                                    plugin_button_record, &bad),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add(panels, 3u, "plain", "Plain",
                                             plugin_panel_record, &plain),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add_button(panels, 2u, "scene.stats", "count", "Count",
                                                    plugin_button_record, &count),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add_button(panels, 1u, "never", "x", "X",
                                                    plugin_button_record, &never),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_set_button_label(panels, 1u, "build.report", "go",
                                                          BREAK_EDITOR_LANG_ZH_CN,
                                                          ZH_UNIT_STATS),
              BREAK_EDITOR_PLUGIN_PANEL_OK);

    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 3u));
    page = find(shell, "editor-plugins-panel");
    ASSERT_NOT_NULL(page);
    /* title, text, buttons row for both panels with buttons; title and
     * text only for the button-less one */
    ASSERT_EQ(my_widget_child_count(page), 8u);
    row = find(shell, "editor-plugin-panel-buttons-build.report");
    ASSERT_NOT_NULL(row);
    ASSERT_TRUE(my_widget_get_child(page, 2u) == row);
    ASSERT_EQ(my_widget_child_count(row), 2u);
    btn = find(shell, "editor-plugin-panel-button-build.report.go");
    ASSERT_NOT_NULL(btn);
    ASSERT_TRUE(my_widget_get_child(row, 0u) == btn);
    ASSERT_STR_EQ(((const my_button_t *)btn)->text, "Rebuild");
    ASSERT_STR_EQ(((const my_button_t *)find(shell,
                                             "editor-plugin-panel-button-build.report.bad"))
                      ->text,
                  "Fail");
    ASSERT_TRUE(find(shell, "editor-plugin-panel-buttons-plain") == NULL);
    ASSERT_TRUE(find(shell, "editor-plugin-panel-buttons-never") == NULL);
    ASSERT_TRUE(find(shell, "editor-plugin-panel-button-never.x") == NULL);

    /* a press runs the callback with the shell doc and rebuilds the page */
    emit_click(btn);
    ASSERT_EQ(go.calls, 1u);
    ASSERT_TRUE(go.doc == break_editor_shell_doc(shell));
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-build.report"), "pressed");
    ASSERT_EQ(bad.calls, 0u);
    ASSERT_EQ(never.calls, 0u);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "failed") == NULL);
    /* a button on a later panel runs its own callback */
    emit_click(find(shell, "editor-plugin-panel-button-scene.stats.count"));
    ASSERT_EQ(count.calls, 1u);
    ASSERT_EQ(go.calls, 1u);
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-scene.stats"), "pressed");

    /* a false result is logged with the panel and button ids */
    emit_click(find(shell, "editor-plugin-panel-button-build.report.bad"));
    ASSERT_EQ(bad.calls, 1u);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "plugin button 'build.report.bad' failed\n");
    ASSERT_NOT_NULL(find(shell, "editor-plugin-panel-button-build.report.bad"));

    /* many rebuilds reuse the click contexts: the buttons stay */
    for (u32 r = 0u; r < 40u; r++) {
        break_editor_shell_refresh_plugin_panels(shell);
    }
    ASSERT_NOT_NULL(find(shell, "editor-plugin-panel-button-scene.stats.count"));

    /* the language switch relabels the buttons */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_STR_EQ(((const my_button_t *)find(shell,
                                             "editor-plugin-panel-button-build.report.go"))
                      ->text,
                  ZH_UNIT_STATS);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));

    /* removing the owner removes its buttons from the page */
    ASSERT_EQ(break_editor_plugin_panels_remove_owner(panels, 1u), 2u);
    break_editor_shell_refresh_plugin_panels(shell);
    ASSERT_TRUE(find(shell, "editor-plugin-panel-buttons-build.report") == NULL);
    ASSERT_NOT_NULL(find(shell, "editor-plugin-panel-buttons-scene.stats"));
    ASSERT_EQ(my_widget_child_count(page), 5u);
    break_editor_shell_destroy(shell);
}

typedef struct InputCall {
    u32 calls;
    BreakEditorDoc *doc;
    char text[64];
    bool result;
    PanelCall *panel; /* its text changes on a submit */
} InputCall;

static bool plugin_input_record(void *user, BreakEditorDoc *doc, const char *text)
{
    InputCall *call = (InputCall *)user;
    call->calls++;
    call->doc = doc;
    (void)snprintf(call->text, sizeof(call->text), "%s", text);
    if (call->panel != NULL) call->panel->text = "submitted";
    return call->result;
}

static u64 input_test_clock_us;

static u64 input_test_clock(void *user)
{
    (void)user;
    return input_test_clock_us;
}

/* A shown panel's inputs are edits between its text and its buttons, with
 * the hint in the current language and the stored draft; typing stores the
 * draft, Enter submits it with the shell doc and keeps the focus on the
 * rebuilt edit, a false result is logged, and the timed refresh waits while
 * an input has focus. */
TEST(plugins_page_panel_inputs_submit_and_keep_drafts)
{
    PanelCall report = {0u, NULL, "errors: 0"};
    InputCall find_in = {0u, NULL, "", true, &report};
    InputCall bad = {0u, NULL, "", false, NULL};
    PanelCall stats = {0u, NULL, "entities: 0"};
    InputCall count_in = {0u, NULL, "", true, &stats};
    ButtonCall go = {0u, NULL, true, NULL};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_window_t *win;
    my_widget_t *page;
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    win = break_editor_shell_window(shell);
    ASSERT_NOT_NULL(win);
    input_test_clock_us = UINT64_C(1000000);
    break_editor_shell_set_plugin_panels_clock_for_test(shell, input_test_clock, NULL);
    BreakEditorPluginPanels *panels = break_editor_shell_plugin_panels(shell);
    ASSERT_EQ(break_editor_plugin_panels_add(panels, 1u, "build.report", "Build Report",
                                             plugin_panel_record, &report),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add_input(panels, 1u, "build.report", "find", "Find",
                                                   plugin_input_record, &find_in),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add_input(panels, 1u, "build.report", "bad", "Bad",
                                                   plugin_input_record, &bad),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add_button(panels, 1u, "build.report", "go", "Go",
                                                    plugin_button_record, &go),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_set_input_hint(panels, 1u, "build.report", "find",
                                                        BREAK_EDITOR_LANG_ZH_CN, ZH_UNIT_STATS),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_TRUE(break_editor_plugin_panels_set_input_text(panels, 0u, 1u, "draft"));
    ASSERT_EQ(break_editor_plugin_panels_add(panels, 2u, "scene.stats", "Scene Stats",
                                             plugin_panel_record, &stats),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    ASSERT_EQ(break_editor_plugin_panels_add_input(panels, 2u, "scene.stats", "n", "N",
                                                   plugin_input_record, &count_in),
              BREAK_EDITOR_PLUGIN_PANEL_OK);

    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 3u));
    page = find(shell, "editor-plugins-panel");
    ASSERT_NOT_NULL(page);
    /* title, text, two inputs, buttons row; then title, text, one input */
    ASSERT_EQ(my_widget_child_count(page), 8u);
    edit = find(shell, "editor-plugin-panel-input-build.report.find");
    ASSERT_NOT_NULL(edit);
    ASSERT_TRUE(my_edit_is_instance(edit));
    ASSERT_TRUE(my_widget_get_child(page, 2u) == edit);
    ASSERT_TRUE(my_widget_get_child(page, 3u) ==
                find(shell, "editor-plugin-panel-input-build.report.bad"));
    ASSERT_TRUE(my_widget_get_child(page, 4u) ==
                find(shell, "editor-plugin-panel-buttons-build.report"));
    ASSERT_STR_EQ(((const my_edit_t *)edit)->hint, "Find");
    ASSERT_EQ(((const my_edit_t *)edit)->max_len, (usize)255u);
    ASSERT_STR_EQ(my_edit_get_text(edit), "");
    ASSERT_STR_EQ(my_edit_get_text(find(shell, "editor-plugin-panel-input-build.report.bad")),
                  "draft");

    /* typing stores the draft; a rebuild shows it again */
    ASSERT_EQ(my_edit_set_text(edit, "needle"), MY_RET_OK);
    ASSERT_EQ(my_emitter_emit(edit->emitter, "changed", (void *)my_edit_get_text(edit)),
              MY_RET_OK);
    ASSERT_STR_EQ(break_editor_plugin_panels_input_text(panels, 0u, 0u), "needle");
    ASSERT_EQ(find_in.calls, 0u);
    break_editor_shell_refresh_plugin_panels(shell);
    edit = find(shell, "editor-plugin-panel-input-build.report.find");
    ASSERT_STR_EQ(my_edit_get_text(edit), "needle");

    /* while an input has focus the timed refresh leaves the page alone */
    my_event_dispatcher_set_focus(&win->dispatcher, edit);
    {
        u32 before = report.calls;
        input_test_clock_us += UINT64_C(1000000);
        break_editor_shell_tick(shell);
        ASSERT_EQ(report.calls, before);
        ASSERT_TRUE(find(shell, "editor-plugin-panel-input-build.report.find") == edit);
        /* focus elsewhere: the next tick rebuilds */
        my_event_dispatcher_set_focus(&win->dispatcher, break_editor_shell_root(shell));
        break_editor_shell_tick(shell);
        ASSERT_EQ(report.calls, before + 1u);
    }

    /* Enter submits the text with the shell doc, rebuilds the page and
     * focuses the new edit */
    edit = find(shell, "editor-plugin-panel-input-build.report.find");
    my_event_dispatcher_set_focus(&win->dispatcher, edit);
    ASSERT_EQ(my_edit_set_text(edit, "pin"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(find_in.calls, 1u);
    ASSERT_TRUE(find_in.doc == break_editor_shell_doc(shell));
    ASSERT_STR_EQ(find_in.text, "pin");
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-build.report"), "submitted");
    edit = find(shell, "editor-plugin-panel-input-build.report.find");
    ASSERT_NOT_NULL(edit);
    ASSERT_STR_EQ(my_edit_get_text(edit), "pin");
    ASSERT_TRUE(win->dispatcher.focused == edit);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "failed") == NULL);
    ASSERT_EQ(bad.calls, 0u);
    ASSERT_EQ(go.calls, 0u);
    /* an input on a later panel submits to its own callback */
    edit = find(shell, "editor-plugin-panel-input-scene.stats.n");
    ASSERT_EQ(my_edit_set_text(edit, "7"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(count_in.calls, 1u);
    ASSERT_STR_EQ(count_in.text, "7");
    ASSERT_EQ(find_in.calls, 1u);
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-scene.stats"), "submitted");
    /* many rebuilds reuse the input contexts: the edits stay */
    for (u32 r = 0u; r < 40u; r++) {
        break_editor_shell_refresh_plugin_panels(shell);
    }
    ASSERT_NOT_NULL(find(shell, "editor-plugin-panel-input-scene.stats.n"));

    /* a false result is logged with the panel and input ids */
    emit_activate(find(shell, "editor-plugin-panel-input-build.report.bad"));
    ASSERT_EQ(bad.calls, 1u);
    ASSERT_STR_EQ(bad.text, "draft");
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "plugin input 'build.report.bad' failed\n");

    /* the language switch translates the hint */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_STR_EQ(((const my_edit_t *)find(shell,
                                           "editor-plugin-panel-input-build.report.find"))
                      ->hint,
                  ZH_UNIT_STATS);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));

    ASSERT_EQ(break_editor_plugin_panels_remove_owner(panels, 1u), 1u);
    break_editor_shell_refresh_plugin_panels(shell);
    ASSERT_TRUE(find(shell, "editor-plugin-panel-input-build.report.find") == NULL);
    ASSERT_NOT_NULL(find(shell, "editor-plugin-panel-input-scene.stats.n"));
    ASSERT_EQ(my_widget_child_count(page), 3u);
    break_editor_shell_destroy(shell);
}

static u64 g_panel_clock_us;

static u64 panel_test_clock(void *user)
{
    (void)user;
    return g_panel_clock_us;
}

/* The tick rebuilds the Plugins page only while it is shown and at most
 * every 250 ms; other pages never run plugin panel callbacks. */
TEST(plugins_page_tick_is_throttled_and_only_runs_when_shown)
{
    PanelCall stats = {0u, NULL, "n=1"};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    g_panel_clock_us = UINT64_C(5000000);
    break_editor_shell_set_plugin_panels_clock_for_test(NULL, panel_test_clock, NULL);
    break_editor_shell_set_plugin_panels_clock_for_test(shell, panel_test_clock, NULL);
    ASSERT_EQ(break_editor_plugin_panels_add(break_editor_shell_plugin_panels(shell), 1u,
                                             "scene.stats", "Stats", plugin_panel_record,
                                             &stats),
              BREAK_EDITOR_PLUGIN_PANEL_OK);
    /* the Lua page is shown: ticks far apart never call the panel */
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 1u));
    g_panel_clock_us += UINT64_C(10000000);
    break_editor_shell_tick(shell);
    ASSERT_EQ(stats.calls, 0u);

    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 3u));
    ASSERT_EQ(stats.calls, 1u);
    /* within 250 ms: no rebuild */
    g_panel_clock_us += UINT64_C(249999);
    break_editor_shell_tick(shell);
    ASSERT_EQ(stats.calls, 1u);
    /* at 250 ms: the tick rebuilds with the new text */
    g_panel_clock_us += UINT64_C(1);
    stats.text = "n=2";
    break_editor_shell_tick(shell);
    ASSERT_EQ(stats.calls, 2u);
    ASSERT_STR_EQ(panel_label(shell, "editor-plugin-panel-scene.stats"), "n=2");
    /* the interval restarts from that rebuild */
    g_panel_clock_us += UINT64_C(100000);
    break_editor_shell_tick(shell);
    ASSERT_EQ(stats.calls, 2u);
    break_editor_shell_destroy(shell);
}

/* Plugin commands registered on the shell registry show up in the palette
 * after the built-in rows, run on Enter with the shell's doc, and a failing
 * command logs a translated console line. */
TEST(palette_lists_and_runs_plugin_commands)
{
    PluginCall ok = {0u, NULL, true};
    PluginCall bad = {0u, NULL, false};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *row;
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_plugin_cmds(NULL) == NULL);
    BreakEditorPluginCmds *reg = break_editor_shell_plugin_cmds(shell);
    ASSERT_NOT_NULL(reg);
    ASSERT_EQ(break_editor_plugin_cmds_add(reg, 1u, "terrain.raise", "Raise Terrain",
                                           plugin_cmd_record, &ok),
              BREAK_EDITOR_PLUGIN_CMD_OK);
    ASSERT_EQ(break_editor_plugin_cmds_add(reg, 2u, "lights.bake", "Bake Lights",
                                           plugin_cmd_record, &bad),
              BREAK_EDITOR_PLUGIN_CMD_OK);

    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 23u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "TERRAIN"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    shell_paint(shell);
    row = palette_selected_row(shell);
    ASSERT_NOT_NULL(row);
    ASSERT_STR_EQ(((const my_button_t *)row)->text, "Raise Terrain");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    ASSERT_EQ(ok.calls, 1u);
    ASSERT_TRUE(ok.doc == break_editor_shell_doc(shell));
    ASSERT_EQ(bad.calls, 0u);
    ASSERT_TRUE(strcmp(last_console_line(break_editor_shell_console_text(shell)),
                       "palette: Raise Terrain\n") == 0);

    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "lights.bake"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_EQ(bad.calls, 1u);
    ASSERT_TRUE(strcmp(last_console_line(break_editor_shell_console_text(shell)),
                       "plugin command 'lights.bake' failed\n") == 0);

    ASSERT_EQ(break_editor_plugin_cmds_remove_owner(reg, 1u), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "terrain"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 0u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, ""));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 22u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_ESCAPE, 0u));
    ASSERT_EQ(ok.calls, 1u);
    break_editor_shell_destroy(shell);
}

TEST(palette_arrow_keys_move_the_highlight_and_enter_runs_it)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *row;
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "tool"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 4u);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_palette_cursor(shell), 0u);
    row = palette_selected_row(shell);
    ASSERT_NOT_NULL(row);
    ASSERT_STR_EQ(((const my_button_t *)row)->text, "Tool: Select");
    dispatch_key_event(shell, MY_KEY_DOWN);
    dispatch_key_event(shell, MY_KEY_DOWN);
    ASSERT_EQ(break_editor_shell_palette_cursor(shell), 2u);
    row = palette_selected_row(shell);
    ASSERT_NOT_NULL(row);
    ASSERT_STR_EQ(((const my_button_t *)row)->text, "Tool: Rotate");
    ASSERT_EQ(my_widget_style_get_color(row, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_SELECTION);
    /* wrap: Up from 0 goes to the last, Down from the last to 0 */
    dispatch_key_event(shell, MY_KEY_UP);
    dispatch_key_event(shell, MY_KEY_UP);
    dispatch_key_event(shell, MY_KEY_UP);
    ASSERT_EQ(break_editor_shell_palette_cursor(shell), 3u);
    dispatch_key_event(shell, MY_KEY_DOWN);
    ASSERT_EQ(break_editor_shell_palette_cursor(shell), 0u);
    /* a filter change resets the highlight to the first match */
    dispatch_key_event(shell, MY_KEY_DOWN);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "tool: s"));
    ASSERT_EQ(break_editor_shell_palette_cursor(shell), 0u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "tool"));
    dispatch_key_event(shell, MY_KEY_DOWN);
    dispatch_key_event(shell, MY_KEY_DOWN);
    /* Enter through the focused edit (activate) runs the highlighted row */
    dispatch_key_event(shell, MY_KEY_RETURN);
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Rotate");
    /* no matches: arrows are bounded no-ops, Enter just closes */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "zzz-none"));
    dispatch_key_event(shell, MY_KEY_DOWN);
    ASSERT_EQ(break_editor_shell_palette_cursor(shell), 0u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    break_editor_shell_destroy(shell);
}

TEST(palette_executes_tool_command_on_activate)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "rotate"));
    edit = find(shell, "editor-palette-edit");
    ASSERT_NOT_NULL(edit);
    emit_activate(edit);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Rotate");
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    break_editor_shell_destroy(shell);
}

TEST(ctrl_s_saves_to_configured_path)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    char dir[512];
    char path[600];
    char sidecar[700];
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_save");
    TEST_MKDIR(dir);
    snprintf(path, sizeof(path), "%s/scene.bscn", dir);
    snprintf(sidecar, sizeof(sidecar), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, path);
    /* No path configured: Ctrl+S is a bounded no-op (consumed, no file). */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    ASSERT_FALSE(file_exists(path));
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    emit_click(find(shell, "editor-add-button"));
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_doc_is_dirty(doc));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    ASSERT_TRUE(file_exists(path));
    ASSERT_TRUE(file_exists(sidecar));
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "saved") !=
                NULL);
    remove(path);
    remove(sidecar);
    TEST_RMDIR(dir);
    break_editor_shell_destroy(shell);
}

TEST(outliner_row_click_selects)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId first;
    my_widget_t *row;
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    emit_click(find(shell, "editor-add-button"));
    shell_paint(shell); /* realize the virtualized rows */
    row = find(shell, "editor-outliner-row");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    doc = break_editor_shell_doc(shell);
    {
        const char *first_name = NULL;
        ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &first, &first_name));
        ASSERT_TRUE(break_editor_entity_id_eq(
            break_editor_shell_selected(shell), first));
        /* The inspector mirrors the selection: name edit shows row 0's name. */
        ASSERT_STR_EQ(break_editor_shell_name_edit_text(shell), first_name);
    }
    break_editor_shell_destroy(shell);
}

TEST(rename_then_undo_reverts_outliner_row_text)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *row;
    my_widget_t *edit;
    const char *row_text;
    char original[BREAK_EDITOR_NAME_CAPACITY];
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    shell_paint(shell); /* realize the virtualized rows */
    row = find(shell, "editor-outliner-row");
    ASSERT_NOT_NULL(row);
    row_text = ((const my_button_t *)row)->text;
    ASSERT_NOT_NULL(row_text);
    /* the row binds the doc's display name, never the "<stale>" fallback
     * (fix-round pin: entity_at rejects NULL out_id, and bind_row must not
     * pass one) */
    ASSERT_TRUE(strcmp(row_text, "<stale>") != 0);
    ASSERT_TRUE(strstr(row_text, "entity_") == row_text);
    snprintf(original, sizeof(original), "%s", row_text);
    /* rename through the shell UI (name edit "activate"), then undo — the
     * OUTLINER ROW's displayed name must follow both ways because rows
     * rebind from the doc on refresh */
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    edit = find(shell, "editor-name-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "hero"), MY_RET_OK);
    emit_activate(edit);
    row = find(shell, "editor-outliner-row");
    ASSERT_NOT_NULL(row);
    ASSERT_STR_EQ(((const my_button_t *)row)->text, "hero");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    row = find(shell, "editor-outliner-row");
    ASSERT_NOT_NULL(row);
    ASSERT_STR_EQ(((const my_button_t *)row)->text, original);
    /* redo re-applies the displayed rename */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'y', MY_KEYMOD_CTRL));
    row = find(shell, "editor-outliner-row");
    ASSERT_NOT_NULL(row);
    ASSERT_STR_EQ(((const my_button_t *)row)->text, "hero");
    break_editor_shell_destroy(shell);
}

TEST(inspector_field_edit_routes_through_command_stack)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    my_widget_t *add_btn;
    my_widget_t *field;
    f32 value = 0.0f;
    char field_name[64];
    const char *unused_name = NULL;
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &unused_name));
    ASSERT_FALSE(break_editor_doc_has_component(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM));
    add_btn = find(shell, "editor-component-add-64");
    ASSERT_NOT_NULL(add_btn);
    emit_click(add_btn);
    ASSERT_TRUE(break_editor_doc_has_component(doc, id,
                                               BREAK_EDITOR_COMPONENT_TRANSFORM));
    snprintf(field_name, sizeof(field_name), "editor-field-%u-%u",
             BREAK_EDITOR_COMPONENT_TRANSFORM, 0u);
    field = find(shell, field_name);
    ASSERT_NOT_NULL(field);
    ASSERT_EQ(my_edit_set_text(field, "1.5"), MY_RET_OK);
    emit_activate(field);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 1.5f, 1e-6f);
    /* Undo restores the previous 4 bytes and the displayed text. */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 0.0f, 1e-6f);
    ASSERT_STR_EQ(my_edit_get_text(find(shell, field_name)), "0");
    /* Garbage input is bounded-rejected and the doc is unchanged. */
    field = find(shell, field_name);
    ASSERT_EQ(my_edit_set_text(field, "not-a-number"), MY_RET_OK);
    emit_activate(field);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 0.0f, 1e-6f);
    /* Undo of the component add removes it again. */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_FALSE(break_editor_doc_has_component(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM));
    break_editor_shell_destroy(shell);
}

TEST(inspector_bool_field_is_a_checkbox_routed_through_undo)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    my_widget_t *box;
    bool on = false;
    const char *unused_name = NULL;
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &unused_name));
    emit_click(find(shell, "editor-component-add-65"));
    ASSERT_TRUE(break_editor_doc_has_component(doc, id,
                                               BREAK_EDITOR_COMPONENT_LIGHT));
    box = find(shell, "editor-field-65-5");
    ASSERT_NOT_NULL(box);
    ASSERT_TRUE(my_checkbox_is_instance(box));
    ASSERT_TRUE(my_checkbox_get_checked(box));
    /* a user click toggles the checkbox, then emits "changed" */
    ASSERT_EQ(my_checkbox_set_checked(box, false), MY_RET_OK);
    ASSERT_EQ(my_emitter_emit(box->emitter, "changed", NULL), MY_RET_OK);
    ASSERT_TRUE(break_editor_doc_get_field_bool(
        doc, id, BREAK_EDITOR_COMPONENT_LIGHT, 5u, &on));
    ASSERT_FALSE(on);
    ASSERT_FALSE(my_checkbox_get_checked(find(shell, "editor-field-65-5")));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_bool(
        doc, id, BREAK_EDITOR_COMPONENT_LIGHT, 5u, &on));
    ASSERT_TRUE(on);
    ASSERT_TRUE(my_checkbox_get_checked(find(shell, "editor-field-65-5")));
    /* f32 fields stay edit boxes */
    ASSERT_FALSE(my_checkbox_is_instance(find(shell, "editor-field-65-4")));
    break_editor_shell_destroy(shell);
}

typedef struct ShellExtra {
    f32 level;
    u32 active;
} ShellExtra;

/* A component type registered after the shell exists (as a plugin does)
 * gets the same inspector rows as the built-in ones: an add button, an edit
 * box for the f32 field, a checkbox for the bool field, and undo. */
TEST(inspector_edits_a_registered_component_type)
{
    static const BreakEditorField fields[2] = {
        {"level", offsetof(ShellExtra, level), BREAK_EDITOR_FIELD_F32},
        {"active", offsetof(ShellExtra, active), BREAK_EDITOR_FIELD_BOOL},
    };
    static const ShellExtra defaults = {2.5f, 1u};
    BreakEditorComponentDesc desc;
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    my_widget_t *w;
    const char *unused_name = NULL;
    f32 level = 0.0f;
    bool on = false;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    desc.component_id = 90u;
    desc.display_name = "Stats";
    desc.size = (u32)sizeof(ShellExtra);
    desc.fields = fields;
    desc.field_count = 2u;
    desc.default_bytes = &defaults;
    ASSERT_EQ(break_editor_doc_register_component(doc, &desc), BREAK_EDITOR_COMPONENT_REG_OK);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0));
    ASSERT_TRUE(break_editor_doc_entity_at(doc, 0, &id, &unused_name));
    ASSERT_TRUE(find(shell, "editor-field-90-0") == NULL);
    emit_click(find(shell, "editor-component-add-90"));
    ASSERT_TRUE(break_editor_doc_has_component(doc, id, 90u));
    w = find(shell, "editor-field-90-0");
    ASSERT_NOT_NULL(w);
    ASSERT_STR_EQ(my_edit_get_text(w), "2.5");
    ASSERT_EQ(my_edit_set_text(w, "4.25"), MY_RET_OK);
    emit_activate(w);
    ASSERT_TRUE(break_editor_doc_get_field_f32(doc, id, 90u, 0u, &level));
    ASSERT_TRUE(level == 4.25f);
    w = find(shell, "editor-field-90-1");
    ASSERT_NOT_NULL(w);
    ASSERT_TRUE(my_checkbox_is_instance(w));
    ASSERT_TRUE(my_checkbox_get_checked(w));
    ASSERT_EQ(my_checkbox_set_checked(w, false), MY_RET_OK);
    ASSERT_EQ(my_emitter_emit(w->emitter, "changed", NULL), MY_RET_OK);
    ASSERT_TRUE(break_editor_doc_get_field_bool(doc, id, 90u, 1u, &on));
    ASSERT_FALSE(on);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(doc, id, 90u, 0u, &level));
    ASSERT_TRUE(level == 2.5f);
    ASSERT_STR_EQ(my_edit_get_text(find(shell, "editor-field-90-0")), "2.5");
    emit_click(find(shell, "editor-component-remove-90"));
    ASSERT_FALSE(break_editor_doc_has_component(doc, id, 90u));
    ASSERT_NOT_NULL(find(shell, "editor-component-add-90"));
    break_editor_shell_destroy(shell);
}

TEST(console_ring_is_bounded_at_64_entries)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    const char *text;
    usize lines = 0u;
    int i;
    ASSERT_NOT_NULL(shell);
    for (i = 0; i < 70; i++) {
        emit_click(find(shell, "editor-add-button"));
    }
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 70u);
    text = break_editor_shell_console_text(shell);
    ASSERT_NOT_NULL(text);
    for (i = 0; text[i] != '\0'; i++) {
        if (text[i] == '\n') {
            lines++;
        }
    }
    ASSERT_EQ(lines, 64u);
    break_editor_shell_destroy(shell);
}

TEST(ppm_smoke_paints_expected_theme_colors)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_window_t *win;
    my_lcd_t *lcd;
    const uint8_t *pixels;
    uint32_t stride;
    size_t bg_count = 0u;
    size_t button_count = 0u;
    size_t viewport_count = 0u;
    uint32_t x, y;
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    shell_paint(shell);
    win = break_editor_shell_window(shell);
    lcd = my_pal_window_get_lcd(win->pal_window);
    ASSERT_NOT_NULL(lcd);
    pixels = my_lcd_mem_get_buffer(lcd);
    stride = my_lcd_mem_get_stride(lcd);
    ASSERT_NOT_NULL(pixels);
    /* Discriminating discriminant (recalibrated 2026-10-28 for the editor
     * sheet, editor_theme.c): tool-window surfaces paint the window colour
     * #2B2D30, content surfaces (lists, console) #1E1F22, and the viewport
     * panel its placeholder rgb(30,31,34). A never-painted dummy lcd stays
     * zero-filled, so every count is 0 unless a frame was rendered; the
     * three colours are distinct, so each count is pinned on its own. The
     * lcd is BGRA8888 on some configs: accept either channel order. */
    for (y = 0u; y < 480u; y++) {
        for (x = 0u; x < 800u; x++) {
            const uint8_t *p = pixels + y * stride + x * 4u;
            if ((p[0] == 0x2bu && p[1] == 0x2du && p[2] == 0x30u) ||
                (p[0] == 0x30u && p[1] == 0x2du && p[2] == 0x2bu)) {
                bg_count++;
            } else if ((p[0] == 0x1eu && p[1] == 0x1fu && p[2] == 0x22u) ||
                       (p[0] == 0x22u && p[1] == 0x1fu && p[2] == 0x1eu)) {
                /* content colour: lists, console, outliner rows and the
                 * viewport placeholder (the same #1E1F22) */
                button_count++;
            }
        }
    }
    printf("    (ppm smoke: %zu tool-window px, %zu content px, %zu viewport "
           "placeholder px)\n",
           bg_count, button_count, viewport_count);
    /* tool windows paint broadly (the palette only covers part of them) */
    ASSERT_TRUE(bg_count > (800u * 480u) / 10u);
    /* ...and the lists, console and viewport placeholder (dummy path: no
     * FBO, ~125k px) painted the content colour */
    ASSERT_TRUE(button_count > 150000u);
    /* the viewport panel itself is the placeholder colour at its centre */
    {
        my_widget_t *vpw = find(shell, "editor-viewport");
        int32_t gx = 0, gy = 0;
        const uint8_t *p;
        ASSERT_NOT_NULL(vpw);
        my_widget_local_to_global(vpw, &gx, &gy);
        gx += vpw->rect.w / 2;
        gy += vpw->rect.h - 4; /* below the open palette */
        p = pixels + (uint32_t)gy * stride + (uint32_t)gx * 4u;
        viewport_count = (p[1] == 31u && (p[0] == 30u || p[0] == 34u)) ? 1u : 0u;
        ASSERT_EQ(viewport_count, 1u);
    }
    break_editor_shell_destroy(shell);
}

/* ---------------- Phase 2 Task 3: viewport panel + wiring ---------------- */

/* Projects a world point through the shell camera's PUBLIC view/proj into
 * the viewport widget's local pixel space (top-left origin, the same
 * unprojection convention break_editor_viewport_screen_ray inverts). */
static bool project_to_viewport(BreakEditorShell *shell,
                                const my_widget_t *vp, const f32 wp[3],
                                f32 out_local[2]) {
    const BreakEditorCamera *cam = break_editor_shell_camera(shell);
    f32 v[16], p[16];
    f32 vx, vy, vz, vw;
    f32 cx, cy, cw;
    f32 ndc_x, ndc_y;
    if (cam == NULL || vp == NULL || vp->rect.w <= 0 || vp->rect.h <= 0) {
        return false;
    }
    break_editor_camera_view(cam, v);
    break_editor_camera_proj(cam, (f32)vp->rect.w / (f32)vp->rect.h, p);
    /* Mat4 is column-major e[col][row]; flat index = col*4 + row. */
    vx = v[0] * wp[0] + v[4] * wp[1] + v[8] * wp[2] + v[12];
    vy = v[1] * wp[0] + v[5] * wp[1] + v[9] * wp[2] + v[13];
    vz = v[2] * wp[0] + v[6] * wp[1] + v[10] * wp[2] + v[14];
    vw = v[3] * wp[0] + v[7] * wp[1] + v[11] * wp[2] + v[15];
    cx = p[0] * vx + p[4] * vy + p[8] * vz + p[12] * vw;
    cy = p[1] * vx + p[5] * vy + p[9] * vz + p[13] * vw;
    cw = p[3] * vx + p[7] * vy + p[11] * vz + p[15] * vw;
    if (cw < 1e-6f) {
        return false; /* behind the camera */
    }
    ndc_x = cx / cw;
    ndc_y = cy / cw;
    out_local[0] = (ndc_x + 1.0f) * 0.5f * (f32)vp->rect.w;
    out_local[1] = (1.0f - ndc_y) * 0.5f * (f32)vp->rect.h;
    return true;
}

/* Dispatches one pointer event at a viewport-LOCAL logical pixel position
 * through the real window dispatcher (hit-test + grab semantics included). */
static void viewport_pointer(BreakEditorShell *shell, my_event_type_t type,
                             f32 local_x, f32 local_y, u8 button, u8 mods,
                             int delta) {
    my_widget_t *vp = break_editor_shell_viewport_widget(shell);
    my_window_t *win = break_editor_shell_window(shell);
    my_event_t ev = my_event_init(type);
    int32_t gx = (int32_t)(local_x + 0.5f);
    int32_t gy = (int32_t)(local_y + 0.5f);
    ASSERT_NOT_NULL(vp);
    ASSERT_NOT_NULL(win);
    my_widget_local_to_global(vp, &gx, &gy);
    ev.u.pointer.x = gx;
    ev.u.pointer.y = gy;
    ev.u.pointer.button = button;
    ev.u.pointer.modifiers = mods;
    ev.u.pointer.delta = delta;
    (void)my_event_dispatch(&win->dispatcher, &ev);
}

/* Adds one entity with an EditorTransform at pos via the real panel buttons
 * (command-stack path) and selects it; the caller reads the id back with
 * break_editor_shell_selected(). */
static void add_transformed_entity(BreakEditorShell *shell, f32 px, f32 py,
                                   f32 pz) {
    my_widget_t *field;
    char val[32];
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0u));
    emit_click(find(shell, "editor-component-add-64"));
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_shell_selected(shell)));
    /* pos.x/y/z are fields 0..2 of the transform component */
    snprintf(val, sizeof(val), "%.9g", (double)px);
    field = find(shell, "editor-field-64-0");
    ASSERT_NOT_NULL(field);
    ASSERT_EQ(my_edit_set_text(field, val), MY_RET_OK);
    emit_activate(field);
    snprintf(val, sizeof(val), "%.9g", (double)py);
    field = find(shell, "editor-field-64-1");
    ASSERT_NOT_NULL(field);
    ASSERT_EQ(my_edit_set_text(field, val), MY_RET_OK);
    emit_activate(field);
    snprintf(val, sizeof(val), "%.9g", (double)pz);
    field = find(shell, "editor-field-64-2");
    ASSERT_NOT_NULL(field);
    ASSERT_EQ(my_edit_set_text(field, val), MY_RET_OK);
    emit_activate(field);
}

TEST(viewport_widget_present_and_laid_out)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *vp;
    my_widget_t *outliner;
    my_widget_t *inspector;
    my_widget_t *right_panel;
    ASSERT_NOT_NULL(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_NOT_NULL(vp);
    ASSERT_TRUE(find(shell, "editor-viewport") == vp);
    shell_paint(shell);
    outliner = find(shell, "editor-outliner-panel");
    inspector = find(shell, "editor-inspector");
    /* Phase 3 Task 3: the inspector is nested in the right column container
     * (inspector over profiler), so the same-parent-space x comparison runs
     * against editor-right-panel (widget->rect is in PARENT coordinates) */
    right_panel = find(shell, "editor-right-panel");
    ASSERT_NOT_NULL(outliner);
    ASSERT_NOT_NULL(inspector);
    ASSERT_NOT_NULL(right_panel);
    /* middle row: outliner 25% | viewport 1f | right column 28% */
    ASSERT_TRUE(vp->rect.w > 0 && vp->rect.h > 0);
    ASSERT_TRUE(vp->rect.x >= outliner->rect.x + outliner->rect.w - 1);
    ASSERT_TRUE(right_panel->rect.x >= vp->rect.x + vp->rect.w - 1);
    ASSERT_TRUE(inspector->rect.w > 0 && inspector->rect.h > 0);
    ASSERT_EQ(vp->rect.h, outliner->rect.h);
    break_editor_shell_destroy(shell);
}

TEST(tool_keys_set_gizmo_mode_and_label)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell), BREAK_EDITOR_GIZMO_NONE);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'w', 0u));
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell),
              BREAK_EDITOR_GIZMO_TRANSLATE);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Translate");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'e', 0u));
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell), BREAK_EDITOR_GIZMO_ROTATE);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Rotate");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'r', 0u));
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell), BREAK_EDITOR_GIZMO_SCALE);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Scale");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'q', 0u));
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell), BREAK_EDITOR_GIZMO_NONE);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Select");
    break_editor_shell_destroy(shell);
}

TEST(focus_key_moves_camera_target_to_selection)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    const BreakEditorCamera *cam;
    ASSERT_NOT_NULL(shell);
    add_transformed_entity(shell, 5.0f, 2.0f, -3.0f);
    cam = break_editor_shell_camera(shell);
    ASSERT_NOT_NULL(cam);
    ASSERT_FLOAT_EQ(cam->target[0], 0.0f, 1e-6f);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'f', 0u));
    cam = break_editor_shell_camera(shell);
    ASSERT_FLOAT_EQ(cam->target[0], 5.0f, 1e-4f);
    ASSERT_FLOAT_EQ(cam->target[1], 2.0f, 1e-4f);
    ASSERT_FLOAT_EQ(cam->target[2], -3.0f, 1e-4f);
    /* focus fits a sane distance (Task 1 contract: clamped, positive) */
    ASSERT_TRUE(cam->distance > 0.04f && cam->distance < 10000.0f);
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "focus") !=
                NULL);
    break_editor_shell_destroy(shell);
}

TEST(pointer_down_on_viewport_picks_entity)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorEntityId id;
    my_widget_t *vp;
    f32 local[2];
    f32 origin[3] = {0.0f, 0.0f, 0.0f};
    ASSERT_NOT_NULL(shell);
    add_transformed_entity(shell, 0.0f, 0.0f, 0.0f);
    id = break_editor_shell_selected(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_NOT_NULL(vp);
    ASSERT_TRUE(project_to_viewport(shell, vp, origin, local));
    /* left press where the proxy projects: pick selects the entity */
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, local[0], local[1], 1u,
                     0u, 0);
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell),
                                          id));
    /* left press far off the proxy (top-left corner area): selection clears */
    viewport_pointer(shell, MY_EVENT_POINTER_UP, local[0], local[1], 1u, 0u,
                     0);
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, 4.0f, 4.0f, 1u, 0u, 0);
    ASSERT_FALSE(break_editor_entity_id_valid(
        break_editor_shell_selected(shell)));
    break_editor_shell_destroy(shell);
}

TEST(gizmo_drag_via_pointer_events_then_single_undo)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    my_widget_t *vp;
    BreakEditorGizmoHandle handles[4];
    usize n;
    f32 local[2];
    f32 center[3];
    f32 value = 0.0f;
    f32 dragged = 0.0f;
    ASSERT_NOT_NULL(shell);
    add_transformed_entity(shell, 0.0f, 0.0f, 0.0f);
    id = break_editor_shell_selected(shell);
    doc = break_editor_shell_doc(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_NOT_NULL(vp);
    /* W = translate mode; selection attached the gizmo */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'w', 0u));
    n = break_editor_gizmo_handles(break_editor_shell_gizmo(shell), handles,
                                   4u);
    ASSERT_EQ(n, 4u);
    /* X handle center in world space */
    center[0] = 0.5f * (handles[0].aabb_min[0] + handles[0].aabb_max[0]);
    center[1] = 0.5f * (handles[0].aabb_min[1] + handles[0].aabb_max[1]);
    center[2] = 0.5f * (handles[0].aabb_min[2] + handles[0].aabb_max[2]);
    ASSERT_EQ(handles[0].part, BREAK_EDITOR_GIZMO_PART_X);
    ASSERT_TRUE(project_to_viewport(shell, vp, center, local));
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, local[0], local[1], 1u,
                     0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, local[0] + 40.0f, local[1],
                     0u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, local[0] + 40.0f, local[1],
                     1u, 0u, 0);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_TRUE(value > 0.01f); /* dragged right along +X */
    dragged = value;
    /* ONE undo reverts the whole drag (single command contract) */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 0.0f, 1e-6f);
    /* redo re-applies the drag result */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'y', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, dragged, 1e-5f);
    break_editor_shell_destroy(shell);
}

/* editor_viewport.md §10 fast-follow 1: a second button pressed during a
 * left gizmo drag used to overwrite the drag kind, leaving the gizmo drag
 * uncommitted (the next Ctrl+Z first committed it, then undid it). Now the
 * new press ends the gizmo drag first: exactly one command lands, and one
 * Ctrl+Z reverts it. */
TEST(second_button_mid_gizmo_drag_commits_the_drag)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    my_widget_t *vp;
    BreakEditorGizmoHandle handles[4];
    f32 local[2], center[3], value = 0.0f;
    u32 depth0;
    ASSERT_NOT_NULL(shell);
    add_transformed_entity(shell, 0.0f, 0.0f, 0.0f);
    id = break_editor_shell_selected(shell);
    doc = break_editor_shell_doc(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'w', 0u));
    ASSERT_EQ(break_editor_gizmo_handles(break_editor_shell_gizmo(shell),
                                         handles, 4u), 4u);
    for (int k = 0; k < 3; k++) {
        center[k] = 0.5f * (handles[0].aabb_min[k] + handles[0].aabb_max[k]);
    }
    ASSERT_TRUE(project_to_viewport(shell, vp, center, local));
    depth0 = break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc));
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, local[0], local[1], 1u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, local[0] + 40.0f, local[1],
                     0u, 0u, 0);
    /* right button joins mid-drag (orbit), then both go up */
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, local[0] + 40.0f, local[1],
                     3u, 0u, 0);
    ASSERT_FALSE(break_editor_gizmo_is_dragging(break_editor_shell_gizmo(shell)));
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc)),
              depth0 + 1u);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, local[0] + 80.0f, local[1],
                     0u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, local[0] + 80.0f, local[1],
                     3u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, local[0] + 80.0f, local[1],
                     1u, 0u, 0);
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc)),
              depth0 + 1u);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_TRUE(value > 0.01f);
    /* one undo reverts exactly the drag */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 0.0f, 1e-6f);
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc)),
              depth0);
    break_editor_shell_destroy(shell);
}

/* editor_viewport.md §10 fast-follow 2: an inspector edit while a gizmo
 * drag is live must not interleave with it. The shell ends the drag first,
 * so the drag and the edit are two separate, correctly ordered commands:
 * undo reverts the edit, then the drag. */
TEST(inspector_edit_mid_gizmo_drag_ends_the_drag_first)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    my_widget_t *vp, *field;
    BreakEditorGizmoHandle handles[4];
    f32 local[2], center[3], x = 0.0f, dragged = 0.0f;
    u32 depth0;
    ASSERT_NOT_NULL(shell);
    add_transformed_entity(shell, 0.0f, 0.0f, 0.0f);
    id = break_editor_shell_selected(shell);
    doc = break_editor_shell_doc(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'w', 0u));
    ASSERT_EQ(break_editor_gizmo_handles(break_editor_shell_gizmo(shell),
                                         handles, 4u), 4u);
    for (int k = 0; k < 3; k++) {
        center[k] = 0.5f * (handles[0].aabb_min[k] + handles[0].aabb_max[k]);
    }
    ASSERT_TRUE(project_to_viewport(shell, vp, center, local));
    depth0 = break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc));
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, local[0], local[1], 1u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, local[0] + 40.0f, local[1],
                     0u, 0u, 0);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &dragged));
    ASSERT_TRUE(dragged > 0.01f);
    /* edit pos.y in the inspector while the drag is live */
    field = find(shell, "editor-field-64-1");
    ASSERT_NOT_NULL(field);
    ASSERT_EQ(my_edit_set_text(field, "3"), MY_RET_OK);
    emit_activate(field);
    ASSERT_FALSE(break_editor_gizmo_is_dragging(break_editor_shell_gizmo(shell)));
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc)),
              depth0 + 2u);
    /* undo #1: the edit (y back to 0, x keeps the drag) */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 1u, &x));
    ASSERT_FLOAT_EQ(x, 0.0f, 1e-6f);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &x));
    ASSERT_FLOAT_EQ(x, dragged, 1e-6f);
    /* undo #2: the drag */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &x));
    ASSERT_FLOAT_EQ(x, 0.0f, 1e-6f);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, local[0] + 40.0f, local[1],
                     1u, 0u, 0);
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc)),
              depth0);
    break_editor_shell_destroy(shell);
}

TEST(mid_drag_ctrl_z_commits_then_undoes_the_drag)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId id;
    my_widget_t *vp;
    BreakEditorGizmoHandle handles[4];
    f32 local[2];
    f32 center[3];
    f32 value = 0.0f;
    ASSERT_NOT_NULL(shell);
    add_transformed_entity(shell, 0.0f, 0.0f, 0.0f);
    id = break_editor_shell_selected(shell);
    doc = break_editor_shell_doc(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_NOT_NULL(vp);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'w', 0u));
    ASSERT_EQ(break_editor_gizmo_handles(break_editor_shell_gizmo(shell),
                                         handles, 4u),
              4u);
    center[0] = 0.5f * (handles[0].aabb_min[0] + handles[0].aabb_max[0]);
    center[1] = 0.5f * (handles[0].aabb_min[1] + handles[0].aabb_max[1]);
    center[2] = 0.5f * (handles[0].aabb_min[2] + handles[0].aabb_max[2]);
    ASSERT_TRUE(project_to_viewport(shell, vp, center, local));
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, local[0], local[1], 1u,
                     0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, local[0] + 40.0f, local[1],
                     0u, 0u, 0);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_TRUE(value > 0.01f); /* mid-drag: live write happened */
    /* External undo mid-drag: the drag is ended+committed FIRST, then the
     * undo reverts exactly that committed drag (documented policy). */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 0.0f, 1e-6f);
    /* the drag is closed: further moves write nothing, the up is a no-op */
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, local[0] + 80.0f, local[1],
                     0u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, local[0] + 80.0f, local[1],
                     1u, 0u, 0);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 0.0f, 1e-6f);
    break_editor_shell_destroy(shell);
}

TEST(camera_orbit_pan_zoom_via_pointer_and_wheel)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    const BreakEditorCamera *cam;
    f32 yaw0, dist0;
    f32 target0[3];
    ASSERT_NOT_NULL(shell);
    shell_paint(shell);
    cam = break_editor_shell_camera(shell);
    ASSERT_NOT_NULL(cam);
    yaw0 = cam->yaw;
    dist0 = cam->distance;
    target0[0] = cam->target[0];
    target0[1] = cam->target[1];
    target0[2] = cam->target[2];
    /* right-drag orbits */
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, 100.0f, 100.0f, 3u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, 160.0f, 100.0f, 0u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, 160.0f, 100.0f, 3u, 0u, 0);
    ASSERT_TRUE(cam->yaw != yaw0);
    /* shift+left-drag pans */
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, 100.0f, 100.0f, 1u,
                     MY_KEYMOD_SHIFT, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, 100.0f, 140.0f, 0u,
                     MY_KEYMOD_SHIFT, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, 100.0f, 140.0f, 1u,
                     MY_KEYMOD_SHIFT, 0);
    ASSERT_TRUE(cam->target[0] != target0[0] || cam->target[1] != target0[1] ||
                cam->target[2] != target0[2]);
    /* wheel zooms */
    viewport_pointer(shell, MY_EVENT_POINTER_WHEEL, 100.0f, 100.0f, 0u, 0u,
                     3);
    ASSERT_TRUE(cam->distance < dist0); /* positive delta zooms in */
    /* camera moves are view state: nothing undoable was recorded */
    {
        char last[128];
        last[0] = '\0';
        (void)break_editor_cmd_stack_describe_last(
            break_editor_doc_stack(break_editor_shell_doc(shell)), last);
        ASSERT_STR_EQ(last, "");
    }
    break_editor_shell_destroy(shell);
}

TEST(viewport_render_without_device_is_bounded_noop)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    /* dummy-PAL path: no RHI device — the render entry must be a guarded
     * no-op (and the per-frame tick must be safe too). */
    break_editor_shell_tick(shell);
    break_editor_shell_render_viewport(shell, NULL, NULL, 800, 480, 800, 480);
    break_editor_shell_tick(NULL);
    break_editor_shell_render_viewport(NULL, NULL, NULL, 0, 0, 0, 0);
    break_editor_shell_destroy(shell);
}

/* Render debugger (docs/design/editor_render_debugger.md §2): the viewport
 * records CPU-side stats for its last render call — never a GPU readback.
 * Headless: a tiny panel and a device whose init fails (the test RHI stubs
 * report no capabilities) each land on a distinct skip reason. */
TEST(viewport_last_stats_report_skip_reasons_headless)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorViewport3D *vp;
    BreakEditorViewport3DStats st;
    static int fake_device, fake_cmd;
    ASSERT_NOT_NULL(shell);
    vp = break_editor_shell_viewport3d(shell);
    ASSERT_NOT_NULL(vp);

    ASSERT_TRUE(break_editor_viewport3d_last_stats(vp, &st));
    ASSERT_EQ(st.init_state, BREAK_EDITOR_VIEWPORT3D_INIT_NOT_ATTEMPTED);
    ASSERT_EQ(st.draws, 0u);
    ASSERT_STR_EQ(break_editor_viewport3d_skip_name(st.skipped), "not-rendered");

    break_editor_viewport3d_render(vp, break_editor_shell_doc(shell),
                                   &fake_device, &fake_cmd, 8, 8);
    ASSERT_TRUE(break_editor_viewport3d_last_stats(vp, &st));
    ASSERT_STR_EQ(break_editor_viewport3d_skip_name(st.skipped), "panel-too-small");

    break_editor_viewport3d_render(vp, break_editor_shell_doc(shell),
                                   &fake_device, &fake_cmd, 200, 120);
    ASSERT_TRUE(break_editor_viewport3d_last_stats(vp, &st));
    ASSERT_EQ(st.init_state, BREAK_EDITOR_VIEWPORT3D_INIT_FAILED);
    ASSERT_STR_EQ(break_editor_viewport3d_skip_name(st.skipped), "init-failed");
    ASSERT_EQ(st.draws, 0u);
    ASSERT_EQ(st.proxies, 0u);
    ASSERT_EQ(st.gizmo_handles, 0u);

    ASSERT_FALSE(break_editor_viewport3d_last_stats(NULL, &st));
    ASSERT_FALSE(break_editor_viewport3d_last_stats(vp, NULL));
    ASSERT_NOT_NULL(break_editor_viewport3d_skip_name(-1));
    break_editor_shell_destroy(shell);
}

TEST(viewport_shell_wrapper_records_no_device)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorViewport3DStats st;
    ASSERT_NOT_NULL(shell);
    break_editor_shell_render_viewport(shell, NULL, NULL, 800, 480, 800, 480);
    ASSERT_TRUE(break_editor_viewport3d_last_stats(
        break_editor_shell_viewport3d(shell), &st));
    ASSERT_STR_EQ(break_editor_viewport3d_skip_name(st.skipped), "no-device");
    break_editor_shell_destroy(shell);
}

/* Entities with a Light draw their proxy in the light's color (clamped to
 * [0, 1]); others keep the slate default. Pure CPU, pinned headless. */
TEST(light_entities_draw_their_proxy_in_the_light_color)
{
    BreakEditorDoc *doc = break_editor_doc_create();
    BreakEditorEntityId plain, lamp;
    f32 c[4];
    ASSERT_NOT_NULL(doc);
    plain = break_editor_doc_add_entity(doc, "plain");
    lamp = break_editor_doc_add_entity(doc, "lamp");
    ASSERT_TRUE(break_editor_doc_add_component(doc, lamp,
                                               BREAK_EDITOR_COMPONENT_LIGHT));
    ASSERT_FALSE(break_editor_viewport3d_proxy_color(doc, plain, c));
    ASSERT_FLOAT_EQ(c[0], 0.55f, 1e-6f);
    ASSERT_FLOAT_EQ(c[3], 1.0f, 0.0f);
    ASSERT_TRUE(break_editor_viewport3d_proxy_color(doc, lamp, c));
    ASSERT_FLOAT_EQ(c[0], 1.0f, 0.0f); /* default light is white */
    ASSERT_FLOAT_EQ(c[1], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(c[2], 1.0f, 0.0f);
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, lamp,
                                               BREAK_EDITOR_COMPONENT_LIGHT,
                                               0u, 4.0f));
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, lamp,
                                               BREAK_EDITOR_COMPONENT_LIGHT,
                                               1u, -1.0f));
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, lamp,
                                               BREAK_EDITOR_COMPONENT_LIGHT,
                                               2u, 0.25f));
    ASSERT_TRUE(break_editor_viewport3d_proxy_color(doc, lamp, c));
    ASSERT_FLOAT_EQ(c[0], 1.0f, 0.0f); /* clamped */
    ASSERT_FLOAT_EQ(c[1], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(c[2], 0.25f, 0.0f);
    ASSERT_FLOAT_EQ(c[3], 1.0f, 0.0f);
    /* a disabled light keeps its hue at a quarter brightness */
    ASSERT_TRUE(break_editor_doc_set_field_bool(doc, lamp,
                                                BREAK_EDITOR_COMPONENT_LIGHT,
                                                5u, false));
    ASSERT_TRUE(break_editor_viewport3d_proxy_color(doc, lamp, c));
    ASSERT_FLOAT_EQ(c[0], 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(c[1], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(c[2], 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(c[3], 1.0f, 0.0f);
    ASSERT_TRUE(break_editor_doc_set_field_bool(doc, lamp,
                                                BREAK_EDITOR_COMPONENT_LIGHT,
                                                5u, true));
    /* a NaN channel falls back to the default color */
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, lamp,
                                               BREAK_EDITOR_COMPONENT_LIGHT,
                                               2u, NAN));
    ASSERT_FALSE(break_editor_viewport3d_proxy_color(doc, lamp, c));
    ASSERT_FLOAT_EQ(c[0], 0.55f, 1e-6f);
    ASSERT_FALSE(break_editor_viewport3d_proxy_color(NULL, lamp, c));
    break_editor_doc_destroy(doc);
}

/* Selection outline geometry: the 12 edges of the unit proxy cube as thin
 * boxes in the entity's model space. Pure CPU, so pinned headless: with an
 * identity model every edge box is centred on a cube edge, long along one
 * axis and thin along the other two; a translated/scaled model moves and
 * stretches them with the proxy. */
TEST(outline_edges_follow_the_proxy_box)
{
    f32 model[16], edges[12][16];
    u32 axis_count[3] = {0u, 0u, 0u};
    break_editor_viewport3d_model_matrix((const f32[]){0, 0, 0},
                                         (const f32[]){0, 0, 0},
                                         (const f32[]){1, 1, 1}, model);
    ASSERT_EQ(break_editor_viewport3d_outline_edges(model, 0.04f, edges), 12u);
    for (u32 e = 0u; e < 12u; e++) {
        const f32 *m = edges[e];
        f32 len[3] = {m[0], m[5], m[10]}; /* axis-aligned: diagonal scale */
        u32 longest = 0u, k;
        u32 halves = 0u;
        for (k = 1u; k < 3u; k++) {
            if (len[k] > len[longest]) longest = k;
        }
        axis_count[longest]++;
        ASSERT_TRUE(len[longest] > 1.0f);       /* overlaps the corners */
        for (k = 0u; k < 3u; k++) {
            if (k != longest) {
                ASSERT_FLOAT_EQ(len[k], 0.04f, 1e-6f);
                ASSERT_FLOAT_EQ(fabsf(m[12 + k]), 0.5f, 1e-6f); /* on the edge */
                halves++;
            } else {
                ASSERT_FLOAT_EQ(m[12 + k], 0.0f, 1e-6f);        /* mid-edge */
            }
        }
        ASSERT_EQ(halves, 2u);
    }
    ASSERT_EQ(axis_count[0], 4u);
    ASSERT_EQ(axis_count[1], 4u);
    ASSERT_EQ(axis_count[2], 4u);
    /* moved + scaled proxy: edges move and stretch with it */
    break_editor_viewport3d_model_matrix((const f32[]){10, 0, 0},
                                         (const f32[]){0, 0, 0},
                                         (const f32[]){2, 2, 2}, model);
    ASSERT_EQ(break_editor_viewport3d_outline_edges(model, 0.04f, edges), 12u);
    for (u32 e = 0u; e < 12u; e++) {
        ASSERT_TRUE(edges[e][12] > 8.9f && edges[e][12] < 11.1f);
    }
    ASSERT_EQ(break_editor_viewport3d_outline_edges(NULL, 0.04f, edges), 0u);
    ASSERT_EQ(break_editor_viewport3d_outline_edges(model, 0.0f, edges), 0u);
}

TEST(model_matrix_known_answers)
{
    f32 m[16];
    /* pos (1,2,3), yaw 90 deg about Y, scale 2: local +X -> world -Z
     * (R_y(90): x' = z, z' = -x), scaled, then translated. */
    break_editor_viewport3d_model_matrix(
        (const f32[]){1.0f, 2.0f, 3.0f}, (const f32[]){0.0f, 90.0f, 0.0f},
        (const f32[]){2.0f, 2.0f, 2.0f}, m);
    {
        /* M * (1,0,0,1) column-vector: row i = m[i] + m[4+i]*0 + ... */
        f32 px = m[0] * 1.0f + m[12];
        f32 py = m[1] * 1.0f + m[13];
        f32 pz = m[2] * 1.0f + m[14];
        ASSERT_FLOAT_EQ(px, 1.0f, 1e-4f);
        ASSERT_FLOAT_EQ(py, 2.0f, 1e-4f);
        ASSERT_FLOAT_EQ(pz, 1.0f, 1e-4f); /* -2 + 3 */
    }
    /* composition order pin: M = R_y * R_x * R_z — (0,1,0) through
     * pitch 90 then yaw 90 lands on +X, not +Z. */
    break_editor_viewport3d_model_matrix(
        (const f32[]){0.0f, 0.0f, 0.0f}, (const f32[]){90.0f, 90.0f, 0.0f},
        (const f32[]){1.0f, 1.0f, 1.0f}, m);
    {
        f32 px = m[4];
        f32 py = m[5];
        f32 pz = m[6];
        ASSERT_FLOAT_EQ(px, 1.0f, 1e-4f);
        ASSERT_FLOAT_EQ(py, 0.0f, 1e-4f);
        ASSERT_FLOAT_EQ(pz, 0.0f, 1e-4f);
    }
    /* degrees, not radians: rot.x = 90 must be a quarter turn */
    break_editor_viewport3d_model_matrix(
        (const f32[]){0.0f, 0.0f, 0.0f}, (const f32[]){90.0f, 0.0f, 0.0f},
        (const f32[]){1.0f, 1.0f, 1.0f}, m);
    {
        /* R_x(90): (0,1,0) -> (0,0,1) */
        ASSERT_FLOAT_EQ(m[5], 0.0f, 1e-4f);
        ASSERT_FLOAT_EQ(m[6], 1.0f, 1e-4f);
    }
}

static bool write_text_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return false;
    }
    fputs(text, f);
    return fclose(f) == 0;
}

/* ---------------- shader source resolution ---------------- */

#if !defined(_WIN32)
extern int setenv(const char *name, const char *value, int overwrite);
extern int unsetenv(const char *name);
#endif

typedef struct {
    char *value;
} EditorShaderEnv;

static bool shader_env_save(EditorShaderEnv *env) {
    const char *value = getenv("BREAK_SHADER_DIR");
    size_t size;
    env->value = NULL;
    if (value == NULL) {
        return true;
    }
    size = strlen(value) + 1u;
    env->value = (char *)malloc(size);
    if (env->value != NULL) {
        memcpy(env->value, value, size);
    }
    return env->value != NULL;
}

static bool shader_env_set(const char *value) {
#if defined(_WIN32)
    return _putenv_s("BREAK_SHADER_DIR", value) == 0;
#else
    return setenv("BREAK_SHADER_DIR", value, 1) == 0;
#endif
}

static void shader_env_restore(EditorShaderEnv *env) {
    if (env->value != NULL) {
        (void)shader_env_set(env->value);
        free(env->value);
    } else {
#if defined(_WIN32)
        (void)_putenv_s("BREAK_SHADER_DIR", "");
#else
        (void)unsetenv("BREAK_SHADER_DIR");
#endif
    }
    env->value = NULL;
}

static void assert_shader_read(const BreakEditorShaderSource *source,
                               BreakEditorShaderStage stage,
                               const char *expected_path,
                               const char *expected_data) {
    BreakEditorShaderBytes bytes;
    memset(&bytes, 0, sizeof(bytes));
    ASSERT_TRUE(break_editor_shader_source_read(source, stage, &bytes));
    ASSERT_STR_EQ(bytes.path, expected_path);
    ASSERT_EQ(bytes.size, strlen(expected_data));
    ASSERT_STR_EQ(bytes.data, expected_data);
    ASSERT_EQ(bytes.data[bytes.size], '\0');
    break_editor_shader_source_destroy_bytes(&bytes);
    ASSERT_TRUE(bytes.data == NULL && bytes.size == 0u);
    ASSERT_EQ(bytes.path[0], '\0');
}

static void shader_source_variants_body(void) {
    BreakEditorShaderSource source;
    char root[512], shaders[600];
    char vert[700], frag[700], vert_vk[700], frag_vk[700];
    test_tmp(root, sizeof(root), "editor_shader_source_variants");
    snprintf(shaders, sizeof(shaders), "%s/shaders", root);
    snprintf(vert, sizeof(vert), "%s/editor_color.vert", shaders);
    snprintf(frag, sizeof(frag), "%s/editor_color.frag", shaders);
    snprintf(vert_vk, sizeof(vert_vk), "%s/editor_color_vk.vert", shaders);
    snprintf(frag_vk, sizeof(frag_vk), "%s/editor_color_vk.frag", shaders);
    ASSERT_EQ(TEST_MKDIR(root), 0);
    ASSERT_EQ(TEST_MKDIR(shaders), 0);
    ASSERT_TRUE(write_text_file(vert, "REV=1 vertex\n"));
    ASSERT_TRUE(write_text_file(frag, "REV=1 fragment\n"));
    ASSERT_TRUE(write_text_file(vert_vk, "REV=1 vertex vk\n"));
    ASSERT_TRUE(write_text_file(frag_vk, "REV=1 fragment vk\n"));
    ASSERT_TRUE(shader_env_set(root));

    ASSERT_TRUE(break_editor_shader_source_configure(
        &source, RHI_SHADER_VARIANT_GLSL));
    ASSERT_EQ(source.root_count, 5u);
    ASSERT_EQ(source.skipped_roots, 0u);
    ASSERT_STR_EQ(source.roots[0], root);
    ASSERT_STR_EQ(source.roots[1], ".");
    ASSERT_STR_EQ(source.roots[2], "engine");
    ASSERT_STR_EQ(source.roots[3], "../engine");
    ASSERT_STR_EQ(source.roots[4], "../../engine");
    ASSERT_STR_EQ(break_editor_shader_source_path(
        &source, BREAK_EDITOR_SHADER_VERTEX), "shaders/editor_color.vert");
    ASSERT_STR_EQ(break_editor_shader_source_path(
        &source, BREAK_EDITOR_SHADER_FRAGMENT), "shaders/editor_color.frag");
    assert_shader_read(&source, BREAK_EDITOR_SHADER_VERTEX, vert,
                       "REV=1 vertex\n");
    assert_shader_read(&source, BREAK_EDITOR_SHADER_FRAGMENT, frag,
                       "REV=1 fragment\n");

    ASSERT_TRUE(break_editor_shader_source_configure(
        &source, RHI_SHADER_VARIANT_GLSL_VK));
    ASSERT_STR_EQ(break_editor_shader_source_path(
        &source, BREAK_EDITOR_SHADER_VERTEX), "shaders/editor_color_vk.vert");
    ASSERT_STR_EQ(break_editor_shader_source_path(
        &source, BREAK_EDITOR_SHADER_FRAGMENT), "shaders/editor_color_vk.frag");
    assert_shader_read(&source, BREAK_EDITOR_SHADER_VERTEX, vert_vk,
                       "REV=1 vertex vk\n");
    assert_shader_read(&source, BREAK_EDITOR_SHADER_FRAGMENT, frag_vk,
                       "REV=1 fragment vk\n");

    remove(vert);
    remove(frag);
    remove(vert_vk);
    remove(frag_vk);
    TEST_RMDIR(shaders);
    TEST_RMDIR(root);
}

TEST(shader_source_resolves_variant_paths_bytes_and_cleanup)
{
    EditorShaderEnv env;
    ASSERT_TRUE(shader_env_save(&env));
    shader_source_variants_body();
    shader_env_restore(&env);
}

/* #include "x" expands from shaders/x across the roots (highest priority
 * first), nests, reports every dependency once, and fails on a missing file,
 * a cycle, too deep a chain or an unsafe path. */
static void shader_source_include_body(void) {
    BreakEditorShaderSource source;
    char root[512], shaders[600], low[512], low_shaders[600];
    char a[700], b[700], c[700], cyc[700], low_b[700], low_only[700];
    char *out = NULL;
    usize out_len = 0u;
    char deps[BREAK_EDITOR_SHADER_MAX_DEPS][96];
    u32 ndeps = 0u;
    const char *top = "#version 450\n#include \"a.glsl\"\nvoid main(){}\n";
    test_tmp(root, sizeof(root), "editor_shader_include");
    test_tmp(low, sizeof(low), "editor_shader_include_low");
    snprintf(shaders, sizeof(shaders), "%s/shaders", root);
    snprintf(low_shaders, sizeof(low_shaders), "%s/shaders", low);
    snprintf(a, sizeof(a), "%s/a.glsl", shaders);
    snprintf(b, sizeof(b), "%s/b.glsl", shaders);
    snprintf(c, sizeof(c), "%s/c.glsl", shaders);
    snprintf(cyc, sizeof(cyc), "%s/cyc.glsl", shaders);
    snprintf(low_b, sizeof(low_b), "%s/b.glsl", low_shaders);
    snprintf(low_only, sizeof(low_only), "%s/lowonly.glsl", low_shaders);
    ASSERT_EQ(TEST_MKDIR(root), 0);
    ASSERT_EQ(TEST_MKDIR(shaders), 0);
    ASSERT_EQ(TEST_MKDIR(low), 0);
    ASSERT_EQ(TEST_MKDIR(low_shaders), 0);
    ASSERT_TRUE(write_text_file(a, "// a\n  #include \"b.glsl\"\nA\n#include \"lowonly.glsl\"\n"));
    ASSERT_TRUE(write_text_file(b, "B high\n"));
    ASSERT_TRUE(write_text_file(low_b, "B low\n"));
    ASSERT_TRUE(write_text_file(low_only, "L\n"));
    ASSERT_TRUE(write_text_file(cyc, "#include \"cyc.glsl\"\n"));
    ASSERT_TRUE(shader_env_set(root));
    ASSERT_TRUE(break_editor_shader_source_configure(&source,
                                                     RHI_SHADER_VARIANT_GLSL));
    source.root_count = 2u;
    memcpy(source.roots[1], low, strlen(low) + 1u);

    ASSERT_TRUE(break_editor_shader_source_expand(
        &source, top, strlen(top), &out, &out_len, deps, &ndeps));
    /* #line keeps compiler messages on the original files: an included
     * file is source string k (its dependency index + 1) from line 1;
     * after it the includer resumes on the line after the #include */
    ASSERT_STR_EQ(out, "#version 450\n"
                       "#line 1 1\n// a\n"
                       "#line 1 2\nB high\n"
                       "#line 3 1\nA\n"
                       "#line 1 3\nL\n"
                       "#line 5 1\n"
                       "#line 3 0\nvoid main(){}\n");
    ASSERT_EQ(out_len, strlen(out));
    ASSERT_EQ(ndeps, 3u);
    ASSERT_STR_EQ(deps[0], "shaders/a.glsl");
    ASSERT_STR_EQ(deps[1], "shaders/b.glsl");
    ASSERT_STR_EQ(deps[2], "shaders/lowonly.glsl");
    free(out);
    out = NULL;

    /* text without includes comes back unchanged, no dependencies */
    ASSERT_TRUE(break_editor_shader_source_expand(
        &source, "plain\n", 6u, &out, &out_len, deps, &ndeps));
    ASSERT_STR_EQ(out, "plain\n");
    ASSERT_EQ(ndeps, 0u);
    free(out);
    out = NULL;

    /* failures: missing, cycle, unsafe paths, malformed */
    {
        static const char *const bad[] = {
            "#include \"missing.glsl\"\n",
            "#include \"cyc.glsl\"\n",
            "#include \"../secret.glsl\"\n",
            "#include \"/etc/passwd\"\n",
            "#include \"sub\\\\x.glsl\"\n",
            "#include <a.glsl>\n",
            "#include \"a.glsl\n",
        };
        for (usize i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
            out = (char *)0x1;
            ASSERT_FALSE(break_editor_shader_source_expand(
                &source, bad[i], strlen(bad[i]), &out, &out_len, deps,
                &ndeps));
            ASSERT_TRUE(out == NULL);
        }
    }
    /* depth: c includes itself through a chain longer than the bound */
    {
        char chain[700];
        for (int d = 0; d < 6; d++) {
            char body[64];
            snprintf(chain, sizeof(chain), "%s/d%d.glsl", shaders, d);
            snprintf(body, sizeof(body), "#include \"d%d.glsl\"\n", d + 1);
            ASSERT_TRUE(write_text_file(chain, body));
        }
        snprintf(chain, sizeof(chain), "%s/d6.glsl", shaders);
        ASSERT_TRUE(write_text_file(chain, "end\n"));
        ASSERT_FALSE(break_editor_shader_source_expand(
            &source, "#include \"d0.glsl\"\n", 19u, &out, &out_len, deps,
            &ndeps));
        ASSERT_TRUE(out == NULL);
        for (int d = 0; d <= 6; d++) {
            snprintf(chain, sizeof(chain), "%s/d%d.glsl", shaders, d);
            remove(chain);
        }
    }
    ASSERT_FALSE(break_editor_shader_source_expand(NULL, top, strlen(top),
                                                   &out, &out_len, deps,
                                                   &ndeps));
    remove(a);
    remove(b);
    remove(c);
    remove(cyc);
    remove(low_b);
    remove(low_only);
    TEST_RMDIR(shaders);
    TEST_RMDIR(root);
    TEST_RMDIR(low_shaders);
    TEST_RMDIR(low);
}

TEST(shader_source_expands_includes_with_bounds)
{
    EditorShaderEnv env;
    ASSERT_TRUE(shader_env_save(&env));
    shader_source_include_body();
    shader_env_restore(&env);
}

static void shader_source_empty_fallback_body(void) {
    static const char fallback_data[] = "REV=2 fallback vertex\n";
    BreakEditorShaderSource source;
    BreakEditorShaderBytes bytes;
    char root[512], shaders[600], vert[700];
    char fallback_root[512], fallback_shaders[600], fallback_vert[700];
    size_t fallback_len;
    test_tmp(root, sizeof(root), "editor_shader_source_fallback");
    test_tmp(fallback_root, sizeof(fallback_root),
             "editor_shader_source_fallback_low");
    snprintf(shaders, sizeof(shaders), "%s/shaders", root);
    snprintf(vert, sizeof(vert), "%s/editor_color.vert", shaders);
    snprintf(fallback_shaders, sizeof(fallback_shaders), "%s/shaders",
             fallback_root);
    snprintf(fallback_vert, sizeof(fallback_vert), "%s/editor_color.vert",
             fallback_shaders);
    ASSERT_EQ(TEST_MKDIR(root), 0);
    ASSERT_EQ(TEST_MKDIR(shaders), 0);
    ASSERT_EQ(TEST_MKDIR(fallback_root), 0);
    ASSERT_EQ(TEST_MKDIR(fallback_shaders), 0);
    ASSERT_TRUE(write_text_file(vert, ""));
    ASSERT_TRUE(write_text_file(fallback_vert, fallback_data));
    ASSERT_TRUE(shader_env_set(root));
    ASSERT_TRUE(break_editor_shader_source_configure(
        &source, RHI_SHADER_VARIANT_GLSL));
    fallback_len = strlen(fallback_root);
    ASSERT_TRUE(fallback_len < sizeof(source.roots[1]));
    source.root_count = 2u;
    memcpy(source.roots[1], fallback_root, fallback_len + 1u);

    memset(&bytes, 0, sizeof(bytes));
    ASSERT_TRUE(break_editor_shader_source_read(
        &source, BREAK_EDITOR_SHADER_VERTEX, &bytes));
    ASSERT_STR_EQ(bytes.path, vert);
    ASSERT_EQ(bytes.size, 0u);
    ASSERT_NOT_NULL(bytes.data);
    ASSERT_EQ(bytes.data[0], '\0');
    break_editor_shader_source_destroy_bytes(&bytes);

    ASSERT_EQ(remove(vert), 0);
    memset(&bytes, 0, sizeof(bytes));
    ASSERT_TRUE(break_editor_shader_source_read(
        &source, BREAK_EDITOR_SHADER_VERTEX, &bytes));
    ASSERT_STR_EQ(bytes.path, fallback_vert);
    ASSERT_TRUE(strcmp(bytes.path, vert) != 0);
    ASSERT_TRUE(file_exists(bytes.path));
    ASSERT_EQ(bytes.size, strlen(fallback_data));
    ASSERT_STR_EQ(bytes.data, fallback_data);
    break_editor_shader_source_destroy_bytes(&bytes);
    remove(fallback_vert);
    TEST_RMDIR(fallback_shaders);
    TEST_RMDIR(fallback_root);
    TEST_RMDIR(shaders);
    TEST_RMDIR(root);
}

TEST(shader_source_empty_file_succeeds_and_missing_root_falls_back)
{
    EditorShaderEnv env;
    ASSERT_TRUE(shader_env_save(&env));
    shader_source_empty_fallback_body();
    shader_env_restore(&env);
}

static void shader_source_all_missing_body(void) {
    BreakEditorShaderSource source;
    BreakEditorShaderBytes bytes;
    char root[512];
    test_tmp(root, sizeof(root), "editor_shader_source_missing");
    ASSERT_EQ(TEST_MKDIR(root), 0);
    ASSERT_TRUE(shader_env_set(root));
    ASSERT_TRUE(break_editor_shader_source_configure(
        &source, RHI_SHADER_VARIANT_GLSL));
    snprintf(source.logical[BREAK_EDITOR_SHADER_VERTEX],
             sizeof(source.logical[BREAK_EDITOR_SHADER_VERTEX]),
             "shaders/break_editor_absent_%d.vert", (int)TEST_GETPID());
    memset(&bytes, 0, sizeof(bytes));
    ASSERT_FALSE(break_editor_shader_source_read(
        &source, BREAK_EDITOR_SHADER_VERTEX, &bytes));
    ASSERT_TRUE(bytes.data == NULL);
    ASSERT_EQ(bytes.size, 0u);
    ASSERT_EQ(bytes.path[0], '\0');
    break_editor_shader_source_destroy_bytes(&bytes);
    ASSERT_TRUE(bytes.data == NULL && bytes.size == 0u);
    TEST_RMDIR(root);
}

TEST(shader_source_all_missing_returns_no_partial_bytes)
{
    EditorShaderEnv env;
    ASSERT_TRUE(shader_env_save(&env));
    shader_source_all_missing_body();
    shader_env_restore(&env);
}

static void shader_source_overlong_root_body(void) {
    BreakEditorShaderSource source;
    char root[VFS_MAX_PATH + 32u];
    memset(root, 'x', VFS_MAX_PATH);
    root[VFS_MAX_PATH] = '\0';
    ASSERT_TRUE(shader_env_set(root));
    ASSERT_TRUE(break_editor_shader_source_configure(
        &source, RHI_SHADER_VARIANT_GLSL));
    ASSERT_EQ(source.root_count, 4u);
    ASSERT_EQ(source.skipped_roots, 1u);
    ASSERT_STR_EQ(source.roots[0], ".");
    ASSERT_STR_EQ(source.roots[1], "engine");
    ASSERT_STR_EQ(source.roots[2], "../engine");
    ASSERT_STR_EQ(source.roots[3], "../../engine");
}

TEST(shader_source_overlong_root_is_skipped_not_truncated)
{
    EditorShaderEnv env;
    ASSERT_TRUE(shader_env_save(&env));
    shader_source_overlong_root_body();
    shader_env_restore(&env);
}

/* ---------------- transactional viewport shader candidates ---------------- */

static bool viewport_gpu_state_equal(const BreakEditorViewport3DGpuState *a,
                                     const BreakEditorViewport3DGpuState *b) {
    return a->pipeline.index == b->pipeline.index &&
           a->pipeline.generation == b->pipeline.generation &&
           a->bindings == b->bindings && a->loc_mvp == b->loc_mvp &&
           a->loc_color == b->loc_color && a->vbo.index == b->vbo.index &&
           a->vbo.generation == b->vbo.generation;
}

static bool editor_fake_stats_equal(const EditorRhiFakeStats *a,
                                    const EditorRhiFakeStats *b) {
    return a->pipeline_creates == b->pipeline_creates &&
           a->pipeline_destroys == b->pipeline_destroys &&
           a->binding_destroys == b->binding_destroys &&
           a->buffer_creates == b->buffer_creates &&
           a->live_shaders == b->live_shaders &&
           a->live_pipelines == b->live_pipelines &&
           a->live_bindings == b->live_bindings &&
           a->live_buffers == b->live_buffers;
}

static void viewport_shader_candidate_body(void) {
    static const char good_frag[] = "fragment";
    static const struct {
        const char *vert, *frag;
        u32 pipeline_creates, pipeline_destroys, binding_destroys;
    } failures[] = {
        {"REV=2 COMPILE_FAIL", "fragment", 0u, 0u, 0u},
        {"REV=2 vertex", "REV=2 COMPILE_FAIL", 0u, 0u, 0u},
        {"REV=2 LINK_FAIL", "fragment", 0u, 0u, 0u},
        {"REV=2 BINDINGS_FAIL", "fragment", 1u, 1u, 0u},
        {"REV=2 NO_MVP", "fragment", 1u, 1u, 1u},
        {"REV=2 NO_COLOR", "fragment", 1u, 1u, 1u}
    };
    BreakEditorViewport3D *vp;
    BreakEditorViewport3DGpuState before, after;
    BreakEditorViewport3DStats viewport_stats;
    EditorRhiFakeStats before_stats, after_stats;
    char root[512], shaders[600], vert_path[700], frag_path[700];
    int device = 0, other_device = 0;
    usize i;
    test_tmp(root, sizeof(root), "editor_shader_candidate");
    snprintf(shaders, sizeof(shaders), "%s/shaders", root);
    snprintf(vert_path, sizeof(vert_path), "%s/editor_color.vert", shaders);
    snprintf(frag_path, sizeof(frag_path), "%s/editor_color.frag", shaders);
    ASSERT_EQ(TEST_MKDIR(root), 0);
    ASSERT_EQ(TEST_MKDIR(shaders), 0);
    ASSERT_TRUE(write_text_file(vert_path, "REV=1 vertex\n"));
    ASSERT_TRUE(write_text_file(frag_path, "fragment\n"));
    ASSERT_TRUE(shader_env_set(root));
    vp = break_editor_viewport3d_create();
    ASSERT_NOT_NULL(vp);
    ASSERT_TRUE(break_editor_viewport3d_prepare(vp, &device));
    break_editor_viewport3d_gpu_state_for_test(vp, &before);
    ASSERT_EQ(editor_rhi_fake_pipeline_revision(before.pipeline), 1u);
    ASSERT_TRUE(rhi_handle_valid(before.vbo));
    ASSERT_NOT_NULL(before.bindings);
    ASSERT_TRUE(before.loc_mvp >= 0 && before.loc_color >= 0);
    editor_rhi_fake_stats(&before_stats);
    ASSERT_EQ(before_stats.live_shaders, 0u);
    ASSERT_EQ(before_stats.live_pipelines, 1u);
    ASSERT_EQ(before_stats.live_bindings, 1u);
    ASSERT_EQ(before_stats.live_buffers, 1u);
    ASSERT_EQ(before_stats.buffer_creates, 1u);

    for (i = 0u; i < sizeof(failures) / sizeof(failures[0]); i++) {
        break_editor_viewport3d_gpu_state_for_test(vp, &before);
        editor_rhi_fake_stats(&before_stats);
        ASSERT_FALSE(break_editor_viewport3d_reload_shader_source(
            vp, failures[i].vert, strlen(failures[i].vert),
            failures[i].frag, strlen(failures[i].frag)));
        break_editor_viewport3d_gpu_state_for_test(vp, &after);
        ASSERT_TRUE(viewport_gpu_state_equal(&before, &after));
        ASSERT_EQ(editor_rhi_fake_pipeline_revision(after.pipeline), 1u);
        ASSERT_TRUE(break_editor_viewport3d_last_stats(vp, &viewport_stats));
        ASSERT_EQ(viewport_stats.init_state, BREAK_EDITOR_VIEWPORT3D_INIT_READY);
        editor_rhi_fake_stats(&after_stats);
        ASSERT_EQ(after_stats.live_shaders, 0u);
        ASSERT_EQ(after_stats.live_pipelines, before_stats.live_pipelines);
        ASSERT_EQ(after_stats.live_bindings, before_stats.live_bindings);
        ASSERT_EQ(after_stats.live_buffers, before_stats.live_buffers);
        ASSERT_EQ(after_stats.pipeline_creates,
                  before_stats.pipeline_creates + failures[i].pipeline_creates);
        ASSERT_EQ(after_stats.pipeline_destroys,
                  before_stats.pipeline_destroys + failures[i].pipeline_destroys);
        ASSERT_EQ(after_stats.binding_destroys,
                  before_stats.binding_destroys + failures[i].binding_destroys);
        ASSERT_EQ(after_stats.buffer_creates, before_stats.buffer_creates);
    }

    {
        static const char prefix[] = "REV=2 vertex";
        static const char suffix[] = "REV=9 COMPILE_FAIL";
        char source[64];
        size_t prefix_len = sizeof(prefix) - 1u;
        memset(source, 'x', sizeof(source));
        memcpy(source, prefix, prefix_len);
        memcpy(source + prefix_len, suffix, sizeof(suffix) - 1u);
        ASSERT_TRUE(break_editor_viewport3d_reload_shader_source(
            vp, source, prefix_len, good_frag, sizeof(good_frag) - 1u));
        break_editor_viewport3d_gpu_state_for_test(vp, &after);
        ASSERT_EQ(editor_rhi_fake_pipeline_revision(after.pipeline), 2u);
        editor_rhi_fake_stats(&after_stats);
        ASSERT_EQ(after_stats.live_shaders, 0u);
    }

    break_editor_viewport3d_gpu_state_for_test(vp, &before);
    editor_rhi_fake_stats(&before_stats);
    ASSERT_TRUE(break_editor_viewport3d_reload_shader_source(
        vp, "REV=2 vertex", strlen("REV=2 vertex"),
        good_frag, sizeof(good_frag) - 1u));
    break_editor_viewport3d_gpu_state_for_test(vp, &after);
    ASSERT_EQ(editor_rhi_fake_pipeline_revision(after.pipeline), 2u);
    ASSERT_TRUE(after.pipeline.index != before.pipeline.index ||
                after.pipeline.generation != before.pipeline.generation);
    ASSERT_EQ(after.vbo.index, before.vbo.index);
    ASSERT_EQ(after.vbo.generation, before.vbo.generation);
    editor_rhi_fake_stats(&after_stats);
    ASSERT_EQ(after_stats.live_shaders, 0u);
    ASSERT_EQ(after_stats.live_pipelines, before_stats.live_pipelines);
    ASSERT_EQ(after_stats.live_bindings, before_stats.live_bindings);
    ASSERT_EQ(after_stats.live_buffers, before_stats.live_buffers);
    ASSERT_EQ(after_stats.pipeline_creates, before_stats.pipeline_creates + 1u);
    ASSERT_EQ(after_stats.pipeline_destroys,
              before_stats.pipeline_destroys + 1u);
    ASSERT_EQ(after_stats.binding_destroys, before_stats.binding_destroys + 1u);
    ASSERT_EQ(after_stats.buffer_creates, before_stats.buffer_creates);

    ASSERT_TRUE(break_editor_viewport3d_reload_shader_source(
        vp, "REV=3 vertex", strlen("REV=3 vertex"),
        "REV=2 fragment", strlen("REV=2 fragment")));
    break_editor_viewport3d_gpu_state_for_test(vp, &after);
    ASSERT_EQ(editor_rhi_fake_pipeline_revision(after.pipeline), 3u);
    ASSERT_EQ(editor_rhi_fake_pipeline_stage_revision(after.pipeline, false), 3u);
    ASSERT_EQ(editor_rhi_fake_pipeline_stage_revision(after.pipeline, true), 2u);

    before = after;
    ASSERT_FALSE(break_editor_viewport3d_prepare(vp, &other_device));
    break_editor_viewport3d_gpu_state_for_test(vp, &after);
    ASSERT_TRUE(viewport_gpu_state_equal(&before, &after));
    break_editor_viewport3d_destroy(vp);
    editor_rhi_fake_stats(&after_stats);
    ASSERT_EQ(after_stats.live_shaders, 0u);
    ASSERT_EQ(after_stats.live_pipelines, 0u);
    ASSERT_EQ(after_stats.live_bindings, 0u);
    ASSERT_EQ(after_stats.live_buffers, 0u);
    remove(vert_path);
    remove(frag_path);
    TEST_RMDIR(shaders);
    TEST_RMDIR(root);
}

TEST(viewport_shader_candidate_failures_preserve_live_state)
{
    EditorShaderEnv env;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    viewport_shader_candidate_body();
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void viewport_shader_initial_recovery_body(void) {
    static const char good_frag[] = "fragment";
    BreakEditorViewport3D *vp;
    BreakEditorViewport3DGpuState state;
    BreakEditorViewport3DStats viewport_stats;
    EditorRhiFakeStats before_stats, after_stats;
    char root[512], shaders[600], vert_path[700], frag_path[700];
    int device = 0;
    test_tmp(root, sizeof(root), "editor_shader_initial_recovery");
    snprintf(shaders, sizeof(shaders), "%s/shaders", root);
    snprintf(vert_path, sizeof(vert_path), "%s/editor_color.vert", shaders);
    snprintf(frag_path, sizeof(frag_path), "%s/editor_color.frag", shaders);
    ASSERT_EQ(TEST_MKDIR(root), 0);
    ASSERT_EQ(TEST_MKDIR(shaders), 0);
    ASSERT_TRUE(write_text_file(vert_path, "COMPILE_FAIL"));
    ASSERT_TRUE(write_text_file(frag_path, "fragment\n"));
    ASSERT_TRUE(shader_env_set(root));
    vp = break_editor_viewport3d_create();
    ASSERT_NOT_NULL(vp);
    ASSERT_FALSE(break_editor_viewport3d_prepare(NULL, &device));
    ASSERT_FALSE(break_editor_viewport3d_prepare(vp, NULL));
    ASSERT_FALSE(break_editor_viewport3d_prepare(vp, &device));
    ASSERT_TRUE(break_editor_viewport3d_last_stats(vp, &viewport_stats));
    ASSERT_EQ(viewport_stats.init_state, BREAK_EDITOR_VIEWPORT3D_INIT_FAILED);
    break_editor_viewport3d_gpu_state_for_test(vp, &state);
    ASSERT_FALSE(rhi_handle_valid(state.pipeline));
    ASSERT_TRUE(state.bindings == NULL);
    ASSERT_FALSE(rhi_handle_valid(state.vbo));
    editor_rhi_fake_stats(&before_stats);
    ASSERT_EQ(before_stats.live_shaders, 0u);
    ASSERT_EQ(before_stats.live_pipelines, 0u);
    ASSERT_EQ(before_stats.live_bindings, 0u);
    ASSERT_EQ(before_stats.live_buffers, 0u);

    ASSERT_FALSE(break_editor_viewport3d_prepare(vp, &device));
    editor_rhi_fake_stats(&after_stats);
    ASSERT_TRUE(editor_fake_stats_equal(&before_stats, &after_stats));
    ASSERT_TRUE(break_editor_viewport3d_reload_shader_source(
        vp, "REV=3 vertex", strlen("REV=3 vertex"),
        good_frag, sizeof(good_frag) - 1u));
    break_editor_viewport3d_gpu_state_for_test(vp, &state);
    ASSERT_EQ(editor_rhi_fake_pipeline_revision(state.pipeline), 3u);
    ASSERT_TRUE(rhi_handle_valid(state.vbo));
    ASSERT_NOT_NULL(state.bindings);
    ASSERT_TRUE(state.loc_mvp >= 0 && state.loc_color >= 0);
    ASSERT_TRUE(break_editor_viewport3d_last_stats(vp, &viewport_stats));
    ASSERT_EQ(viewport_stats.init_state, BREAK_EDITOR_VIEWPORT3D_INIT_READY);
    editor_rhi_fake_stats(&before_stats);
    ASSERT_EQ(before_stats.pipeline_creates, 1u);
    ASSERT_EQ(before_stats.buffer_creates, 1u);
    ASSERT_EQ(before_stats.live_shaders, 0u);
    ASSERT_EQ(before_stats.live_pipelines, 1u);
    ASSERT_EQ(before_stats.live_bindings, 1u);
    ASSERT_EQ(before_stats.live_buffers, 1u);

    ASSERT_TRUE(break_editor_viewport3d_prepare(vp, &device));
    editor_rhi_fake_stats(&after_stats);
    ASSERT_TRUE(editor_fake_stats_equal(&before_stats, &after_stats));
    break_editor_viewport3d_destroy(vp);
    editor_rhi_fake_stats(&after_stats);
    ASSERT_EQ(after_stats.live_shaders, 0u);
    ASSERT_EQ(after_stats.live_pipelines, 0u);
    ASSERT_EQ(after_stats.live_bindings, 0u);
    ASSERT_EQ(after_stats.live_buffers, 0u);
    remove(vert_path);
    remove(frag_path);
    TEST_RMDIR(shaders);
    TEST_RMDIR(root);
}

TEST(viewport_shader_initial_failure_recovers_through_explicit_reload)
{
    EditorShaderEnv env;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    viewport_shader_initial_recovery_body();
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

/* ---------------- Phase 3 Task 3: assets / lua / profiler panels -------- */

/* Saves a scratch doc with `n` entities to `path` (BSCN + sidecar) so the
 * assets panel has a loadable .bscn fixture. */
static void save_fixture_scene(const char *path, u32 n) {
    BreakEditorDoc *doc = break_editor_doc_create();
    u32 i;
    ASSERT_NOT_NULL(doc);
    for (i = 0u; i < n; i++) {
        ASSERT_TRUE(break_editor_entity_id_valid(
            break_editor_doc_add_entity(doc, NULL)));
    }
    ASSERT_TRUE(break_editor_doc_save(doc, path));
    break_editor_doc_destroy(doc);
}

/* Iterates the realized (painted) rows of a list_view and returns the first
 * row whose button text equals `text` (rows are direct children of the
 * list — my_list_view.c my_widget_add_child(self, row)). */
static void img_shell_write(void *context, void *data, int size) {
    if (size > 0) {
        (void)fwrite(data, 1u, (size_t)size, (FILE *)context);
    }
}

static my_widget_t *list_row_by_text(my_widget_t *list, const char *text) {
    usize i, n;
    if (list == NULL || text == NULL) {
        return NULL;
    }
    n = my_widget_child_count(list);
    for (i = 0u; i < n; i++) {
        my_widget_t *row = my_widget_get_child(list, i);
        const char *t;
        if (row == NULL) {
            continue;
        }
        t = ((const my_button_t *)row)->text;
        if (t != NULL && strcmp(t, text) == 0) {
            return row;
        }
    }
    return NULL;
}

/* Emits a raw key_down on a widget's emitter (the path the myui dispatcher
 * takes for keys the widget itself did not consume — my_edit returns
 * MY_RET_FAIL for Up/Down, so they reach the panel's "key_down" handler). */
static void emit_key_down(my_widget_t *w, u32 key) {
    my_event_t ev = my_event_init(MY_EVENT_KEY_DOWN);
    ASSERT_NOT_NULL(w);
    ev.u.key.key = key;
    ev.u.key.modifiers = 0u;
    ASSERT_EQ(my_emitter_emit(w->emitter, "key_down", &ev), MY_RET_OK);
}

TEST(assets_panel_lists_fixture_root)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char dir[512];
    char sub[600];
    char f1[700];
    char f2[700];
    my_widget_t *list;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_list");
    TEST_MKDIR(dir);
    snprintf(sub, sizeof(sub), "%s/sub", dir);
    TEST_MKDIR(sub);
    snprintf(f1, sizeof(f1), "%s/a.txt", dir);
    snprintf(f2, sizeof(f2), "%s/b.txt", dir);
    ASSERT_TRUE(write_text_file(f1, "a"));
    ASSERT_TRUE(write_text_file(f2, "b"));
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    /* rows: the always-present ".." + sub/ + a.txt + b.txt (the model sorts
     * directories first, then byte-wise) */
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 4u);
    ASSERT_TRUE(strstr(break_editor_shell_assets_path_text(shell), "assets:") !=
                NULL);
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    ASSERT_NOT_NULL(list_row_by_text(list, ".."));
    ASSERT_NOT_NULL(list_row_by_text(list, "sub/"));
    ASSERT_NOT_NULL(list_row_by_text(list, "a.txt"));
    ASSERT_NOT_NULL(list_row_by_text(list, "b.txt"));
    break_editor_shell_destroy(shell);
    remove(f1);
    remove(f2);
    TEST_RMDIR(sub);
    TEST_RMDIR(dir);
}

/* Image rows open the preview (texture hot reload, 2026-10-28); .bscn rows
 * still load scenes and other files still log "not loadable". */
TEST(assets_panel_image_row_opens_the_preview)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char dir[512];
    char png[700];
    char txt[700];
    my_widget_t *list;
    my_widget_t *row;
    BreakEditorImagePreviewStats st;
    int i;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_image");
    TEST_MKDIR(dir);
    snprintf(png, sizeof(png), "%s/pic.png", dir);
    snprintf(txt, sizeof(txt), "%s/note.txt", dir);
    {
        static u8 px[6 * 4 * 4];
        FILE *f;
        memset(px, 0x7f, sizeof(px));
        f = fopen(png, "wb");
        ASSERT_NOT_NULL(f);
        ASSERT_TRUE(stbi_write_png_to_func(img_shell_write, f, 6, 4, 4, px, 24) != 0);
        fclose(f);
    }
    ASSERT_TRUE(write_text_file(txt, "n"));
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    ASSERT_NOT_NULL(find(shell, "editor-assets-preview"));
    ASSERT_TRUE(break_editor_shell_image_preview_stats(shell, &st));
    ASSERT_FALSE(st.has_image);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    row = list_row_by_text(list, "pic.png");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    for (i = 0; i < 3000; i++) {
        ASSERT_TRUE(break_editor_shell_image_preview_stats(shell, &st));
        if (st.reloads == 1u) break;
        break_editor_shell_tick(shell);
        time_sleep_us(2000u);
    }
    ASSERT_EQ(st.reloads, 1u);
    ASSERT_EQ(st.width, 6u);
    ASSERT_EQ(st.height, 4u);
    /* a non-image, non-scene file leaves the preview alone */
    row = list_row_by_text(list, "note.txt");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_image_preview_stats(shell, &st));
    ASSERT_TRUE(st.has_image);
    ASSERT_EQ(st.width, 6u);
    break_editor_shell_destroy(shell);
    remove(png);
    remove(txt);
    TEST_RMDIR(dir);
}

static bool write_wav_file(const char *path, u32 rate, u32 channels,
                           const i16 *samples, u32 frames) {
    static u8 bytes[AUDIO_WAV_HEADER_SIZE + 4096u];
    usize size = 0u;
    const AudioWavInfo info = {rate, channels, frames};
    FILE *f;
    bool ok;
    if (audio_wav_encode_i16(&info, samples, bytes, sizeof(bytes), &size) != AUDIO_OK) {
        return false;
    }
    f = fopen(path, "wb");
    if (f == NULL) {
        return false;
    }
    ok = fwrite(bytes, 1u, size, f) == size;
    return fclose(f) == 0 && ok;
}

/* Audio page (design 2026-11-19-editor-audio-waveform): a .wav row opens the
 * file into the document's attachment, the page shows its format and a
 * min/max waveform that follows edits, undo and reset. */
TEST(audio_page_opens_wav_assets_and_follows_edits)
{
    static i16 pcm[2u * 400u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    char dir[512], wav[700], wav2[700], bad[700];
    my_widget_t *list, *row, *page;
    i16 lo, hi;
    u32 i, columns;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_audio");
    TEST_MKDIR(dir);
    snprintf(wav, sizeof(wav), "%s/tone.wav", dir);
    snprintf(wav2, sizeof(wav2), "%s/two.wav", dir);
    snprintf(bad, sizeof(bad), "%s/bad.wav", dir);
    /* stereo, 400 frames: left ramps 0..3990, right is -left */
    for (i = 0u; i < 400u; i++) {
        pcm[2u * i] = (i16)(i * 10u);
        pcm[2u * i + 1u] = (i16)-(i16)(i * 10u);
    }
    ASSERT_TRUE(write_wav_file(wav, 8000u, 2u, pcm, 400u));
    ASSERT_TRUE(write_wav_file(wav2, 8000u, 1u, pcm, 10u));
    ASSERT_TRUE(write_text_file(bad, "RIFF? not really"));
    break_editor_shell_tick(shell);
    shell_paint(shell);
    page = find(shell, "editor-audio-panel");
    ASSERT_NOT_NULL(page);
    ASSERT_NOT_NULL(find(shell, "editor-audio-info"));
    ASSERT_NOT_NULL(find(shell, "editor-audio-waveform"));
    ASSERT_FALSE(page->visible);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                  "No audio: click a .wav asset to open it");
    ASSERT_EQ(break_editor_shell_audio_column_count(shell), 0u);

    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    /* a corrupt file attaches nothing */
    row = list_row_by_text(list, "bad.wav");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    ASSERT_FALSE(break_editor_doc_audio_attached(doc));
    ASSERT_TRUE(strstr(last_console_line(break_editor_shell_console_text(shell)),
                       "bad.wav") != NULL);
    ASSERT_EQ(break_editor_shell_active_tab(shell, 0u), 0u);

    row = list_row_by_text(list, "tone.wav");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    ASSERT_TRUE(break_editor_doc_audio_attached(doc));
    ASSERT_EQ(break_editor_doc_audio_frames(doc), 400u);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "audio opened: tone.wav\n");
    ASSERT_EQ(break_editor_shell_active_tab(shell, 0u), 4u);
    shell_paint(shell);
    ASSERT_TRUE(page->visible);
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell), "8000 Hz, 2 ch, 0.050 s");
    columns = break_editor_shell_audio_column_count(shell);
    ASSERT_TRUE(columns > 0u && columns <= 400u);
    {
        /* the page draws one lane per channel, so a column reports that
         * channel's min/max, not the two merged */
        i16 emin[BREAK_EDITOR_AUDIO_WAVEFORM_MAX_COLUMNS];
        i16 emax[BREAK_EDITOR_AUDIO_WAVEFORM_MAX_COLUMNS];
        ASSERT_EQ(break_editor_shell_audio_lane_count(shell), 2u);
        ASSERT_TRUE(break_editor_doc_audio_waveform_channel(doc, 0u, 0u, 400u, columns,
                                                            emin, emax));
        for (i = 0u; i < columns; i++) {
            i16 rlo = 0, rhi = 0;
            ASSERT_TRUE(break_editor_shell_audio_column(shell, i, &lo, &hi));
            ASSERT_EQ(lo, emin[i]);
            ASSERT_EQ(hi, emax[i]);
            /* the right channel is the left one negated */
            ASSERT_TRUE(break_editor_shell_audio_lane_column(shell, 1u, i, &rlo, &rhi));
            ASSERT_EQ(rhi, (i16)-lo);
            ASSERT_EQ(rlo, (i16)-hi);
        }
    }
    ASSERT_FALSE(break_editor_shell_audio_column(shell, columns, &lo, &hi));
    ASSERT_TRUE(break_editor_shell_audio_column(shell, columns - 1u, &lo, &hi));
    ASSERT_EQ(hi, 3990);

    /* an undoable edit shows up on the next tick; undo restores it */
    ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 100u));
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell), "8000 Hz, 2 ch, 0.013 s");
    columns = break_editor_shell_audio_column_count(shell);
    ASSERT_TRUE(columns > 0u && columns <= 100u);
    ASSERT_TRUE(break_editor_shell_audio_column(shell, columns - 1u, &lo, &hi));
    ASSERT_EQ(hi, 990);
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell), "8000 Hz, 2 ch, 0.050 s");
    columns = break_editor_shell_audio_column_count(shell);
    ASSERT_TRUE(break_editor_shell_audio_column(shell, columns - 1u, &lo, &hi));
    ASSERT_EQ(hi, 3990);

    /* a second file is refused while one is attached */
    row = list_row_by_text(list, "two.wav");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    ASSERT_EQ(break_editor_doc_audio_frames(doc), 400u);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "audio already open, not opening two.wav\n");

    /* the page follows the language */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                  "8000 Hz\xEF\xBC\x8C" "2 \xE5\xA3\xB0\xE9\x81\x93\xEF\xBC\x8C"
                  "0.050 \xE7\xA7\x92"); /* 8000 Hz，2 声道，0.050 秒 */
    /* reset detaches: back to the empty text */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                  "\xE6\xB2\xA1\xE6\x9C\x89\xE9\x9F\xB3\xE9\xA2\x91\xEF\xBC\x9A"
                  "\xE7\x82\xB9\xE5\x87\xBB .wav \xE8\xB5\x84\xE6\xBA\x90"
                  "\xE6\x89\x93\xE5\xBC\x80"); /* 没有音频：点击 .wav 资源打开 */
    ASSERT_EQ(break_editor_shell_audio_column_count(shell), 0u);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                  "No audio: click a .wav asset to open it");
    break_editor_shell_destroy(shell);
    remove(wav);
    remove(wav2);
    remove(bad);
    TEST_RMDIR(dir);
}

/* One waveform column per pixel when the clip has more frames than the
 * widget is wide, re-computed when the width changes; opening a WAV keeps a
 * clean document clean. */
TEST(audio_page_uses_one_column_per_pixel_and_follows_the_width)
{
    static i16 pcm[2000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave, *list, *row;
    my_rect_t rect;
    char dir[512], wav[700];
    i16 lo, hi;
    u32 i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    for (i = 0u; i < 2000u; i++) {
        pcm[i] = (i16)((i % 2u) ? 1000 : -1000);
    }
    test_tmp(dir, sizeof(dir), "editor_shell_audio_width");
    TEST_MKDIR(dir);
    snprintf(wav, sizeof(wav), "%s/long.wav", dir);
    ASSERT_TRUE(write_wav_file(wav, 8000u, 1u, pcm, 2000u));
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    list = find(shell, "editor-assets-list");
    row = list_row_by_text(list, "long.wav");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    ASSERT_TRUE(break_editor_doc_audio_attached(doc));
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    wave = find(shell, "editor-audio-waveform");
    ASSERT_NOT_NULL(wave);
    ASSERT_TRUE(wave->rect.w > 0 && wave->rect.w < 2000);
    ASSERT_EQ(break_editor_shell_audio_column_count(shell), (u32)wave->rect.w);
    /* every column spans at least two frames: both signs show */
    ASSERT_TRUE(break_editor_shell_audio_column(shell, 0u, &lo, &hi));
    ASSERT_EQ(lo, -1000);
    ASSERT_EQ(hi, 1000);
    rect = wave->rect;
    rect.w = 37;
    ASSERT_EQ(my_widget_set_rect(wave, &rect), MY_RET_OK);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_column_count(shell), 37u);
    /* the light theme paints too (centre line follows the theme) */
    ASSERT_TRUE(break_editor_shell_set_theme(shell, true));
    shell_paint(shell);
    ASSERT_TRUE(break_editor_shell_set_theme(shell, false));
    break_editor_shell_destroy(shell);
    remove(wav);
    TEST_RMDIR(dir);
}

/* Fake preview sink: accepts at most `chunk` frames per write into a
 * recording buffer and plays (drains) only when told to. */
typedef struct {
    bool refuse_open;
    bool is_open;
    u32 opens, closes;
    u32 rate, channels;
    u32 chunk;
    u32 written;  /* frames recorded since the last open */
    u32 played;   /* frames drained so far */
    u32 tail;     /* frames reported by tail_frames */
    i16 data[2u * 4096u];
} FakeAudioSink;

static bool fake_sink_open(void *user, u32 rate, u32 channels) {
    FakeAudioSink *f = (FakeAudioSink *)user;
    if (f->refuse_open) return false;
    f->opens++;
    f->is_open = true;
    f->rate = rate;
    f->channels = channels;
    f->written = 0u;
    f->played = 0u;
    return true;
}

static bool fake_sink_write(void *user, const i16 *samples, u32 frames, u32 *out) {
    FakeAudioSink *f = (FakeAudioSink *)user;
    u32 n = frames < f->chunk ? frames : f->chunk;
    if (!f->is_open) return false;
    if ((f->written + n) * f->channels > sizeof(f->data) / sizeof(f->data[0])) {
        n = (u32)(sizeof(f->data) / sizeof(f->data[0])) / f->channels - f->written;
    }
    memcpy(f->data + (usize)f->written * f->channels, samples,
           (usize)n * f->channels * sizeof(i16));
    f->written += n;
    *out = n;
    return true;
}

static bool fake_sink_queued(void *user, u32 *out) {
    FakeAudioSink *f = (FakeAudioSink *)user;
    if (!f->is_open) return false;
    *out = f->written - f->played;
    return true;
}

static void fake_sink_close(void *user) {
    FakeAudioSink *f = (FakeAudioSink *)user;
    f->closes++;
    f->is_open = false;
}

static u32 fake_sink_tail(void *user) { return ((FakeAudioSink *)user)->tail; }

static const BreakEditorAudioSink k_fake_sink = {fake_sink_open, fake_sink_write,
                                                 fake_sink_queued, fake_sink_close, NULL};
static const BreakEditorAudioSink k_fake_tail_sink = {fake_sink_open, fake_sink_write,
                                                      fake_sink_queued, fake_sink_close,
                                                      fake_sink_tail};

/* Preview playback (design 2026-11-19-editor-audio-preview). */
TEST(audio_page_plays_the_attachment_through_the_sink)
{
    static i16 pcm[2u * 1000u];
    static FakeAudioSink fake;
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *play;
    u32 i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    memset(&fake, 0, sizeof(fake));
    fake.chunk = 300u;
    for (i = 0u; i < 2000u; i++) {
        pcm[i] = (i16)(i * 7u - 5000);
    }
    play = find(shell, "editor-audio-play");
    ASSERT_NOT_NULL(play);
    ASSERT_STR_EQ(((const my_button_t *)play)->text, "Play");
    /* no attachment and no sink: nothing starts */
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "no audio output\n");
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 2u, pcm, 1000u));
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));

    break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
    /* a sink that refuses to open */
    fake.refuse_open = true;
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "audio could not be played\n");
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    fake.refuse_open = false;

    /* the button starts it; the first chunk goes out at once */
    emit_click(play);
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.opens, 1u);
    ASSERT_EQ(fake.rate, 8000u);
    ASSERT_EQ(fake.channels, 2u);
    ASSERT_EQ(fake.written, 300u);
    ASSERT_STR_EQ(((const my_button_t *)play)->text, "Stop");
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                  "8000 Hz, 2 ch, 0.125 s | 0.000 / 0.125 s");
    /* pumps continue where the sink stopped accepting */
    break_editor_shell_tick(shell);
    break_editor_shell_tick(shell);
    break_editor_shell_tick(shell);
    ASSERT_EQ(fake.written, 1000u);
    ASSERT_EQ(memcmp(fake.data, pcm, sizeof(i16) * 2000u), 0);
    /* the position is what has been heard */
    fake.played = 400u;
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                  "8000 Hz, 2 ch, 0.125 s | 0.050 / 0.125 s");
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    /* written and drained: it stops by itself and closes once */
    fake.played = 1000u;
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.closes, 1u);
    ASSERT_STR_EQ(((const my_button_t *)play)->text, "Play");
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell), "8000 Hz, 2 ch, 0.125 s");
    break_editor_shell_tick(shell);
    ASSERT_EQ(fake.closes, 1u);

    /* the button stops it */
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.opens, 2u);
    emit_click(play);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.closes, 2u);

    /* an edit while playing stops it (the copy would be stale) */
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 500u));
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.closes, 3u);
    /* playing again uses the edited buffer */
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    for (i = 0u; i < 4u; i++) break_editor_shell_tick(shell);
    ASSERT_EQ(fake.written, 500u);

    /* the label follows the language */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_STR_EQ(((const my_button_t *)play)->text,
                  "\xE5\x81\x9C\xE6\xAD\xA2"); /* 停止 */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    /* removing the sink stops it */
    break_editor_shell_set_audio_sink(shell, NULL, NULL);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.closes, 4u);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    /* a sink with a tail: the clip is padded with silence, the position
     * never passes the clip and the queue down to the tail counts as done */
    break_editor_shell_set_audio_sink(shell, &k_fake_tail_sink, &fake);
    fake.tail = 4u;
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    for (i = 0u; i < 4u; i++) break_editor_shell_tick(shell);
    ASSERT_EQ(fake.written, 504u);
    for (i = 500u; i < 504u; i++) {
        ASSERT_EQ(fake.data[2u * i], 0);
        ASSERT_EQ(fake.data[2u * i + 1u], 0);
    }
    fake.played = 499u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    fake.played = 502u; /* 2 queued: inside the tail */
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    /* part of the tail written and already consumed: the position stops at
     * the clip length */
    fake.chunk = 502u;
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.written, 502u);
    fake.played = 502u;
    fake.chunk = 0u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                  "8000 Hz, 2 ch, 0.062 s | 0.062 / 0.062 s");
    fake.chunk = 300u;
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
    fake.tail = 0u;
    /* destroy while playing closes the sink */
    break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    break_editor_shell_destroy(shell);
    ASSERT_EQ(fake.closes, 7u);
    ASSERT_FALSE(fake.is_open);
}

static void pointer_click(BreakEditorShell *shell, my_widget_t *w);

/* True when a pending dirty rect of the shell's window overlaps `w`. */
static bool dirty_overlaps(BreakEditorShell *shell, my_widget_t *w) {
    my_window_t *win = break_editor_shell_window(shell);
    int32_t gx = 0, gy = 0;
    usize i;
    my_widget_local_to_global(w, &gx, &gy);
    for (i = 0u; i < win->dirty.count; i++) {
        const my_rect_t *r = &win->dirty.rects[i];
        if (r->x < gx + w->rect.w && gx < r->x + r->w && r->y < gy + w->rect.h &&
            gy < r->y + r->h) {
            return true;
        }
    }
    return false;
}

static void pointer_press(BreakEditorShell *shell, my_widget_t *w, u8 button) {
    my_window_t *win = break_editor_shell_window(shell);
    int32_t gx = 0, gy = 0;
    my_event_t ev;
    my_widget_local_to_global(w, &gx, &gy);
    ev = my_event_init(MY_EVENT_POINTER_DOWN);
    ev.u.pointer.x = gx + w->rect.w / 4;
    ev.u.pointer.y = gy + w->rect.h / 2;
    ev.u.pointer.button = button;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ev = my_event_init(MY_EVENT_POINTER_UP);
    ev.u.pointer.x = gx + w->rect.w / 4;
    ev.u.pointer.y = gy + w->rect.h / 2;
    ev.u.pointer.button = button;
    (void)my_event_dispatch(&win->dispatcher, &ev);
}

/* Seek (design 2026-11-19-editor-audio-seek): a click on the waveform picks
 * where playback is or starts. */
/* First sample of the attachment (Play from 0 writes it first). */
static i16 pcm_after_fade_first(BreakEditorDoc *doc) {
    return break_editor_doc_audio_samples(doc)[0];
}

TEST(audio_page_seeks_from_the_waveform)
{
    static i16 pcm[2000u];
    static FakeAudioSink fake;
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave;
    u32 i, cursor;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    memset(&fake, 0, sizeof(fake));
    fake.chunk = 4096u;
    for (i = 0u; i < 2000u; i++) pcm[i] = (i16)i;
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 2000u));
    break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    wave = find(shell, "editor-audio-waveform");
    ASSERT_NOT_NULL(wave);
    ASSERT_TRUE(wave->rect.w > 4);
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 0u);

    /* stopped: a click at the middle only moves the cursor */
    pointer_click(shell, wave);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    cursor = break_editor_shell_audio_cursor_frames(shell);
    ASSERT_TRUE(cursor >= 900u && cursor <= 1100u);
    ASSERT_EQ(fake.opens, 0u);
    /* other buttons are ignored */
    pointer_press(shell, wave, 2u);
    pointer_press(shell, wave, 3u);
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), cursor);
    /* Play starts there; the cursor line repaints as playback moves */
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    shell_paint(shell);
    my_dirty_rects_clear(&break_editor_shell_window(shell)->dirty);
    break_editor_shell_tick(shell);
    ASSERT_FALSE(dirty_overlaps(shell, wave));
    fake.played = 50u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(dirty_overlaps(shell, wave));
    shell_paint(shell);
    ASSERT_EQ(fake.written, 2000u - cursor);
    ASSERT_EQ(fake.data[0], (i16)cursor);
    fake.played = 100u;
    break_editor_shell_tick(shell);
    {
        char expect[96];
        snprintf(expect, sizeof(expect), "8000 Hz, 1 ch, 0.250 s | %.3f / 0.250 s",
                 (double)(cursor + 100u) / 8000.0);
        ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell), expect);
    }
    /* playing: a seek reopens the sink at the new frame */
    ASSERT_TRUE(break_editor_shell_audio_seek(shell, 1500u));
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.opens, 2u);
    ASSERT_EQ(fake.closes, 1u);
    ASSERT_EQ(fake.written, 500u);
    ASSERT_EQ(fake.data[0], (i16)1500);
    /* the end by itself resets the cursor and repaints the line away */
    shell_paint(shell);
    my_dirty_rects_clear(&break_editor_shell_window(shell)->dirty);
    fake.played = 500u;
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    ASSERT_TRUE(dirty_overlaps(shell, wave));
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 0u);
    /* past the end clamps to the last frame */
    ASSERT_FALSE(break_editor_shell_audio_seek(shell, 99999u));
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 1999u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.written, 1u);
    ASSERT_EQ(fake.data[0], (i16)1999);
    break_editor_shell_audio_play(shell); /* stop */
    /* Stop keeps the cursor; an edit resets it */
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 1999u);
    ASSERT_TRUE(break_editor_doc_audio_fade(doc, 1.0, 0.0));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 0u);
    /* an edit followed at once by Play (no tick in between) still resets */
    ASSERT_FALSE(break_editor_shell_audio_seek(shell, 1200u));
    ASSERT_TRUE(break_editor_doc_audio_fade(doc, 2.0, 0.0));
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.data[0], pcm_after_fade_first(doc));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    /* an edit then a seek while playing (no tick in between): the stale
     * copy stops and the seek does not restart it */
    ASSERT_TRUE(break_editor_doc_audio_fade(doc, 3.0, 0.0));
    ASSERT_FALSE(break_editor_shell_audio_seek(shell, 5u));
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 5u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.data[0], break_editor_doc_audio_samples(doc)[5]);
    /* a seek whose restart fails stops and says so */
    fake.refuse_open = true;
    ASSERT_FALSE(break_editor_shell_audio_seek(shell, 10u));
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "audio could not be played\n");
    fake.refuse_open = false;
    /* no attachment: a seek does nothing */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_seek(shell, 10u));
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 0u);
    pointer_click(shell, wave);
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 0u);
    shell_paint(shell);
    break_editor_shell_destroy(shell);
}

static void pointer_press_at(BreakEditorShell *shell, my_widget_t *w, int32_t lx, u8 mods) {
    my_window_t *win = break_editor_shell_window(shell);
    int32_t gx = 0, gy = 0;
    my_event_t ev;
    my_widget_local_to_global(w, &gx, &gy);
    ev = my_event_init(MY_EVENT_POINTER_DOWN);
    ev.u.pointer.x = gx + lx;
    ev.u.pointer.y = gy + w->rect.h / 2;
    ev.u.pointer.button = 1u;
    ev.u.pointer.modifiers = mods;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ev = my_event_init(MY_EVENT_POINTER_UP);
    ev.u.pointer.x = gx + lx;
    ev.u.pointer.y = gy + w->rect.h / 2;
    ev.u.pointer.button = 1u;
    ev.u.pointer.modifiers = mods;
    (void)my_event_dispatch(&win->dispatcher, &ev);
}

/* Selection (design 2026-11-19-editor-audio-selection). */
TEST(audio_page_selects_and_trims_or_cuts)
{
    static i16 pcm[1000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave, *trim, *cut;
    u32 b = 0u, e = 0u, i, cursor;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    for (i = 0u; i < 1000u; i++) pcm[i] = (i16)i;
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 1000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    wave = find(shell, "editor-audio-waveform");
    trim = find(shell, "editor-audio-trim");
    cut = find(shell, "editor-audio-cut");
    ASSERT_TRUE(wave && trim && cut);
    ASSERT_STR_EQ(((const my_button_t *)trim)->text, "Trim");
    ASSERT_STR_EQ(((const my_button_t *)cut)->text, "Cut");
    ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b, &e));
    /* no selection: the buttons log and change nothing */
    emit_click(trim);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "select a range first (Shift+click)\n");
    ASSERT_EQ(break_editor_doc_audio_frames(doc), 1000u);
    ASSERT_FALSE(break_editor_shell_audio_cut(shell));

    /* click at 1/4, Shift+click at 3/4: the range between, both included */
    pointer_press_at(shell, wave, wave->rect.w / 4, 0u);
    cursor = break_editor_shell_audio_cursor_frames(shell);
    pointer_press_at(shell, wave, (wave->rect.w * 3) / 4, MY_KEYMOD_SHIFT);
    ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_EQ(b, cursor);
    ASSERT_TRUE(e > 700u && e <= 760u);
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), cursor);
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 0u, 600u));
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                  "8000 Hz, 1 ch, 0.125 s | sel 0.000 - 0.075 s");
    shell_paint(shell);
    /* a plain click clears it */
    pointer_press_at(shell, wave, 3, 0u);
    ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b, &e));
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell), "8000 Hz, 1 ch, 0.125 s");
    /* Shift+click before the cursor selects backwards; the pressed frame and
     * the cursor frame are both included */
    ASSERT_FALSE(break_editor_shell_audio_seek(shell, 600u));
    pointer_press_at(shell, wave, 0, MY_KEYMOD_SHIFT);
    ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 601u);

    /* Trim keeps exactly the selection; Undo restores */
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 100u, 300u));
    emit_click(trim);
    ASSERT_EQ(break_editor_doc_audio_frames(doc), 200u);
    ASSERT_EQ(break_editor_doc_audio_samples(doc)[0], 100);
    ASSERT_EQ(break_editor_doc_audio_samples(doc)[199], 299);
    ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 0u);
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_editor_doc_audio_frames(doc), 1000u);
    /* Cut removes it */
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 100u, 300u));
    emit_click(cut);
    ASSERT_EQ(break_editor_doc_audio_frames(doc), 800u);
    ASSERT_EQ(break_editor_doc_audio_samples(doc)[99], 99);
    ASSERT_EQ(break_editor_doc_audio_samples(doc)[100], 300);
    ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_TRUE(break_editor_undo(doc));

    /* an edit that no tick has seen yet (undo in the same frame): the old
     * selection is gone, Trim refuses, a new selection survives the tick */
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 100u, 300u));
    emit_click(cut);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 10u, 20u));
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_FALSE(break_editor_shell_audio_trim(shell));
    ASSERT_EQ(break_editor_doc_audio_frames(doc), 1000u);
    ASSERT_TRUE(break_editor_redo(doc));
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 10u, 20u));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_EQ(b, 10u);
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    /* Trim of the whole clip changes nothing and is refused */
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 0u, 1000u));
    ASSERT_FALSE(break_editor_shell_audio_trim(shell));
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc)), 0u);
    /* Cut while the preview plays stops it */
    {
        static FakeAudioSink fake;
        memset(&fake, 0, sizeof(fake));
        fake.chunk = 4096u;
        break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
        ASSERT_TRUE(break_editor_shell_audio_play(shell));
        ASSERT_TRUE(break_editor_shell_audio_select(shell, 0u, 10u));
        ASSERT_TRUE(break_editor_shell_audio_cut(shell));
        ASSERT_FALSE(break_editor_shell_audio_playing(shell));
        ASSERT_EQ(fake.closes, 1u);
        ASSERT_EQ(break_editor_doc_audio_frames(doc), 990u);
        ASSERT_TRUE(break_editor_undo(doc));
        break_editor_shell_set_audio_sink(shell, NULL, NULL);
    }
    /* with a selection, Play plays only the selection and stops at its end;
     * the output's silent tail follows the range end, the cursor stays */
    {
        static FakeAudioSink fake;
        memset(&fake, 0, sizeof(fake));
        fake.chunk = 4096u;
        fake.tail = 8u;
        break_editor_shell_set_audio_sink(shell, &k_fake_tail_sink, &fake);
        ASSERT_FALSE(break_editor_shell_audio_seek(shell, 600u));
        ASSERT_TRUE(break_editor_shell_audio_select(shell, 100u, 300u));
        ASSERT_TRUE(break_editor_shell_audio_play(shell));
        ASSERT_EQ(fake.written, 208u);
        ASSERT_EQ(fake.data[0], 100);
        ASSERT_EQ(fake.data[199], 299);
        for (i = 200u; i < 208u; i++) ASSERT_EQ(fake.data[i], 0);
        fake.played = 50u;
        break_editor_shell_tick(shell);
        ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell),
                      "8000 Hz, 1 ch, 0.125 s | 0.019 / 0.037 s");
        /* a seek inside the range keeps playing to the range end */
        ASSERT_TRUE(break_editor_shell_audio_seek(shell, 150u));
        ASSERT_EQ(fake.written, 158u);
        ASSERT_EQ(fake.data[0], 150);
        fake.played = 158u;
        break_editor_shell_tick(shell);
        ASSERT_FALSE(break_editor_shell_audio_playing(shell));
        ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), 150u);
        /* the selection stays; playing again plays it again */
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
        ASSERT_TRUE(break_editor_shell_audio_play(shell));
        ASSERT_EQ(fake.opens, 3u);
        ASSERT_EQ(fake.written, 208u);
        ASSERT_EQ(fake.data[0], 100);
        /* a seek outside the range plays from there to the clip end */
        ASSERT_TRUE(break_editor_shell_audio_seek(shell, 900u));
        ASSERT_EQ(fake.written, 108u);
        ASSERT_EQ(fake.data[0], 900);
        ASSERT_FALSE(break_editor_shell_audio_play(shell)); /* stop */
        break_editor_shell_set_audio_sink(shell, NULL, NULL);
    }
    /* clamped; an empty or out-of-clip range selects nothing */
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 900u, 5000u));
    ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_EQ(e, 1000u);
    ASSERT_FALSE(break_editor_shell_audio_select(shell, 1000u, 2000u));
    ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_FALSE(break_editor_shell_audio_select(shell, 50u, 50u));
    /* an edit from elsewhere clears it */
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 10u, 20u));
    ASSERT_TRUE(break_editor_doc_audio_normalize(doc, -3.0));
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b, &e));
    /* labels follow the language */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_STR_EQ(((const my_button_t *)trim)->text, "\xE8\xA3\x81\xE5\x89\xAA"); /* 裁剪 */
    ASSERT_STR_EQ(((const my_button_t *)cut)->text, "\xE5\x89\xAA\xE5\x88\x87");  /* 剪切 */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    break_editor_shell_destroy(shell);
}

/* Zoom and scroll (design 2026-11-19-editor-audio-zoom). */
TEST(audio_page_zooms_and_scrolls_the_view)
{
    static i16 pcm[4000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave, *zin, *zout, *left, *right;
    u32 b = 0u, e = 0u, i, n, w;
    i16 lo = 0, hi = 0;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i < 2000u ? 0 : 20000);
    ASSERT_FALSE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    wave = find(shell, "editor-audio-waveform");
    zin = find(shell, "editor-audio-zoom-in");
    zout = find(shell, "editor-audio-zoom-out");
    left = find(shell, "editor-audio-scroll-left");
    right = find(shell, "editor-audio-scroll-right");
    ASSERT_TRUE(wave && zin && zout && left && right);
    w = (u32)wave->rect.w;
    /* the default view is the whole clip */
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 4000u);
    /* zoom out at the full view changes nothing */
    ASSERT_FALSE(break_editor_shell_audio_zoom(shell, false));
    /* zoom in halves the view around its centre: [1000, 3000) */
    emit_click(zin);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 1000u);
    ASSERT_EQ(e, 3000u);
    break_editor_shell_tick(shell);
    /* the columns now come from the view: the first half is silent */
    n = break_editor_shell_audio_column_count(shell);
    ASSERT_TRUE(n > 0u);
    ASSERT_TRUE(break_editor_shell_audio_column(shell, 0u, &lo, &hi));
    ASSERT_EQ(hi, 0);
    ASSERT_TRUE(break_editor_shell_audio_column(shell, n - 1u, &lo, &hi));
    ASSERT_EQ(hi, 20000);
    /* scrolling moves by a quarter of the view and stops at the ends */
    emit_click(right);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 1500u);
    ASSERT_EQ(e, 3500u);
    emit_click(right);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 2000u);
    ASSERT_EQ(e, 4000u);
    ASSERT_FALSE(break_editor_shell_audio_scroll(shell, true));
    /* a click maps through a scrolled view: the middle of [2000, 4000) */
    pointer_press_at(shell, wave, (int32_t)(w / 2u), 0u);
    ASSERT_TRUE(break_editor_shell_audio_cursor_frames(shell) >= 2950u);
    ASSERT_TRUE(break_editor_shell_audio_cursor_frames(shell) <= 3050u);
    /* the ruler starts at the first round time inside the view, at x >= 0 */
    {
        u32 frame = 0u;
        const char *label = NULL;
        i32 x = -1;
        ASSERT_TRUE(break_editor_shell_audio_tick(shell, 0u, &frame, &x, &label));
        ASSERT_TRUE(frame >= 2000u);
        ASSERT_TRUE(x >= 0 && x < (i32)w);
    }
    for (i = 0u; i < 8u; i++) (void)break_editor_shell_audio_scroll(shell, false);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 2000u);
    /* a click maps through the view */
    pointer_press_at(shell, wave, (int32_t)(w / 2u), 0u);
    ASSERT_TRUE(break_editor_shell_audio_cursor_frames(shell) >= 950u);
    ASSERT_TRUE(break_editor_shell_audio_cursor_frames(shell) <= 1050u);
    /* the ruler ticks follow the view: finer than at the full clip */
    {
        u32 frame = 0u;
        const char *label = NULL;
        i32 x = 0;
        ASSERT_TRUE(break_editor_shell_audio_tick(shell, 1u, &frame, &x, &label));
        ASSERT_TRUE(frame <= 800u); /* 100 ms or less over a 0.25 s view */
    }
    /* zoom in to the floor, then out all the way */
    for (i = 0u; i < 12u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 16u);
    ASSERT_FALSE(break_editor_shell_audio_zoom(shell, true));
    for (i = 0u; i < 12u; i++) (void)break_editor_shell_audio_zoom(shell, false);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 4000u);
    /* an attachment change resets the view */
    ASSERT_TRUE(break_editor_shell_audio_zoom(shell, true));
    ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 1000u));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 1000u);
    shell_paint(shell);
    break_editor_shell_destroy(shell);
}

static void wheel_at(BreakEditorShell *shell, my_widget_t *w, int32_t lx, int32_t delta,
                     u8 mods) {
    my_window_t *win = break_editor_shell_window(shell);
    int32_t gx = 0, gy = 0;
    my_event_t ev = my_event_init(MY_EVENT_POINTER_WHEEL);
    my_widget_local_to_global(w, &gx, &gy);
    ev.u.pointer.x = gx + lx;
    ev.u.pointer.y = gy + w->rect.h / 2;
    ev.u.pointer.delta = delta;
    ev.u.pointer.modifiers = mods;
    (void)my_event_dispatch(&win->dispatcher, &ev);
}

/* Wheel zoom and scroll (design 2026-11-19-editor-audio-wheel). */
TEST(audio_page_zooms_with_the_wheel_around_the_pointer)
{
    static i16 pcm[4000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave;
    u32 b = 0u, e = 0u, i, w;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i % 100u);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    wave = find(shell, "editor-audio-waveform");
    ASSERT_NOT_NULL(wave);
    w = (u32)wave->rect.w;
    wheel_at(shell, wave, (int32_t)(w / 4u), 1, 0u); /* no attachment: no-op */
    ASSERT_FALSE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    /* a wheel up over the left quarter halves the view and keeps frame 1000
     * (the quarter point of [0, 4000)) at the same quarter of the view */
    wheel_at(shell, wave, (int32_t)(w / 4u), 1, 0u);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 2000u);
    ASSERT_TRUE(b <= 500u + 2u && b + 2u >= 500u); /* 1000 - 2000/4 */
    /* a wheel down returns to the whole clip */
    wheel_at(shell, wave, (int32_t)(w / 4u), -1, 0u);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 4000u);
    /* Shift+wheel scrolls instead: down moves forward, up moves back */
    for (i = 0u; i < 2u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 1000u);
    {
        const u32 was = b;
        wheel_at(shell, wave, (int32_t)(w / 2u), -1, MY_KEYMOD_SHIFT);
        ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
        ASSERT_EQ(b, was + 250u);
        ASSERT_EQ(e - b, 1000u);
        wheel_at(shell, wave, (int32_t)(w / 2u), 1, MY_KEYMOD_SHIFT);
        ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
        ASSERT_EQ(b, was);
    }
    /* scrolling back stops at frame 0, and a full view does not scroll */
    for (i = 0u; i < 20u; i++) wheel_at(shell, wave, 0, 1, MY_KEYMOD_SHIFT);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 1000u);
    for (i = 0u; i < 4u; i++) (void)break_editor_shell_audio_zoom(shell, false);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 4000u);
    wheel_at(shell, wave, 0, -1, MY_KEYMOD_SHIFT);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    /* a zoom at the right edge keeps the frame there near the right edge */
    {
        const u32 anchor = (u32)((u64)(w - 1u) * 4000u / w);
        wheel_at(shell, wave, (int32_t)(w - 1u), 1, 0u);
        ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
        ASSERT_EQ(e - b, 2000u);
        ASSERT_TRUE(anchor >= b && anchor < e);
        ASSERT_TRUE(e - anchor <= 2000u / 100u); /* still in the last percent */
    }
    shell_paint(shell);
    break_editor_shell_destroy(shell);
}

static bool key_to_window(BreakEditorShell *shell, u32 key, u8 mods) {
    my_window_t *win = break_editor_shell_window(shell);
    my_event_t ev = my_event_init(MY_EVENT_KEY_DOWN);
    ev.u.key.key = key;
    ev.u.key.modifiers = mods;
    return my_event_dispatch(&win->dispatcher, &ev);
}

/* Counts rows of `w` carrying the accent colour at its horizontal middle. */
static u32 waveform_painted_rows(BreakEditorShell *shell, my_widget_t *w) {
    my_window_t *win = break_editor_shell_window(shell);
    my_lcd_t *lcd = my_pal_window_get_lcd(win->pal_window);
    const uint8_t *pixels = my_lcd_mem_get_buffer(lcd);
    uint32_t stride = my_lcd_mem_get_stride(lcd);
    const uint32_t accent = BREAK_EDITOR_THEME_ACCENT;
    int32_t gx = 0, gy = 0, y;
    u32 rows = 0u;
    my_widget_local_to_global(w, &gx, &gy);
    for (y = 0; y < w->rect.h; ++y) {
        const uint8_t *p = pixels + (uint32_t)(gy + y) * stride +
                           (uint32_t)(gx + w->rect.w / 2) * 4u;
        /* the LCD is BGRA; compare the three colour bytes */
        if (p[2] == (uint8_t)(accent >> 24) && p[1] == (uint8_t)(accent >> 16) &&
            p[0] == (uint8_t)(accent >> 8)) {
            rows++;
        }
    }
    return rows;
}

/* Per-lane amplitude zoom (design 2026-11-20-editor-audio-lane-gain). */
TEST(audio_page_scales_each_lane_independently)
{
    static i16 stereo[4000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    u32 i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    /* left near full scale, right 32x quieter */
    for (i = 0u; i < 2000u; i++) {
        stereo[i * 2u] = (i16)(i % 2u == 0u ? 16000 : -16000);
        stereo[i * 2u + 1u] = (i16)(i % 2u == 0u ? 500 : -500);
    }
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 2u, stereo, 2000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_lane_count(shell), 2u);
    /* both lanes start at 1x, and lane 0's factor is the page's */
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 0u), 1u);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 1u), 1u);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), 1u);
    /* one lane at a time, leaving the other alone */
    ASSERT_EQ(break_editor_shell_audio_set_lane_gain(shell, 1u, 8u), 8u);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 1u), 8u);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 0u), 1u);
    /* an out-of-range lane changes nothing */
    ASSERT_EQ(break_editor_shell_audio_set_lane_gain(shell, 2u, 16u), 0u);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 1u), 8u);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 2u), 0u);
    /* the info line names both factors when they differ */
    ASSERT_TRUE(strstr(break_editor_shell_audio_info_text(shell), "1x/8x") != NULL);
    /* the page-wide setter sets both, and then the suffix is a single one */
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 4u), 4u);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 0u), 4u);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 1u), 4u);
    ASSERT_TRUE(strstr(break_editor_shell_audio_info_text(shell), "| 4x") != NULL);
    ASSERT_TRUE(strstr(break_editor_shell_audio_info_text(shell), "4x/") == NULL);
    /* fitting one lane uses that lane's peak only */
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 1u), 1u);
    {
        u32 expect_left = 1u, expect_right = 1u;
        while (expect_left * 2u <= 32u && (expect_left * 2u) * 16000u <= 32768u) {
            expect_left *= 2u;
        }
        while (expect_right * 2u <= 32u && (expect_right * 2u) * 500u <= 32768u) {
            expect_right *= 2u;
        }
        ASSERT_TRUE(expect_right > expect_left);
        ASSERT_EQ(break_editor_shell_audio_fit_lane_gain(shell, 1u), expect_right);
        ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 0u), 1u); /* untouched */
        /* fitting the page fits each lane to its own peak */
        ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 1u), 1u);
        (void)break_editor_shell_audio_fit_gain(shell);
        ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 0u), expect_left);
        ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 1u), expect_right);
        ASSERT_EQ(break_editor_shell_audio_fit_lane_gain(shell, 5u), 0u);
    }
    /* lane 1's grid follows lane 1's factor: with lane 0 at 1x and lane 1
     * at 8x, the two lanes draw different level sets */
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 1u), 1u);
    ASSERT_EQ(break_editor_shell_audio_set_lane_gain(shell, 1u, 8u), 8u);
    shell_paint(shell);
    {
        const u32 m = break_editor_shell_audio_grid_count(shell);
        double lane0_min = 0.0, lane1_min = 0.0;
        u32 lane0 = 0u, lane1 = 0u;
        ASSERT_TRUE(m > 0u);
        for (i = 0u; i < m; i++) {
            double db = 0.0;
            i32 y = 0;
            const u32 lane = break_editor_shell_audio_grid_lane(shell, i);
            ASSERT_TRUE(break_editor_shell_audio_grid(shell, i, &db, &y));
            ASSERT_TRUE(lane < 2u);
            if (lane == 0u) {
                if (db < lane0_min) lane0_min = db;
                lane0++;
            } else {
                if (db < lane1_min) lane1_min = db;
                lane1++;
            }
        }
        ASSERT_TRUE(lane0 > 0u && lane1 > 0u);
        /* 8x pushes the loud levels off lane 1, leaving only quieter ones */
        ASSERT_TRUE(lane1_min < lane0_min);
    }
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 1u), 1u);
    /* an attachment change puts both back to 1 */
    ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 1000u));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 0u), 1u);
    ASSERT_EQ(break_editor_shell_audio_lane_gain(shell, 1u), 1u);
    shell_paint(shell);
    break_editor_shell_destroy(shell);
}

/* True-peak dynamic limiting (design 2026-11-20-editor-audio-tp-dynamic). */
TEST(audio_page_limits_the_true_peak_dynamically)
{
    static i16 pcm[24000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *button;
    u32 i;
    double before;
    const double two_pi = 2.0 * 3.14159265358979323846;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    /* quiet, with a burst whose intersample peaks exceed -1 dBTP while its
     * samples stay under -1 dBFS */
    for (i = 0u; i < 24000u; i++) {
        if (i >= 12000u && i < 12400u) {
            const double phase = two_pi * ((double)i / 4.0 + 0.125);
            pcm[i] = (i16)(sin(phase) * 29000.0);
        } else {
            pcm[i] = (i16)(i % 2u == 0u ? 3000 : -3000);
        }
    }
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 24000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    button = find(shell, "editor-audio-dyn-tp-limit");
    ASSERT_NOT_NULL(button);
    ASSERT_STR_EQ(((const my_button_t *)button)->text, "Limit TP");
    before = break_editor_shell_audio_true_peak_db(shell);
    ASSERT_TRUE(before > -1.0);
    /* the button brings it under the ceiling and keeps the quiet part */
    emit_click(button);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_true_peak_db(shell) <= -0.9);
    ASSERT_EQ(break_editor_doc_audio_samples(doc)[0] < 0
                  ? -break_editor_doc_audio_samples(doc)[0]
                  : break_editor_doc_audio_samples(doc)[0],
              3000);
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_true_peak_db(shell) > -1.0);
    /* a silent clip logs the edit-failed line */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    memset(pcm, 0, sizeof(pcm));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 24000u));
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_limit_dynamic_true_peak(shell, -1.0, 5.0, 50.0));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "audio edit failed\n");
    break_editor_shell_destroy(shell);
}

/* Look-ahead dynamic limiter (design
 * 2026-11-20-editor-audio-lookahead-limiter). */
TEST(audio_page_limits_dynamically_without_costing_the_quiet_part)
{
    static i16 pcm[24000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *button;
    u32 i;
    i16 dyn_quiet = 0;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    /* quiet with one loud burst, as in the core case */
    for (i = 0u; i < 24000u; i++) {
        const i16 amp = (i >= 12000u && i < 12200u) ? 32000 : 3000;
        pcm[i] = (i16)(i % 2u == 0u ? amp : -amp);
    }
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 24000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    button = find(shell, "editor-audio-dyn-limit");
    ASSERT_NOT_NULL(button);
    ASSERT_STR_EQ(((const my_button_t *)button)->text, "Limit");
    /* the button brings the burst under the ceiling */
    emit_click(button);
    break_editor_shell_tick(shell);
    {
        const i16 *now = break_editor_doc_audio_samples(doc);
        /* at the ceiling, not merely under it: -1 dBFS is 29204, so a
         * lower ceiling would leave the burst visibly quieter */
        for (i = 12000u; i < 12200u; i++) {
            const i32 magnitude = now[i] < 0 ? -(i32)now[i] : (i32)now[i];
            ASSERT_TRUE(magnitude <= 29300);
            ASSERT_TRUE(magnitude >= 29000);
        }
        dyn_quiet = now[0] < 0 ? (i16)-now[0] : now[0];
        ASSERT_EQ(dyn_quiet, 3000); /* the clip's start keeps its level */
    }
    /* the static peak normalize to the same ceiling costs that level */
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_normalize(shell));
    {
        const i16 *now = break_editor_doc_audio_samples(doc);
        const i32 static_quiet = now[0] < 0 ? -(i32)now[0] : (i32)now[0];
        ASSERT_TRUE(static_quiet < dyn_quiet - 100);
    }
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    /* a silent clip logs the edit-failed line */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    memset(pcm, 0, sizeof(pcm));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 24000u));
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_limit_dynamic(shell, -1.0, 5.0, 50.0));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "audio edit failed\n");
    break_editor_shell_destroy(shell);
}

/* True-peak ceiling (design 2026-11-20-editor-audio-tp-limit). */
TEST(audio_page_limits_the_true_peak)
{
    static i16 pcm[40000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *button;
    u32 i;
    double before, after;
    const double two_pi = 2.0 * 3.14159265358979323846;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    /* a hot sine with intersample peaks: above -1 dBTP */
    for (i = 0u; i < 40000u; i++) {
        const double phase = two_pi * ((double)i / 4.0 + 0.125);
        pcm[i] = (i16)(sin(phase) * 32000.0);
    }
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 40000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    button = find(shell, "editor-audio-tp-limit");
    ASSERT_NOT_NULL(button);
    ASSERT_STR_EQ(((const my_button_t *)button)->text, "-1 dBTP");
    before = break_editor_shell_audio_true_peak_db(shell);
    /* 32000 samples at +-45 degrees reconstruct past full scale, so the
     * figure is positive: that is the case the ceiling exists for */
    ASSERT_TRUE(before > -1.0);
    /* the button brings it under the ceiling, as one undoable edit */
    emit_click(button);
    break_editor_shell_tick(shell);
    after = break_editor_shell_audio_true_peak_db(shell);
    ASSERT_TRUE(after <= -0.9 && after > -1.3);
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_true_peak_db(shell) > -1.0);
    /* a silent clip logs the edit-failed line */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    memset(pcm, 0, sizeof(pcm));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 40000u));
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_limit_true_peak(shell, -1.0));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "audio edit failed\n");
    break_editor_shell_destroy(shell);
}

/* The loudness curve (design 2026-11-20-editor-audio-loudness-curve). */
TEST(audio_page_draws_the_loudness_curve)
{
    static i16 pcm[60000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave;
    u32 i, n;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    /* loud for the first half, quiet for the second */
    for (i = 0u; i < 60000u; i++) {
        const i16 amp = (i16)(i < 30000u ? 8000 : 250);
        pcm[i] = (i16)(i % 2u == 0u ? amp : -amp);
    }
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    wave = find(shell, "editor-audio-waveform");
    ASSERT_NOT_NULL(wave);
    ASSERT_EQ(break_editor_shell_audio_curve_count(shell), 0u); /* no attachment */
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 60000u));
    break_editor_shell_tick(shell);
    shell_paint(shell);
    n = break_editor_shell_audio_curve_count(shell);
    ASSERT_TRUE(n > 4u);
    /* every point sits inside the waveform, and the curve falls with the
     * loudness (a lower level is a larger y) */
    {
        double first = 0.0, last = 0.0;
        i32 first_y = 0, last_y = 0;
        for (i = 0u; i < n; i++) {
            double lufs = 0.0;
            i32 x = -1, y = -1;
            ASSERT_TRUE(break_editor_shell_audio_curve(shell, i, &lufs, &x, &y));
            ASSERT_TRUE(lufs > BREAK_EDITOR_AUDIO_LUFS_FLOOR && lufs <= 0.0);
            ASSERT_TRUE(x >= 0 && x < wave->rect.w);
            ASSERT_TRUE(y >= 0 && y < wave->rect.h);
            if (i == 0u) {
                first = lufs;
                first_y = y;
            }
            last = lufs;
            last_y = y;
        }
        ASSERT_TRUE(first > last + 10.0);
        ASSERT_TRUE(last_y > first_y);
    }
    ASSERT_FALSE(break_editor_shell_audio_curve(shell, n, NULL, NULL, NULL));
    /* a silent passage leaves a gap rather than a line pinned to the
     * bottom: the clip below is loud then digitally silent, so the curve
     * has points only over the loud part */
    {
        u32 loud_only;
        for (i = 0u; i < 60000u; i++) {
            pcm[i] = (i16)(i >= 30000u ? 0 : (i % 2u == 0u ? 8000 : -8000));
        }
        ASSERT_TRUE(break_editor_doc_reset(doc));
        ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 60000u));
        break_editor_shell_tick(shell);
        shell_paint(shell);
        loud_only = break_editor_shell_audio_curve_count(shell);
        ASSERT_TRUE(loud_only > 0u);
        ASSERT_TRUE(loud_only < n); /* the silent half contributed nothing */
        for (i = 0u; i < loud_only; i++) {
            double lufs = 0.0;
            ASSERT_TRUE(break_editor_shell_audio_curve(shell, i, &lufs, NULL, NULL));
            ASSERT_TRUE(lufs > BREAK_EDITOR_AUDIO_LUFS_FLOOR);
        }
    }
    /* a 100 ms view is too short to measure: no curve */
    ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 800u));
    break_editor_shell_tick(shell);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_audio_curve_count(shell), 0u);
    break_editor_shell_destroy(shell);
}

/* Normalize to a loudness target (design
 * 2026-11-20-editor-audio-lufs-normalize). */
TEST(audio_page_normalizes_to_the_loudness_target)
{
    static i16 pcm[40000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *button;
    u32 i;
    double before, after;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    /* 5 s of a quiet square wave, far below the target */
    for (i = 0u; i < 40000u; i++) pcm[i] = (i16)(i % 2u == 0u ? 300 : -300);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 40000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    button = find(shell, "editor-audio-lufs-norm");
    ASSERT_NOT_NULL(button);
    ASSERT_STR_EQ(((const my_button_t *)button)->text, "-23 LUFS");
    before = break_editor_shell_audio_lufs(shell);
    ASSERT_TRUE(before < -35.0);
    /* the button moves the clip to the target, as one undoable edit */
    emit_click(button);
    break_editor_shell_tick(shell);
    after = break_editor_shell_audio_lufs(shell);
    ASSERT_TRUE(after > -24.0 && after < -22.0);
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_lufs(shell) < -35.0);
    /* a silent clip logs the edit-failed line and changes nothing */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    memset(pcm, 0, sizeof(pcm));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 40000u));
    break_editor_shell_tick(shell);
    {
        const u64 revision = break_editor_doc_audio_revision(doc);
        ASSERT_FALSE(break_editor_shell_audio_normalize_lufs(shell, -23.0));
        ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                      "audio edit failed\n");
        ASSERT_EQ(break_editor_doc_audio_revision(doc), revision);
    }
    break_editor_shell_destroy(shell);
}

/* dB grid (design 2026-11-20-editor-audio-db-grid). */
TEST(audio_page_draws_a_db_grid_on_each_lane)
{
    static i16 pcm[2000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave;
    u32 i, n;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    for (i = 0u; i < 2000u; i++) pcm[i] = (i16)(i % 2u == 0u ? 8000 : -8000);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    wave = find(shell, "editor-audio-waveform");
    ASSERT_NOT_NULL(wave);
    /* no attachment: no grid */
    ASSERT_EQ(break_editor_shell_audio_grid_count(shell), 0u);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 2000u));
    break_editor_shell_tick(shell);
    shell_paint(shell);
    n = break_editor_shell_audio_grid_count(shell);
    ASSERT_TRUE(n > 0u);
    /* every entry matches the linear mapping the trace uses, stays inside
     * the lane and keeps away from the centre line */
    {
        const double half = (double)wave->rect.h / 2.0;
        u32 above = 0u, below = 0u;
        for (i = 0u; i < n; i++) {
            double db = 0.0;
            i32 y = -1;
            double expect;
            ASSERT_TRUE(break_editor_shell_audio_grid(shell, i, &db, &y));
            ASSERT_EQ(break_editor_shell_audio_grid_lane(shell, i), 0u); /* mono */
            ASSERT_TRUE(db <= -6.0 && db >= -24.0);
            expect = pow(10.0, db / 20.0) * half;
            ASSERT_TRUE((double)y >= half - expect - 1.5 &&
                        (double)y <= half + expect + 1.5);
            ASSERT_TRUE(y >= 0 && y < wave->rect.h);
            ASSERT_TRUE((double)y <= half - 4.0 || (double)y >= half + 4.0);
            if ((double)y < half) {
                above++;
            } else {
                below++;
            }
        }
        ASSERT_EQ(above, below); /* mirrored */
    }
    ASSERT_FALSE(break_editor_shell_audio_grid(shell, n, NULL, NULL));
    /* each upper line names its level; the mirrored lower one does not
     * (design 2026-11-20-editor-audio-grid-labels) */
    {
        const double half = (double)wave->rect.h / 2.0;
        u32 labelled = 0u;
        for (i = 0u; i < n; i++) {
            double db = 0.0;
            i32 y = 0;
            char expect[8];
            const char *label;
            ASSERT_TRUE(break_editor_shell_audio_grid(shell, i, &db, &y));
            label = break_editor_shell_audio_grid_label(shell, i);
            ASSERT_NOT_NULL(label);
            (void)snprintf(expect, sizeof(expect), "%d", (int)db);
            if ((double)y < half && (double)y >= 11.0) {
                ASSERT_STR_EQ(label, expect);
                labelled++;
            } else {
                ASSERT_STR_EQ(label, "");
            }
        }
        ASSERT_TRUE(labelled > 0u);
        ASSERT_TRUE(break_editor_shell_audio_grid_label(shell, n) == NULL);
        /* a line too close to the lane's top keeps its line but loses its
         * label. A full-height lane never gets there with powers-of-two
         * gains (the levels land at 13.5 px or less from the centre, and
         * anything past 27 px is dropped outright), so the stereo case
         * below is what exercises it. */
    }
    /* the gain moves the grid: at 4x, -18 dB sits where -6 dB was at 1x.
     * On a 54 px lane only -6 and -12 clear the 4 px gap at 1x, which is
     * why the pair checked here is -6/-18 rather than -12/-24. */
    {
        i32 y6_at_1x = 0;
        bool found = false;
        for (i = 0u; i < n; i++) {
            double db = 0.0;
            i32 y = 0;
            ASSERT_TRUE(break_editor_shell_audio_grid(shell, i, &db, &y));
            if (db < -5.0 && db > -7.0 && y < wave->rect.h / 2) {
                y6_at_1x = y;
                found = true;
            }
        }
        ASSERT_TRUE(found);
        ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 4u), 4u);
        shell_paint(shell);
        n = break_editor_shell_audio_grid_count(shell);
        ASSERT_TRUE(n > 0u);
        found = false;
        for (i = 0u; i < n; i++) {
            double db = 0.0;
            i32 y = 0;
            ASSERT_TRUE(break_editor_shell_audio_grid(shell, i, &db, &y));
            if (db < -17.0 && db > -19.0 && y < wave->rect.h / 2) {
                ASSERT_TRUE(y >= y6_at_1x - 1 && y <= y6_at_1x + 1);
                /* the labels follow the levels that still fit */
                ASSERT_STR_EQ(break_editor_shell_audio_grid_label(shell, i), "-18");
                found = true;
            }
            /* -6 dB no longer fits: 4x puts it past the lane's edge */
            ASSERT_TRUE(db <= -12.0);
        }
        ASSERT_TRUE(found);
        ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 1u), 1u);
        shell_paint(shell);
        n = break_editor_shell_audio_grid_count(shell);
    }
    /* a stereo clip reports the same lane-0 entries */
    {
        static i16 st[400u];
        u32 mono_n;
        shell_paint(shell);
        mono_n = break_editor_shell_audio_grid_count(shell);
        for (i = 0u; i < 200u; i++) {
            st[i * 2u] = 8000;
            st[i * 2u + 1u] = -8000;
        }
        ASSERT_TRUE(break_editor_doc_reset(doc));
        ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 2u, st, 200u));
        break_editor_shell_tick(shell);
        shell_paint(shell);
        ASSERT_EQ(break_editor_shell_audio_lane_count(shell), 2u);
        /* half the lane height, so fewer levels clear the 4 px gap per
         * lane; the count now covers both lanes */
        ASSERT_TRUE(break_editor_shell_audio_grid_count(shell) <= mono_n * 2u);
        {
            bool saw_unlabelled_upper = false;
            for (i = 0u; i < break_editor_shell_audio_grid_count(shell); i++) {
                double db = 0.0;
                i32 y = 0;
                const char *label;
                ASSERT_TRUE(break_editor_shell_audio_grid(shell, i, &db, &y));
                ASSERT_TRUE(y >= 0 && y < wave->rect.h);
                /* both lanes report now, each inside its own half */
                if (break_editor_shell_audio_grid_lane(shell, i) != 0u) {
                    ASSERT_TRUE(y >= wave->rect.h / 2);
                    continue;
                }
                ASSERT_TRUE(y < wave->rect.h / 2);
                label = break_editor_shell_audio_grid_label(shell, i);
                ASSERT_NOT_NULL(label);
                /* a 27 px lane leaves no room above the line, so the upper
                 * entries lose their labels while keeping their lines */
                if (y < wave->rect.h / 4) {
                    ASSERT_STR_EQ(label, "");
                    saw_unlabelled_upper = true;
                }
            }
            ASSERT_TRUE(saw_unlabelled_upper);
        }
    }
    break_editor_shell_destroy(shell);
}

/* dB readout (design 2026-11-19-editor-audio-db). */
TEST(audio_page_reports_peak_and_rms_in_db)
{
    static i16 pcm[4000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    u32 i;
    double peak, rms;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    /* no attachment: the floor */
    ASSERT_TRUE(break_editor_shell_audio_peak_db(shell) <= -119.0);
    ASSERT_TRUE(break_editor_shell_audio_rms_db(shell) <= -119.0);
    /* a -6 dBFS square wave: peak and RMS both about -6 */
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i % 2u == 0u ? 16384 : -16384);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    peak = break_editor_shell_audio_peak_db(shell);
    rms = break_editor_shell_audio_rms_db(shell);
    ASSERT_TRUE(peak > -6.2 && peak < -5.9);
    ASSERT_TRUE(rms > -6.2 && rms < -5.9);
    /* the readout label carries both, and the info line is untouched. The
     * clip is changed to one loud frame among quiet ones so peak and RMS
     * differ and their order in the label is pinned. */
    {
        const my_widget_t *label = find(shell, "editor-audio-levels");
        ASSERT_NOT_NULL(label);
        /* the true-peak figure follows the two others on the same label */
        ASSERT_TRUE(strncmp(((const my_label_t *)label)->text,
                            "peak -6.0 dB  rms -6.0 dB  tp ", 30u) == 0);
        ASSERT_STR_EQ(break_editor_shell_audio_info_text(shell), "8000 Hz, 1 ch, 0.500 s");
        ASSERT_TRUE(break_editor_doc_reset(doc));
        for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i == 3999u ? 16384 : 328);
        ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
        break_editor_shell_tick(shell);
        /* peak -6.0 dB, RMS about -37 dB: the label must not swap them */
        ASSERT_TRUE(break_editor_shell_audio_peak_db(shell) > -6.2);
        ASSERT_TRUE(break_editor_shell_audio_rms_db(shell) < -30.0);
        ASSERT_TRUE(strncmp(((const my_label_t *)label)->text, "peak -6.0 dB", 12u) == 0);
    }
    /* zooming into a quiet half reports that half */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    for (i = 0u; i < 4000u; i++) {
        const i16 amp = (i16)(i < 2000u ? 16384 : 164);
        pcm[i] = (i16)(i % 2u == 0u ? amp : -amp);
    }
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_peak_db(shell) > -6.2);
    for (i = 0u; i < 2u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    for (i = 0u; i < 8u; i++) (void)break_editor_shell_audio_scroll(shell, true);
    break_editor_shell_tick(shell);
    peak = break_editor_shell_audio_peak_db(shell);
    ASSERT_TRUE(peak < -40.0 && peak > -50.0); /* 164/32768 is about -46 dB */
    /* a silent clip reports the floor */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    memset(pcm, 0, sizeof(pcm));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_peak_db(shell) <= -119.0);
    ASSERT_TRUE(break_editor_shell_audio_rms_db(shell) <= -119.0);
    /* a normalize to -1 dBFS reads back as about -1 */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i % 2u == 0u ? 1000 : -1000);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    ASSERT_TRUE(break_editor_doc_audio_normalize(doc, -1.0));
    break_editor_shell_tick(shell);
    peak = break_editor_shell_audio_peak_db(shell);
    ASSERT_TRUE(peak > -1.2 && peak < -0.8);
    /* the true peak is never below the sample peak, and the label names it
     * (design 2026-11-20-editor-audio-true-peak) */
    {
        const my_widget_t *label = find(shell, "editor-audio-levels");
        const double tp = break_editor_shell_audio_true_peak_db(shell);
        ASSERT_NOT_NULL(label);
        ASSERT_TRUE(tp >= peak - 0.1);
        ASSERT_TRUE(strstr(((const my_label_t *)label)->text, "tp ") != NULL);
        /* the loudness needs a 400 ms view: 4000 frames at 8 kHz is 500 ms,
         * so this clip has a figure and the label names it
         * (design 2026-11-20-editor-audio-lufs) */
        ASSERT_TRUE(break_editor_shell_audio_lufs(shell) > BREAK_EDITOR_AUDIO_LUFS_FLOOR);
        ASSERT_TRUE(strstr(((const my_label_t *)label)->text, "lufs ") != NULL);
        /* the short-term figure and the range need 3 s and two 3 s windows:
         * a 500 ms view has neither (design 2026-11-20-editor-audio-lra) */
        ASSERT_TRUE(break_editor_shell_audio_short_term_lufs(shell) <=
                    BREAK_EDITOR_AUDIO_LUFS_FLOOR + 0.001);
        ASSERT_TRUE(break_editor_shell_audio_lra(shell) == 0.0);
        ASSERT_TRUE(strstr(((const my_label_t *)label)->text, "lra ") == NULL);
        /* a 5 s clip has both, and the label names the range */
        {
            static i16 longer[40000u];
            for (i = 0u; i < 40000u; i++) {
                longer[i] = (i16)(i % 2u == 0u ? 8000 : -8000);
            }
            ASSERT_TRUE(break_editor_doc_reset(doc));
            ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, longer, 40000u));
            break_editor_shell_tick(shell);
            ASSERT_TRUE(break_editor_shell_audio_short_term_lufs(shell) >
                        BREAK_EDITOR_AUDIO_LUFS_FLOOR);
            ASSERT_TRUE(strstr(((const my_label_t *)label)->text, "lra ") != NULL);
        }
        /* a 100 ms clip is too short: the floor, and no "lufs" in the label */
        ASSERT_TRUE(break_editor_doc_reset(doc));
        ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 800u));
        break_editor_shell_tick(shell);
        ASSERT_TRUE(break_editor_shell_audio_lufs(shell) <=
                    BREAK_EDITOR_AUDIO_LUFS_FLOOR + 0.001);
        ASSERT_TRUE(strstr(((const my_label_t *)label)->text, "lufs ") == NULL);
        /* a quiet clip's figures move together */
        ASSERT_TRUE(break_editor_doc_reset(doc));
        memset(pcm, 0, sizeof(pcm));
        ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
        break_editor_shell_tick(shell);
        ASSERT_TRUE(break_editor_shell_audio_true_peak_db(shell) <= -119.0);
        ASSERT_TRUE(break_editor_shell_audio_lufs(shell) <=
                    BREAK_EDITOR_AUDIO_LUFS_FLOOR + 0.001);
    }
    break_editor_shell_destroy(shell);
}

/* Mute one channel in the preview (design 2026-11-19-editor-audio-mute). */
TEST(audio_page_mutes_one_channel_in_the_preview)
{
    static i16 stereo[400u];
    static i16 mono[100u];
    static FakeAudioSink fake;
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *mute;
    u32 i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    memset(&fake, 0, sizeof(fake));
    fake.chunk = 4096u;
    /* left 1000s, right 2000s: both audible, so a mute is visible */
    for (i = 0u; i < 200u; i++) {
        stereo[i * 2u] = 1000;
        stereo[i * 2u + 1u] = 2000;
    }
    for (i = 0u; i < 100u; i++) mono[i] = 500;
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 2u, stereo, 200u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    mute = find(shell, "editor-audio-mute");
    ASSERT_NOT_NULL(mute);
    ASSERT_EQ(break_editor_shell_audio_mute(shell), BREAK_EDITOR_AUDIO_MUTE_NONE);
    ASSERT_STR_EQ(((const my_button_t *)mute)->text, "Mute");
    break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
    /* no mute: both channels as they are */
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.data[0], 1000);
    ASSERT_EQ(fake.data[1], 2000);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    /* mute the right channel: the left stays put */
    ASSERT_EQ(break_editor_shell_audio_set_mute(shell, 1u), 1u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.data[0], 1000);
    ASSERT_EQ(fake.data[1], 0);
    ASSERT_EQ(fake.data[20], 1000);
    ASSERT_EQ(fake.data[21], 0);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    /* mute the left channel: the mirror image */
    ASSERT_EQ(break_editor_shell_audio_set_mute(shell, 0u), 0u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.data[0], 0);
    ASSERT_EQ(fake.data[1], 2000);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    /* an out-of-range mute plays as if none: an index past the frame must
     * not reach a later frame's samples either */
    ASSERT_EQ(break_editor_shell_audio_set_mute(shell, 7u), 7u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    for (i = 0u; i < 200u; i++) {
        ASSERT_EQ(fake.data[i * 2u], 1000);
        ASSERT_EQ(fake.data[i * 2u + 1u], 2000);
    }
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    /* a solo wins over a mute: both outputs carry the soloed channel */
    ASSERT_EQ(break_editor_shell_audio_set_mute(shell, 0u), 0u);
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, 0u), 0u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.data[0], 1000);
    ASSERT_EQ(fake.data[1], 1000);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, BREAK_EDITOR_AUDIO_SOLO_NONE),
              BREAK_EDITOR_AUDIO_SOLO_NONE);
    /* the button cycles and relabels */
    ASSERT_EQ(break_editor_shell_audio_set_mute(shell, BREAK_EDITOR_AUDIO_MUTE_NONE),
              BREAK_EDITOR_AUDIO_MUTE_NONE);
    emit_click(mute);
    ASSERT_EQ(break_editor_shell_audio_mute(shell), 0u);
    ASSERT_STR_EQ(((const my_button_t *)mute)->text, "Mute L");
    emit_click(mute);
    ASSERT_EQ(break_editor_shell_audio_mute(shell), 1u);
    ASSERT_STR_EQ(((const my_button_t *)mute)->text, "Mute R");
    emit_click(mute);
    ASSERT_EQ(break_editor_shell_audio_mute(shell), BREAK_EDITOR_AUDIO_MUTE_NONE);
    ASSERT_STR_EQ(((const my_button_t *)mute)->text, "Mute");
    /* an attachment change resets it */
    ASSERT_EQ(break_editor_shell_audio_set_mute(shell, 1u), 1u);
    ASSERT_TRUE(break_editor_doc_reset(doc));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, mono, 100u));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_mute(shell), BREAK_EDITOR_AUDIO_MUTE_NONE);
    /* mono: muting channel 0 is silence */
    ASSERT_EQ(break_editor_shell_audio_set_mute(shell, 0u), 0u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.channels, 1u);
    ASSERT_EQ(fake.data[0], 0);
    ASSERT_EQ(fake.data[50], 0);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    ASSERT_STR_EQ(((const my_button_t *)mute)->text, "Mute 1");
    break_editor_shell_set_audio_sink(shell, NULL, NULL);
    break_editor_shell_destroy(shell);
}

/* Solo one channel in the preview (design 2026-11-19-editor-audio-solo). */
TEST(audio_page_solos_one_channel_in_the_preview)
{
    static i16 stereo[400u];
    static i16 mono[100u];
    static FakeAudioSink fake;
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *solo;
    u32 i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    memset(&fake, 0, sizeof(fake));
    fake.chunk = 4096u;
    /* left silent, right a loud ramp */
    for (i = 0u; i < 200u; i++) {
        stereo[i * 2u] = 0;
        stereo[i * 2u + 1u] = (i16)(i * 100u);
    }
    for (i = 0u; i < 100u; i++) mono[i] = (i16)(i + 1u);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 2u, stereo, 200u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    solo = find(shell, "editor-audio-solo");
    ASSERT_NOT_NULL(solo);
    ASSERT_EQ(break_editor_shell_audio_solo(shell), BREAK_EDITOR_AUDIO_SOLO_NONE);
    ASSERT_STR_EQ(((const my_button_t *)solo)->text, "Solo");
    break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
    /* no solo: both channels go out as they are */
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.channels, 2u);
    ASSERT_EQ(fake.data[0], 0);
    ASSERT_EQ(fake.data[1], 0);
    ASSERT_EQ(fake.data[20], 0);
    ASSERT_EQ(fake.data[21], 1000);
    ASSERT_FALSE(break_editor_shell_audio_play(shell)); /* stop */
    /* solo the right channel: both output channels carry it */
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, 1u), 1u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.channels, 2u);
    ASSERT_EQ(fake.data[20], 1000);
    ASSERT_EQ(fake.data[21], 1000);
    ASSERT_EQ(fake.data[40], 2000);
    ASSERT_EQ(fake.data[41], 2000);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    /* solo the silent left channel: silence out */
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, 0u), 0u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.data[20], 0);
    ASSERT_EQ(fake.data[21], 0);
    ASSERT_EQ(fake.data[40], 0);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    /* an out-of-range solo plays as if none */
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, 5u), 5u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.data[20], 0);
    ASSERT_EQ(fake.data[21], 1000);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    /* the button cycles none -> L -> R -> none and relabels */
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, BREAK_EDITOR_AUDIO_SOLO_NONE),
              BREAK_EDITOR_AUDIO_SOLO_NONE);
    emit_click(solo);
    ASSERT_EQ(break_editor_shell_audio_solo(shell), 0u);
    ASSERT_STR_EQ(((const my_button_t *)solo)->text, "Solo L");
    emit_click(solo);
    ASSERT_EQ(break_editor_shell_audio_solo(shell), 1u);
    ASSERT_STR_EQ(((const my_button_t *)solo)->text, "Solo R");
    emit_click(solo);
    ASSERT_EQ(break_editor_shell_audio_solo(shell), BREAK_EDITOR_AUDIO_SOLO_NONE);
    ASSERT_STR_EQ(((const my_button_t *)solo)->text, "Solo");
    /* an attachment change resets it */
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, 1u), 1u);
    ASSERT_TRUE(break_editor_doc_reset(doc));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, mono, 100u));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_solo(shell), BREAK_EDITOR_AUDIO_SOLO_NONE);
    /* mono: channel 0 soloed changes nothing, and the cycle is none -> 0 */
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, 0u), 0u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.channels, 1u);
    ASSERT_EQ(fake.data[0], 1);
    ASSERT_EQ(fake.data[10], 11);
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(break_editor_shell_audio_set_solo(shell, BREAK_EDITOR_AUDIO_SOLO_NONE),
              BREAK_EDITOR_AUDIO_SOLO_NONE);
    emit_click(solo);
    ASSERT_EQ(break_editor_shell_audio_solo(shell), 0u);
    ASSERT_STR_EQ(((const my_button_t *)solo)->text, "Solo 1");
    emit_click(solo);
    ASSERT_EQ(break_editor_shell_audio_solo(shell), BREAK_EDITOR_AUDIO_SOLO_NONE);
    break_editor_shell_set_audio_sink(shell, NULL, NULL);
    break_editor_shell_destroy(shell);
}

/* Fit the amplitude zoom to the peak (design 2026-11-19-editor-audio-autogain). */
TEST(audio_page_fits_the_gain_to_the_visible_peak)
{
    static i16 pcm[4000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *fit;
    u32 i, expected;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    fit = find(shell, "editor-audio-gain-fit");
    ASSERT_NOT_NULL(fit);
    /* no attachment: nothing to fit */
    ASSERT_EQ(break_editor_shell_audio_fit_gain(shell), 0u);
    /* a quiet clip: the largest power of two whose peak still fits */
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i % 2u == 0u ? 1000 : -1000);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    expected = 1u;
    while (expected * 2u <= 32u && (expected * 2u) * 1000u <= 32768u) expected *= 2u;
    ASSERT_EQ(break_editor_shell_audio_fit_gain(shell), expected);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), expected);
    /* a clip at full scale fits to 1x */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i % 2u == 0u ? 32000 : -32000);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), 1u); /* reset with the view */
    ASSERT_EQ(break_editor_shell_audio_fit_gain(shell), 1u);
    /* a silent clip leaves the gain alone */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    memset(pcm, 0, sizeof(pcm));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 4u), 4u);
    ASSERT_EQ(break_editor_shell_audio_fit_gain(shell), 4u);
    /* zoomed into a quiet part of a loud clip, the fit uses that part */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    for (i = 0u; i < 4000u; i++) {
        const i16 amp = (i16)(i < 2000u ? 32000 : 500);
        pcm[i] = (i16)(i % 2u == 0u ? amp : -amp);
    }
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_fit_gain(shell), 1u); /* the loud half */
    for (i = 0u; i < 2u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    for (i = 0u; i < 8u; i++) (void)break_editor_shell_audio_scroll(shell, true);
    break_editor_shell_tick(shell);
    expected = 1u;
    while (expected * 2u <= 32u && (expected * 2u) * 500u <= 32768u) expected *= 2u;
    ASSERT_EQ(break_editor_shell_audio_fit_gain(shell), expected);
    ASSERT_TRUE(expected > 1u);
    /* the button runs it */
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 1u), 1u);
    emit_click(fit);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), expected);
    /* the peak is the loudest column, not the first one: a quiet clip with
     * one loud burst at its end fits to the burst */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    for (i = 0u; i < 4000u; i++) {
        const i16 amp = (i16)(i >= 3900u ? 8000 : 200);
        pcm[i] = (i16)(i % 2u == 0u ? amp : -amp);
    }
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    expected = 1u;
    while (expected * 2u <= 32u && (expected * 2u) * 8000u <= 32768u) expected *= 2u;
    ASSERT_EQ(break_editor_shell_audio_fit_gain(shell), expected);
    /* a fit after an edit the page has not ticked yet still uses the new
     * clip: trimming to the quiet part raises the gain */
    ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 1000u));
    expected = 1u;
    while (expected * 2u <= 32u && (expected * 2u) * 200u <= 32768u) expected *= 2u;
    ASSERT_EQ(break_editor_shell_audio_fit_gain(shell), expected);
    break_editor_shell_destroy(shell);
}

/* Per-channel lanes (design 2026-11-19-editor-audio-channels). */
TEST(audio_page_draws_one_lane_per_channel)
{
    static i16 stereo[4000u];
    static i16 mono[1000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    u32 i, n;
    i16 lo = 0, hi = 0;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_EQ(break_editor_shell_audio_lane_count(shell), 0u); /* no attachment */
    /* 2000 stereo frames: left silent, right loud */
    /* the right channel alternates every frame, so a column spans a real
     * min/max range rather than a flat line: +-12000 in the first half,
     * +-6000 in the second */
    for (i = 0u; i < 2000u; i++) {
        const i16 amp = (i16)(i < 1000u ? 12000 : 6000);
        stereo[i * 2u] = 0;
        stereo[i * 2u + 1u] = (i16)(i % 2u == 0u ? amp : -amp);
    }
    for (i = 0u; i < 1000u; i++) mono[i] = (i16)(i % 100u);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 2u, stereo, 2000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    /* two lanes, the first silent and the second loud */
    ASSERT_EQ(break_editor_shell_audio_lane_count(shell), 2u);
    n = break_editor_shell_audio_column_count(shell);
    ASSERT_TRUE(n > 1u);
    for (i = 0u; i < n; i++) {
        ASSERT_TRUE(break_editor_shell_audio_lane_column(shell, 0u, i, &lo, &hi));
        ASSERT_EQ(lo, 0);
        ASSERT_EQ(hi, 0);
        ASSERT_TRUE(break_editor_shell_audio_lane_column(shell, 1u, i, &lo, &hi));
        ASSERT_TRUE(hi >= 6000 && lo <= -6000);
    }
    /* audio_column still reads lane 0 */
    ASSERT_TRUE(break_editor_shell_audio_column(shell, 0u, &lo, &hi));
    ASSERT_EQ(hi, 0);
    /* the loud right channel is painted in the lower half only: at 1x a
     * +-12000 trace fills most of its own lane and none of the silent lane
     * above it */
    {
        my_widget_t *wave = find(shell, "editor-audio-waveform");
        my_window_t *win = break_editor_shell_window(shell);
        my_lcd_t *lcd = my_pal_window_get_lcd(win->pal_window);
        const uint8_t *pixels = my_lcd_mem_get_buffer(lcd);
        uint32_t stride = my_lcd_mem_get_stride(lcd);
        const uint32_t accent = BREAK_EDITOR_THEME_ACCENT;
        int32_t gx = 0, gy = 0, y;
        u32 upper = 0u, lower = 0u;
        ASSERT_NOT_NULL(wave);
        shell_paint(shell);
        my_widget_local_to_global(wave, &gx, &gy);
        for (y = 0; y < wave->rect.h; ++y) {
            const uint8_t *p = pixels + (uint32_t)(gy + y) * stride +
                               (uint32_t)(gx + wave->rect.w / 2) * 4u;
            if (p[2] == (uint8_t)(accent >> 24) && p[1] == (uint8_t)(accent >> 16) &&
                p[0] == (uint8_t)(accent >> 8)) {
                if (y < wave->rect.h / 2) {
                    upper++;
                } else {
                    lower++;
                }
            }
        }
        ASSERT_TRUE(upper <= 1u);  /* only the silent lane's flat trace */
        ASSERT_TRUE(lower >= 4u);  /* the loud lane spans real height */
    }
    /* out-of-range lanes and columns report nothing */
    ASSERT_FALSE(break_editor_shell_audio_lane_column(shell, 2u, 0u, &lo, &hi));
    ASSERT_FALSE(break_editor_shell_audio_lane_column(shell, 0u, n, &lo, &hi));
    /* the lanes follow the view: zoomed into the clip's end, lane 1 only
     * shows the quieter second half. The view is then shorter than the
     * widget is wide, so a column may hold a single frame and read either
     * +6000 or -6000 rather than both. */
    ASSERT_FALSE(break_editor_shell_audio_scroll(shell, true)); /* full view */
    for (i = 0u; i < 2u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    for (i = 0u; i < 8u; i++) (void)break_editor_shell_audio_scroll(shell, true);
    break_editor_shell_tick(shell);
    n = break_editor_shell_audio_column_count(shell);
    ASSERT_TRUE(n > 0u);
    for (i = 0u; i < n; i++) {
        ASSERT_TRUE(break_editor_shell_audio_lane_column(shell, 1u, i, &lo, &hi));
        ASSERT_TRUE(hi == 6000 || hi == -6000);
        ASSERT_TRUE(lo == 6000 || lo == -6000);
        ASSERT_TRUE(break_editor_shell_audio_lane_column(shell, 0u, i, &lo, &hi));
        ASSERT_EQ(lo, 0); /* the left channel stays silent */
        ASSERT_EQ(hi, 0);
    }
    /* back to mono: one lane again */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, mono, 1000u));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_lane_count(shell), 1u);
    ASSERT_FALSE(break_editor_shell_audio_lane_column(shell, 1u, 0u, &lo, &hi));
    shell_paint(shell);
    break_editor_shell_destroy(shell);
}

/* Amplitude zoom (design 2026-11-19-editor-audio-gain). */
TEST(audio_page_amplitude_zoom_scales_the_drawn_columns)
{
    static i16 pcm[2000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave, *up, *down, *ruler;
    u32 i, rows_1x, rows_8x;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    /* a quiet clip: a 1000-amplitude square wave, 3% of full scale */
    for (i = 0u; i < 2000u; i++) pcm[i] = (i16)(i % 2u == 0u ? 1000 : -1000);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 2000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    wave = find(shell, "editor-audio-waveform");
    ruler = find(shell, "editor-audio-ruler");
    up = find(shell, "editor-audio-gain-up");
    down = find(shell, "editor-audio-gain-down");
    ASSERT_TRUE(wave && ruler && up && down);
    /* the default is 1x, and the setter snaps and clamps */
    ASSERT_EQ(break_editor_shell_audio_gain(shell), 1u);
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 3u), 2u);
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 100u), 32u);
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 0u), 1u);
    /* the buttons step by a factor of two and stop at the ends */
    emit_click(up);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), 2u);
    emit_click(down);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), 1u);
    emit_click(down);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), 1u);
    for (i = 0u; i < 8u; i++) emit_click(up);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), 32u);
    /* the painted height follows gain * amplitude: a +-1000 square wave
     * reaches gain * 1000 / 32768 of the half-height each way, so
     * gain * 1000 * h / 32768 rows in total. At 1x that is under a pixel,
     * so only the 8x figure is worth predicting. */
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 1u), 1u);
    shell_paint(shell);
    rows_1x = waveform_painted_rows(shell, wave);
    ASSERT_TRUE(rows_1x > 0u);
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 8u), 8u);
    shell_paint(shell);
    rows_8x = waveform_painted_rows(shell, wave);
    {
        const u32 predicted = (u32)(8u * 1000u * (u32)wave->rect.h / 32768u);
        ASSERT_TRUE(rows_8x + 2u >= predicted && rows_8x <= predicted + 2u);
        ASSERT_TRUE(rows_8x > rows_1x);
    }
    /* the info line shows the gain above 1x and nothing at 1x */
    ASSERT_TRUE(strstr(break_editor_shell_audio_info_text(shell), "8x") != NULL);
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 1u), 1u);
    ASSERT_TRUE(strstr(break_editor_shell_audio_info_text(shell), "x |") == NULL);
    /* a loud clip at 32x stays inside the widget */
    ASSERT_TRUE(break_editor_doc_audio_normalize(doc, -1.0));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_set_gain(shell, 32u), 32u);
    shell_paint(shell);
    ASSERT_EQ(waveform_painted_rows(shell, ruler), 0u);
    ASSERT_EQ(waveform_painted_rows(shell, wave), (u32)wave->rect.h);
    /* an attachment change resets the gain */
    ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 500u));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_gain(shell), 1u);
    break_editor_shell_destroy(shell);
}

/* The view's scroll bar (design 2026-11-19-editor-audio-scrollbar). */
TEST(audio_page_scroll_bar_mirrors_and_moves_the_view)
{
    static i16 pcm[4000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *bar;
    u32 b = 0u, e = 0u, i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i % 100u);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    bar = find(shell, "editor-audio-scrollbar");
    ASSERT_NOT_NULL(bar);
    ASSERT_TRUE(my_scroll_bar_is_horizontal(bar));
    /* no attachment: nothing to scroll */
    break_editor_shell_tick(shell);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_value(bar), 0.0f, 0.0001f);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_page_size(bar), 1.0f, 0.0001f);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_page_size(bar), 1.0f, 0.0001f);
    /* a 1000-frame view at 1500: a quarter page, half way along */
    for (i = 0u; i < 2u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 1500u);
    ASSERT_EQ(e, 2500u);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_page_size(bar), 0.25f, 0.0001f);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_value(bar), 0.5f, 0.0001f);
    /* scrolling moves the bar with the view */
    ASSERT_TRUE(break_editor_shell_audio_scroll(shell, true));
    ASSERT_FLOAT_EQ(my_scroll_bar_get_value(bar), 1750.0f / 3000.0f, 0.001f);
    /* the bar drives the view: value 1 goes to the clip's end */
    ASSERT_EQ(my_scroll_bar_set_value(bar, 1.0f), MY_RET_OK);
    ASSERT_EQ(my_emitter_emit(bar->emitter, "changed", NULL), MY_RET_OK);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 3000u);
    ASSERT_EQ(e, 4000u);
    ASSERT_EQ(my_scroll_bar_set_value(bar, 0.0f), MY_RET_OK);
    ASSERT_EQ(my_emitter_emit(bar->emitter, "changed", NULL), MY_RET_OK);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 1000u);
    /* zooming out all the way restores a full-width thumb at the start */
    for (i = 0u; i < 4u; i++) (void)break_editor_shell_audio_zoom(shell, false);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 4000u);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_page_size(bar), 1.0f, 0.0001f);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_value(bar), 0.0f, 0.0001f);
    /* a changed event with a full view changes nothing */
    ASSERT_EQ(my_scroll_bar_set_value(bar, 1.0f), MY_RET_OK);
    ASSERT_EQ(my_emitter_emit(bar->emitter, "changed", NULL), MY_RET_OK);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 4000u);
    /* an attachment change resets the bar with the view */
    for (i = 0u; i < 2u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_page_size(bar), 0.25f, 0.0001f);
    ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 1000u));
    break_editor_shell_tick(shell);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_page_size(bar), 1.0f, 0.0001f);
    ASSERT_FLOAT_EQ(my_scroll_bar_get_value(bar), 0.0f, 0.0001f);
    shell_paint(shell);
    break_editor_shell_destroy(shell);
}

/* Keyboard zoom and scroll (design 2026-11-19-editor-audio-keys). */
TEST(audio_page_zooms_and_scrolls_from_the_keyboard)
{
    static i16 pcm[4000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_window_t *win;
    my_widget_t *wave;
    BreakEditorCamera *cam;
    u32 b = 0u, e = 0u, i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    win = break_editor_shell_window(shell);
    cam = break_editor_shell_camera(shell);
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i % 100u);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    wave = find(shell, "editor-audio-waveform");
    ASSERT_NOT_NULL(wave);
    /* without an attachment the keys are not consumed: Home reaches the
     * shell (an emitter listener, so the dispatch itself reports nothing)
     * and resets the camera */
    pointer_press_at(shell, wave, 10, 0u);
    cam->distance = 42.0f;
    ASSERT_FALSE(key_to_window(shell, MY_KEY_HOME, 0u));
    ASSERT_TRUE(cam->distance != 42.0f);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    break_editor_shell_tick(shell);
    /* a press on the waveform focuses it */
    pointer_press_at(shell, wave, 10, 0u);
    ASSERT_EQ(win->dispatcher.focused, wave);
    /* '+' halves the view around its centre, '-' restores it */
    ASSERT_TRUE(key_to_window(shell, '+', 0u));
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 1000u);
    ASSERT_EQ(e, 3000u);
    ASSERT_TRUE(key_to_window(shell, '=', 0u)); /* the unshifted plus key */

    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 1000u);
    ASSERT_TRUE(key_to_window(shell, '-', 0u));
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 2000u);
    /* the arrows scroll by a quarter and clamp at the ends */
    {
        const u32 was = b;
        ASSERT_TRUE(key_to_window(shell, MY_KEY_RIGHT, 0u));
        ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
        ASSERT_EQ(b, was + 500u);
        ASSERT_TRUE(key_to_window(shell, MY_KEY_LEFT, 0u));
        ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
        ASSERT_EQ(b, was);
    }
    for (i = 0u; i < 8u; i++) (void)key_to_window(shell, MY_KEY_RIGHT, 0u);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e, 4000u);
    ASSERT_EQ(e - b, 2000u);
    /* the keys are scoped to the focus: with the outliner focused, the
     * arrows move its selection and leave the view alone */
    {
        BreakEditorEntityId was_sel;
        u32 b2 = 0u, e2 = 0u;
        (void)break_editor_doc_add_entity(doc, "a");
        (void)break_editor_doc_add_entity(doc, "z");
        break_editor_shell_tick(shell);
        ASSERT_TRUE(break_editor_shell_select_index(shell, 1u));
        was_sel = break_editor_shell_selected(shell);
        /* move the focus off the waveform; the root is focusable and is
         * where the shell's own key listener lives */
        win->dispatcher.focused = break_editor_shell_root(shell);
        (void)key_to_window(shell, MY_KEY_UP, 0u);
        ASSERT_FALSE(break_editor_entity_id_eq(break_editor_shell_selected(shell), was_sel));
        ASSERT_TRUE(break_editor_shell_audio_view(shell, &b2, &e2));
        ASSERT_EQ(b2, b);
        ASSERT_EQ(e2, e);
        (void)key_to_window(shell, '+', 0u); /* unfocused: no zoom */
        ASSERT_TRUE(break_editor_shell_audio_view(shell, &b2, &e2));
        ASSERT_EQ(e2 - b2, 2000u);
        pointer_press_at(shell, wave, 10, 0u); /* focus it again */
    }
    /* Home returns the whole clip and does not reset the camera */
    cam->distance = 42.0f;
    ASSERT_TRUE(key_to_window(shell, MY_KEY_HOME, 0u));
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 4000u);
    ASSERT_EQ(cam->distance, 42.0f);
    /* an unhandled key still bubbles to the shell's shortcuts */
    ASSERT_FALSE(key_to_window(shell, 'w', 0u)); /* not consumed here */
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Translate");
    (void)key_to_window(shell, 'q', 0u);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Select");
    break_editor_shell_destroy(shell);
}

/* Follow the playing position (design 2026-11-19-editor-audio-wheel). */
TEST(audio_page_follows_the_playing_position)
{
    static i16 pcm[4000u];
    static FakeAudioSink fake;
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *follow;
    u32 b = 0u, e = 0u, i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    memset(&fake, 0, sizeof(fake));
    fake.chunk = 4096u;
    for (i = 0u; i < 4000u; i++) pcm[i] = (i16)(i % 100u);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    follow = find(shell, "editor-audio-follow");
    ASSERT_NOT_NULL(follow);
    ASSERT_FALSE(break_editor_shell_audio_follow(shell));
    break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
    /* a quarter view at the start, playing from frame 0 */
    for (i = 0u; i < 2u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 1500u);
    ASSERT_EQ(e, 2500u);
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    /* follow off: the position leaving the view does not move it */
    fake.played = 3000u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 1500u);
    ASSERT_EQ(e, 2500u);
    /* follow on: the view jumps a view length at a time until it holds it */
    ASSERT_TRUE(break_editor_shell_audio_set_follow(shell, true));
    ASSERT_TRUE(my_checkbox_get_checked(follow));
    break_editor_shell_tick(shell);
    /* one jump of a full view length: [1500, 2500) -> [2500, 3500) */
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 2500u);
    ASSERT_EQ(e, 3500u);
    /* a position before the view brings it back, again a length at a time:
     * [2500, 3500) -> [1500, 2500) -> [500, 1500) -> [0, 1000) */
    fake.played = 100u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 1000u);
    /* a full view never moves */
    for (i = 0u; i < 4u; i++) (void)break_editor_shell_audio_zoom(shell, false);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 4000u);
    fake.played = 3900u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, 4000u);
    /* the checkbox drives the flag, and it survives a stop */
    pointer_press_at(shell, follow, follow->rect.w / 2, 0u);
    ASSERT_FALSE(my_checkbox_get_checked(follow));
    ASSERT_FALSE(break_editor_shell_audio_follow(shell));
    ASSERT_FALSE(break_editor_shell_audio_play(shell)); /* Stop */
    ASSERT_TRUE(break_editor_shell_audio_set_follow(shell, true));
    for (i = 0u; i < 2u; i++) (void)break_editor_shell_audio_zoom(shell, true);
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 1000u);
    break_editor_shell_tick(shell); /* not playing: no jump */
    ASSERT_TRUE(break_editor_shell_audio_view(shell, &b, &e));
    ASSERT_EQ(e - b, 1000u);
    break_editor_shell_set_audio_sink(shell, NULL, NULL);
    break_editor_shell_destroy(shell);
}

/* Loop playback (design 2026-11-19-editor-audio-loop). */
TEST(audio_page_loops_the_playing_range)
{
    static i16 pcm[600u];
    static FakeAudioSink fake;
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *loop;
    u32 i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    memset(&fake, 0, sizeof(fake));
    fake.chunk = 4096u;
    for (i = 0u; i < 600u; i++) pcm[i] = (i16)(i + 1u);
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 600u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    loop = find(shell, "editor-audio-loop");
    ASSERT_NOT_NULL(loop);
    ASSERT_FALSE(break_editor_shell_audio_loop(shell));
    break_editor_shell_set_audio_sink(shell, &k_fake_sink, &fake);
    /* loop off: the clip stops at its end (the existing behaviour) */
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    fake.played = 600u;
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.closes, 1u);
    /* loop on: the same range starts again without closing the sink */
    ASSERT_TRUE(break_editor_shell_audio_set_loop(shell, true));
    ASSERT_TRUE(break_editor_shell_audio_loop(shell));
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 100u, 300u));
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.written, 200u);
    ASSERT_EQ(fake.opens, 2u);
    fake.played = 200u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.opens, 2u); /* the sink stayed open */
    ASSERT_EQ(fake.closes, 1u);
    ASSERT_EQ(fake.written, 400u);   /* the range was written again */
    ASSERT_EQ(fake.data[200], 101);  /* from its start, right after the first pass */
    ASSERT_EQ(fake.data[399], 300);
    /* it keeps looping */
    fake.played = 400u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    ASSERT_EQ(fake.written, 600u);
    /* Stop ends it; the selection and loop flag stay */
    ASSERT_FALSE(break_editor_shell_audio_play(shell));
    ASSERT_EQ(fake.closes, 2u);
    ASSERT_TRUE(break_editor_shell_audio_loop(shell));
    ASSERT_TRUE(break_editor_shell_audio_selection(shell, NULL, NULL));
    /* turning it off mid-play stops at the next end */
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_FALSE(break_editor_shell_audio_set_loop(shell, false));
    fake.played = fake.written;
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    /* an edit while looping stops it */
    ASSERT_TRUE(break_editor_shell_audio_set_loop(shell, true));
    ASSERT_TRUE(break_editor_shell_audio_play(shell));
    ASSERT_TRUE(break_editor_shell_audio_playing(shell));
    ASSERT_TRUE(break_editor_doc_audio_normalize(doc, -3.0));
    break_editor_shell_tick(shell);
    ASSERT_FALSE(break_editor_shell_audio_playing(shell));
    /* the checkbox itself toggles the loop, and follows the language */
    ASSERT_FALSE(break_editor_shell_audio_set_loop(shell, false));
    pointer_click(shell, loop);
    ASSERT_TRUE(break_editor_shell_audio_loop(shell));
    pointer_click(shell, loop);
    ASSERT_FALSE(break_editor_shell_audio_loop(shell));
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_STR_EQ(((const my_checkbox_t *)loop)->text, "\xE5\xBE\xAA\xE7\x8E\xAF"); /* 循环 */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    break_editor_shell_set_audio_sink(shell, NULL, NULL);
    break_editor_shell_destroy(shell);
}

/* Timeline ruler (design 2026-11-19-editor-audio-timeline). */
TEST(audio_page_shows_a_timeline_ruler)
{
    static i16 pcm[4000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *ruler, *wave;
    const char *label = NULL;
    u32 frame = 0u, i, n, frames;
    i32 x = 0, prev_x = 0;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_EQ(break_editor_shell_audio_tick_count(shell), 0u);
    ASSERT_FALSE(break_editor_shell_audio_tick(shell, 0u, &frame, &x, &label));
    /* 0.5 s at 8 kHz */
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    ruler = find(shell, "editor-audio-ruler");
    wave = find(shell, "editor-audio-waveform");
    ASSERT_TRUE(ruler && wave);
    ASSERT_EQ(ruler->rect.w, wave->rect.w);
    frames = 4000u;
    n = break_editor_shell_audio_tick_count(shell);
    ASSERT_TRUE(n >= 3u && n <= EDITOR_AUDIO_TICKS_MAX);
    ASSERT_TRUE(break_editor_shell_audio_tick(shell, 0u, &frame, &x, &label));
    ASSERT_EQ(frame, 0u);
    ASSERT_EQ(x, 0);
    ASSERT_STR_EQ(label, "0.000 s");
    for (i = 0u; i < n; i++) {
        ASSERT_TRUE(break_editor_shell_audio_tick(shell, i, &frame, &x, &label));
        /* inside the clip, at frame * width / frames, >= 60 px apart */
        ASSERT_TRUE(frame < frames);
        ASSERT_EQ(x, (i32)((u64)frame * (u32)ruler->rect.w / frames));
        if (i > 0u) ASSERT_TRUE(x - prev_x >= 60);
        prev_x = x;
        {
            char expect[16];
            snprintf(expect, sizeof(expect), "%.3f s", (double)frame / 8000.0);
            ASSERT_STR_EQ(label, expect);
        }
    }
    /* the step is a ladder value whose spacing is the first >= 60 px */
    ASSERT_TRUE(break_editor_shell_audio_tick(shell, 1u, &frame, &x, &label));
    {
        const u32 step = frame;
        const u32 w = (u32)ruler->rect.w;
        static const u32 ladder[] = {400u, 800u, 4000u}; /* 50, 100, 500 ms */
        bool on_ladder = false;
        for (u32 k = 0u; k < 3u; k++) on_ladder = on_ladder || ladder[k] == step;
        ASSERT_TRUE(on_ladder);
        ASSERT_TRUE((u64)step * w / frames >= 60u);
        /* the next smaller ladder step would be too narrow */
        ASSERT_TRUE((u64)(step / 2u) * w / frames < 60u);
        ASSERT_EQ(n, (frames + step - 1u) / step);
    }
    /* a long clip labels minutes and seconds */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 4000u));
    ASSERT_TRUE(break_editor_doc_audio_mix(doc, pcm, 4000u, 0.0));
    /* 90 s needs a longer clip: 65536 frames at 800 Hz is not allowed, so
     * use the maximum clip at 8 kHz (8.192 s) and check the 1 s ladder */
    ASSERT_TRUE(break_editor_doc_reset(doc));
    {
        static i16 longpcm[65536];
        ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, longpcm, 65536u));
        break_editor_shell_tick(shell);
        n = break_editor_shell_audio_tick_count(shell);
        ASSERT_TRUE(n >= 3u);
        ASSERT_TRUE(break_editor_shell_audio_tick(shell, 1u, &frame, &x, &label));
        ASSERT_EQ(frame, 8000u); /* 1 s step */
        ASSERT_STR_EQ(label, "1.000 s");
    }
    ASSERT_TRUE(break_editor_doc_reset(doc));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_audio_tick_count(shell), 0u);
    shell_paint(shell);
    break_editor_shell_destroy(shell);
}

/* Drag on the waveform selects (design 2026-11-19-editor-audio-drag). */
static void pointer_drag(BreakEditorShell *shell, my_widget_t *w, int32_t from_x,
                         int32_t to_x, bool release) {
    my_window_t *win = break_editor_shell_window(shell);
    int32_t gx = 0, gy = 0;
    my_event_t ev;
    my_widget_local_to_global(w, &gx, &gy);
    ev = my_event_init(MY_EVENT_POINTER_DOWN);
    ev.u.pointer.x = gx + from_x;
    ev.u.pointer.y = gy + w->rect.h / 2;
    ev.u.pointer.button = 1u;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ev = my_event_init(MY_EVENT_POINTER_MOVE);
    ev.u.pointer.x = gx + (from_x + to_x) / 2;
    ev.u.pointer.y = gy + w->rect.h / 2;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ev = my_event_init(MY_EVENT_POINTER_MOVE);
    ev.u.pointer.x = gx + to_x;
    ev.u.pointer.y = gy + w->rect.h / 2;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    if (release) {
        ev = my_event_init(MY_EVENT_POINTER_UP);
        ev.u.pointer.x = gx + to_x;
        ev.u.pointer.y = gy + w->rect.h / 2;
        ev.u.pointer.button = 1u;
        (void)my_event_dispatch(&win->dispatcher, &ev);
    }
}

TEST(audio_page_selects_by_dragging_the_waveform)
{
    static i16 pcm[1000u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *wave;
    u32 b = 0u, e = 0u, i, w;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    for (i = 0u; i < 1000u; i++) pcm[i] = (i16)i;
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 1000u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    break_editor_shell_tick(shell);
    wave = find(shell, "editor-audio-waveform");
    ASSERT_NOT_NULL(wave);
    w = (u32)wave->rect.w;
    /* drag right: [press, release] with the release frame included */
    {
        const u32 from = (u32)((u64)(w / 4u) * 1000u / w);
        const u32 to = (u32)((u64)(w / 2u) * 1000u / w);
        pointer_drag(shell, wave, (int32_t)(w / 4u), (int32_t)(w / 2u), true);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
        ASSERT_EQ(b, from);
        ASSERT_EQ(e, to + 1u);
    }
    /* the cursor stays at the press, so Play plays the selection */
    ASSERT_EQ(break_editor_shell_audio_cursor_frames(shell), b);
    /* drag left: the same range, whichever way it is dragged */
    {
        u32 b2 = 0u, e2 = 0u;
        pointer_drag(shell, wave, (int32_t)(w / 2u), (int32_t)(w / 4u), true);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_EQ(b2, b);
        ASSERT_EQ(e2, e);
    }
    /* the selection updates while the button is still down */
    pointer_drag(shell, wave, 0, (int32_t)(w / 8u), false);
    ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_EQ(b, 0u);
    ASSERT_EQ(e, (u32)((u64)(w / 8u) * 1000u / w) + 1u);
    /* a release without moving is a plain click: seek, no selection */
    pointer_drag(shell, wave, (int32_t)(w / 2u), (int32_t)(w / 2u), true);
    ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b, &e));
    ASSERT_TRUE(break_editor_shell_audio_cursor_frames(shell) >= 490u);
    /* switching the tab mid-drag ends it: later moves select nothing */
    {
        my_window_t *win = break_editor_shell_window(shell);
        int32_t gx = 0, gy = 0;
        my_event_t ev;
        u32 b2 = 0u, e2 = 0u;
        pointer_drag(shell, wave, 0, (int32_t)(w / 8u), false);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
        ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 0u));
        shell_paint(shell);
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_MOVE);
        ev.u.pointer.x = gx + (int32_t)(w / 2u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_EQ(b2, b);
        ASSERT_EQ(e2, e);
        ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
        shell_paint(shell);
        ASSERT_FALSE(break_editor_shell_audio_seek(shell, 0u)); /* clears nothing */
        pointer_drag(shell, wave, (int32_t)(w / 2u), (int32_t)(w / 2u), true);
        ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b2, &e2));
    }
    /* a second press without a release re-anchors instead of extending */
    {
        u32 b2 = 0u, e2 = 0u;
        pointer_drag(shell, wave, 0, (int32_t)(w / 4u), false);
        pointer_drag(shell, wave, (int32_t)(w / 2u), (int32_t)((w * 3u) / 4u), true);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_EQ(b2, (u32)((u64)(w / 2u) * 1000u / w));
        ASSERT_EQ(e2, (u32)((u64)((w * 3u) / 4u) * 1000u / w) + 1u);
        pointer_drag(shell, wave, 1, 1, true); /* back to no selection */
        ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b2, &e2));
    }
    /* a reset mid-drag ends it: the next move selects nothing */
    {
        my_window_t *win = break_editor_shell_window(shell);
        int32_t gx = 0, gy = 0;
        my_event_t ev;
        u32 b2 = 0u, e2 = 0u;
        pointer_drag(shell, wave, 0, (int32_t)(w / 4u), false);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_TRUE(break_editor_doc_reset(doc));
        break_editor_shell_tick(shell);
        ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b2, &e2));
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_MOVE);
        ev.u.pointer.x = gx + (int32_t)(w / 2u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 1000u));
        break_editor_shell_tick(shell);
    }
    /* the release applies its own x, not just the last move's */
    {
        my_window_t *win = break_editor_shell_window(shell);
        int32_t gx = 0, gy = 0;
        my_event_t ev;
        u32 b2 = 0u, e2 = 0u;
        pointer_drag(shell, wave, (int32_t)(w / 4u), (int32_t)(w / 2u), false);
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_UP);
        ev.u.pointer.x = gx + (int32_t)((w * 3u) / 4u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        ev.u.pointer.button = 1u;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_EQ(b2, (u32)((u64)(w / 4u) * 1000u / w));
        ASSERT_EQ(e2, (u32)((u64)((w * 3u) / 4u) * 1000u / w) + 1u);
    }
    /* a non-primary release still ends the drag: the dispatcher drops the
     * grab on any UP, so a later move must not select */
    {
        my_window_t *win = break_editor_shell_window(shell);
        int32_t gx = 0, gy = 0;
        my_event_t ev;
        u32 b2 = 0u, e2 = 0u;
        pointer_drag(shell, wave, 0, (int32_t)(w / 8u), false);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_UP);
        ev.u.pointer.x = gx + (int32_t)(w / 8u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        ev.u.pointer.button = 3u; /* a right-button release */
        (void)my_event_dispatch(&win->dispatcher, &ev);
        /* a release carries no grab to check, so the non-primary one has to
         * end the drag by itself: a later primary release must not apply
         * its own x on top of the range */
        ev = my_event_init(MY_EVENT_POINTER_UP);
        ev.u.pointer.x = gx + (int32_t)(w / 2u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        ev.u.pointer.button = 1u;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_EQ(b2, b);
        ASSERT_EQ(e2, e);
        /* and neither does a move, the grab having gone away */
        ev = my_event_init(MY_EVENT_POINTER_MOVE);
        ev.u.pointer.x = gx + (int32_t)((w * 3u) / 4u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_EQ(b2, b);
        ASSERT_EQ(e2, e);
    }
    /* a press on another widget takes the grab: the waveform never sees an
     * UP, so a later hover move must not select either */
    {
        my_window_t *win = break_editor_shell_window(shell);
        my_widget_t *play = find(shell, "editor-audio-play");
        int32_t gx = 0, gy = 0, px = 0, py = 0;
        my_event_t ev;
        u32 b2 = 0u, e2 = 0u;
        ASSERT_NOT_NULL(play);
        pointer_drag(shell, wave, 0, (int32_t)(w / 8u), false);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b, &e));
        my_widget_local_to_global(play, &px, &py);
        ev = my_event_init(MY_EVENT_POINTER_DOWN);
        ev.u.pointer.x = px + play->rect.w / 2;
        ev.u.pointer.y = py + play->rect.h / 2;
        ev.u.pointer.button = 1u;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ev = my_event_init(MY_EVENT_POINTER_UP); /* Play's own release */
        ev.u.pointer.x = px + play->rect.w / 2;
        ev.u.pointer.y = py + play->rect.h / 2;
        ev.u.pointer.button = 1u;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        break_editor_shell_tick(shell);
        /* now a hover move over the waveform, with nothing pressed */
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_MOVE);
        ev.u.pointer.x = gx + (int32_t)(w / 2u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_EQ(b2, b);
        ASSERT_EQ(e2, e);
    }
    /* an attachment change mid-drag ends it on the next move, not only on
     * the next press: the old anchor must not meet the new clip */
    {
        my_window_t *win = break_editor_shell_window(shell);
        int32_t gx = 0, gy = 0;
        my_event_t ev;
        u32 b2 = 0u, e2 = 0u;
        pointer_drag(shell, wave, 0, (int32_t)(w / 8u), false);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_TRUE(break_editor_doc_audio_trim(doc, 0u, 500u)); /* no tick */
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_MOVE);
        ev.u.pointer.x = gx + (int32_t)(w / 2u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ASSERT_TRUE(break_editor_undo(doc));
        break_editor_shell_tick(shell);
    }
    /* dragging back onto the anchor clears the selection again */
    {
        my_window_t *win = break_editor_shell_window(shell);
        int32_t gx = 0, gy = 0;
        my_event_t ev;
        u32 b2 = 0u, e2 = 0u;
        pointer_drag(shell, wave, (int32_t)(w / 4u), (int32_t)(w / 2u), false);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_MOVE);
        ev.u.pointer.x = gx + (int32_t)(w / 4u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ev = my_event_init(MY_EVENT_POINTER_UP);
        ev.u.pointer.x = gx + (int32_t)(w / 4u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        ev.u.pointer.button = 1u;
        (void)my_event_dispatch(&win->dispatcher, &ev);
    }
    /* a Shift press during a live drag ends the drag: its range survives */
    {
        my_window_t *win = break_editor_shell_window(shell);
        int32_t gx = 0, gy = 0;
        my_event_t ev;
        u32 b2 = 0u, e2 = 0u, b3 = 0u, e3 = 0u;
        pointer_drag(shell, wave, (int32_t)(w / 8u), (int32_t)(w / 4u), false);
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_DOWN);
        ev.u.pointer.x = gx + (int32_t)((w * 3u) / 4u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        ev.u.pointer.button = 1u;
        ev.u.pointer.modifiers = MY_KEYMOD_SHIFT;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b2, &e2));
        ev = my_event_init(MY_EVENT_POINTER_MOVE);
        ev.u.pointer.x = gx + (int32_t)(w / 2u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_TRUE(break_editor_shell_audio_selection(shell, &b3, &e3));
        ASSERT_EQ(b3, b2); /* the move did not re-anchor at the old drag */
        ASSERT_EQ(e3, e2);
        ev = my_event_init(MY_EVENT_POINTER_UP);
        ev.u.pointer.x = gx + (int32_t)(w / 2u);
        ev.u.pointer.y = gy + wave->rect.h / 2;
        ev.u.pointer.button = 1u;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        pointer_drag(shell, wave, 1, 1, true); /* back to no selection */
        ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b2, &e2));
    }
    /* a move without a press does not select */
    {
        my_window_t *win = break_editor_shell_window(shell);
        int32_t gx = 0, gy = 0;
        my_event_t ev;
        my_widget_local_to_global(wave, &gx, &gy);
        ev = my_event_init(MY_EVENT_POINTER_MOVE);
        ev.u.pointer.x = gx + 10;
        ev.u.pointer.y = gy + wave->rect.h / 2;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_FALSE(break_editor_shell_audio_selection(shell, &b, &e));
    }
    shell_paint(shell);
    /* destroying the shell mid-drag must not touch freed panel state */
    pointer_drag(shell, wave, 0, (int32_t)(w / 4u), false);
    break_editor_shell_destroy(shell);
}

/* Fade / Normalize on the selection or the whole clip (design
 * 2026-11-19-editor-audio-range-effects). */
TEST(audio_page_fades_and_normalizes_the_selection_or_clip)
{
    static i16 pcm[800u];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *fade, *norm;
    const i16 *now;
    u32 i;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_FALSE(break_editor_shell_audio_normalize(shell));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "audio edit failed\n");
    for (i = 0u; i < 800u; i++) pcm[i] = 1000;
    ASSERT_TRUE(break_editor_doc_audio_attach(doc, 8000u, 1u, pcm, 800u));
    break_editor_shell_tick(shell);
    fade = find(shell, "editor-audio-fade");
    norm = find(shell, "editor-audio-normalize");
    ASSERT_TRUE(fade && norm);
    ASSERT_STR_EQ(((const my_button_t *)fade)->text, "Fade");
    ASSERT_STR_EQ(((const my_button_t *)norm)->text, "Normalize");
    /* Normalize with a selection: only the selection reaches -1 dBFS */
    ASSERT_TRUE(break_editor_shell_audio_select(shell, 200u, 400u));
    emit_click(norm);
    now = break_editor_doc_audio_samples(doc);
    ASSERT_EQ(now[199], 1000);
    ASSERT_TRUE(now[200] > 29000 && now[399] > 29000);
    ASSERT_EQ(now[400], 1000);
    ASSERT_FALSE(break_editor_shell_audio_selection(shell, NULL, NULL));
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_editor_doc_audio_samples(doc)[300], 1000);
    /* Fade without a selection: the whole clip, 10 ms = 80 frames each end */
    emit_click(fade);
    now = break_editor_doc_audio_samples(doc);
    ASSERT_TRUE(now[0] < 50);
    ASSERT_EQ(now[400], 1000);
    ASSERT_TRUE(now[799] < 50);
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_editor_doc_audio_samples(doc)[0], 1000);
    /* the toolbar leaves room for the info label at the default size */
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 4u));
    shell_paint(shell);
    ASSERT_TRUE(find(shell, "editor-audio-info")->rect.w > 200);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_STR_EQ(((const my_button_t *)fade)->text,
                  "\xE6\xB7\xA1\xE5\x85\xA5\xE6\xB7\xA1\xE5\x87\xBA"); /* 淡入淡出 */
    ASSERT_STR_EQ(((const my_button_t *)norm)->text,
                  "\xE5\xBD\x92\xE4\xB8\x80\xE5\x8C\x96"); /* 归一化 */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    break_editor_shell_destroy(shell);
}

/* The editor applies its JetBrains New UI dark sheet at shell create
 * (editor_theme.c): widgets resolve the palette through the real cascade. */
TEST(shell_applies_the_new_ui_dark_theme)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *w;
    ASSERT_NOT_NULL(shell);
    w = find(shell, "editor-toolbar");
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_BG_WINDOW);
    w = find(shell, "editor-remove-button");
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_BG_WINDOW);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_HOVER, "bg_color", 0u),
              BREAK_EDITOR_THEME_HOVER);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "fg_color", 0u),
              BREAK_EDITOR_THEME_TEXT);
    ASSERT_EQ(my_widget_style_get_int(w, MY_STATE_NORMAL, "round_radius", -1), 4);
    w = find(shell, "editor-add-button");
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_ACCENT);
    w = find(shell, "editor-outliner");
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_BG_CONTENT);
    w = find(shell, "editor-console");
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_BG_CONTENT);
    w = find(shell, "editor-status");
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "fg_color", 0u),
              BREAK_EDITOR_THEME_TEXT_SECONDARY);
    /* a focused edit borrows the HOVER slot (my_edit.h): accent border */
    w = find(shell, "editor-palette-edit");
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "border_color", 0u),
              BREAK_EDITOR_THEME_BORDER_STRONG);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_HOVER, "border_color", 0u),
              BREAK_EDITOR_THEME_ACCENT);
    /* labels sit on their panel: no light base-theme bg */
    w = find(shell, "editor-outliner-label");
    ASSERT_NOT_NULL(w);
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 1u) &
                  0xFFu,
              0u);
    /* the sheet survives a language switch (panels are retranslated, not
     * rebuilt) */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    w = find(shell, "editor-add-button");
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_ACCENT);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    break_editor_shell_destroy(shell);
}

/* Real pointer input must reach the floating palette's rows: myui's hit
 * test skips floating children with no on_event vtable slot, and the
 * palette is a plain container, so row clicks used to land on the widgets
 * underneath. */
TEST(palette_row_click_via_pointer_switches_language)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_window_t *win;
    my_widget_t *row;
    int32_t gx = 0, gy = 0;
    my_event_t ev;
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    /* filter so the target row is the first, fully visible one */
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "Chinese"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    shell_paint(shell);
    row = list_row_by_text(find(shell, "editor-palette-list"),
                           "Language: \xE4\xB8\xAD\xE6\x96\x87 (Chinese)");
    ASSERT_NOT_NULL(row);
    my_widget_local_to_global(row, &gx, &gy);
    gx += row->rect.w / 2;
    gy += row->rect.h / 2;
    win = break_editor_shell_window(shell);
    ev = my_event_init(MY_EVENT_POINTER_DOWN);
    ev.u.pointer.x = gx;
    ev.u.pointer.y = gy;
    ev.u.pointer.button = 1u;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ev = my_event_init(MY_EVENT_POINTER_UP);
    ev.u.pointer.x = gx;
    ev.u.pointer.y = gy;
    ev.u.pointer.button = 1u;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ASSERT_EQ(break_editor_i18n_lang(), BREAK_EDITOR_LANG_ZH_CN);
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    /* i18n is process-global: leave it in English for the later cases */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    break_editor_shell_destroy(shell);
}

/* Keys dispatched through the real event dispatcher must still reach the
 * shell root while the palette is open: the palette consumes pointer events
 * only. */
TEST(palette_escape_via_event_dispatcher_closes)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_window_t *win;
    my_event_t ev;
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    shell_paint(shell);
    ASSERT_TRUE(break_editor_shell_palette_is_open(shell));
    win = break_editor_shell_window(shell);
    ev = my_event_init(MY_EVENT_KEY_DOWN);
    ev.u.key.key = MY_KEY_ESCAPE;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    break_editor_shell_destroy(shell);
}

/* Theme switch: the palette's "Theme: Light" applies the New UI light sheet
 * through the real cascade and repaints; "Theme: Dark" restores it. The
 * self-painting viewport surround follows the mode. */
TEST(theme_switches_between_dark_and_light)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *w;
    my_window_t *win;
    my_lcd_t *lcd;
    const uint8_t *pixels, *p;
    uint32_t stride;
    int32_t gx = 0, gy = 0;
    ASSERT_NOT_NULL(shell);
    ASSERT_FALSE(break_editor_theme_is_light());
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "Theme: Light"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_TRUE(break_editor_theme_is_light());
    w = find(shell, "editor-toolbar");
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_LIGHT_BG_WINDOW);
    w = find(shell, "editor-console");
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_LIGHT_BG_CONTENT);
    w = find(shell, "editor-remove-button");
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "fg_color", 0u),
              BREAK_EDITOR_THEME_LIGHT_TEXT);
    /* the accent button keeps its colour in both modes */
    w = find(shell, "editor-add-button");
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_ACCENT);
    /* painted: the viewport placeholder is the light content colour */
    shell_paint(shell);
    win = break_editor_shell_window(shell);
    lcd = my_pal_window_get_lcd(win->pal_window);
    pixels = my_lcd_mem_get_buffer(lcd);
    stride = my_lcd_mem_get_stride(lcd);
    w = find(shell, "editor-viewport");
    ASSERT_NOT_NULL(w);
    my_widget_local_to_global(w, &gx, &gy);
    p = pixels + (uint32_t)(gy + w->rect.h / 2) * stride +
        (uint32_t)(gx + w->rect.w / 2) * 4u;
    ASSERT_TRUE(p[0] == 0xffu && p[1] == 0xffu && p[2] == 0xffu);
    /* and back */
    ASSERT_TRUE(break_editor_shell_set_theme(shell, false));
    ASSERT_FALSE(break_editor_theme_is_light());
    w = find(shell, "editor-toolbar");
    ASSERT_EQ(my_widget_style_get_color(w, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_BG_WINDOW);
    ASSERT_FALSE(break_editor_shell_set_theme(NULL, true));
    break_editor_shell_destroy(shell);
}

/* Tool-window tabs (design 2026-10-29-editor-tool-window-tabs-design.md):
 * the bottom area (Console / Lua) and the right diagnostics area
 * (Profiler / Network / Render) each show one page at a time behind a tab
 * strip. */
static my_widget_t *tab_at(my_widget_t *strip, usize i) {
    return strip != NULL && i < my_widget_child_count(strip)
               ? my_widget_get_child(strip, i)
               : NULL;
}

static bool tab_is_active(my_widget_t *tab) {
    const char *cls = my_widget_get_style_class(tab);
    return cls != NULL && strcmp(cls, "active") == 0;
}

static void pointer_click(BreakEditorShell *shell, my_widget_t *w) {
    my_window_t *win = break_editor_shell_window(shell);
    int32_t gx = 0, gy = 0;
    my_event_t ev;
    ASSERT_NOT_NULL(w);
    my_widget_local_to_global(w, &gx, &gy);
    gx += w->rect.w / 2;
    gy += w->rect.h / 2;
    ev = my_event_init(MY_EVENT_POINTER_DOWN);
    ev.u.pointer.x = gx;
    ev.u.pointer.y = gy;
    ev.u.pointer.button = 1u;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ev = my_event_init(MY_EVENT_POINTER_UP);
    ev.u.pointer.x = gx;
    ev.u.pointer.y = gy;
    ev.u.pointer.button = 1u;
    (void)my_event_dispatch(&win->dispatcher, &ev);
}

TEST(tool_window_tabs_show_one_page_per_area)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *bottom_tabs, *diag_tabs, *console, *lua, *profiler, *network,
        *render, *diag;
    ASSERT_NOT_NULL(shell);
    break_editor_shell_tick(shell);
    shell_paint(shell);
    bottom_tabs = find(shell, "editor-bottom-tabs");
    diag_tabs = find(shell, "editor-diag-tabs");
    ASSERT_NOT_NULL(bottom_tabs);
    ASSERT_NOT_NULL(diag_tabs);
    ASSERT_EQ(my_widget_child_count(bottom_tabs), 5u);
    ASSERT_EQ(my_widget_child_count(diag_tabs), 3u);
    ASSERT_STR_EQ(((const my_button_t *)tab_at(bottom_tabs, 0u))->text, "Console");
    ASSERT_STR_EQ(((const my_button_t *)tab_at(bottom_tabs, 1u))->text, "Lua");
    ASSERT_STR_EQ(((const my_button_t *)tab_at(bottom_tabs, 2u))->text, "Flow");
    ASSERT_STR_EQ(((const my_button_t *)tab_at(bottom_tabs, 3u))->text, "Plugins");
    ASSERT_STR_EQ(((const my_button_t *)tab_at(bottom_tabs, 4u))->text, "Audio");
    ASSERT_STR_EQ(((const my_button_t *)tab_at(diag_tabs, 0u))->text, "Profiler");
    ASSERT_STR_EQ(((const my_button_t *)tab_at(diag_tabs, 1u))->text, "Network");
    ASSERT_STR_EQ(((const my_button_t *)tab_at(diag_tabs, 2u))->text, "Render");
    console = find(shell, "editor-console");
    lua = find(shell, "editor-lua-panel");
    profiler = find(shell, "editor-profiler-panel");
    network = find(shell, "editor-network-panel");
    render = find(shell, "editor-render-panel");
    diag = find(shell, "editor-diag-row");
    ASSERT_TRUE(console && lua && profiler && network && render && diag);
    /* defaults: Console, Profiler */
    ASSERT_EQ(break_editor_shell_active_tab(shell, 0u), 0u);
    ASSERT_EQ(break_editor_shell_active_tab(shell, 1u), 0u);
    ASSERT_TRUE(console->visible && !lua->visible);
    ASSERT_TRUE(profiler->visible && !network->visible && !render->visible);
    ASSERT_TRUE(tab_is_active(tab_at(bottom_tabs, 0u)));
    ASSERT_FALSE(tab_is_active(tab_at(bottom_tabs, 1u)));
    /* themed: the active tab sits on the content colour, the others on the
     * window colour */
    ASSERT_EQ(my_widget_style_get_color(tab_at(bottom_tabs, 0u), MY_STATE_NORMAL,
                                        "bg_color", 0u),
              BREAK_EDITOR_THEME_BG_CONTENT);
    ASSERT_EQ(my_widget_style_get_color(tab_at(bottom_tabs, 1u), MY_STATE_NORMAL,
                                        "bg_color", 0u),
              BREAK_EDITOR_THEME_BG_WINDOW);
    /* the active page fills its area under the strip */
    ASSERT_TRUE(profiler->rect.y >= diag_tabs->rect.y + diag_tabs->rect.h);
    ASSERT_EQ(profiler->rect.w, diag->rect.w);
    ASSERT_TRUE(profiler->rect.h >= diag->rect.h - diag_tabs->rect.h - 4);
    ASSERT_TRUE(console->rect.h + find(shell, "editor-console-panel")->rect.h >=
                find(shell, "editor-bottom")->rect.h - bottom_tabs->rect.h - 4);
    /* real pointer click on a tab switches the page */
    pointer_click(shell, tab_at(diag_tabs, 2u));
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_active_tab(shell, 1u), 2u);
    ASSERT_TRUE(render->visible && !profiler->visible && !network->visible);
    ASSERT_TRUE(tab_is_active(tab_at(diag_tabs, 2u)));
    ASSERT_FALSE(tab_is_active(tab_at(diag_tabs, 0u)));
    ASSERT_EQ(render->rect.w, diag->rect.w);
    pointer_click(shell, tab_at(bottom_tabs, 1u));
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_active_tab(shell, 0u), 1u);
    ASSERT_TRUE(lua->visible && !console->visible);
    /* API, bounds */
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 1u, 1u));
    ASSERT_TRUE(network->visible && !render->visible);
    ASSERT_FALSE(break_editor_shell_select_tab(shell, 1u, 3u));
    ASSERT_FALSE(break_editor_shell_select_tab(shell, 0u, 5u));
    ASSERT_FALSE(break_editor_shell_select_tab(shell, 2u, 0u));
    ASSERT_FALSE(break_editor_shell_select_tab(NULL, 0u, 0u));
    ASSERT_EQ(break_editor_shell_active_tab(shell, 1u), 1u);
    /* hidden panels keep refreshing (weak lists stay valid) */
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_render_row_count(shell), 1u);
    /* labels follow the language */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_STR_EQ(((const my_button_t *)tab_at(bottom_tabs, 0u))->text,
                  "\xE6\x8E\xA7\xE5\x88\xB6\xE5\x8F\xB0"); /* 控制台 */
    ASSERT_STR_EQ(((const my_button_t *)tab_at(diag_tabs, 1u))->text,
                  "\xE7\xBD\x91\xE7\xBB\x9C"); /* 网络 */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    break_editor_shell_destroy(shell);
}

/* UI preferences persist: theme, language and active tabs written by one
 * shell are applied by the next (editor_settings.h). An explicit --lang
 * (keep_current_lang) wins over the stored language. */
TEST(settings_persist_theme_language_and_tabs_across_shells)
{
    char path[256];
    BreakEditorShell *shell;
    FILE *f;
    test_tmp(path, sizeof(path), "editor_shell_settings.ini");
    remove(path);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, false));
    /* missing file: defaults, nothing written yet */
    ASSERT_FALSE(break_editor_theme_is_light());
    f = fopen(path, "rb");
    ASSERT_TRUE(f == NULL);
    ASSERT_TRUE(break_editor_shell_set_theme(shell, true));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 1u, 2u));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 1u));
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    break_editor_shell_destroy(shell);
    /* reset process-global UI state like a fresh run */
    (void)break_editor_i18n_set_lang(BREAK_EDITOR_LANG_EN_US);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_set_theme(shell, false));
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, false));
    ASSERT_TRUE(break_editor_theme_is_light());
    ASSERT_EQ(break_editor_shell_active_tab(shell, 1u), 2u);
    ASSERT_EQ(break_editor_shell_active_tab(shell, 0u), 1u);
    ASSERT_EQ(break_editor_i18n_lang(), BREAK_EDITOR_LANG_ZH_CN);
    ASSERT_TRUE(find(shell, "editor-render-panel")->visible);
    /* the Plugins page (bottom tab 3) is stored and restored too */
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 3u));
    break_editor_shell_destroy(shell);
    (void)break_editor_i18n_set_lang(BREAK_EDITOR_LANG_EN_US);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, false));
    ASSERT_EQ(break_editor_shell_active_tab(shell, 0u), 3u);
    ASSERT_TRUE(find(shell, "editor-plugins-panel")->visible);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 1u));
    break_editor_shell_destroy(shell);
    /* --lang given: stored language ignored, the rest still applied */
    (void)break_editor_i18n_set_lang(BREAK_EDITOR_LANG_EN_US);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    ASSERT_EQ(break_editor_i18n_lang(), BREAK_EDITOR_LANG_EN_US);
    ASSERT_TRUE(break_editor_theme_is_light());
    /* bounds */
    ASSERT_FALSE(break_editor_shell_use_settings(shell, "", false));
    ASSERT_FALSE(break_editor_shell_use_settings(shell, NULL, false));
    ASSERT_FALSE(break_editor_shell_use_settings(NULL, path, false));
    /* leave global state as the other cases expect */
    ASSERT_TRUE(break_editor_shell_set_theme(shell, false));
    break_editor_shell_destroy(shell);
    remove(path);
}

/* Editing an inspector field with real input: click the field, move to the
 * end of its text, type characters and press Enter — all through the event
 * dispatcher. The value commits as one undoable set_field command. */
TEST(inspector_field_edits_through_real_key_events)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *field;
    f32 x = -1.0f;
    const char *typed = "2.75";
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    emit_click(find(shell, "editor-component-add-64"));
    shell_paint(shell);
    field = find(shell, "editor-field-64-0");
    ASSERT_NOT_NULL(field);
    pointer_click(shell, field);
    shell_paint(shell);
    /* the field shows "0"; select-all is not implied, so clear it first */
    dispatch_key_event(shell, MY_KEY_END);
    dispatch_key_event(shell, MY_KEY_BACKSPACE);
    for (const char *c = typed; *c != '\0'; c++) {
        dispatch_key_event(shell, (u32)(unsigned char)*c);
    }
    ASSERT_STR_EQ(my_edit_get_text(field), typed);
    dispatch_key_event(shell, MY_KEY_RETURN);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        break_editor_shell_doc(shell), break_editor_shell_selected(shell),
        BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &x));
    ASSERT_TRUE(x == 2.75f);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        break_editor_shell_doc(shell), break_editor_shell_selected(shell),
        BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &x));
    ASSERT_TRUE(x == 0.0f);
    break_editor_shell_destroy(shell);
}

/* Delete removes the selected entity; Ctrl+D duplicates it (with its
 * transform) and selects the copy. Both through the real key dispatcher
 * with the shell root focused, and both undoable. */
TEST(delete_and_ctrl_d_shortcuts)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorEntityId src, dup;
    f32 x = 0.0f;
    ASSERT_NOT_NULL(shell);
    add_transformed_entity(shell, 1.25f, 0.0f, 0.0f);
    src = break_editor_shell_selected(shell);
    ASSERT_TRUE(break_editor_entity_id_valid(src));
    my_event_dispatcher_set_focus(&break_editor_shell_window(shell)->dispatcher,
                                  break_editor_shell_root(shell));
    {
        my_window_t *win = break_editor_shell_window(shell);
        my_event_t ev = my_event_init(MY_EVENT_KEY_DOWN);
        ev.u.key.key = 'd';
        ev.u.key.modifiers = MY_KEYMOD_CTRL;
        (void)my_event_dispatch(&win->dispatcher, &ev);
    }
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 2u);
    dup = break_editor_shell_selected(shell);
    ASSERT_TRUE(break_editor_entity_id_valid(dup));
    ASSERT_FALSE(break_editor_entity_id_eq(dup, src));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        break_editor_shell_doc(shell), dup, BREAK_EDITOR_COMPONENT_TRANSFORM,
        0u, &x));
    ASSERT_TRUE(x == 1.25f);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "duplicate") != NULL);
    dispatch_key_event(shell, MY_KEY_DELETE);
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    ASSERT_FALSE(break_editor_entity_id_valid(break_editor_shell_selected(shell)));
    /* nothing selected: Delete and Ctrl+D are bounded no-ops */
    dispatch_key_event(shell, MY_KEY_DELETE);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'd', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    /* both undo */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 2u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    /* With focus on a clicked outliner row (real pointer), Ctrl+D then
     * Delete must both reach the shell: the duplicate rebinds the list,
     * and the recycled row must not take key focus out of the shell. */
    {
        my_widget_t *row;
        my_window_t *win = break_editor_shell_window(shell);
        my_event_t ev;
        u32 before;
        shell_paint(shell);
        row = my_widget_get_child(find(shell, "editor-outliner"), 0u);
        ASSERT_NOT_NULL(row);
        pointer_click(shell, row);
        ASSERT_TRUE(break_editor_entity_id_valid(break_editor_shell_selected(shell)));
        before = (u32)break_editor_shell_outliner_count(shell);
        ev = my_event_init(MY_EVENT_KEY_DOWN);
        ev.u.key.key = 'd';
        ev.u.key.modifiers = MY_KEYMOD_CTRL;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        shell_paint(shell);
        ASSERT_EQ(break_editor_shell_outliner_count(shell), before + 1u);
        dispatch_key_event(shell, MY_KEY_DELETE);
        ASSERT_EQ(break_editor_shell_outliner_count(shell), before);
    }
    /* the palette lists it too */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "Duplicate"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    break_editor_shell_destroy(shell);
}

/* Opening a scene given on the command line: an existing file is LOADED
 * (so a later Ctrl+S re-saves its content, not an empty document over
 * it); a missing file only becomes the save target (new scene); a corrupt
 * file is NOT made the save target, so Ctrl+S cannot clobber it. */
TEST(open_scene_loads_existing_and_targets_missing)
{
    char path[512], sidecar[600], missing[512], corrupt[512];
    BreakEditorShell *shell;
    test_tmp(path, sizeof(path), "editor_shell_open.bscn");
    snprintf(sidecar, sizeof(sidecar), "%s.editor.json", path);
    test_tmp(missing, sizeof(missing), "editor_shell_open_missing.bscn");
    test_tmp(corrupt, sizeof(corrupt), "editor_shell_open_corrupt.bscn");
    remove(missing);
    /* author a scene with two entities */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    break_editor_shell_destroy(shell);

    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_open_scene(shell, path));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 2u);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), path);
    break_editor_shell_destroy(shell);

    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_open_scene(shell, missing));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 0u);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), missing);
    break_editor_shell_destroy(shell);

    ASSERT_TRUE(write_text_file(corrupt, "not a scene"));
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_FALSE(break_editor_shell_open_scene(shell, corrupt));
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), "");
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    {
        usize n = 0;
        FILE *f = fopen(corrupt, "rb");
        char buf[32];
        ASSERT_NOT_NULL(f);
        n = fread(buf, 1u, sizeof(buf), f);
        fclose(f);
        ASSERT_EQ(n, 11u); /* untouched */
    }
    ASSERT_FALSE(break_editor_shell_open_scene(NULL, path));
    ASSERT_FALSE(break_editor_shell_open_scene(shell, NULL));
    break_editor_shell_destroy(shell);
    remove(path);
    remove(sidecar);
    remove(corrupt);
}

/* Closing with unsaved changes: the first request is refused (a console
 * line and the status bar say so); a second request discards. Any edit in
 * between re-arms the guard; a clean document closes at once. */
TEST(close_request_guards_unsaved_changes)
{
    char path[512], sidecar[600];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_request_close(shell)); /* clean */
    emit_click(find(shell, "editor-add-button"));
    ASSERT_FALSE(break_editor_shell_request_close(shell));
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "unsaved") != NULL);
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "unsaved") != NULL);
    /* an edit after the warning re-arms it */
    emit_click(find(shell, "editor-add-button"));
    ASSERT_FALSE(break_editor_shell_request_close(shell));
    ASSERT_TRUE(break_editor_shell_request_close(shell)); /* second: discard */
    /* saving clears the need */
    test_tmp(path, sizeof(path), "editor_shell_close.bscn");
    snprintf(sidecar, sizeof(sidecar), "%s.editor.json", path);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_request_close(shell));
    ASSERT_TRUE(break_editor_shell_request_close(NULL)); /* nothing to guard */
    break_editor_shell_destroy(shell);
    remove(path);
    remove(sidecar);
}

/* Snap toggle: Ctrl+G (and the palette's "Toggle snapping") flips the
 * gizmo snap between off and the defaults (0.25 units, 15 degrees, 0.1
 * scale); the tool label shows it; the choice is persisted. */
TEST(snap_toggle_sets_gizmo_steps_and_persists)
{
    char path[256];
    BreakEditorShell *shell;
    f32 t = -1.0f, r = -1.0f, sc = -1.0f;
    test_tmp(path, sizeof(path), "editor_shell_snap.ini");
    remove(path);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    break_editor_gizmo_get_snap(break_editor_shell_gizmo(shell), &t, &r, &sc);
    ASSERT_TRUE(t == 0.0f && r == 0.0f && sc == 0.0f);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'g', MY_KEYMOD_CTRL));
    break_editor_gizmo_get_snap(break_editor_shell_gizmo(shell), &t, &r, &sc);
    ASSERT_FLOAT_EQ(t, 0.25f, 0.0f);
    ASSERT_FLOAT_EQ(r, 15.0f, 0.0f);
    ASSERT_FLOAT_EQ(sc, 0.1f, 0.0f);
    ASSERT_TRUE(strstr(break_editor_shell_tool_text(shell), "Snap") != NULL);
    break_editor_shell_destroy(shell);
    /* the next shell comes back with snapping on */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    break_editor_gizmo_get_snap(break_editor_shell_gizmo(shell), &t, &r, &sc);
    ASSERT_FLOAT_EQ(t, 0.25f, 0.0f);
    /* palette entry toggles it off */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "snapping"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    break_editor_gizmo_get_snap(break_editor_shell_gizmo(shell), &t, &r, &sc);
    ASSERT_TRUE(t == 0.0f && r == 0.0f && sc == 0.0f);
    ASSERT_TRUE(strstr(break_editor_shell_tool_text(shell), "Snap") == NULL);
    break_editor_shell_destroy(shell);
    remove(path);
}

/* Viewport stats overlay: a short line (entities, selected, draws, FBO
 * size) painted over the top-left of the viewport; the palette toggles it
 * and the choice persists. */
TEST(viewport_stats_overlay_text_toggles_and_persists)
{
    char path[256];
    BreakEditorShell *shell;
    const char *t;
    test_tmp(path, sizeof(path), "editor_shell_stats.ini");
    remove(path);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    ASSERT_TRUE(break_editor_shell_viewport_stats_visible(shell));
    t = break_editor_shell_viewport_overlay_text(shell);
    ASSERT_NOT_NULL(t);
    ASSERT_TRUE(strstr(t, "Entities 0") != NULL);
    ASSERT_TRUE(strstr(t, "Selected 0") != NULL);
    ASSERT_TRUE(strstr(t, "Draws ") != NULL);
    add_transformed_entity(shell, 0.0f, 0.0f, 0.0f);
    t = break_editor_shell_viewport_overlay_text(shell);
    ASSERT_TRUE(strstr(t, "Entities 1") != NULL);
    ASSERT_TRUE(strstr(t, "Selected 1") != NULL);
    /* translated with the UI */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    t = break_editor_shell_viewport_overlay_text(shell);
    ASSERT_TRUE(strstr(t, "实体 1") != NULL);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    /* the palette toggles it off; the text is empty then */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "viewport stats"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_FALSE(break_editor_shell_viewport_stats_visible(shell));
    ASSERT_STR_EQ(break_editor_shell_viewport_overlay_text(shell), "");
    break_editor_shell_destroy(shell);
    /* the next shell comes back with it off */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    ASSERT_FALSE(break_editor_shell_viewport_stats_visible(shell));
    break_editor_shell_destroy(shell);
    remove(path);
}

/* Ctrl+P paints the palette over the shell and its focused edit shows the
 * accent focus ring (soft LCD, full-window repaint). */
TEST(palette_paints_with_focused_edit_ring)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_window_t *win;
    my_lcd_t *lcd;
    const uint8_t *pixels;
    uint32_t stride;
    my_widget_t *edit;
    int32_t gx = 0, gy = 0;
    const uint8_t *p;
    ASSERT_NOT_NULL(shell);
    shell_paint(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_is_open(shell));
    shell_paint(shell);
    win = break_editor_shell_window(shell);
    lcd = my_pal_window_get_lcd(win->pal_window);
    ASSERT_NOT_NULL(lcd);
    pixels = my_lcd_mem_get_buffer(lcd);
    stride = my_lcd_mem_get_stride(lcd);
    edit = find(shell, "editor-palette-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_TRUE(edit->rect.w > 0 && edit->rect.h > 0);
    my_widget_local_to_global(edit, &gx, &gy);
    /* top border row, a quarter in from the left */
    p = pixels + (uint32_t)gy * stride + (uint32_t)(gx + edit->rect.w / 4) * 4u;
    printf("    (palette edit at %d,%d %dx%d top px %02x%02x%02x)\n", gx, gy,
           edit->rect.w, edit->rect.h, p[0], p[1], p[2]);
    ASSERT_TRUE((p[0] == 0x35u && p[1] == 0x74u && p[2] == 0xf0u) ||
                (p[0] == 0xf0u && p[1] == 0x74u && p[2] == 0x35u));
    break_editor_shell_destroy(shell);
}

/* The outliner row of the selected entity carries the "selected" class and
 * resolves the selection tint; other rows keep the content background.
 * Covers both selection paths: a row click (select_index, no list refresh)
 * and add/remove (refresh_all rebinds rows). */
static usize outliner_selected_rows(my_widget_t *list, my_widget_t **out) {
    usize i, n = my_widget_child_count(list), hits = 0u;
    for (i = 0u; i < n; i++) {
        my_widget_t *row = my_widget_get_child(list, i);
        const char *cls = my_widget_get_style_class(row);
        if (cls != NULL && strcmp(cls, "selected") == 0) {
            if (out != NULL) *out = row;
            hits++;
        }
    }
    return hits;
}

TEST(outliner_highlights_the_selected_row)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *list;
    my_widget_t *row = NULL;
    my_widget_t *other;
    BreakEditorEntityId id;
    const char *name = NULL;
    char first[BREAK_EDITOR_NAME_CAPACITY];
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    emit_click(find(shell, "editor-add-button"));
    shell_paint(shell);
    list = find(shell, "editor-outliner");
    ASSERT_NOT_NULL(list);
    ASSERT_TRUE(break_editor_doc_entity_at(break_editor_shell_doc(shell), 0u,
                                           &id, &name));
    snprintf(first, sizeof(first), "%s", name);
    /* add selects the new entity (index 1): exactly one highlighted row */
    ASSERT_EQ(outliner_selected_rows(list, &row), 1u);
    ASSERT_EQ(my_widget_style_get_color(row, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_SELECTION);
    other = list_row_by_text(list, first);
    ASSERT_NOT_NULL(other);
    ASSERT_TRUE(other != row);
    ASSERT_EQ(my_widget_style_get_color(other, MY_STATE_NORMAL, "bg_color", 0u),
              BREAK_EDITOR_THEME_BG_CONTENT);
    /* clicking the first row moves the highlight */
    emit_click(other);
    ASSERT_EQ(outliner_selected_rows(list, &row), 1u);
    ASSERT_TRUE(row == other);
    /* removing the selection clears every highlight */
    emit_click(find(shell, "editor-remove-button"));
    shell_paint(shell);
    ASSERT_EQ(outliner_selected_rows(list, NULL), 0u);
    break_editor_shell_destroy(shell);
}

/* The asset browser's filter box: typing extensions (CSV, case-folded by
 * the model) narrows the listing after Enter; directories and ".." stay;
 * an empty filter shows everything again. Real key events into the edit. */
/* Multi-select: Ctrl+click on outliner rows toggles entities in and out of
 * the selection (the last one clicked is the primary: gizmo + inspector);
 * a plain click selects only that row. Every selected row carries the
 * "selected" class. Delete removes all selected entities as ONE undo step;
 * Ctrl+D duplicates the primary only. */
static void mod_click_row(BreakEditorShell *shell, my_widget_t *row, u8 mods);
static void ctrl_click_row(BreakEditorShell *shell, my_widget_t *row) {
    mod_click_row(shell, row, MY_KEYMOD_CTRL);
}

static void mod_click_row(BreakEditorShell *shell, my_widget_t *row, u8 mods) {
    my_window_t *win = break_editor_shell_window(shell);
    int32_t gx = 0, gy = 0;
    my_event_t ev;
    my_widget_local_to_global(row, &gx, &gy);
    gx += row->rect.w / 2;
    gy += row->rect.h / 2;
    ev = my_event_init(MY_EVENT_POINTER_DOWN);
    ev.u.pointer.x = gx;
    ev.u.pointer.y = gy;
    ev.u.pointer.button = 1u;
    ev.u.pointer.modifiers = mods;
    (void)my_event_dispatch(&win->dispatcher, &ev);
    ev = my_event_init(MY_EVENT_POINTER_UP);
    ev.u.pointer.x = gx;
    ev.u.pointer.y = gy;
    ev.u.pointer.button = 1u;
    ev.u.pointer.modifiers = mods;
    (void)my_event_dispatch(&win->dispatcher, &ev);
}

TEST(outliner_ctrl_click_multi_select_and_group_delete)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *list;
    u32 depth;
    ASSERT_NOT_NULL(shell);
    for (int i = 0; i < 4; i++) emit_click(find(shell, "editor-add-button"));
    shell_paint(shell);
    list = find(shell, "editor-outliner");
    ASSERT_EQ(break_editor_shell_selection_count(shell), 1u);
    pointer_click(shell, my_widget_get_child(list, 0u));
    /* rows 0..2 are fully visible in the 800x480 test window (row 3 is
     * clipped by the list's height) */
    ctrl_click_row(shell, my_widget_get_child(list, 1u));
    ctrl_click_row(shell, my_widget_get_child(list, 2u));
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    ASSERT_EQ(outliner_selected_rows(list, NULL), 3u);
    /* the last one clicked is primary */
    {
        BreakEditorEntityId id;
        const char *name = NULL;
        ASSERT_TRUE(break_editor_doc_entity_at(break_editor_shell_doc(shell), 2u,
                                               &id, &name));
        ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), id));
    }
    /* Ctrl+click again toggles one out */
    ctrl_click_row(shell, my_widget_get_child(list, 1u));
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u);
    ASSERT_EQ(outliner_selected_rows(list, NULL), 2u);
    /* Delete: both (rows 0 and 2) go, one undo step brings both back */
    depth = break_editor_cmd_stack_undo_count(
        break_editor_doc_stack(break_editor_shell_doc(shell)));
    my_event_dispatcher_set_focus(&break_editor_shell_window(shell)->dispatcher,
                                  break_editor_shell_root(shell));
    dispatch_key_event(shell, MY_KEY_DELETE);
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 2u);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    ASSERT_EQ(break_editor_cmd_stack_undo_count(
                  break_editor_doc_stack(break_editor_shell_doc(shell))),
              depth + 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 4u);
    /* a plain click resets to one */
    shell_paint(shell);
    ctrl_click_row(shell, my_widget_get_child(list, 0u));
    ctrl_click_row(shell, my_widget_get_child(list, 1u));
    pointer_click(shell, my_widget_get_child(list, 2u));
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 1u);
    ASSERT_EQ(outliner_selected_rows(list, NULL), 1u);
    break_editor_shell_destroy(shell);
}

/* Shift+click selects the contiguous outliner range from the anchor (the
 * last plain or Ctrl click) to the clicked row, inclusive, in either
 * direction; Shift+Ctrl adds the range to the current selection. */
TEST(outliner_shift_click_selects_a_range)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *list;
    ASSERT_NOT_NULL(shell);
    for (int i = 0; i < 3; i++) emit_click(find(shell, "editor-add-button"));
    shell_paint(shell);
    list = find(shell, "editor-outliner");
    pointer_click(shell, my_widget_get_child(list, 0u));
    mod_click_row(shell, my_widget_get_child(list, 2u), MY_KEYMOD_SHIFT);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    ASSERT_EQ(outliner_selected_rows(list, NULL), 3u);
    {
        BreakEditorEntityId id;
        const char *name = NULL;
        ASSERT_TRUE(break_editor_doc_entity_at(break_editor_shell_doc(shell), 2u,
                                               &id, &name));
        ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), id));
    }
    /* backwards from a new anchor: a fresh range (not added to the old) */
    pointer_click(shell, my_widget_get_child(list, 1u));
    mod_click_row(shell, my_widget_get_child(list, 0u), MY_KEYMOD_SHIFT);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u);
    /* Shift+Ctrl adds the range to the current selection */
    pointer_click(shell, my_widget_get_child(list, 2u));
    mod_click_row(shell, my_widget_get_child(list, 1u),
                  MY_KEYMOD_SHIFT | MY_KEYMOD_CTRL);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u); /* {2} + {1,2} */
    mod_click_row(shell, my_widget_get_child(list, 0u),
                  MY_KEYMOD_SHIFT | MY_KEYMOD_CTRL);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    break_editor_shell_destroy(shell);
}

/* With two entities selected (Ctrl+click), dragging the gizmo X handle
 * moves both by the same amount; one Ctrl+Z puts both back. */
TEST(gizmo_drag_moves_every_selected_entity)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId first, second;
    my_widget_t *list, *vp;
    BreakEditorGizmoHandle handles[4];
    f32 local[2], center[3], x1 = 0.0f, x2 = 0.0f;
    const char *unused = NULL;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    first = break_editor_doc_add_entity(doc, "first");
    second = break_editor_doc_add_entity(doc, "second");
    ASSERT_TRUE(break_editor_doc_add_component(doc, first,
                                               BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_add_component(doc, second,
                                               BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_set_field_f32(
        doc, second, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, 2.0f));
    break_editor_shell_refresh(shell);
    (void)unused;
    shell_paint(shell);
    list = find(shell, "editor-outliner");
    pointer_click(shell, my_widget_get_child(list, 1u));
    ctrl_click_row(shell, my_widget_get_child(list, 0u)); /* primary: first */
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u);
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), first));
    break_editor_shell_tick(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'w', 0u));
    ASSERT_EQ(break_editor_gizmo_handles(break_editor_shell_gizmo(shell),
                                         handles, 4u), 4u);
    for (int k = 0; k < 3; k++) {
        center[k] = 0.5f * (handles[0].aabb_min[k] + handles[0].aabb_max[k]);
    }
    ASSERT_TRUE(project_to_viewport(shell, vp, center, local));
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, local[0], local[1], 1u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, local[0] + 40.0f, local[1],
                     0u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, local[0] + 40.0f, local[1],
                     1u, 0u, 0);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, first, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &x1));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, second, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &x2));
    ASSERT_TRUE(x1 > 0.01f);
    ASSERT_FLOAT_EQ(x2 - 2.0f, x1, 1e-5f);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, first, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &x1));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, second, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &x2));
    ASSERT_FLOAT_EQ(x1, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(x2, 2.0f, 1e-6f);
    break_editor_shell_destroy(shell);
}

TEST(viewport_box_drag_selects_entities_inside)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId a, b, c;
    my_widget_t *vp;
    f32 pa[2], pb[2], pc[2];
    f32 wa[3] = {0.0f, 0.0f, 0.0f}, wb[3] = {1.0f, 0.0f, 0.0f};
    f32 wc[3] = {0.0f, 1.2f, 0.0f};
    f32 lo_x, lo_y, hi_x, hi_y;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    a = break_editor_doc_add_entity(doc, "a");
    b = break_editor_doc_add_entity(doc, "b");
    c = break_editor_doc_add_entity(doc, "c");
    ASSERT_TRUE(break_editor_doc_add_component(doc, a, BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_add_component(doc, b, BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_add_component(doc, c, BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, b, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, 1.0f));
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, c, BREAK_EDITOR_COMPONENT_TRANSFORM, 1u, 1.2f));
    for (u32 k = 6u; k < 9u; k++) {
        ASSERT_TRUE(break_editor_doc_set_field_f32(doc, a, BREAK_EDITOR_COMPONENT_TRANSFORM, k, 0.2f));
        ASSERT_TRUE(break_editor_doc_set_field_f32(doc, b, BREAK_EDITOR_COMPONENT_TRANSFORM, k, 0.2f));
        ASSERT_TRUE(break_editor_doc_set_field_f32(doc, c, BREAK_EDITOR_COMPONENT_TRANSFORM, k, 0.2f));
    }
    break_editor_shell_refresh(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_NOT_NULL(vp);
    ASSERT_TRUE(project_to_viewport(shell, vp, wa, pa));
    ASSERT_TRUE(project_to_viewport(shell, vp, wb, pb));
    ASSERT_TRUE(project_to_viewport(shell, vp, wc, pc));
    /* a box around a and b that stops short of c (c sits above a) */
    lo_x = pa[0] - 0.5f * (pb[0] - pa[0]);
    hi_x = pb[0] + 0.5f * (pb[0] - pa[0]);
    lo_y = pa[1] - 0.5f * (pa[1] - pc[1]);
    hi_y = pa[1] + 0.5f * (pa[1] - pc[1]);
    ASSERT_TRUE(lo_y > pc[1]);
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, hi_x, hi_y, 1u, 0u, 0);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, lo_x, lo_y, 0u, 0u, 0);
    ASSERT_TRUE(break_editor_shell_viewport_box_active(shell));
    viewport_pointer(shell, MY_EVENT_POINTER_UP, lo_x, lo_y, 1u, 0u, 0);
    ASSERT_FALSE(break_editor_shell_viewport_box_active(shell));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u);
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), a));

    /* Ctrl+box around c adds it; the earlier two stay selected */
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, pc[0] - 20.0f, pc[1] - 20.0f,
                     1u, MY_KEYMOD_CTRL, 0);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, pc[0] + 20.0f, lo_y - 1.0f,
                     0u, MY_KEYMOD_CTRL, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, pc[0] + 20.0f, lo_y - 1.0f,
                     1u, MY_KEYMOD_CTRL, 0);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), c));

    /* a box over empty space selects nothing; a plain click clears too */
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, 2.0f, 2.0f, 1u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_MOVE, 30.0f, 30.0f, 0u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, 30.0f, 30.0f, 1u, 0u, 0);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    break_editor_shell_destroy(shell);
}

static void dispatch_key_up_event(BreakEditorShell *shell, u32 key) {
    my_window_t *win = break_editor_shell_window(shell);
    my_event_t ev = my_event_init(MY_EVENT_KEY_UP);
    ev.u.key.key = key;
    (void)my_event_dispatch(&win->dispatcher, &ev);
}

TEST(viewport_right_drag_flies_with_wasd)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorCamera *cam;
    my_widget_t *vp;
    f32 step, cx, cy;
    ASSERT_NOT_NULL(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    cam = break_editor_shell_camera(shell);
    ASSERT_NOT_NULL(vp);
    ASSERT_NOT_NULL(cam);
    cam->pitch = 0.0f; /* level camera: forward is exactly -Z */
    step = break_editor_camera_fly_step(cam);
    cx = 0.5f * (f32)vp->rect.w;
    cy = 0.5f * (f32)vp->rect.h;

    /* without the right button W is the translate tool and nothing flies */
    dispatch_key_event(shell, 'w');
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell), BREAK_EDITOR_GIZMO_TRANSLATE);
    dispatch_key_up_event(shell, 'w');
    dispatch_key_event(shell, 'q');
    dispatch_key_up_event(shell, 'q');
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell), BREAK_EDITOR_GIZMO_NONE);
    break_editor_shell_fly_advance(shell, 1.0f);
    ASSERT_FLOAT_EQ(cam->target[2], 0.0f, 0.0f);

    /* right button held: W flies forward (-Z at yaw 0) and leaves the tool */
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, cx, cy, 3u, 0u, 0);
    dispatch_key_event(shell, 'w');
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell), BREAK_EDITOR_GIZMO_NONE);
    break_editor_shell_fly_advance(shell, 0.5f);
    ASSERT_FLOAT_EQ(cam->target[2], -0.5f * step, 1e-5f);
    /* D adds right (+X); both held move diagonally */
    dispatch_key_event(shell, 'd');
    break_editor_shell_fly_advance(shell, 0.5f);
    ASSERT_FLOAT_EQ(cam->target[2], -1.0f * step, 1e-5f);
    ASSERT_FLOAT_EQ(cam->target[0], 0.5f * step, 1e-5f);
    dispatch_key_up_event(shell, 'w');
    dispatch_key_up_event(shell, 'd');
    /* E rises, Q sinks */
    dispatch_key_event(shell, 'e');
    break_editor_shell_fly_advance(shell, 1.0f);
    ASSERT_FLOAT_EQ(cam->target[1], step, 1e-5f);
    dispatch_key_up_event(shell, 'e');
    break_editor_shell_fly_advance(shell, 1.0f);
    ASSERT_FLOAT_EQ(cam->target[1], step, 1e-5f);
    /* releasing the button drops any key still held */
    dispatch_key_event(shell, 's');
    viewport_pointer(shell, MY_EVENT_POINTER_UP, cx, cy, 3u, 0u, 0);
    break_editor_shell_fly_advance(shell, 1.0f);
    ASSERT_FLOAT_EQ(cam->target[2], -1.0f * step, 1e-5f);
    ASSERT_EQ(break_editor_shell_gizmo_mode(shell), BREAK_EDITOR_GIZMO_NONE);
    /* flying is view state */
    ASSERT_EQ(break_editor_cmd_stack_undo_count(
                  break_editor_doc_stack(break_editor_shell_doc(shell))), 0u);
    break_editor_shell_destroy(shell);
}

TEST(focus_key_frames_every_selected_entity)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId first, second;
    BreakEditorCamera *cam;
    my_widget_t *list;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    first = break_editor_doc_add_entity(doc, "first");
    second = break_editor_doc_add_entity(doc, "second");
    ASSERT_TRUE(break_editor_doc_add_component(doc, first,
                                               BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_add_component(doc, second,
                                               BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_set_field_f32(
        doc, first, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, -4.0f));
    ASSERT_TRUE(break_editor_doc_set_field_f32(
        doc, second, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, 4.0f));
    break_editor_shell_refresh(shell);
    shell_paint(shell);
    list = find(shell, "editor-outliner");
    pointer_click(shell, my_widget_get_child(list, 0u));
    ctrl_click_row(shell, my_widget_get_child(list, 1u));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'f', 0u));
    cam = break_editor_shell_camera(shell);
    /* the pivot lands between the two, far enough back to see both */
    ASSERT_FLOAT_EQ(cam->target[0], 0.0f, 1e-5f);
    ASSERT_TRUE(cam->distance > 4.0f / 0.5773503f);
    /* a single selection still frames just that entity */
    pointer_click(shell, my_widget_get_child(list, 1u));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'f', 0u));
    ASSERT_FLOAT_EQ(cam->target[0], 4.0f, 1e-5f);
    break_editor_shell_destroy(shell);
}

TEST(ctrl_a_selects_all_and_escape_clears)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *list;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "a")));
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "b")));
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "c")));
    break_editor_shell_refresh(shell);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'a', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    list = find(shell, "editor-outliner");
    ASSERT_EQ(outliner_selected_rows(list, NULL), 3u);
    /* Delete after select-all removes everything as one undo step */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_DELETE, 0u));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 3u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'a', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    /* Escape (palette closed) clears the selection */
    dispatch_key_event(shell, MY_KEY_ESCAPE);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    ASSERT_EQ(outliner_selected_rows(list, NULL), 0u);
    /* with the palette open Escape closes it and keeps the selection */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'a', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_ESCAPE, 0u));
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    /* Ctrl+A in a focused text field selects its text, not entities */
    ASSERT_TRUE(break_editor_shell_select_ids(shell, NULL, 0u, false));
    {
        my_widget_t *edit = find(shell, "editor-assets-filter");
        my_window_t *win = break_editor_shell_window(shell);
        my_event_t ev = my_event_init(MY_EVENT_KEY_DOWN);
        ASSERT_NOT_NULL(edit);
        my_event_dispatcher_set_focus(&win->dispatcher, edit);
        ev.u.key.key = 'a';
        ev.u.key.modifiers = MY_KEYMOD_CTRL;
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
        my_event_dispatcher_set_focus(&win->dispatcher,
                                      break_editor_shell_root(shell));
        (void)my_event_dispatch(&win->dispatcher, &ev);
        ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    }
    break_editor_shell_destroy(shell);
}

TEST(arrow_keys_walk_the_outliner_selection)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId e[3];
    my_widget_t *list;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    e[0] = break_editor_doc_add_entity(doc, "a");
    e[1] = break_editor_doc_add_entity(doc, "b");
    e[2] = break_editor_doc_add_entity(doc, "c");
    break_editor_shell_refresh(shell);
    shell_paint(shell);
    list = find(shell, "editor-outliner");
    /* nothing selected: Down picks the first row, Up the last */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_DOWN, 0u));
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[0]));
    (void)break_editor_shell_select_ids(shell, NULL, 0u, false);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_UP, 0u));
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[2]));
    /* walk and clamp at the ends */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_DOWN, 0u));
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[2]));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_UP, 0u));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_UP, 0u));
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[0]));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_UP, 0u));
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[0]));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 1u);
    ASSERT_EQ(outliner_selected_rows(list, NULL), 1u);
    /* Shift extends from the anchor (row 0) */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_DOWN, MY_KEYMOD_SHIFT));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_DOWN, MY_KEYMOD_SHIFT));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 3u);
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[2]));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_UP, MY_KEYMOD_SHIFT));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u);
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[1]));
    /* a plain arrow collapses back to one */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_DOWN, 0u));
    ASSERT_EQ(break_editor_shell_selection_count(shell), 1u);
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[2]));
    /* arrows typed into a text field (Lua console history) stay there */
    {
        my_window_t *win = break_editor_shell_window(shell);
        my_widget_t *edit = find(shell, "editor-lua-edit");
        ASSERT_NOT_NULL(edit);
        my_event_dispatcher_set_focus(&win->dispatcher, edit);
        dispatch_key_event(shell, MY_KEY_UP);
        ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[2]));
        my_event_dispatcher_set_focus(&win->dispatcher,
                                      break_editor_shell_root(shell));
        dispatch_key_event(shell, MY_KEY_UP);
        ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[1]));
        dispatch_key_event(shell, MY_KEY_DOWN);
    }
    /* the open palette keeps the arrows for itself */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_UP, 0u));
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), e[2]));
    break_editor_shell_destroy(shell);
}

TEST(ctrl_d_duplicates_every_selected_entity)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "a")));
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "b")));
    break_editor_shell_refresh(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'a', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'd', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 4u);
    /* the copies become the selection */
    ASSERT_EQ(break_editor_shell_selection_count(shell), 2u);
    {
        BreakEditorEntityId id;
        const char *name = NULL;
        ASSERT_TRUE(break_editor_doc_entity_at(doc, 2u, &id, &name));
        ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), id));
    }
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    break_editor_shell_destroy(shell);
}

TEST(focus_without_selection_frames_the_whole_scene)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId a, b;
    BreakEditorCamera *cam;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    cam = break_editor_shell_camera(shell);
    /* empty scene: F says so and leaves the camera alone */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'f', 0u));
    ASSERT_FLOAT_EQ(cam->target[0], 0.0f, 0.0f);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell),
                       "nothing to focus") != NULL);
    a = break_editor_doc_add_entity(doc, "a");
    b = break_editor_doc_add_entity(doc, "b");
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "bare")));
    ASSERT_TRUE(break_editor_doc_add_component(doc, a, BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_add_component(doc, b, BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, a, BREAK_EDITOR_COMPONENT_TRANSFORM, 2u, 6.0f));
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, b, BREAK_EDITOR_COMPONENT_TRANSFORM, 2u, 10.0f));
    break_editor_shell_refresh(shell);
    (void)break_editor_shell_select_ids(shell, NULL, 0u, false);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'f', 0u));
    ASSERT_FLOAT_EQ(cam->target[2], 8.0f, 1e-5f);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell),
                       "focus scene") != NULL);
    /* still nothing selected */
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    break_editor_shell_destroy(shell);
}

TEST(f2_renames_the_selected_entity)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_window_t *win;
    my_widget_t *edit;
    size_t a = 0u, b = 0u;
    ASSERT_NOT_NULL(shell);
    win = break_editor_shell_window(shell);
    /* nothing selected: F2 only logs */
    dispatch_key_event(shell, MY_KEY_F2);
    ASSERT_TRUE(win->dispatcher.focused == NULL ||
                !my_edit_is_instance(win->dispatcher.focused));
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0u));
    my_event_dispatcher_set_focus(&win->dispatcher, break_editor_shell_root(shell));
    dispatch_key_event(shell, MY_KEY_F2);
    edit = find(shell, "editor-name-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_TRUE(win->dispatcher.focused == edit);
    /* the current name is selected, so typing replaces it */
    my_edit_get_selection(edit, &a, &b);
    ASSERT_EQ(a, 0u);
    ASSERT_EQ(b, strlen(my_edit_get_text(edit)));
    ASSERT_TRUE(b > 0u);
    break_editor_shell_destroy(shell);
}

TEST(home_and_palette_reset_the_view)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorCamera *cam, start;
    ASSERT_NOT_NULL(shell);
    cam = break_editor_shell_camera(shell);
    start = *cam;
    ASSERT_TRUE(start.pitch > 0.0f);
    break_editor_camera_orbit(cam, 40.0f, 10.0f);
    break_editor_camera_pan(cam, 30.0f, 0.0f);
    break_editor_camera_zoom(cam, 3.0f);
    ASSERT_TRUE(cam->yaw != start.yaw);
    dispatch_key_event(shell, MY_KEY_HOME);
    ASSERT_TRUE(memcmp(cam, &start, sizeof(start)) == 0);
    break_editor_camera_orbit(cam, 40.0f, 10.0f);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "reset view"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_TRUE(memcmp(cam, &start, sizeof(start)) == 0);
    /* view state: nothing on the undo stack */
    ASSERT_EQ(break_editor_cmd_stack_undo_count(
                  break_editor_doc_stack(break_editor_shell_doc(shell))), 0u);
    break_editor_shell_destroy(shell);
}

TEST(digit_keys_snap_to_front_right_top_views)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorCamera *cam;
    f32 target[3] = {1.0f, 2.0f, 3.0f};
    ASSERT_NOT_NULL(shell);
    cam = break_editor_shell_camera(shell);
    memcpy(cam->target, target, sizeof(target));
    cam->distance = 7.0f;
    cam->yaw = 0.3f;
    cam->pitch = 0.2f;
    dispatch_key_event(shell, '1');
    ASSERT_FLOAT_EQ(cam->yaw, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(cam->pitch, 0.0f, 0.0f);
    dispatch_key_event(shell, '2');
    ASSERT_FLOAT_EQ(cam->yaw, 1.5707963f, 1e-6f);
    ASSERT_FLOAT_EQ(cam->pitch, 0.0f, 0.0f);
    dispatch_key_event(shell, '3');
    ASSERT_FLOAT_EQ(cam->yaw, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(cam->pitch, BREAK_EDITOR_CAMERA_PITCH_LIMIT, 1e-6f);
    /* orientation only: pivot and distance are kept */
    ASSERT_TRUE(memcmp(cam->target, target, sizeof(target)) == 0);
    ASSERT_FLOAT_EQ(cam->distance, 7.0f, 0.0f);
    /* digits typed into a text field stay there */
    {
        my_window_t *win = break_editor_shell_window(shell);
        my_widget_t *edit = find(shell, "editor-lua-edit");
        ASSERT_NOT_NULL(edit);
        my_event_dispatcher_set_focus(&win->dispatcher, edit);
        dispatch_key_event(shell, '1');
        ASSERT_FLOAT_EQ(cam->pitch, BREAK_EDITOR_CAMERA_PITCH_LIMIT, 1e-6f);
    }
    break_editor_shell_destroy(shell);
}

TEST(h_hides_the_selection_alt_h_shows_all)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    BreakEditorEntityId a, b;
    my_widget_t *vp;
    f32 pa[2], wa[3] = {0.0f, 0.0f, 0.0f};
    u32 depth;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    a = break_editor_doc_add_entity(doc, "a");
    b = break_editor_doc_add_entity(doc, "b");
    ASSERT_TRUE(break_editor_doc_add_component(doc, a, BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_add_component(doc, b, BREAK_EDITOR_COMPONENT_TRANSFORM));
    ASSERT_TRUE(break_editor_doc_set_field_f32(doc, b, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, 5.0f));
    break_editor_shell_refresh(shell);
    shell_paint(shell);
    vp = break_editor_shell_viewport_widget(shell);
    ASSERT_TRUE(project_to_viewport(shell, vp, wa, pa));
    ASSERT_TRUE(break_editor_shell_select_id(shell, a));
    break_editor_doc_clear_dirty(doc);
    depth = break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'h', 0u));
    ASSERT_TRUE(break_editor_shell_entity_hidden(shell, a));
    /* view state: no command, document untouched */
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc)), depth);
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    ASSERT_FALSE(break_editor_shell_entity_hidden(shell, b));
    ASSERT_EQ(break_editor_shell_hidden_count(shell), 1u);
    /* hiding drops it from the selection; a click where it was misses */
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, pa[0], pa[1], 1u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, pa[0], pa[1], 1u, 0u, 0);
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    /* F with nothing selected frames only the visible entity */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'f', 0u));
    ASSERT_FLOAT_EQ(break_editor_shell_camera(shell)->target[0], 5.0f, 1e-5f);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'h', MY_KEYMOD_ALT));
    ASSERT_EQ(break_editor_shell_hidden_count(shell), 0u);
    dispatch_key_event(shell, MY_KEY_HOME); /* F moved the camera */
    ASSERT_TRUE(project_to_viewport(shell, vp, wa, pa));
    viewport_pointer(shell, MY_EVENT_POINTER_DOWN, pa[0], pa[1], 1u, 0u, 0);
    viewport_pointer(shell, MY_EVENT_POINTER_UP, pa[0], pa[1], 1u, 0u, 0);
    ASSERT_TRUE(break_editor_entity_id_eq(break_editor_shell_selected(shell), a));
    /* a removed entity leaves the hidden set */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'h', 0u));
    ASSERT_EQ(break_editor_shell_hidden_count(shell), 1u);
    ASSERT_TRUE(break_editor_doc_remove_entity(doc, a));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_hidden_count(shell), 0u);
    break_editor_shell_destroy(shell);
}

TEST(hidden_entities_are_dimmed_in_the_outliner)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *list, *r0, *r1;
    const char *c0;
    ASSERT_NOT_NULL(shell);
    emit_click(find(shell, "editor-add-button"));
    emit_click(find(shell, "editor-add-button"));
    shell_paint(shell);
    list = find(shell, "editor-outliner");
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0u));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'h', 0u));
    shell_paint(shell);
    r0 = my_widget_get_child(list, 0u);
    r1 = my_widget_get_child(list, 1u);
    c0 = my_widget_get_style_class(r0);
    ASSERT_NOT_NULL(c0);
    ASSERT_STR_EQ(c0, "hidden");
    ASSERT_EQ(my_widget_style_get_color(r0, MY_STATE_NORMAL, "fg_color", 0u),
              BREAK_EDITOR_THEME_TEXT_DISABLED);
    ASSERT_TRUE(my_widget_get_style_class(r1) == NULL);
    /* selecting a hidden row shows the selection; it dims again after */
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0u));
    ASSERT_STR_EQ(my_widget_get_style_class(r0), "selected");
    ASSERT_TRUE(break_editor_shell_select_index(shell, 1u));
    ASSERT_STR_EQ(my_widget_get_style_class(r0), "hidden");
    /* Alt+H clears the mark */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'h', MY_KEYMOD_ALT));
    ASSERT_TRUE(my_widget_get_style_class(r0) == NULL);
    break_editor_shell_destroy(shell);
}

TEST(window_title_names_the_scene_and_marks_unsaved_changes)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char path[256], want[512];
    const char *base;
    ASSERT_NOT_NULL(shell);
    ASSERT_STR_EQ(break_editor_shell_window_title(shell),
                  "Untitled - Break Scene Editor");
    emit_click(find(shell, "editor-add-button"));
    ASSERT_STR_EQ(break_editor_shell_window_title(shell),
                  "* Untitled - Break Scene Editor");
    test_tmp(path, sizeof(path), "editor_title_scene.bscn");
    remove(path);
    base = strrchr(path, '/') != NULL ? strrchr(path, '/') + 1 : path;
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    snprintf(want, sizeof(want), "* %s - Break Scene Editor", base);
    ASSERT_STR_EQ(break_editor_shell_window_title(shell), want);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    ASSERT_STR_EQ(break_editor_shell_window_title(shell), want + 2);
    /* translated with the UI */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    snprintf(want, sizeof(want), "%s - Break 场景编辑器", base);
    ASSERT_STR_EQ(break_editor_shell_window_title(shell), want);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    /* the counter only changes when the title does (the host retitles on it) */
    {
        u32 rev;
        (void)break_editor_shell_window_title(shell);
        rev = break_editor_shell_window_title_revision(shell);
        (void)break_editor_shell_window_title(shell);
        ASSERT_EQ(break_editor_shell_window_title_revision(shell), rev);
        emit_click(find(shell, "editor-add-button"));
        (void)break_editor_shell_window_title(shell);
        ASSERT_TRUE(break_editor_shell_window_title_revision(shell) != rev);
    }
    remove(path);
    snprintf(want, sizeof(want), "%s.editor.json", path);
    remove(want);
    break_editor_shell_destroy(shell);
}

TEST(assets_panel_filter_box_narrows_the_listing)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char dir[512], sub[600], f1[700], f2[700], f3[700];
    my_widget_t *box, *list;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_filter");
    TEST_MKDIR(dir);
    snprintf(sub, sizeof(sub), "%s/sub", dir);
    TEST_MKDIR(sub);
    snprintf(f1, sizeof(f1), "%s/a.bscn", dir);
    snprintf(f2, sizeof(f2), "%s/b.png", dir);
    snprintf(f3, sizeof(f3), "%s/c.txt", dir);
    ASSERT_TRUE(write_text_file(f1, "a"));
    ASSERT_TRUE(write_text_file(f2, "b"));
    ASSERT_TRUE(write_text_file(f3, "c"));
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 5u);
    shell_paint(shell);
    box = find(shell, "editor-assets-filter");
    ASSERT_NOT_NULL(box);
    pointer_click(shell, box);
    {
        my_window_t *win = break_editor_shell_window(shell);
        my_event_t ev = my_event_init(MY_EVENT_IME_COMMIT);
        ev.u.ime.text = "bscn, PNG";
        (void)my_event_dispatch(&win->dispatcher, &ev);
    }
    dispatch_key_event(shell, MY_KEY_RETURN);
    shell_paint(shell);
    /* .. + sub/ + a.bscn + b.png */
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 4u);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list_row_by_text(list, "a.bscn"));
    ASSERT_NOT_NULL(list_row_by_text(list, "b.png"));
    ASSERT_TRUE(list_row_by_text(list, "c.txt") == NULL);
    /* the filter survives navigation and the hot refresh */
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 4u);
    /* clearing it shows everything */
    ASSERT_EQ(my_edit_set_text(box, ""), MY_RET_OK);
    emit_activate(box);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 5u);
    break_editor_shell_destroy(shell);
    remove(f1);
    remove(f2);
    remove(f3);
    TEST_RMDIR(sub);
    TEST_RMDIR(dir);
}

TEST(assets_panel_navigation_updates_rows)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char dir[512];
    char sub[600];
    char f1[700];
    char f2[700];
    my_widget_t *list;
    my_widget_t *row;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_nav");
    TEST_MKDIR(dir);
    snprintf(sub, sizeof(sub), "%s/sub", dir);
    TEST_MKDIR(sub);
    snprintf(f1, sizeof(f1), "%s/a.txt", dir);
    snprintf(f2, sizeof(f2), "%s/inner.txt", sub);
    ASSERT_TRUE(write_text_file(f1, "a"));
    ASSERT_TRUE(write_text_file(f2, "i"));
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 3u);
    /* enter the subdirectory: rows rebind from the model's new snapshot */
    row = list_row_by_text(list, "sub/");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 2u);
    ASSERT_TRUE(strstr(break_editor_shell_assets_path_text(shell), "sub") !=
                NULL);
    shell_paint(shell);
    ASSERT_NOT_NULL(list_row_by_text(list, "inner.txt"));
    /* ".." row on top navigates back, clamped at the root */
    row = list_row_by_text(list, "..");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 3u);
    shell_paint(shell);
    ASSERT_NOT_NULL(list_row_by_text(list, "sub/"));
    /* at the root, ".." is a clamped no-op */
    row = list_row_by_text(list, "..");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 3u);
    break_editor_shell_destroy(shell);
    remove(f1);
    remove(f2);
    TEST_RMDIR(sub);
    TEST_RMDIR(dir);
}

TEST(assets_panel_bscn_activation_loads_doc_and_clears_undo)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    char dir[512];
    char scene[600];
    char sidecar[700];
    my_widget_t *list;
    my_widget_t *row;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_load");
    TEST_MKDIR(dir);
    snprintf(scene, sizeof(scene), "%s/scene.bscn", dir);
    snprintf(sidecar, sizeof(sidecar), "%s" BREAK_EDITOR_SIDECAR_SUFFIX,
             scene);
    save_fixture_scene(scene, 2u);
    doc = break_editor_shell_doc(shell);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    row = list_row_by_text(list, "scene.bscn");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    /* confirm-free load (Phase 2 documents the world swap + undo clear) */
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 2u);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "load") != NULL);
    /* the load cleared the command stack: Ctrl+Z cannot resurrect the
     * pre-load (empty) document */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    break_editor_shell_destroy(shell);
    remove(scene);
    remove(sidecar);
    TEST_RMDIR(dir);
}

/* Loading a scene from the asset browser over unsaved changes asks first:
 * the first click only warns, a second click (no edit in between) loads. */
/* Activating a .pak lists its servable entries in the console (read-only;
 * nothing is mounted or loaded). */
TEST(assets_panel_pak_activation_lists_entries)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char dir[512];
    char pak[600];
    const char *text;
    my_widget_t *list;
    my_widget_t *row;
    BreakEditorDoc *doc;
    static const VFSPakSource src[] = {
        {"scenes/main.bscn", "SCENE", 5},
        {"lua/init.lua", "return 1", 8},
    };
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_pak");
    TEST_MKDIR(dir);
    snprintf(pak, sizeof(pak), "%s/content.pak", dir);
    ASSERT_TRUE(vfs_pak_write(pak, src, 2u));
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    row = list_row_by_text(list, "content.pak");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    text = break_editor_shell_console_text(shell);
    ASSERT_TRUE(strstr(text, "content.pak") != NULL);
    ASSERT_TRUE(strstr(text, "2") != NULL);
    ASSERT_TRUE(strstr(text, "scenes/main.bscn (5 B)") != NULL);
    ASSERT_TRUE(strstr(text, "lua/init.lua (8 B)") != NULL);
    ASSERT_TRUE(strstr(text, "pak v2: 2 entries, 0 checksum failures") != NULL);
    ASSERT_TRUE(strstr(text, "not a .bscn") == NULL);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    /* long archives list 16 entries and summarize the rest */
    {
        VFSPakSource many[20];
        char names[20][16];
        u32 k;
        for (k = 0u; k < 20u; k++) {
            snprintf(names[k], sizeof(names[k]), "f%02u.txt", (unsigned)k);
            many[k].name = names[k];
            many[k].data = NULL;
            many[k].size = 0u;
        }
        ASSERT_TRUE(vfs_pak_write(pak, many, 20u));
        emit_click(list_row_by_text(find(shell, "editor-assets-list"),
                                    "content.pak"));
        text = break_editor_shell_console_text(shell);
        ASSERT_TRUE(strstr(text, "20 entries") != NULL);
        ASSERT_TRUE(strstr(text, "f15.txt") != NULL);
        ASSERT_TRUE(strstr(text, "f16.txt") == NULL);
        ASSERT_TRUE(strstr(last_console_line(text), "4 more") != NULL);
    }
    /* a v2 pak with a flipped data byte reports the failing entry count */
    {
        static const VFSPakSource two[] = {
            {"a.txt", "alpha", 5},
            {"b.txt", "beta", 4},
        };
        FILE *fp;
        int c;
        ASSERT_TRUE(vfs_pak_write(pak, two, 2u));
        fp = fopen(pak, "r+b");
        ASSERT_NOT_NULL(fp);
        ASSERT_EQ(fseek(fp, -1L, SEEK_END), 0);
        c = fgetc(fp);
        ASSERT_TRUE(c != EOF);
        ASSERT_EQ(fseek(fp, -1L, SEEK_END), 0);
        ASSERT_TRUE(fputc(c ^ 0x01, fp) != EOF);
        ASSERT_EQ(fclose(fp), 0);
        emit_click(list_row_by_text(find(shell, "editor-assets-list"),
                                    "content.pak"));
        ASSERT_TRUE(strstr(break_editor_shell_console_text(shell),
                           "pak v2: 2 entries, 1 checksum failures") != NULL);
        /* the summary is translated */
        ASSERT_TRUE(break_editor_i18n_set_lang(BREAK_EDITOR_LANG_ZH_CN));
        emit_click(list_row_by_text(find(shell, "editor-assets-list"),
                                    "content.pak"));
        text = break_editor_shell_console_text(shell);
        (void)break_editor_i18n_set_lang(BREAK_EDITOR_LANG_EN_US);
        ASSERT_TRUE(strstr(text, "pak 格式 v2：2 个条目，1 个校验失败") != NULL);
    }
    /* a v2 pak cut short by one byte: the mount drops b.txt and the
     * listing says so instead of looking clean */
    {
        static const VFSPakSource two[] = {
            {"a.txt", "alpha", 5},
            {"b.txt", "beta", 4},
        };
        unsigned char bytes[256];
        size_t len;
        FILE *fp;
        ASSERT_TRUE(vfs_pak_write(pak, two, 2u));
        fp = fopen(pak, "rb");
        ASSERT_NOT_NULL(fp);
        len = fread(bytes, 1u, sizeof(bytes), fp);
        ASSERT_EQ(fclose(fp), 0);
        ASSERT_TRUE(len > 1u && len < sizeof(bytes));
        fp = fopen(pak, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_EQ(fwrite(bytes, 1u, len - 1u, fp), len - 1u);
        ASSERT_EQ(fclose(fp), 0);
        emit_click(list_row_by_text(find(shell, "editor-assets-list"),
                                    "content.pak"));
        text = break_editor_shell_console_text(shell);
        ASSERT_TRUE(strstr(text, "pak v2: 1 entries, 0 checksum failures") != NULL);
        ASSERT_TRUE(strstr(text, "  1 entries rejected at mount") != NULL);
        ASSERT_TRUE(break_editor_i18n_set_lang(BREAK_EDITOR_LANG_ZH_CN));
        emit_click(list_row_by_text(find(shell, "editor-assets-list"),
                                    "content.pak"));
        text = break_editor_shell_console_text(shell);
        (void)break_editor_i18n_set_lang(BREAK_EDITOR_LANG_EN_US);
        ASSERT_TRUE(strstr(text, "  挂载时丢弃了 1 个条目") != NULL);
    }
    /* a v1 pak lists its entries and says it carries no checksums */
    {
        static const unsigned char v1[] = {
            0x45, 0x50, 0x41, 0x54, 1, 0, 0, 0, 1, 0, 0, 0, 6, 0, 0, 0,
            /* fnv1a("a.txt") = 0xE3BF6DFA; data at 16 + 16 + 6 = 38 */
            0xFA, 0x6D, 0xBF, 0xE3, 0, 0, 0, 0, 38, 0, 0, 0, 2, 0, 0, 0,
            'a', '.', 't', 'x', 't', 0, 'h', 'i',
        };
        FILE *fp = fopen(pak, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_EQ(fwrite(v1, 1u, sizeof(v1), fp), sizeof(v1));
        ASSERT_EQ(fclose(fp), 0);
        emit_click(list_row_by_text(find(shell, "editor-assets-list"),
                                    "content.pak"));
        text = break_editor_shell_console_text(shell);
        ASSERT_TRUE(strstr(text, "a.txt (2 B)") != NULL);
        ASSERT_TRUE(strstr(text, "pak v1: no checksums") != NULL);
        ASSERT_TRUE(strstr(last_console_line(text), "a.txt (2 B)") != NULL);
    }
    /* a corrupt pak reports a failure instead of a listing */
    {
        FILE *fp = fopen(pak, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_EQ(fwrite("JUNK", 1u, 4u, fp), (size_t)4u);
        ASSERT_EQ(fclose(fp), 0);
    }
    emit_click(list_row_by_text(find(shell, "editor-assets-list"),
                                "content.pak"));
    ASSERT_TRUE(strstr(last_console_line(break_editor_shell_console_text(shell)),
                       "content.pak") != NULL);
    break_editor_shell_destroy(shell);
    remove(pak);
    TEST_RMDIR(dir);
}

TEST(assets_panel_load_guards_unsaved_changes)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    char dir[512], scene[600], sidecar[700];
    my_widget_t *list, *row;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_guard");
    TEST_MKDIR(dir);
    snprintf(scene, sizeof(scene), "%s/scene.bscn", dir);
    snprintf(sidecar, sizeof(sidecar), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, scene);
    save_fixture_scene(scene, 2u);
    doc = break_editor_shell_doc(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_TRUE(break_editor_doc_is_dirty(doc));
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    row = list_row_by_text(list, "scene.bscn");
    ASSERT_NOT_NULL(row);
    emit_click(row);
    /* warned, nothing loaded, the edit is still there */
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell),
                       "unsaved changes") != NULL);
    /* an edit in between re-arms the warning */
    emit_click(find(shell, "editor-add-button"));
    shell_paint(shell);
    row = list_row_by_text(list, "scene.bscn");
    emit_click(row);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_FALSE(break_editor_shell_scene_path(shell)[0] != '\0' &&
                 strcmp(break_editor_shell_scene_path(shell), scene) == 0);
    /* second click with nothing new: load */
    row = list_row_by_text(list, "scene.bscn");
    emit_click(row);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), scene);
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    /* a clean document loads on the first click */
    {
        char other[600], other_side[700];
        snprintf(other, sizeof(other), "%s/other.bscn", dir);
        snprintf(other_side, sizeof(other_side), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, other);
        save_fixture_scene(other, 3u);
        ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
        shell_paint(shell);
        row = list_row_by_text(list, "other.bscn");
        ASSERT_NOT_NULL(row);
        emit_click(row);
        ASSERT_EQ(break_editor_doc_entity_count(doc), 3u);
        remove(other);
        remove(other_side);
    }
    break_editor_shell_destroy(shell);
    remove(scene);
    remove(sidecar);
    TEST_RMDIR(dir);
}

/* "save as <path>" typed into the command palette offers one entry that
 * saves there and makes it the scene path (Ctrl+S without a path points
 * the user at it). */
TEST(palette_save_as_writes_the_typed_path)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char path[256], filter[300], side[300];
    FILE *f;
    ASSERT_NOT_NULL(shell);
    test_tmp(path, sizeof(path), "editor_save_as.bscn");
    snprintf(side, sizeof(side), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, path);
    remove(path);
    remove(side);
    emit_click(find(shell, "editor-add-button"));
    /* no path yet: Ctrl+S explains how to pick one */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "save as") != NULL);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    /* the plain filter "save" still lists the static entries only */
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "save as"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 0u);
    snprintf(filter, sizeof(filter), "save as %s", path);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, filter));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    f = fopen(path, "rb");
    ASSERT_NOT_NULL(f);
    fclose(f);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), path);
    ASSERT_FALSE(break_editor_doc_is_dirty(break_editor_shell_doc(shell)));
    /* a later Ctrl+S goes to the same file */
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    ASSERT_FALSE(break_editor_doc_is_dirty(break_editor_shell_doc(shell)));
    remove(path);
    remove(side);
    break_editor_shell_destroy(shell);
}

/* "open <path>" in the command palette opens a scene the way the command
 * line does, behind the same unsaved-changes guard as the asset browser. */
TEST(palette_open_loads_the_typed_path_with_the_guard)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    char dir[512], scene[600], side[700], filter[700];
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    test_tmp(dir, sizeof(dir), "editor_palette_open");
    TEST_MKDIR(dir);
    snprintf(scene, sizeof(scene), "%s/two.bscn", dir);
    snprintf(side, sizeof(side), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, scene);
    save_fixture_scene(scene, 2u);
    snprintf(filter, sizeof(filter), "open %s", scene);
    /* clean document: loads at once */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, filter));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), scene);
    /* with an unsaved edit the first open only warns */
    emit_click(find(shell, "editor-add-button"));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 3u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, filter));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 3u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, filter));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    /* a missing file becomes the save target of a new, empty scene */
    {
        char fresh[700];
        snprintf(fresh, sizeof(fresh), "open %s/new.bscn", dir);
        ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
        ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, fresh));
        ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
        ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
        ASSERT_TRUE(strstr(break_editor_shell_scene_path(shell), "new.bscn") != NULL);
    }
    /* "open" without a path is an ordinary filter: it lists the recent
     * scenes (two.bscn opened above), no "Open scene" entry */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "open "));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "open notapath"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 0u);
    break_editor_shell_destroy(shell);
    remove(scene);
    remove(side);
    TEST_RMDIR(dir);
}

/* Ctrl+N / palette "New scene": an empty untitled document, behind the
 * unsaved-changes guard (first request warns, a repeat discards). */
TEST(new_scene_starts_empty_and_guards_unsaved_changes)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    char path[256];
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    test_tmp(path, sizeof(path), "editor_new_scene.bscn");
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'n', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u); /* warned only */
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell),
                       "unsaved changes") != NULL);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'n', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), "");
    ASSERT_EQ(break_editor_shell_selection_count(shell), 0u);
    ASSERT_STR_EQ(break_editor_shell_window_title(shell),
                  "Untitled - Break Scene Editor");
    /* clean: palette entry acts at once */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "new scene"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    break_editor_shell_destroy(shell);
}

/* Saved and loaded scenes are remembered in the settings file and listed in
 * the palette as "Open recent: <file>"; running one loads it (guarded). */
TEST(recent_scenes_are_listed_in_the_palette)
{
    char ini[256], dir[512], a[600], b[600], sa[700], sb[700];
    BreakEditorShell *shell;
    BreakEditorDoc *doc;
    test_tmp(ini, sizeof(ini), "editor_recent.ini");
    remove(ini);
    test_tmp(dir, sizeof(dir), "editor_recent_dir");
    TEST_MKDIR(dir);
    snprintf(a, sizeof(a), "%s/alpha.bscn", dir);
    snprintf(b, sizeof(b), "%s/beta.bscn", dir);
    snprintf(sa, sizeof(sa), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, a);
    snprintf(sb, sizeof(sb), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, b);
    save_fixture_scene(a, 2u);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, ini, true));
    ASSERT_TRUE(break_editor_shell_open_scene(shell, a));
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, b));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    break_editor_shell_destroy(shell);

    /* a fresh editor lists both, newest (beta) first */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, ini, true));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "open recent"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 2u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "alpha"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), a);
    /* the plain list has the static commands plus the two recents */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, ""));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 23u);
    break_editor_shell_destroy(shell);
    remove(a);
    remove(b);
    remove(sa);
    remove(sb);
    remove(ini);
    TEST_RMDIR(dir);
}

TEST(lua_panel_eval_routes_result_to_console_ring)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-lua-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "return 1+2"), MY_RET_OK);
    emit_activate(edit);
    /* Task 2 core output lands in the SHARED console ring with the lua|
     * prefix */
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "lua| 3") !=
                NULL);
    ASSERT_EQ(break_editor_shell_lua_history_count(shell), 1u);
    /* the input field is cleared for the next line */
    ASSERT_STR_EQ(my_edit_get_text(edit), "");
    break_editor_shell_destroy(shell);
}

TEST(lua_panel_spawn_updates_outliner_and_ctrl_z_reverts)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-lua-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "brk.ecs.spawn()"), MY_RET_OK);
    emit_activate(edit);
    /* the console core drains its ECS batch into undoable doc commands; the
     * outliner refresh after eval picks the new entity up */
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 0u);
    break_editor_shell_destroy(shell);
}

TEST(lua_panel_history_up_down_recall)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-lua-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "return 1"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(my_edit_set_text(edit, "return 2"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(break_editor_shell_lua_history_count(shell), 2u);
    /* Up walks newest->oldest; Down walks back; past the newest the
     * in-progress (stashed) line is restored */
    emit_key_down(edit, MY_KEY_UP);
    ASSERT_STR_EQ(my_edit_get_text(edit), "return 2");
    emit_key_down(edit, MY_KEY_UP);
    ASSERT_STR_EQ(my_edit_get_text(edit), "return 1");
    emit_key_down(edit, MY_KEY_DOWN);
    ASSERT_STR_EQ(my_edit_get_text(edit), "return 2");
    emit_key_down(edit, MY_KEY_DOWN);
    ASSERT_STR_EQ(my_edit_get_text(edit), "");
    /* Up past the oldest is a clamped no-op */
    emit_key_down(edit, MY_KEY_UP);
    emit_key_down(edit, MY_KEY_UP);
    emit_key_down(edit, MY_KEY_UP);
    ASSERT_STR_EQ(my_edit_get_text(edit), "return 1");
    break_editor_shell_destroy(shell);
}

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
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "unknown command") == NULL);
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

TEST(console_panel_tab_through_real_dispatch_completes_and_keeps_focus)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_window_t *win;
    my_widget_t *edit;
    my_event_t ev;
    ASSERT_NOT_NULL(shell);
    win = break_editor_shell_window(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(win);
    ASSERT_NOT_NULL(edit);
    shell_paint(shell);
    ASSERT_EQ(my_edit_set_text(edit, "scene.s"), MY_RET_OK);
    my_event_dispatcher_set_focus(&win->dispatcher, edit);
    ASSERT_TRUE(win->dispatcher.focused == edit);
    /* Tab goes through the real dispatcher: the edit does not consume it, so
     * without the panel swallowing it focus traversal would leave the field */
    ev = my_event_init(MY_EVENT_KEY_DOWN);
    ev.u.key.key = MY_KEY_TAB;
    ev.u.key.modifiers = 0u;
    ASSERT_TRUE(my_event_dispatch(&win->dispatcher, &ev));
    ASSERT_STR_EQ(my_edit_get_text(edit), "scene.save");
    ASSERT_TRUE(win->dispatcher.focused == edit);
    /* Shift+Tab is not completion: it still walks focus */
    ev.u.key.modifiers = MY_KEYMOD_SHIFT;
    ASSERT_TRUE(my_event_dispatch(&win->dispatcher, &ev));
    ASSERT_STR_EQ(my_edit_get_text(edit), "scene.save");
    ASSERT_TRUE(win->dispatcher.focused != edit);
    break_editor_shell_destroy(shell);
}

static BreakConsoleStatus console_test_noop(BreakConsole *console, u32 argc,
                                            const char *const *argv, void *user) {
    (void)console;
    (void)argc;
    (void)argv;
    (void)user;
    return BREAK_CONSOLE_OK;
}

/* Every line of the joined console text is valid UTF-8 and at most 127 bytes. */
static bool console_lines_valid_utf8(const char *text) {
    const unsigned char *p = (const unsigned char *)text;
    size_t line = 0u;
    while (*p != '\0') {
        unsigned char c = *p;
        size_t n = c < 0x80u ? 1u : (c & 0xE0u) == 0xC0u ? 2u
                 : (c & 0xF0u) == 0xE0u ? 3u : (c & 0xF8u) == 0xF0u ? 4u : 0u;
        if (c == '\n') {
            line = 0u;
            p++;
            continue;
        }
        if (n == 0u) {
            return false;
        }
        for (size_t i = 1u; i < n; i++) {
            if ((p[i] & 0xC0u) != 0x80u) {
                return false;
            }
        }
        line += n;
        if (line > 127u) {
            return false;
        }
        p += n;
    }
    return true;
}

TEST(console_panel_tab_logs_every_shown_candidate_in_full)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakConsoleCommandDesc desc;
    my_widget_t *edit;
    char names[9][64];
    const char *text;
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    memset(&desc, 0, sizeof(desc));
    desc.run = console_test_noop;
    for (u32 i = 0u; i < 9u; i++) {
        snprintf(names[i], sizeof(names[i]),
                 "zz.a_rather_long_console_command_name_for_wrapping_%u", i);
        desc.name = names[i];
        ASSERT_EQ(break_console_register(break_editor_shell_console(shell), &desc),
                  BREAK_CONSOLE_OK);
    }
    ASSERT_EQ(my_edit_set_text(edit, "zz."), MY_RET_OK);
    emit_key_down(edit, MY_KEY_TAB);
    text = break_editor_shell_console_text(shell);
    for (u32 i = 0u; i < 8u; i++) {
        char needle[72];
        snprintf(needle, sizeof(needle), "  %s", names[i]);
        ASSERT_TRUE(strstr(text, needle) != NULL);
    }
    ASSERT_TRUE(strstr(text, names[8]) == NULL);
    ASSERT_TRUE(console_lines_valid_utf8(text));
    break_editor_shell_destroy(shell);
}

TEST(console_ring_cuts_long_lines_on_utf8_boundaries)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    char line[256];
    const char *text;
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    /* "> echo a" + 3-byte characters: the 127-byte cut lands mid-character */
    snprintf(line, sizeof(line), "echo a");
    for (u32 i = 0u; i < 60u; i++) {
        strcat(line, "\xe4\xb8\xad");
    }
    ASSERT_EQ(my_edit_set_text(edit, line), MY_RET_OK);
    emit_activate(edit);
    text = break_editor_shell_console_text(shell);
    ASSERT_TRUE(strstr(text, "> echo a\xe4\xb8\xad") != NULL);
    ASSERT_TRUE(console_lines_valid_utf8(text));
    break_editor_shell_destroy(shell);
}

TEST(console_panel_without_core_leaves_tab_to_focus_traversal)
{
    BreakEditorShell *shell;
    my_window_t *win;
    my_widget_t *edit;
    my_event_t ev;
    break_editor_shell_fail_console_core_for_test();
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_console(shell) == NULL);
    win = break_editor_shell_window(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(win);
    ASSERT_NOT_NULL(edit);
    shell_paint(shell);
    ASSERT_EQ(my_edit_set_text(edit, "scene.s"), MY_RET_OK);
    my_event_dispatcher_set_focus(&win->dispatcher, edit);
    ev = my_event_init(MY_EVENT_KEY_DOWN);
    ev.u.key.key = MY_KEY_TAB;
    ev.u.key.modifiers = 0u;
    ASSERT_TRUE(my_event_dispatch(&win->dispatcher, &ev));
    ASSERT_STR_EQ(my_edit_get_text(edit), "scene.s");
    ASSERT_TRUE(win->dispatcher.focused != edit);
    emit_activate(edit);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "> scene.s") != NULL);
    break_editor_shell_destroy(shell);
    /* the hook is one-shot: the next shell has a console again */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_NOT_NULL(break_editor_shell_console(shell));
    break_editor_shell_destroy(shell);
}

TEST(log_warn_reaches_console_ring_after_drain)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    LOG_WARN("probe warn %d", 7);
    ASSERT_EQ(break_editor_shell_log_pending(shell), 1u);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "probe warn 7") == NULL);
    break_editor_shell_drain_log(shell);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "[WARN] test_editor_shell.c:") != NULL);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "probe warn 7") != NULL);
    ASSERT_EQ(break_editor_shell_log_pending(shell), 0u);
    break_editor_shell_destroy(shell);
    LOG_WARN("after destroy must not crash");
}

TEST(log_tick_drains_staged_records_in_order)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    const char *text;
    const char *first;
    const char *second;
    ASSERT_NOT_NULL(shell);
    LOG_ERROR("tick first");
    LOG_INFO("tick second");
    LOG_DEBUG("tick below the sink level");
    ASSERT_EQ(break_editor_shell_log_pending(shell), 2u);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_log_pending(shell), 0u);
    text = break_editor_shell_console_text(shell);
    first = strstr(text, "[ERROR] test_editor_shell.c:");
    second = strstr(text, "[INFO] test_editor_shell.c:");
    ASSERT_TRUE(first != NULL && second != NULL && first < second);
    ASSERT_TRUE(strstr(text, "tick second") != NULL);
    ASSERT_TRUE(strstr(text, "tick below the sink level") == NULL);
    break_editor_shell_destroy(shell);
}

TEST(log_long_message_is_cut_on_a_utf8_boundary)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char message[400];
    ASSERT_NOT_NULL(shell);
    snprintf(message, sizeof(message), "x");
    for (u32 i = 0u; i < 100u; i++) {
        strcat(message, "\xe4\xb8\xad");
    }
    LOG_WARN("%s", message);
    break_editor_shell_drain_log(shell);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "x\xe4\xb8\xad") != NULL);
    ASSERT_TRUE(console_lines_valid_utf8(break_editor_shell_console_text(shell)));
    break_editor_shell_destroy(shell);
}

TEST(log_stage_overflow_reports_dropped_count)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    for (u32 i = 0u; i < 70u; ++i) LOG_INFO("flood %u", i);
    ASSERT_EQ(break_editor_shell_log_pending(shell), 64u);
    break_editor_shell_drain_log(shell);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "[log] dropped 6 line(s)") != NULL);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "flood 69") != NULL);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "flood 5\n") == NULL);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "flood 7\n") != NULL);
    /* the note follows the batch: a full batch would push a leading note out
     * of the 64-line console ring */
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "[log] dropped 6 line(s)\n");
    LOG_INFO("after the flood");
    break_editor_shell_drain_log(shell);
    ASSERT_TRUE(strstr(last_console_line(break_editor_shell_console_text(shell)),
                       "after the flood") != NULL);
    break_editor_shell_destroy(shell);
}

TEST(console_log_level_commands_filter_routing)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "log.console_level error"), MY_RET_OK);
    emit_activate(edit);
    LOG_WARN("hidden warn");
    LOG_ERROR("shown error");
    break_editor_shell_drain_log(shell);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "hidden warn") == NULL);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "shown error") != NULL);
    ASSERT_EQ(my_edit_set_text(edit, "log.console_level"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "log.console_level = error\n");
    ASSERT_EQ(my_edit_set_text(edit, "log.console_level loud"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "error: INVALID") != NULL);
    ASSERT_EQ(my_edit_set_text(edit, "log.level"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "log.level = ") != NULL);
    break_editor_shell_destroy(shell);
}

TEST(console_log_level_command_sets_the_global_level)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    LogLevel before = log_get_level();
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "log.level WARN"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(log_get_level(), LOG_WARN);
    ASSERT_EQ(my_edit_set_text(edit, "log.level"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "log.level = warn\n");
    /* the editor sink keeps its own level */
    LOG_INFO("info still routed");
    break_editor_shell_drain_log(shell);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "info still routed") != NULL);
    ASSERT_EQ(my_edit_set_text(edit, "log.level nope"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(strstr(last_console_line(break_editor_shell_console_text(shell)),
                       "error: INVALID") != NULL);
    ASSERT_EQ(log_get_level(), LOG_WARN);
    ASSERT_EQ(my_edit_set_text(edit, "log.level info extra"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(strstr(last_console_line(break_editor_shell_console_text(shell)),
                       "error: INVALID") != NULL);
    log_set_level(before);
    break_editor_shell_destroy(shell);
}

TEST(log_sinks_are_released_by_shell_destroy)
{
    for (u32 i = 0u; i < 3u * LOG_MAX_SINKS; i++) {
        BreakEditorShell *shell = break_editor_shell_create_for_test();
        ASSERT_NOT_NULL(shell);
        LOG_WARN("cycle %u", i);
        ASSERT_EQ(break_editor_shell_log_pending(shell), 1u);
        break_editor_shell_destroy(shell);
    }
}

static void log_test_null_sink(const LogRecord *record, void *user) {
    (void)record;
    (void)user;
}

TEST(log_routing_degrades_when_the_sink_table_is_full)
{
    LogSinkHandle fillers[LOG_MAX_SINKS];
    u32 filled = 0u;
    BreakEditorShell *shell;
    my_widget_t *edit;
    while (filled < LOG_MAX_SINKS) {
        LogSinkHandle h = log_add_sink(log_test_null_sink, NULL, LOG_FATAL);
        if (h == 0u) {
            break;
        }
        fillers[filled++] = h;
    }
    shell = break_editor_shell_create_for_test();
    if (shell != NULL) {
        LOG_WARN("not routed");
    }
    for (u32 i = 0u; i < filled; i++) {
        (void)log_remove_sink(fillers[i]);
    }
    ASSERT_NOT_NULL(shell);
    ASSERT_EQ(break_editor_shell_log_pending(shell), 0u);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell),
                       "[log] console routing unavailable") != NULL);
    break_editor_shell_drain_log(shell);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "not routed") == NULL);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "log.console_level error"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(strstr(last_console_line(break_editor_shell_console_text(shell)),
                       "error: FAILED") != NULL);
    break_editor_shell_destroy(shell);
}

#ifdef BREAK_EDITOR_SHELL_THREAD_TESTS
static void *log_test_worker(void *arg) {
    (void)arg;
    LOG_WARN("from worker");
    return NULL;
}

TEST(log_from_another_thread_reaches_console_after_drain)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    pthread_t worker;
    ASSERT_NOT_NULL(shell);
    ASSERT_EQ(pthread_create(&worker, NULL, log_test_worker, NULL), 0);
    ASSERT_EQ(pthread_join(worker, NULL), 0);
    ASSERT_EQ(break_editor_shell_log_pending(shell), 1u);
    break_editor_shell_drain_log(shell);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "from worker") != NULL);
    break_editor_shell_destroy(shell);
}
#endif

TEST(console_panel_scene_save_command_reports_like_ctrl_s)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *edit;
    char dir[512];
    char path[600];
    char sidecar[700];
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    test_tmp(dir, sizeof(dir), "editor_shell_console_save");
    TEST_MKDIR(dir);
    snprintf(path, sizeof(path), "%s/scene.bscn", dir);
    snprintf(sidecar, sizeof(sidecar), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, path);
    /* no scene path: the Ctrl+S message, and the command fails */
    ASSERT_EQ(break_console_execute(break_editor_shell_console(shell), "scene.save"),
              BREAK_CONSOLE_FAILED);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "no scene path yet") != NULL);
    ASSERT_FALSE(file_exists(path));
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    emit_click(find(shell, "editor-add-button"));
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_doc_is_dirty(doc));
    ASSERT_EQ(my_edit_set_text(edit, "scene.save"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_TRUE(file_exists(path));
    ASSERT_TRUE(file_exists(sidecar));
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "saved ") != NULL);
    remove(path);
    remove(sidecar);
    TEST_RMDIR(dir);
    break_editor_shell_destroy(shell);
}

TEST(console_panel_mem_reports_process_and_lua_memory)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *edit;
    const char *text;
    const char *process;
    const char *lua;
    ASSERT_NOT_NULL(shell);
    edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "mem"), MY_RET_OK);
    emit_activate(edit);
    text = break_editor_shell_console_text(shell);
    ASSERT_TRUE(strstr(text, "> mem\n") != NULL);
    ASSERT_TRUE(strstr(text, "unknown command") == NULL);
    process = strstr(text, "\nprocess ");
    ASSERT_NOT_NULL(process);
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
    ASSERT_TRUE(strncmp(process, "\nprocess rss ", 13u) == 0);
    ASSERT_TRUE(strstr(process, " (peak ") != NULL);
    ASSERT_TRUE(strstr(process, "), virtual ") != NULL);
    ASSERT_EQ(break_console_execute(break_editor_shell_console(shell), "mem"),
              BREAK_CONSOLE_OK);
#endif
    lua = strstr(text, "\nlua ");
    ASSERT_NOT_NULL(lua);
    ASSERT_TRUE(lua > process);
    ASSERT_TRUE(strstr(lua, " in use\n") != NULL);
    ASSERT_TRUE(console_lines_valid_utf8(text));
    /* the lines follow the editor language */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    editor_shell_console_clear(shell);
    (void)break_console_execute(break_editor_shell_console(shell), "mem");
    text = break_editor_shell_console_text(shell);
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
    ASSERT_TRUE(strstr(text, "\xe8\xbf\x9b\xe7\xa8\x8b") != NULL); /* 进程 */
    ASSERT_TRUE(strstr(text, "process rss ") == NULL);
#endif
    ASSERT_TRUE(strstr(text, "lua \xe4\xbd\xbf\xe7\x94\xa8\xe4\xb8\xad ") != NULL); /* 使用中 */
    ASSERT_TRUE(console_lines_valid_utf8(text));
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    break_editor_shell_destroy(shell);
}

TEST(console_panel_mem_without_lua_core_prints_only_the_process_line)
{
    BreakEditorShell *shell;
    const char *text;
    break_editor_shell_fail_lua_core_for_test();
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_NOT_NULL(break_editor_shell_console(shell));
    (void)break_console_execute(break_editor_shell_console(shell), "mem");
    text = break_editor_shell_console_text(shell);
    ASSERT_TRUE(strstr(text, "process ") != NULL);
    ASSERT_TRUE(strstr(text, "lua ") == NULL);
    break_editor_shell_destroy(shell);
    /* the hook is one-shot: the next shell has a Lua core again */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    (void)break_console_execute(break_editor_shell_console(shell), "mem");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "lua ") != NULL);
    break_editor_shell_destroy(shell);
}

TEST(console_panel_sits_under_the_console_log)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *bottom, *console, *panel, *edit;
    ASSERT_NOT_NULL(shell);
    shell_paint(shell);
    bottom = find(shell, "editor-bottom");
    console = find(shell, "editor-console");
    panel = find(shell, "editor-console-panel");
    edit = find(shell, "editor-console-edit");
    ASSERT_TRUE(bottom && console && panel && edit);
    ASSERT_TRUE(panel->parent == bottom);
    /* Console page: the log on top, the command field under it */
    ASSERT_TRUE(console->visible && panel->visible);
    ASSERT_TRUE(panel->rect.h > 0);
    ASSERT_EQ(panel->rect.w, bottom->rect.w);
    ASSERT_TRUE(panel->rect.y >= console->rect.y + console->rect.h);
    ASSERT_STR_EQ(((const my_label_t *)find(shell, "editor-console-label"))->text, "Console");
    /* part of the Console page: hidden with the log on other pages */
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 1u));
    ASSERT_FALSE(panel->visible);
    ASSERT_FALSE(console->visible);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 0u));
    ASSERT_TRUE(panel->visible);
    break_editor_shell_destroy(shell);
}

TEST(profiler_panel_populates_rows_after_pumped_frame)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    u32 frames_before;
    ASSERT_NOT_NULL(shell);
    /* pump one frame with a marker region in THIS process */
    profiler_set_enabled(true);
    profiler_begin_frame();
    profiler_push("p33_marker_region");
    profiler_pop();
    profiler_end_frame();
    frames_before = g_profiler.frame_count;
    ASSERT_TRUE(frames_before >= 1u);
    /* the first tick after create always refreshes (4 Hz throttle onwards);
     * the panel is a pure view: profiler state is byte-identical across the
     * refresh */
    break_editor_shell_tick(shell);
    ASSERT_EQ(g_profiler.frame_count, frames_before);
    ASSERT_TRUE(break_editor_shell_profiler_row_count(shell) >= 1u);
    ASSERT_NOT_NULL(break_editor_shell_profiler_row_text(shell, 0u));
    ASSERT_TRUE(strstr(break_editor_shell_profiler_row_text(shell, 0u),
                       "p33_marker_region") != NULL);
    ASSERT_TRUE(strstr(break_editor_shell_profiler_row_text(shell, 0u), "ms") !=
                NULL);
    profiler_set_enabled(false);
    break_editor_shell_destroy(shell);
}

TEST(phase3_layout_assets_lua_profiler_panels_present)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *bottom;
    my_widget_t *console;
    my_widget_t *lua_panel;
    my_widget_t *outliner_panel;
    my_widget_t *assets_panel;
    my_widget_t *inspector;
    my_widget_t *profiler_panel;
    ASSERT_NOT_NULL(shell);
    shell_paint(shell);
    /* widget presence */
    ASSERT_NOT_NULL(find(shell, "editor-assets-list"));
    ASSERT_NOT_NULL(find(shell, "editor-assets-path"));
    ASSERT_NOT_NULL(find(shell, "editor-lua-edit"));
    ASSERT_NOT_NULL(find(shell, "editor-profiler-list"));
    /* bottom tool window (tabs, 2026-10-29): console and lua are pages of
     * editor-bottom; the console page is shown and spans the full width */
    bottom = find(shell, "editor-bottom");
    console = find(shell, "editor-console");
    lua_panel = find(shell, "editor-lua-panel");
    ASSERT_NOT_NULL(bottom);
    ASSERT_NOT_NULL(console);
    ASSERT_NOT_NULL(lua_panel);
    ASSERT_TRUE(console->parent == bottom && lua_panel->parent == bottom);
    ASSERT_TRUE(console->visible && !lua_panel->visible);
    ASSERT_EQ(console->rect.w, bottom->rect.w);
    /* assets panel under the outliner; profiler panel under the inspector */
    outliner_panel = find(shell, "editor-outliner-panel");
    assets_panel = find(shell, "editor-assets-panel");
    inspector = find(shell, "editor-inspector");
    profiler_panel = find(shell, "editor-profiler-panel");
    ASSERT_NOT_NULL(outliner_panel);
    ASSERT_NOT_NULL(assets_panel);
    ASSERT_NOT_NULL(inspector);
    ASSERT_NOT_NULL(profiler_panel);
    ASSERT_TRUE(assets_panel->rect.y > outliner_panel->rect.y);
    ASSERT_TRUE(assets_panel->rect.h * 10 >= outliner_panel->rect.h * 3);
    ASSERT_TRUE(assets_panel->rect.h * 10 <= outliner_panel->rect.h * 5);
    /* profiler: first page of the diagnostics tool window under the
     * inspector (tabs, 2026-10-29) */
    ASSERT_TRUE(profiler_panel->rect.y > inspector->rect.y);
    ASSERT_TRUE(profiler_panel->rect.h * 10 >= inspector->rect.h * 3);
    ASSERT_TRUE(profiler_panel->rect.h * 10 <= inspector->rect.h * 12);
    break_editor_shell_destroy(shell);
}

/* ---------------- Phase 4 Task 3: network diagnostics panel -------------
 * Pure view over the borrowed remote (editor_panel_network.c). The panel
 * clock is injectable (break_editor_shell_set_network_clock_for_test) so
 * the <= 4 Hz throttle is pinned deterministically, without sleeps. */

static u64 g_net_clock_us = 0u;

static u64 net_test_clock(void *user) {
    (void)user;
    return g_net_clock_us;
}

/* ---------------- Phase 4 Task 2: --remote CLI (default OFF) ------------- */

#include "editor_remote.h"

static bool remote_cli(int argc, const char **argv, BreakEditorRemoteCli *cli) {
    char err[160];
    err[0] = '\0';
    return break_editor_remote_cli_parse(argc, (char **)argv, cli, err,
                                         sizeof(err));
}

TEST(remote_cli_default_off_and_fail_closed_flags)
{
    static const char k_hex64[] =
        "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    BreakEditorRemoteCli cli;
    BreakEditorRemoteConfig cfg;
    char err[160];
    u32 i;
    {
        const char *argv[] = {"editor"};
        ASSERT_TRUE(remote_cli(1, argv, &cli));
        ASSERT_FALSE(cli.enabled); /* no flag: no remote, no listener */
        ASSERT_TRUE(cli.scene_path == NULL);
    }
    {
        const char *argv[] = {"editor", "scene.bscn"};
        ASSERT_TRUE(remote_cli(2, argv, &cli));
        ASSERT_FALSE(cli.enabled);
        ASSERT_STR_EQ(cli.scene_path, "scene.bscn");
    }
    {
        /* --remote requires TLS cert/key AND a PSK: fail closed */
        const char *argv[] = {"editor", "--remote"};
        err[0] = '\0';
        ASSERT_FALSE(break_editor_remote_cli_parse(2, (char **)argv, &cli, err,
                                                   sizeof(err)));
        ASSERT_TRUE(err[0] != '\0');
    }
    {
        const char *argv[] = {"editor", "--remote", "--remote-cert", "c.pem",
                              "--remote-key", "k.pem"};
        ASSERT_FALSE(remote_cli(6, argv, &cli));
    }
    {
        const char *argv[] = {"editor", "--remote", "--remote-psk-hex", k_hex64};
        ASSERT_FALSE(remote_cli(4, argv, &cli)); /* no cert/key */
    }
    {
        /* remote options without --remote are rejected (no silent no-op) */
        const char *argv[] = {"editor", "--remote-port", "5000"};
        ASSERT_FALSE(remote_cli(3, argv, &cli));
    }
    {
        const char *argv[] = {"editor", "--remote", "--remote-port", "70000",
                              "--remote-cert", "c.pem", "--remote-key", "k.pem",
                              "--remote-psk-hex", k_hex64};
        ASSERT_FALSE(remote_cli(10, argv, &cli));
    }
    {
        const char *argv[] = {"editor", "--remote", "--remote-cert", "c.pem",
                              "--remote-key", "k.pem", "--remote-psk-hex",
                              "0011"};
        ASSERT_FALSE(remote_cli(8, argv, &cli)); /* short PSK */
    }
    {
        const char *argv[] = {"editor", "--remote", "--remote-cert", "c.pem",
                              "--remote-key", "k.pem", "--remote-psk-hex",
                              k_hex64, "--remote-key-id-hex", "zz00000000000000"};
        ASSERT_FALSE(remote_cli(10, argv, &cli)); /* non-hex key id */
    }
    {
        const char *argv[] = {"editor", "--remote", "--remote-bogus"};
        ASSERT_FALSE(remote_cli(3, argv, &cli));
    }
    {
        /* an inline "=value" is never echoed: it may be the PSK */
        char argbuf[96];
        const char *argv[] = {"editor", "--remote", argbuf};
        snprintf(argbuf, sizeof(argbuf), "--remote-psk-hex=%s", k_hex64);
        err[0] = '\0';
        ASSERT_FALSE(break_editor_remote_cli_parse(3, (char **)argv, &cli, err,
                                                   sizeof(err)));
        ASSERT_TRUE(strstr(err, "--remote-psk-hex") != NULL);
        ASSERT_TRUE(strstr(err, "0001020304") == NULL);
    }
    {
        const char *argv[] = {"editor", "--remote", "--remote-cert"};
        ASSERT_FALSE(remote_cli(3, argv, &cli)); /* missing value */
    }
    {
        const char *argv[] = {"editor",          "--remote",
                              "--remote-port",   "5000",
                              "--remote-cert",   "c.pem",
                              "--remote-key",    "k.pem",
                              "--remote-ca",     "ca.pem",
                              "--remote-psk-hex", k_hex64,
                              "--remote-key-id-hex", "6564697430303031",
                              "my.bscn"};
        ASSERT_TRUE(remote_cli(15, argv, &cli));
        ASSERT_TRUE(cli.enabled);
        ASSERT_EQ(cli.port, 5000u);
        ASSERT_STR_EQ(cli.cert_file, "c.pem");
        ASSERT_STR_EQ(cli.key_file, "k.pem");
        ASSERT_STR_EQ(cli.ca_file, "ca.pem");
        ASSERT_STR_EQ(cli.scene_path, "my.bscn");
        ASSERT_TRUE(cli.has_psk);
        for (i = 0u; i < 32u; i++) {
            ASSERT_EQ(cli.psk[i], (u8)i);
        }
        ASSERT_TRUE(memcmp(cli.key_id, "edit0001", 8u) == 0);
        break_editor_remote_cli_to_config(&cli, &cfg);
        ASSERT_STR_EQ(cfg.bind_host, "127.0.0.1"); /* loopback-first */
        ASSERT_EQ(cfg.bind_port, 5000u);
        ASSERT_TRUE(cfg.use_tls); /* TLS is required for --remote */
        ASSERT_STR_EQ(cfg.tls_cert_file, "c.pem");
        ASSERT_EQ(cfg.rate_global_per_sec,
                  BREAK_EDITOR_REMOTE_DEFAULT_RATE_PER_SEC);
        ASSERT_EQ(cfg.rate_global_burst, BREAK_EDITOR_REMOTE_DEFAULT_RATE_BURST);
        ASSERT_EQ(cfg.rate_per_ip_per_minute,
                  BREAK_EDITOR_REMOTE_DEFAULT_RATE_PER_IP_PER_MIN);
        ASSERT_TRUE(cfg.rate_global_per_sec != 0u &&
                    cfg.rate_global_burst != 0u &&
                    cfg.rate_per_ip_per_minute != 0u);
        /* --remote always evicts peers that never authenticate */
        ASSERT_EQ(cfg.auth_timeout_ms, BREAK_EDITOR_REMOTE_DEFAULT_AUTH_TIMEOUT_MS);
        ASSERT_TRUE(cfg.auth_timeout_ms != 0u);
        break_editor_remote_cli_wipe(&cli);
        ASSERT_FALSE(cli.has_psk);
        for (i = 0u; i < 32u; i++) {
            ASSERT_EQ(cli.psk[i], 0u);
        }
        break_editor_remote_cli_wipe(NULL);
    }
    {
        /* default port + all-zero key id when not given; dev PSK file of
         * exactly 32 raw bytes */
        char k_psk_path[256];
        FILE *f;
        test_tmp(k_psk_path, sizeof(k_psk_path), "editor_remote_cli_test.psk");
        f = fopen(k_psk_path, "wb");
        u8 raw[33];
        ASSERT_NOT_NULL(f);
        for (i = 0u; i < 33u; i++) {
            raw[i] = (u8)(0xa0u + i);
        }
        ASSERT_EQ(fwrite(raw, 1u, 32u, f), 32u);
        fclose(f);
        {
            const char *argv[] = {"editor", "--remote", "--remote-cert", "c.pem",
                                  "--remote-key", "k.pem", "--remote-psk-file",
                                  k_psk_path};
            ASSERT_TRUE(remote_cli(8, argv, &cli));
            ASSERT_EQ(cli.port, BREAK_EDITOR_REMOTE_DEFAULT_PORT);
            ASSERT_TRUE(memcmp(cli.psk, raw, 32u) == 0);
            for (i = 0u; i < 8u; i++) {
                ASSERT_EQ(cli.key_id[i], 0u);
            }
            ASSERT_TRUE(cli.ca_file == NULL);
        }
        f = fopen(k_psk_path, "wb");
        ASSERT_NOT_NULL(f);
        ASSERT_EQ(fwrite(raw, 1u, 33u, f), 33u); /* wrong size: rejected */
        fclose(f);
        {
            const char *argv[] = {"editor", "--remote", "--remote-cert", "c.pem",
                                  "--remote-key", "k.pem", "--remote-psk-file",
                                  k_psk_path};
            ASSERT_FALSE(remote_cli(8, argv, &cli));
        }
        remove(k_psk_path);
        {
            const char *argv[] = {"editor", "--remote", "--remote-cert", "c.pem",
                                  "--remote-key", "k.pem", "--remote-psk-file",
                                  k_psk_path};
            ASSERT_FALSE(remote_cli(8, argv, &cli)); /* missing file */
        }
    }
    {
        /* --remote-keyring-file: one "<16 hex id> <64 hex psk>" per line,
         * '#' comments and blank lines skipped, <= 8 keys, no duplicate
         * ids; exclusive with --remote-psk-hex/--remote-psk-file */
        char k_ring[256];
        static const char *k_good =
            "# devices\n"
            "6465766963653031 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n"
            "\n"
            "6465766963653032 ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100\n";
        static const char *k_bad[] = {
            "6465766963653031 0011\n",                       /* short psk */
            "zz65766963653031 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n",
            /* duplicate key_id across two valid lines must reject the ring */
            "6465766963653031 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n6465766963653031 ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100\n",
            "# empty ring\n"};
        const char *argv[] = {"editor", "--remote", "--remote-cert", "c.pem",
                              "--remote-key", "k.pem", "--remote-keyring-file",
                              NULL};
        FILE *f;
        test_tmp(k_ring, sizeof(k_ring), "editor_remote_cli_test.keyring");
        argv[7] = k_ring;
        f = fopen(k_ring, "wb");
        usize b;
        ASSERT_NOT_NULL(f);
        fputs(k_good, f);
        fclose(f);
        ASSERT_TRUE(remote_cli(8, argv, &cli));
        ASSERT_TRUE(cli.has_psk);
        ASSERT_EQ(cli.key_count, 2u);
        ASSERT_TRUE(memcmp(cli.keys[0].key_id, "device01", 8u) == 0);
        ASSERT_TRUE(memcmp(cli.keys[1].key_id, "device02", 8u) == 0);
        ASSERT_EQ(cli.keys[0].psk[1], 0x11u);
        ASSERT_EQ(cli.keys[1].psk[31], 0x00u);
        ASSERT_EQ(cli.keys[1].psk[0], 0xffu);
        break_editor_remote_cli_wipe(&cli);
        ASSERT_EQ(cli.key_count, 0u);
        ASSERT_EQ(cli.keys[0].psk[1], 0u);
        {
            const char *both[] = {"editor", "--remote", "--remote-cert", "c.pem",
                                  "--remote-key", "k.pem", "--remote-keyring-file",
                                  k_ring, "--remote-psk-hex",
                                  "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"};
            ASSERT_FALSE(remote_cli(10, both, &cli));
        }
        for (b = 0u; b < sizeof(k_bad) / sizeof(k_bad[0]); b++) {
            f = fopen(k_ring, "wb");
            ASSERT_NOT_NULL(f);
            fputs(k_bad[b], f);
            fclose(f);
            ASSERT_FALSE(remote_cli(8, argv, &cli));
            ASSERT_EQ(cli.key_count, 0u);
        }
        f = fopen(k_ring, "wb");
        ASSERT_NOT_NULL(f);
        for (b = 0u; b < 9u; b++) {
            fprintf(f, "64657669636530%02x 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n",
                    (unsigned)b);
        }
        fclose(f);
        ASSERT_FALSE(remote_cli(8, argv, &cli)); /* 9 keys: over the ring */
        remove(k_ring);
    }
}

/* A pose can pass every range check and still collapse the view: at a target
 * 1e6 away, a distance of 0.05 is smaller than one f32 step (0.0625), so the
 * eye rounds onto the target and the look-at has no direction. The pose is
 * rejected whole, the camera untouched, and the same distance near the origin
 * is still fine. */
TEST(camera_pose_whose_eye_collapses_onto_the_target_is_rejected)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorCamera ok, bad, before;
    ASSERT_NOT_NULL(shell);
    memset(&ok, 0, sizeof(ok));
    ok.distance = 0.05f;
    ok.fov_y = 0.9f;
    ASSERT_TRUE(break_editor_shell_set_camera_pose(shell, &ok));   /* near the origin: fine */

    /* the reported case: every axis offset (0.0289) is below half an f32 step
     * (0.03125) of 1e6, so the eye rounds onto the target */
    bad = ok;
    bad.target[0] = bad.target[1] = bad.target[2] = 1e6f;
    bad.yaw = 0.7853982f;
    bad.pitch = 0.6154797f;
    before = *break_editor_shell_camera(shell);
    ASSERT_FALSE(break_editor_shell_set_camera_pose(shell, &bad));
    ASSERT_TRUE(memcmp(&before, break_editor_shell_camera(shell), sizeof(before)) == 0);

    /* a distance that survives the rounding on every axis: accepted */
    bad.distance = 5.0f;
    ASSERT_TRUE(break_editor_shell_set_camera_pose(shell, &bad));

    /* only the DISTANCE is quantised (0.05 becomes 0.0625 along X), the look
     * direction is intact: accepted */
    {
        BreakEditorCamera along = ok;
        along.target[0] = 1e6f;
        along.yaw = 1.5707963f;      /* looks along X */
        along.distance = 0.05f;
        ASSERT_TRUE(break_editor_shell_set_camera_pose(shell, &along));
    }

    /* the direction is distorted: at 1e6 the f32 step is 0.0625, so X moves
     * 0.05 (rounds UP to 0.0625) but Y moves 0.025 (rounds to 0). The eye is
     * placed along X alone while the pose asked for a 26.6 degree climb
     * (cos^2 of the angle between them = 0.8): rejected */
    {
        BreakEditorCamera tilt = ok;
        tilt.target[0] = tilt.target[1] = tilt.target[2] = 1e6f;
        tilt.yaw = 1.5707963f;
        tilt.pitch = 0.4636476f;     /* atan(0.5) */
        tilt.distance = 0.0559017f;
        before = *break_editor_shell_camera(shell);
        ASSERT_FALSE(break_editor_shell_set_camera_pose(shell, &tilt));
        ASSERT_TRUE(memcmp(&before, break_editor_shell_camera(shell), sizeof(before)) == 0);
    }

    /* the same pose at a coordinate where f32 still resolves it: accepted */
    {
        BreakEditorCamera fine = ok;
        fine.target[0] = fine.target[1] = fine.target[2] = 1e3f;
        fine.yaw = 1.5707963f;
        fine.pitch = 0.4636476f;
        fine.distance = 0.0559017f;
        ASSERT_TRUE(break_editor_shell_set_camera_pose(shell, &fine));
    }
    break_editor_shell_destroy(shell);
}

#ifdef BREAK_EDITOR_REMOTE_TESTS
typedef struct {
    u32 count;
    char rows[16][96];
} NetRowsSnapshot;

static void net_rows_capture(BreakEditorShell *shell, NetRowsSnapshot *out) {
    u32 i;
    memset(out, 0, sizeof(*out));
    out->count = break_editor_shell_network_row_count(shell);
    for (i = 0u; i < out->count && i < 16u; i++) {
        const char *t = break_editor_shell_network_row_text(shell, i);
        (void)snprintf(out->rows[i], sizeof(out->rows[i]), "%s",
                       t != NULL ? t : "<null>");
    }
}

static bool net_rows_equal(const NetRowsSnapshot *a, const NetRowsSnapshot *b) {
    u32 i;
    if (a->count != b->count) {
        return false;
    }
    for (i = 0u; i < a->count && i < 16u; i++) {
        if (strcmp(a->rows[i], b->rows[i]) != 0) {
            return false;
        }
    }
    return true;
}
#endif /* BREAK_EDITOR_REMOTE_TESTS */

TEST(network_panel_remote_off_row)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_remote(shell) == NULL);
    break_editor_shell_tick(shell);
    /* remote == NULL: exactly one bounded "remote: off" row */
    ASSERT_EQ(break_editor_shell_network_row_count(shell), 1u);
    ASSERT_STR_EQ(break_editor_shell_network_row_text(shell, 0u), "remote: off");
    ASSERT_TRUE(break_editor_shell_network_row_text(shell, 1u) == NULL);
    ASSERT_TRUE(strlen(break_editor_shell_network_row_text(shell, 0u)) < 96u);
    /* NULL-safe accessors */
    ASSERT_EQ(break_editor_shell_network_row_count(NULL), 0u);
    ASSERT_TRUE(break_editor_shell_network_row_text(NULL, 0u) == NULL);
    break_editor_shell_set_network_clock_for_test(NULL, net_test_clock, NULL);
    break_editor_shell_destroy(shell);
}

TEST(network_panel_layout_in_diagnostics_column_under_profiler)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *profiler_panel;
    my_widget_t *network_panel;
    my_widget_t *right_panel;
    ASSERT_NOT_NULL(shell);
    break_editor_shell_tick(shell);
    shell_paint(shell);
    ASSERT_NOT_NULL(find(shell, "editor-network-list"));
    ASSERT_NOT_NULL(find(shell, "editor-network-label"));
    profiler_panel = find(shell, "editor-profiler-panel");
    network_panel = find(shell, "editor-network-panel");
    right_panel = find(shell, "editor-right-panel");
    ASSERT_NOT_NULL(profiler_panel);
    ASSERT_NOT_NULL(network_panel);
    ASSERT_NOT_NULL(right_panel);
    /* diagnostics tool window (tabs, 2026-10-29): profiler, network and
     * render are pages of editor-diag-row under the inspector (h:45% of the
     * right column); the network page fills the row width when shown */
    {
        my_widget_t *diag = find(shell, "editor-diag-row");
        ASSERT_NOT_NULL(diag);
        ASSERT_TRUE(diag->parent == right_panel);
        ASSERT_TRUE(network_panel->parent == diag);
        ASSERT_TRUE(profiler_panel->parent == diag);
        ASSERT_TRUE(diag->rect.h * 10 >= right_panel->rect.h * 3);
        ASSERT_TRUE(diag->rect.h * 10 <= right_panel->rect.h * 6);
        ASSERT_TRUE(break_editor_shell_select_tab(shell, 1u, 1u));
        shell_paint(shell);
        ASSERT_TRUE(network_panel->visible);
        ASSERT_EQ(network_panel->rect.w, diag->rect.w);
        /* page rects are relative to the tool window: below the strip */
        ASSERT_TRUE(network_panel->rect.y >=
                    find(shell, "editor-diag-tabs")->rect.y +
                        find(shell, "editor-diag-tabs")->rect.h);
    }
    break_editor_shell_destroy(shell);
}

/* Strips C comments so prose that names a forbidden call does not trip the
 * scan (code tokens only). */
static void net_strip_comments(char *s) {
    char *r = s, *w = s;
    while (*r != '\0') {
        if (r[0] == '/' && r[1] == '*') {
            r += 2;
            while (*r != '\0' && !(r[0] == '*' && r[1] == '/')) {
                r++;
            }
            if (*r != '\0') {
                r += 2;
            }
            *w++ = ' ';
        } else if (r[0] == '/' && r[1] == '/') {
            while (*r != '\0' && *r != '\n') {
                r++;
            }
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

#define NET_PANEL_STR2(x) #x
#define NET_PANEL_STR(x) NET_PANEL_STR2(x)

TEST(network_panel_source_never_calls_send_close_transition)
{
    /* source-scan pin (the house test_rhi_metal_* source-read precedent):
     * the panel TU reaches the network ONLY through the read-only
     * editor_remote.h accessors — no transport/session headers, no send,
     * close, transition, or lifecycle calls. */
    static char src[65536];
    static const char *const k_forbidden[] = {
        "break_net_reactor_send",          "break_net_reactor_stop",
        "break_net_reactor_step",          "break_net_reactor_poll_event",
        "break_session_manager_close",     "break_session_manager_transition",
        "break_session_manager_bind",      "break_session_manager_begin_auth",
        "break_session_manager_auth_succeeded",
        "break_session_manager_apply_event",
        "break_session_manager_apply_adapter_event",
        "break_session_manager_poll",      "break_session_manager_destroy",
        "break_editor_remote_tick",        "break_editor_remote_start",
        "break_editor_remote_destroy",     "break_editor_remote_set_psk",
        "break_editor_remote_manager_for_test",
        "break_editor_shell_set_remote",   "network/break_net",
        "network/break_session",           "snow/",
        "close(",                          "send(",
        "break_editor_doc_",               "break_editor_undo",
        "break_editor_redo"};
    FILE *f = fopen(NET_PANEL_STR(BREAK_EDITOR_NETWORK_PANEL_SOURCE), "rb");
    size_t n, i;
    ASSERT_NOT_NULL(f);
    n = fread(src, 1u, sizeof(src) - 1u, f);
    fclose(f);
    ASSERT_TRUE(n > 0u && n < sizeof(src) - 1u);
    src[n] = '\0';
    net_strip_comments(src);
    /* positive control: the scan sees real code */
    ASSERT_TRUE(strstr(src, "editor_panel_network_tick") != NULL);
    ASSERT_TRUE(strstr(src, "break_editor_remote_session_stats") != NULL);
    for (i = 0u; i < sizeof(k_forbidden) / sizeof(k_forbidden[0]); i++) {
        if (strstr(src, k_forbidden[i]) != NULL) {
            printf("  FAIL: %s:%d: panel source contains forbidden token "
                   "\"%s\"\n",
                   __FILE__, __LINE__, k_forbidden[i]);
            g_test_fail++;
            return;
        }
    }
}

/* ---------------- render debugger panel (docs/design/editor_render_debugger.md) ---------------- */

static u64 g_render_clock_us = 0u;
static u64 render_test_clock(void *user) {
    (void)user;
    return g_render_clock_us;
}

/* Fake read-only source: what the panel would get from the RHI. */
static int g_render_fake_lost;
static u32 g_render_fake_used = 17u;
static bool render_fake_info(const void *dev, RHIDeviceInfo *out) {
    (void)dev;
    memset(out, 0, sizeof(*out));
    out->backend = RHI_BACKEND_VULKAN;
    snprintf(out->device_name, sizeof(out->device_name), "%s",
             "Fake GPU 9000 with a deliberately very long marketing name that must be truncated safely");
    out->vendor_id = 0x10deu;
    out->device_id = 0x2489u;
    out->api_version = 4206592u; /* 1.3.0 */
    out->driver_version = 12345u;
    return true;
}
static bool render_fake_caps(const void *dev, RHICapabilities *out) {
    (void)dev;
    memset(out, 0, sizeof(*out));
    out->backend = RHI_BACKEND_VULKAN;
    out->shader_variant = (u32)RHI_SHADER_VARIANT_GLSL_VK;
    out->compute_supported = true;
    out->indirect_draw_supported = true;
    out->push_constants_supported = true;
    out->max_push_constant_size = 256u;
    out->color_sample_counts = 0x5u;
    return true;
}
static RHIDeviceStatus render_fake_status(const void *dev) {
    (void)dev;
    return g_render_fake_lost ? RHI_DEVICE_STATUS_LOST : RHI_DEVICE_STATUS_READY;
}
static u32 render_fake_frame(const void *dev) { (void)dev; return 42u; }
static bool render_fake_usage(const void *dev, u32 *used, u32 *cap) {
    (void)dev;
    *used = g_render_fake_used;
    *cap = 4096u;
    return true;
}
static const char *render_fake_backend(void) { return "vulkan"; }
static const char *render_fake_reason(void) { return "platform-default"; }

static const BreakEditorRenderSource k_render_fake_source = {
    render_fake_info, render_fake_caps, render_fake_status, render_fake_frame,
    render_fake_usage, render_fake_backend, render_fake_reason};

static int g_render_fake_device;

static bool render_row_has(BreakEditorShell *shell, const char *needle) {
    u32 i, n = break_editor_shell_render_row_count(shell);
    for (i = 0u; i < n; i++) {
        const char *t = break_editor_shell_render_row_text(shell, i);
        if (t != NULL && strstr(t, needle) != NULL) return true;
    }
    return false;
}

TEST(render_panel_no_device_row)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_render_row_count(shell), 1u);
    ASSERT_STR_EQ(break_editor_shell_render_row_text(shell, 0u), "render: no device");
    ASSERT_TRUE(break_editor_shell_render_row_text(shell, 1u) == NULL);
    ASSERT_EQ(break_editor_shell_render_row_count(NULL), 0u);
    ASSERT_TRUE(break_editor_shell_render_row_text(NULL, 0u) == NULL);
    break_editor_shell_set_render_device(NULL, NULL); /* NULL shell: no-op */
    break_editor_shell_destroy(shell);
}

TEST(render_panel_diag_attach_failure_does_not_leave_dangling_lists)
{
    BreakEditorShell *shell;
    break_editor_shell_fail_diag_attach_for_test();
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    /* Both panels are forced to refresh on their first tick. The failed row
     * attach must leave their weak list pointers NULL, never dangling. */
    break_editor_shell_tick(shell);
    ASSERT_TRUE(find(shell, "editor-diag-row") == NULL);
    ASSERT_EQ(break_editor_shell_network_row_count(shell), 1u);
    ASSERT_STR_EQ(break_editor_shell_network_row_text(shell, 0u), "remote: off");
    ASSERT_EQ(break_editor_shell_render_row_count(shell), 1u);
    ASSERT_STR_EQ(break_editor_shell_render_row_text(shell, 0u), "render: no device");
    break_editor_shell_destroy(shell);
}

TEST(render_panel_layout_beside_network_in_diagnostics_row)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    my_widget_t *network_panel, *render_panel, *right_panel;
    ASSERT_NOT_NULL(shell);
    break_editor_shell_tick(shell);
    shell_paint(shell);
    ASSERT_NOT_NULL(find(shell, "editor-render-list"));
    ASSERT_NOT_NULL(find(shell, "editor-render-label"));
    network_panel = find(shell, "editor-network-panel");
    render_panel = find(shell, "editor-render-panel");
    right_panel = find(shell, "editor-right-panel");
    ASSERT_NOT_NULL(network_panel);
    ASSERT_NOT_NULL(render_panel);
    /* same diagnostics tool window as the network panel (a sibling page,
     * tabs 2026-10-29): selecting the Render tab gives it the same slot */
    ASSERT_NOT_NULL(right_panel);
    ASSERT_TRUE(render_panel->parent == network_panel->parent);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 1u, 1u));
    shell_paint(shell);
    {
        my_rect_t net = network_panel->rect;
        ASSERT_TRUE(break_editor_shell_select_tab(shell, 1u, 2u));
        shell_paint(shell);
        ASSERT_TRUE(render_panel->visible && !network_panel->visible);
        ASSERT_EQ(render_panel->rect.y, net.y);
        ASSERT_EQ(render_panel->rect.h, net.h);
        ASSERT_EQ(render_panel->rect.w, net.w);
        ASSERT_TRUE(render_panel->rect.w > 0);
    }
    break_editor_shell_destroy(shell);
}

TEST(render_panel_rows_from_device_source_and_viewport_stats)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    u32 i, n;
    ASSERT_NOT_NULL(shell);
    g_render_clock_us = UINT64_C(1000000);
    g_render_fake_lost = 0;
    g_render_fake_used = 17u;
    break_editor_shell_set_render_clock_for_test(shell, render_test_clock, NULL);
    break_editor_shell_set_render_source_for_test(shell, &k_render_fake_source);
    break_editor_shell_set_render_device(shell, (RHIDevice *)&g_render_fake_device);
    break_editor_shell_tick(shell);
    n = break_editor_shell_render_row_count(shell);
    ASSERT_EQ(n, 9u);
    for (i = 0u; i < n; i++) {
        const char *t = break_editor_shell_render_row_text(shell, i);
        ASSERT_NOT_NULL(t);
        ASSERT_TRUE(strlen(t) < 96u);
    }
    ASSERT_TRUE(render_row_has(shell, "backend: vulkan (platform-default) status=ready frame=42"));
    ASSERT_TRUE(render_row_has(shell, "gpu: Fake GPU 9000"));
    ASSERT_TRUE(render_row_has(shell, "vendor=0x10de device=0x2489 api=1.3.0"));
    ASSERT_TRUE(render_row_has(shell, "caps: shader=glsl_vk compute=1 indirect=1 push=256"));
    ASSERT_TRUE(render_row_has(shell, "msaa=0x5"));
    ASSERT_TRUE(render_row_has(shell, "resources: 17/4096 slots"));
    ASSERT_TRUE(render_row_has(shell, "viewport: failed"));
    ASSERT_TRUE(render_row_has(shell, "skipped=not-rendered"));
    ASSERT_STR_EQ(break_editor_shell_render_row_text(shell, 8u),
                  "shader reload: unavailable");
    /* detach: back to the single no-device row on the next tick */
    break_editor_shell_set_render_device(shell, NULL);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_render_row_count(shell), 1u);
    break_editor_shell_destroy(shell);
}

TEST(render_panel_throttle_4hz_and_device_lost)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    g_render_clock_us = UINT64_C(2000000);
    g_render_fake_lost = 0;
    g_render_fake_used = 17u;
    break_editor_shell_set_render_clock_for_test(shell, render_test_clock, NULL);
    break_editor_shell_set_render_source_for_test(shell, &k_render_fake_source);
    break_editor_shell_set_render_device(shell, (RHIDevice *)&g_render_fake_device);
    break_editor_shell_tick(shell); /* attach forces a refresh */
    ASSERT_TRUE(render_row_has(shell, "resources: 17/4096"));
    /* sources change inside the window: rows held */
    g_render_fake_used = 99u;
    g_render_fake_lost = 1;
    g_render_clock_us += UINT64_C(249999);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "resources: 17/4096"));
    ASSERT_TRUE(render_row_has(shell, "status=ready"));
    /* exactly 250,000 us later: live values, including the lost device */
    g_render_clock_us += UINT64_C(1);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "resources: 99/4096"));
    ASSERT_TRUE(render_row_has(shell, "status=lost"));
    break_editor_shell_destroy(shell);
}

#define RENDER_PANEL_STR2(x) #x
#define RENDER_PANEL_STR(x) RENDER_PANEL_STR2(x)

static u32 mainloop_editor_subscriber_id(BreakRuntimeBus *bus) {
    char topology[2048];
    usize len = 0u;
    const char *subscribers;
    u32 id = 0u;
    if (break_runtime_bus_export_topology(bus, topology, sizeof(topology), &len) !=
            BREAK_RUNTIME_OK ||
        strstr(topology, "\"name\":\"editor.shell\"") == NULL) {
        return 0u;
    }
    subscribers = strstr(topology, "\"subscribers\":[{\"id\":");
    if (subscribers == NULL ||
        sscanf(subscribers, "\"subscribers\":[{\"id\":%u", &id) != 1) {
        return 0u;
    }
    return id;
}

static void assert_mainloop_editor_detached(BreakRuntimeBus *bus, u32 subscriber_id) {
    BreakRuntimeBusSubscriberStats stats;
    char topology[2048];
    usize len = 0u;
    /* Check the id first: a broken destroy leaves a freed queue in topology. */
    ASSERT_EQ(break_runtime_bus_subscriber_stats(bus, subscriber_id, &stats),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_runtime_bus_export_topology(bus, topology, sizeof(topology), &len),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(strstr(topology, "\"name\":\"editor.shell\"") == NULL);
}

TEST(main_loop_shell_destroy_detaches_bus)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakRuntimeBus *bus = NULL;
    u32 subscriber_id;
    ASSERT_NOT_NULL(shell);
    ASSERT_EQ(break_runtime_bus_create(&bus), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_editor_shell_attach_mainloop_bus(shell, bus));
    subscriber_id = mainloop_editor_subscriber_id(bus);
    ASSERT_NEQ(subscriber_id, 0u);

    /* No explicit detach: destroying the owner must remove the subscription. */
    ASSERT_TRUE(break_editor_shell_destroy(shell));
    assert_mainloop_editor_detached(bus, subscriber_id);
    break_runtime_bus_destroy(bus);
}

/* Window facts from the main loop reach the render debugger through the
 * runtime bus: the shell subscribes, drains its queue every tick and shows
 * the latest size, surface state, scale and close requests. */
TEST(render_panel_shows_main_loop_window_notices)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakRuntimeBus *bus = NULL;
    BreakRuntimeMainLoop *ml = NULL;
    BreakRuntimeMainLoopFacts f;
    BreakEditorMainLoopStats st;
    char detached_rows[32][96];
    u32 detached_count;
    u32 i;
    ASSERT_NOT_NULL(shell);
    ASSERT_EQ(break_runtime_bus_create(&bus), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_mainloop_create(bus, &ml), BREAK_RUNTIME_OK);
    ASSERT_FALSE(break_editor_shell_attach_mainloop_bus(NULL, bus));
    ASSERT_TRUE(break_editor_shell_attach_mainloop_bus(shell, bus));
    ASSERT_FALSE(break_editor_shell_attach_mainloop_bus(shell, bus)); /* once */
    g_render_clock_us = UINT64_C(5000000);
    break_editor_shell_set_render_clock_for_test(shell, render_test_clock, NULL);
    break_editor_shell_set_render_source_for_test(shell, &k_render_fake_source);
    break_editor_shell_set_render_device(shell, (RHIDevice *)&g_render_fake_device);

    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "window: no notices"));

    memset(&f, 0, sizeof(f));
    f.frame = 1u;
    f.drawable_width = 1280u;
    f.drawable_height = 800u;
    f.content_scale = 1.25f;
    f.wsi_state = 1u;
    ASSERT_EQ(break_runtime_mainloop_observe(ml, &f), BREAK_RUNTIME_OK);
    g_render_clock_us += UINT64_C(300000);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "window: 1280x800 scale=1.250 wsi=created closes=0"));

    f.frame = 2u;
    f.drawable_width = 640u;
    f.wsi_state = 4u;
    f.close_requested = true;
    ASSERT_EQ(break_runtime_mainloop_observe(ml, &f), BREAK_RUNTIME_OK);
    g_render_clock_us += UINT64_C(300000);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "window: 640x800 scale=1.250 wsi=suspended closes=1"));

    ASSERT_TRUE(break_editor_shell_mainloop_stats(shell, &st));
    ASSERT_EQ(st.received, 6u);
    ASSERT_EQ(st.last_frame, 2u);

    /* Notice text changes obey the panel's 250 ms throttle; only adding or
     * removing the row forces an immediate refresh. */
    f.frame = 3u;
    f.drawable_width = 600u;
    f.drawable_height = 750u;
    f.content_scale = 1.5f;
    f.wsi_state = 3u;
    f.close_requested = false;
    ASSERT_EQ(break_runtime_mainloop_observe(ml, &f), BREAK_RUNTIME_OK);
    g_render_clock_us += UINT64_C(1000);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "window: 640x800 scale=1.250 wsi=suspended closes=1"));
    g_render_clock_us += UINT64_C(299000);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "window: 600x750 scale=1.500 wsi=lost closes=1"));

    /* NULL unsubscribes, removes the row and is safe to repeat. */
    ASSERT_TRUE(break_editor_shell_attach_mainloop_bus(shell, NULL));
    ASSERT_TRUE(break_editor_shell_attach_mainloop_bus(shell, NULL));
    g_render_clock_us += UINT64_C(300000);
    break_editor_shell_tick(shell);
    ASSERT_FALSE(render_row_has(shell, "window:"));
    detached_count = break_editor_shell_render_row_count(shell);
    ASSERT_TRUE(detached_count <= 32u);
    for (i = 0u; i < detached_count; i++) {
        const char *text = break_editor_shell_render_row_text(shell, i);
        ASSERT_NOT_NULL(text);
        (void)snprintf(detached_rows[i], sizeof(detached_rows[i]), "%s", text);
    }

    /* A real fact change after detach must not reach the old shell queue. */
    f.frame = 4u;
    f.drawable_width = 320u;
    f.drawable_height = 640u;
    f.content_scale = 2.0f;
    f.wsi_state = 0u;
    ASSERT_EQ(break_runtime_mainloop_observe(ml, &f), BREAK_RUNTIME_OK);
    g_render_clock_us += UINT64_C(300000);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_mainloop_stats(shell, &st));
    ASSERT_EQ(st.received, 9u);
    ASSERT_EQ(st.last_frame, 3u);
    ASSERT_EQ(break_editor_shell_render_row_count(shell), detached_count);
    for (i = 0u; i < detached_count; i++) {
        ASSERT_STR_EQ(break_editor_shell_render_row_text(shell, i), detached_rows[i]);
    }

    /* Reattachment starts with no cached window state. If the only later
     * change is a close request, fields missed while detached are unknown,
     * never values carried over from the previous subscription. */
    ASSERT_TRUE(break_editor_shell_attach_mainloop_bus(shell, bus));
    ASSERT_FALSE(break_editor_shell_attach_mainloop_bus(shell, bus));
    g_render_clock_us += UINT64_C(300000);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "window: no notices"));
    f.frame = 5u;
    f.close_requested = true;
    ASSERT_EQ(break_runtime_mainloop_observe(ml, &f), BREAK_RUNTIME_OK);
    g_render_clock_us += UINT64_C(300000);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(render_row_has(shell, "window: ? scale=? wsi=? closes=1"));
    ASSERT_TRUE(break_editor_shell_mainloop_stats(shell, &st));
    ASSERT_EQ(st.received, 1u);
    ASSERT_EQ(st.last_frame, 5u);

    /* Detach before destroying the bus; shell destruction then has no stale
     * subscription or queue to touch. */
    ASSERT_TRUE(break_editor_shell_attach_mainloop_bus(shell, NULL));
    ASSERT_TRUE(break_editor_shell_attach_mainloop_bus(shell, NULL));
    g_render_clock_us += UINT64_C(300000);
    break_editor_shell_tick(shell);
    ASSERT_FALSE(render_row_has(shell, "window:"));
    break_runtime_mainloop_destroy(ml);
    break_runtime_bus_destroy(bus);
    break_editor_shell_set_render_device(shell, NULL);
    break_editor_shell_destroy(shell);
}

TEST(render_panel_source_is_read_only)
{
    /* source-scan pin: the panel reaches the renderer only through the
     * read-only queries; it never creates, destroys, binds, records,
     * submits or presents anything. */
    static char src[65536];
    static const char *const forbidden[] = {
        "_create(", "_destroy(", "rhi_cmd_", "rhi_frame_begin", "rhi_frame_end",
        "rhi_present", "rhi_device_resize", "rhi_set_vsync", "rhi_buffer_",
        "rhi_texture_", "rhi_pipeline_", "rhi_screenshot", "rhi_device_idle",
        "rhi_offscreen_fbo_", "rhi_device_attach_wsi", "rhi_rollout_set_",
        "rhi_device_control_", "rhi_frame_submit", "rhi_frame_acquire",
        "rhi_set_", "rhi_shader_", "rhi_cubemap_", "rhi_framebuffer_",
        "break_editor_viewport3d_request_shader_reload(",
        "break_editor_viewport3d_tick(", "break_editor_shader_reload_"};
    FILE *f = fopen(RENDER_PANEL_STR(BREAK_EDITOR_RENDER_PANEL_SOURCE), "rb");
    size_t n, i;
    char *body;
    ASSERT_NOT_NULL(f);
    n = fread(src, 1u, sizeof(src) - 1u, f);
    fclose(f);
    src[n] = '\0';
    /* scan only the read-only region (between the BEGIN/END markers); the
     * panel's own widget lifecycle below END is allowed to create/destroy */
    body = strstr(src, "RENDER_PANEL_READONLY_BEGIN");
    ASSERT_NOT_NULL(body);
    {
        char *end = strstr(body, "RENDER_PANEL_READONLY_END");
        ASSERT_NOT_NULL(end);
        *end = '\0';
    }
    net_strip_comments(body);
    for (i = 0u; i < sizeof(forbidden) / sizeof(forbidden[0]); i++) {
        if (strstr(body, forbidden[i]) != NULL)
            printf("    forbidden token in render panel: %s\n", forbidden[i]);
        ASSERT_TRUE(strstr(body, forbidden[i]) == NULL);
    }
}


/* ---------------- Phase 4 Task 1: remote session host (plaintext seam) ----
 * Compiled only when the build has BREAK_ENABLE_SNOWFLAKE=ON (CMake gates
 * the break_net link and defines BREAK_EDITOR_REMOTE_TESTS); with snowflake
 * OFF this suite is byte-identical to the Phase 3 one. */

#ifdef BREAK_EDITOR_REMOTE_TESTS

#include "editor_remote.h"

#include <editor/editor_protocol.h>
#include <network/break_net_adapter.h>
#include <network/break_net_envelope.h>
#include <network/break_session.h>

#include <snow/network_buffer.h>
#include <snow/openssl.h>
#ifdef BREAK_ENABLE_CRYPTO
#include <crypto/break_crypto.h>
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* Test isolation: every remote a test creates is tracked, and
 * RUN_REMOTE_TEST destroys any a failed test left behind (an early ASSERT
 * return skips the test's own destroy). A leaked remote keeps its sessions
 * non-NEW, which pins the process-global session auth domain and would
 * cascade into the TLS tests' break_session_set_auth installs. */
#define REMOTE_TRACK_MAX 8u
static BreakEditorRemote *g_remote_live[REMOTE_TRACK_MAX];

static BreakEditorRemote *remote_tracked_create(
    BreakEditorShell *shell, const BreakEditorRemoteConfig *cfg) {
    BreakEditorRemote *r = break_editor_remote_create(shell, cfg);
    u32 i;
    for (i = 0u; r != NULL && i < REMOTE_TRACK_MAX; i++) {
        if (g_remote_live[i] == NULL) {
            g_remote_live[i] = r;
            break;
        }
    }
    return r;
}

static void remote_tracked_destroy(BreakEditorRemote *r) {
    u32 i;
    for (i = 0u; r != NULL && i < REMOTE_TRACK_MAX; i++) {
        if (g_remote_live[i] == r) {
            g_remote_live[i] = NULL;
        }
    }
    break_editor_remote_destroy(r);
}

static void remote_reap_leaked(void) {
    u32 i;
    for (i = 0u; i < REMOTE_TRACK_MAX; i++) {
        if (g_remote_live[i] != NULL) {
            BreakEditorRemote *r = g_remote_live[i];
            g_remote_live[i] = NULL;
            printf("  (reaped a remote leaked by a failed test)\n");
            break_editor_remote_destroy(r);
        }
    }
}

#define break_editor_remote_create(shell, cfg) remote_tracked_create(shell, cfg)
#define break_editor_remote_destroy(r) remote_tracked_destroy(r)
#define RUN_REMOTE_TEST(name) do { \
    RUN_TEST(name); \
    remote_reap_leaked(); \
} while (0)

static u64 remote_monotonic_us(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (u64)now.tv_sec * UINT64_C(1000000) +
           (u64)now.tv_nsec / UINT64_C(1000);
}

/* get16/put16/put32: canonical little-endian lanes (the wire rule — no
 * structs on the wire). */
static u16 rd16(const void *p) {
    const u8 *b = (const u8 *)p;
    return (u16)((u16)b[0] | ((u16)b[1] << 8u));
}
static void wr16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8u); }
static void wr32(u8 *p, u32 v) {
    p[0] = (u8)v; p[1] = (u8)(v >> 8u); p[2] = (u8)(v >> 16u);
    p[3] = (u8)(v >> 24u);
}

typedef struct {
    int fd;                  /* -1 = closed */
    BreakEditorRemote *remote;
    BreakEditorShell *shell;
    u32 next_seq;            /* per-connection monotonically increasing */
    bool saw_eof;
} RemoteClient;

/* One pump cycle: tick the shell — its per-frame wiring drives the
 * attached remote's poll_adapter (the per-frame wiring pin) — then poll the
 * client socket with a real kernel deadline so the test sleeps instead of
 * spinning. */
static void remote_client_pump(RemoteClient *c, int poll_ms) {
    struct pollfd pfd;
    break_editor_shell_tick(c->shell);
    if (c->fd >= 0) {
        pfd.fd = c->fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        (void)poll(&pfd, 1, poll_ms);
    } else if (poll_ms > 0) {
        struct timespec ts = {0, (long)poll_ms * 1000000L};
        nanosleep(&ts, NULL);
    }
}

static void remote_client_close(RemoteClient *c) {
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
}

/* Connects the `nth` client (1-based) and waits until the host tracks `nth`
 * connections and every one of them completed the plaintext-seam auth. */
static void remote_client_connect_nth(RemoteClient *c, BreakEditorShell *shell,
                                      BreakEditorRemote *remote, u32 nth) {
    struct sockaddr_in address;
    u64 deadline;
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    c->shell = shell;
    c->remote = remote;
    c->next_seq = 1u;
    c->fd = socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_TRUE(c->fd >= 0);
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(break_editor_remote_port(remote));
    ASSERT_EQ(connect(c->fd, (const struct sockaddr *)&address,
                      sizeof(address)),
              0);
    /* wait until the host tracks the connection */
    deadline = remote_monotonic_us() + UINT64_C(3000000);
    while (remote_monotonic_us() < deadline) {
        if (break_editor_remote_connection_count(remote) >= nth) {
            break;
        }
        remote_client_pump(c, 5);
    }
    ASSERT_TRUE(break_editor_remote_connection_count(remote) >= nth);
    /* let the plaintext-seam auto-auth complete before the first request
     * leaves: remote_table_sync transitions NEW → AUTHENTICATED on the tick
     * after the OPENED event is adopted, and a request arriving while the
     * session is still NEW gets dropped without a response. */
    {
        u64 auth_deadline = remote_monotonic_us() + UINT64_C(3000000);
        uint64_t keys[4];
        uint32_t states[4];
        uint32_t n = 0u;
        bool all_auth = false;
        while (remote_monotonic_us() < auth_deadline) {
            n = break_editor_remote_connections_snapshot(remote, keys, states, 4u);
            all_auth = n >= nth;
            for (uint32_t i = 0u; all_auth && i < nth && i < 4u; i++) {
                all_auth = states[i] == 2u /* BREAK_SESSION_AUTHENTICATED */;
            }
            if (all_auth) {
                break;
            }
            remote_client_pump(c, 5);
        }
        ASSERT_TRUE(all_auth);
    }
}

static void remote_client_connect(RemoteClient *c, BreakEditorShell *shell,
                                  BreakEditorRemote *remote) {
    remote_client_connect_nth(c, shell, remote, 1u);
}

/* Encodes + sends one request envelope (payload may be NULL with size 0).
 * Well-formed messages only — payloads above the 4096 B protocol bound or
 * unregistered ids are rejected by the client-side codec, so negative
 * tests use remote_client_send_raw below. */
static void remote_client_send_correlated(RemoteClient *c, u16 id,
                                          u64 correlation_id,
                                          const u8 *payload,
                                          size_t payload_size) {
    BreakNetEnvelope env;
    u8 wire[BREAK_NET_ENVELOPE_HEADER_SIZE +
            BREAK_NET_ENVELOPE_CORRELATION_SIZE +
            BREAK_EDITOR_PROTO_MAX_PAYLOAD];
    size_t wire_size = 0u;
    size_t off = 0u;
    ASSERT_TRUE(payload_size <= BREAK_EDITOR_PROTO_MAX_PAYLOAD);
    memset(&env, 0, sizeof(env));
    env.protocol_version = BREAK_EDITOR_PROTO_VERSION;
    env.message_id = id;
    env.sequence = c->next_seq++;
    env.correlation_id = correlation_id;
    env.payload = payload;
    env.payload_size = payload_size;
    ASSERT_EQ(break_net_envelope_encode(&env, wire, sizeof(wire), &wire_size),
              BREAK_NET_ENVELOPE_OK);
    /* Deliver before returning: the request must reach the server before
     * the following remote_client_recv starts pumping for the response,
     * otherwise the deadline could pass with the frame still local. */
    while (off < wire_size) {
        ssize_t n = write(c->fd, wire + off, wire_size - off);
        ASSERT_TRUE(n > 0);
        off += (size_t)n;
        remote_client_pump(c, 0);
    }
}

static void remote_client_send(RemoteClient *c, u16 id, const u8 *payload,
                               size_t payload_size) {
    remote_client_send_correlated(c, id, 0u, payload, payload_size);
}

/* Hand-crafts one envelope WITHOUT the codec (unknown ids / oversized
 * payloads the codec refuses to encode — the fail-closed negative tests). */
static void remote_client_send_raw(RemoteClient *c, u16 id,
                                   const u8 *payload, size_t payload_size) {
    u8 frame[BREAK_NET_ENVELOPE_HEADER_SIZE + 5000];
    size_t off = 0u;
    ASSERT_TRUE(payload_size <= 5000u);
    ASSERT_TRUE(payload_size == 0u || payload != NULL);
    wr32(frame, BREAK_NET_ENVELOPE_MAGIC);
    wr16(frame + 4u, BREAK_EDITOR_PROTO_VERSION);
    wr16(frame + 6u, id);
    wr16(frame + 8u, 0u);
    wr32(frame + 10u, c->next_seq++);
    wr32(frame + 14u, (u32)payload_size);
    if (payload_size != 0u) {
        memcpy(frame + BREAK_NET_ENVELOPE_HEADER_SIZE, payload, payload_size);
    }
    off = 0u;
    while (off < BREAK_NET_ENVELOPE_HEADER_SIZE + payload_size) {
        ssize_t n = write(c->fd, frame + off,
                          BREAK_NET_ENVELOPE_HEADER_SIZE + payload_size - off);
        if (n <= 0) {
            break; /* the server may close mid-write (fail closed) */
        }
        off += (size_t)n;
    }
}

/* Reads exactly one response envelope, pumping the host between reads.
 * Returns the payload size; the envelope is decoded into *out_env with
 * out_env->payload pointing into the static buffer. Returns SIZE_MAX on a
 * read failure (the callers assert against their expected size, which never
 * equals SIZE_MAX). */
static size_t remote_client_recv(RemoteClient *c, BreakNetEnvelope *out_env) {
    static u8 buf[BREAK_NET_ENVELOPE_HEADER_SIZE +
                  BREAK_NET_ENVELOPE_CORRELATION_SIZE +
                  BREAK_EDITOR_PROTO_MAX_PAYLOAD];
    size_t have = 0u;
    size_t need;
    u32 payload_size;
    u64 deadline = remote_monotonic_us() + UINT64_C(3000000);
    while (have < BREAK_NET_ENVELOPE_HEADER_SIZE &&
           remote_monotonic_us() < deadline) {
        struct pollfd pfd = {c->fd, POLLIN, 0};
        remote_client_pump(c, 0);
        if (poll(&pfd, 1, 10) > 0) {
            ssize_t n = read(c->fd, buf + have, sizeof(buf) - have);
            if (n <= 0) {
                break;
            }
            have += (size_t)n;
        }
    }
    if (have < BREAK_NET_ENVELOPE_HEADER_SIZE) {
        return SIZE_MAX;
    }
    payload_size = (u32)buf[14] | ((u32)buf[15] << 8u) | ((u32)buf[16] << 16u) |
                   ((u32)buf[17] << 24u);
    need = BREAK_NET_ENVELOPE_HEADER_SIZE + (size_t)payload_size;
    if (need > sizeof(buf)) {
        return SIZE_MAX;
    }
    while (have < need && remote_monotonic_us() < deadline) {
        struct pollfd pfd = {c->fd, POLLIN, 0};
        remote_client_pump(c, 0);
        if (poll(&pfd, 1, 10) > 0) {
            ssize_t n = read(c->fd, buf + have, sizeof(buf) - have);
            if (n <= 0) {
                break;
            }
            have += (size_t)n;
        }
    }
    if (have != need ||
        break_net_envelope_decode(buf, have, out_env) != BREAK_NET_ENVELOPE_OK) {
        return SIZE_MAX;
    }
    return out_env->payload_size;
}

static void remote_client_wait_eof(RemoteClient *c) {
    u64 deadline = remote_monotonic_us() + UINT64_C(3000000);
    u8 sink[64];
    while (remote_monotonic_us() < deadline) {
        struct pollfd pfd = {c->fd, POLLIN, 0};
        int ready;
        remote_client_pump(c, 0);
        ready = poll(&pfd, 1, 10);
        if (ready > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            ssize_t n = read(c->fd, sink, sizeof(sink));
            if (n == 0) {
                c->saw_eof = true;
                return;
            }
        }
    }
}

/* Waits until the host drops the connection from its table. */
static void remote_wait_connection_count(BreakEditorRemote *remote,
                                         BreakEditorShell *shell, u32 want) {
    u64 deadline = remote_monotonic_us() + UINT64_C(3000000);
    while (remote_monotonic_us() < deadline) {
        if (break_editor_remote_connection_count(remote) == want) {
            return;
        }
        break_editor_shell_tick(shell);
        {
            struct timespec ts = {0, 1000000L};
            nanosleep(&ts, NULL);
        }
    }
}

static BreakEditorRemote *remote_start_default(BreakEditorShell *shell) {
    BreakEditorRemoteConfig cfg;
    BreakEditorRemote *remote;
    memset(&cfg, 0, sizeof(cfg));
    cfg.bind_host = "127.0.0.1";
    cfg.bind_port = 0u;
    cfg.max_connections = 8u;
    remote = break_editor_remote_create(shell, &cfg);
    if (remote == NULL) {
        printf("  FAIL: %s:%d: remote create returned NULL\n", __FILE__,
               __LINE__);
        g_test_fail++;
        return NULL;
    }
    if (!break_editor_remote_start(remote)) {
        printf("  FAIL: %s:%d: remote start failed\n", __FILE__, __LINE__);
        g_test_fail++;
        break_editor_remote_destroy(remote);
        return NULL;
    }
    if (break_editor_remote_port(remote) == 0u) {
        printf("  FAIL: %s:%d: remote port is 0 after start\n", __FILE__,
               __LINE__);
        g_test_fail++;
        break_editor_remote_destroy(remote);
        return NULL;
    }
    /* the shell tick drives the remote once per frame (borrowed — the test
     * destroys the remote before the shell) */
    break_editor_shell_set_remote(shell, remote);
    return remote;
}

TEST(remote_protocol_ids_live_in_default_registry)
{
    /* The envelope codec only consults the default registry, so every editor
     * id must be registered there with the 4096 B payload limit and v1. */
    const struct {
        u16 id;
    } ids[] = {{BREAK_EDITOR_MSG_DESCRIBE}, {BREAK_EDITOR_MSG_LIST},
               {BREAK_EDITOR_MSG_SPAWN},    {BREAK_EDITOR_MSG_REMOVE},
               {BREAK_EDITOR_MSG_RENAME},   {BREAK_EDITOR_MSG_SET_FIELD},
               {BREAK_EDITOR_MSG_UNDO},     {BREAK_EDITOR_MSG_REDO},
               {BREAK_EDITOR_MSG_EVAL},     {BREAK_EDITOR_MSG_RESULT},
               {BREAK_EDITOR_MSG_SAVE},     {BREAK_EDITOR_MSG_LOAD},
               {BREAK_EDITOR_MSG_VIEW},     {BREAK_EDITOR_MSG_CAMERA_SET},
               {BREAK_EDITOR_MSG_HISTORY},  {BREAK_EDITOR_MSG_UNDO_OWN},
               {BREAK_EDITOR_MSG_REDO_OWN}, {BREAK_EDITOR_MSG_RENDER}};
    const BreakNetMessageRegistry *registry = break_net_message_registry_default();
    usize i;
    for (i = 0u; i < sizeof(ids) / sizeof(ids[0]); i++) {
        const BreakNetMessageDefinition *def =
            break_net_message_registry_lookup(registry, ids[i].id);
        ASSERT_NOT_NULL(def);
        ASSERT_EQ(def->minimum_version, 1u);
        ASSERT_EQ(def->maximum_version, 1u);
        ASSERT_EQ(def->payload_limit, (size_t)BREAK_EDITOR_PROTO_MAX_PAYLOAD);
    }
    /* 4..21 free space is claimed, not beyond */
    ASSERT_TRUE(break_net_message_registry_lookup(registry, 22u) == NULL);
}

TEST(remote_describe_returns_version_entity_count_dirty)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    doc = break_editor_shell_doc(shell);
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    ASSERT_EQ(rd16(((const u8 *)rsp.payload)), BREAK_EDITOR_PROTO_VERSION);
    ASSERT_EQ((u32)((const u8 *)rsp.payload)[2] | ((u32)((const u8 *)rsp.payload)[3] << 8u) |
                  ((u32)((const u8 *)rsp.payload)[4] << 16u) | ((u32)((const u8 *)rsp.payload)[5] << 24u),
              (u32)break_editor_doc_entity_count(doc));
    ASSERT_EQ(((const u8 *)rsp.payload)[6], 0u); /* clean doc */
    /* a spawn flips the dirty flag reported by the next DESCRIBE
     * (name_len 0 = generated name) */
    remote_client_send(&c, BREAK_EDITOR_MSG_SPAWN, (const u8[]){0u, 0u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 8u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SPAWN);
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    ASSERT_EQ(((const u8 *)rsp.payload)[6], 1u);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_response_echoes_request_correlation_id)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    static const u8 zero_id[8] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);

    remote_client_send_correlated(&c, BREAK_EDITOR_MSG_DESCRIBE,
                                  UINT64_C(0x1234567890abcdef), NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    ASSERT_TRUE(rsp.correlation_id == UINT64_C(0x1234567890abcdef));

    remote_client_send_correlated(&c, BREAK_EDITOR_MSG_REMOVE, 77u, zero_id,
                                  sizeof(zero_id));
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_RESULT);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], BREAK_EDITOR_PROTO_STATUS_INVALID);
    ASSERT_TRUE(rsp.correlation_id == 77u);

    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    ASSERT_TRUE(rsp.correlation_id == 0u);

    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_spawn_list_rename_remove_roundtrip_and_ctrl_z_pin)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    u32 index, generation;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    doc = break_editor_shell_doc(shell);

    /* SPAWN "hero" → entity id {index, generation} */
    {
        u8 req[2 + 4];
        wr16(req, 4u);
        memcpy(req + 2u, "hero", 4u);
        remote_client_send(&c, BREAK_EDITOR_MSG_SPAWN, req, 6u);
    }
    ASSERT_EQ(remote_client_recv(&c, &rsp), 8u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SPAWN);
    index = (u32)((const u8 *)rsp.payload)[0] | ((u32)((const u8 *)rsp.payload)[1] << 8u) |
            ((u32)((const u8 *)rsp.payload)[2] << 16u) | ((u32)((const u8 *)rsp.payload)[3] << 24u);
    generation = (u32)((const u8 *)rsp.payload)[4] | ((u32)((const u8 *)rsp.payload)[5] << 8u) |
                 ((u32)((const u8 *)rsp.payload)[6] << 16u) | ((u32)((const u8 *)rsp.payload)[7] << 24u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);

    /* LIST → one row {id, "hero"} */
    remote_client_send(&c, BREAK_EDITOR_MSG_LIST, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 2u + 8u + 2u + 4u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_LIST);
    ASSERT_EQ(rd16(((const u8 *)rsp.payload)), 1u);
    ASSERT_EQ(rd16(((const u8 *)rsp.payload) + 10u), 4u);
    ASSERT_TRUE(memcmp(((const u8 *)rsp.payload) + 12u, "hero", 4u) == 0);

    /* RENAME id → "villain" */
    {
        u8 req[17];
        wr32(req, index);
        wr32(req + 4u, generation);
        wr16(req + 8u, 7u);
        memcpy(req + 10u, "villain", 7u);
        remote_client_send(&c, BREAK_EDITOR_MSG_RENAME, req, 17u);
    }
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_RENAME);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    {
        BreakEditorEntityId id = {index, generation};
        const char *name = NULL;
        BreakEditorEntityId got;
        ASSERT_TRUE(break_editor_doc_entity_at(doc, 0u, &got, &name));
        ASSERT_STR_EQ(name, "villain");
        ASSERT_TRUE(break_editor_entity_id_eq(got, id));
    }

    /* REMOVE id → removed=1, doc empty */
    {
        u8 req[8];
        wr32(req, index);
        wr32(req + 4u, generation);
        remote_client_send(&c, BREAK_EDITOR_MSG_REMOVE, req, 8u);
    }
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);

    /* Ctrl+Z on the shell undoes the REMOTE remove, then the rename, then
     * the spawn — the command-stack 1:1 mapping pin. */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    {
        const char *name = NULL;
        BreakEditorEntityId got;
        ASSERT_TRUE(break_editor_doc_entity_at(doc, 0u, &got, &name));
        ASSERT_STR_EQ(name, "hero");
    }
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_spawn_then_remote_undo_redo)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    doc = break_editor_shell_doc(shell);
    remote_client_send(&c, BREAK_EDITOR_MSG_SPAWN, (const u8[]){0u, 0u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 8u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    /* UNDO applied=1 reverts the remote spawn (Ctrl+Z equivalence pin) */
    remote_client_send(&c, BREAK_EDITOR_MSG_UNDO, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_UNDO);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    /* REDO re-applies it */
    remote_client_send(&c, BREAK_EDITOR_MSG_REDO, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    /* UNDO on an empty undo side reports applied=0 (bounded, not an error) */
    remote_client_send(&c, BREAK_EDITOR_MSG_UNDO, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    remote_client_send(&c, BREAK_EDITOR_MSG_UNDO, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* SAVE writes to the shell's configured scene path only (the wire carries
 * no path, so a remote client cannot choose where files land); without a
 * path it reports saved=0 and writes nothing. */
TEST(remote_save_writes_configured_path_only)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    char dir[512];
    char path[600];
    char sidecar[700];
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_remote_save");
    TEST_MKDIR(dir);
    snprintf(path, sizeof(path), "%s/scene.bscn", dir);
    snprintf(sidecar, sizeof(sidecar), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, path);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    doc = break_editor_shell_doc(shell);

    remote_client_send(&c, BREAK_EDITOR_MSG_SAVE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SAVE);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u);
    ASSERT_FALSE(file_exists(path));

    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    remote_client_send(&c, BREAK_EDITOR_MSG_SPAWN, (const u8[]){0u, 0u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 8u);
    ASSERT_TRUE(break_editor_doc_is_dirty(doc));
    remote_client_send(&c, BREAK_EDITOR_MSG_SAVE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_TRUE(file_exists(path));
    ASSERT_TRUE(file_exists(sidecar));
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));

    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
    remove(path);
    remove(sidecar);
    TEST_RMDIR(dir);
}

/* LOAD reverts to the configured scene file. It never discards unsaved
 * work: while the document is dirty it reports loaded=0 and changes
 * nothing (there is no remote "discard anyway"). */
TEST(remote_load_reverts_configured_path_and_refuses_when_dirty)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    char dir[512];
    char path[600];
    char sidecar[700];
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_remote_load");
    TEST_MKDIR(dir);
    snprintf(path, sizeof(path), "%s/scene.bscn", dir);
    snprintf(sidecar, sizeof(sidecar), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, path);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    doc = break_editor_shell_doc(shell);

    /* no path configured */
    remote_client_send(&c, BREAK_EDITOR_MSG_LOAD, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_LOAD);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u);

    /* save one entity, then add a second (dirty) */
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    remote_client_send(&c, BREAK_EDITOR_MSG_SPAWN, (const u8[]){0u, 0u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 8u);
    remote_client_send(&c, BREAK_EDITOR_MSG_SAVE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    remote_client_send(&c, BREAK_EDITOR_MSG_SPAWN, (const u8[]){0u, 0u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 8u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);

    /* dirty: refused twice (no confirm-by-repeat over the wire) */
    remote_client_send(&c, BREAK_EDITOR_MSG_LOAD, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u);
    remote_client_send(&c, BREAK_EDITOR_MSG_LOAD, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);

    /* saved again: LOAD now reloads from disk (the world swap clears the
     * undo stack, so UNDO afterwards has nothing to apply) */
    remote_client_send(&c, BREAK_EDITOR_MSG_SAVE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    remote_client_send(&c, BREAK_EDITOR_MSG_LOAD, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    remote_client_send(&c, BREAK_EDITOR_MSG_UNDO, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), path);

    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
    remove(path);
    remove(sidecar);
    TEST_RMDIR(dir);
}

/* VIEW is view state only (grid, stats overlay, camera reset): it never
 * touches the document or the undo stack. Request mask/u8 + value/u8;
 * mask 0 is a pure query. Response grid/u8 stats/u8 then the camera as 7
 * f32 (target xyz, yaw, pitch, distance, fov_y) after applying. */
TEST(remote_view_toggles_view_state_without_touching_the_doc)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    BreakEditorCamera *cam;
    f32 distance;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_shell_grid_visible(shell));
    ASSERT_TRUE(break_editor_shell_viewport_stats_visible(shell));

    /* query */
    remote_client_send(&c, BREAK_EDITOR_MSG_VIEW, (const u8[]){0u, 0u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 2u + 7u * 4u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_VIEW);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[1], 1u);

    /* grid off, stats untouched */
    remote_client_send(&c, BREAK_EDITOR_MSG_VIEW, (const u8[]){0x01u, 0x00u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 30u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u);
    ASSERT_EQ(((const u8 *)rsp.payload)[1], 1u);
    ASSERT_FALSE(break_editor_shell_grid_visible(shell));
    ASSERT_TRUE(break_editor_shell_viewport_stats_visible(shell));

    /* stats off + camera reset */
    cam = break_editor_shell_camera(shell);
    cam->distance = 123.0f;
    remote_client_send(&c, BREAK_EDITOR_MSG_VIEW, (const u8[]){0x06u, 0x00u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 30u);
    ASSERT_EQ(((const u8 *)rsp.payload)[1], 0u);
    ASSERT_FALSE(break_editor_shell_viewport_stats_visible(shell));
    ASSERT_TRUE(cam->distance != 123.0f);
    memcpy(&distance, (const u8 *)rsp.payload + 2u + 5u * 4u, 4u);
    ASSERT_FLOAT_EQ(distance, cam->distance, 1e-6f);

    /* view state is not a document edit */
    ASSERT_FALSE(break_editor_doc_is_dirty(doc));
    remote_client_send(&c, BREAK_EDITOR_MSG_UNDO, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u);

    /* unknown mask bits → RESULT invalid, nothing applied */
    remote_client_send(&c, BREAK_EDITOR_MSG_VIEW, (const u8[]){0x11u, 0x01u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_RESULT);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], BREAK_EDITOR_PROTO_STATUS_INVALID);
    ASSERT_FALSE(break_editor_shell_grid_visible(shell));

    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

static void put_cam_f32(u8 *out, f32 v) {
    u32 bits;
    memcpy(&bits, &v, 4u);
    wr32(out, bits);
}

/* CAMERA_SET takes the 7-f32 pose VIEW reports (target xyz, yaw, pitch,
 * distance, fov_y). Out-of-range or non-finite values are rejected whole
 * (RESULT invalid, camera untouched); a valid pose is applied exactly and
 * echoed in the VIEW response layout. */
TEST(remote_camera_set_applies_a_validated_pose)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorCamera *cam;
    BreakEditorCamera before;
    const f32 pose[7] = {1.0f, 2.0f, -3.0f, 0.5f, -0.25f, 12.0f, 0.9f};
    u8 req[28];
    usize i;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    cam = break_editor_shell_camera(shell);

    for (i = 0u; i < 7u; i++) put_cam_f32(req + i * 4u, pose[i]);
    remote_client_send(&c, BREAK_EDITOR_MSG_CAMERA_SET, req, 28u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 30u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_CAMERA_SET);
    ASSERT_FLOAT_EQ(cam->target[0], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(cam->target[2], -3.0f, 0.0f);
    ASSERT_FLOAT_EQ(cam->yaw, 0.5f, 0.0f);
    ASSERT_FLOAT_EQ(cam->pitch, -0.25f, 0.0f);
    ASSERT_FLOAT_EQ(cam->distance, 12.0f, 0.0f);
    ASSERT_FLOAT_EQ(cam->fov_y, 0.9f, 0.0f);
    ASSERT_TRUE(memcmp((const u8 *)rsp.payload + 2u, req, 28u) == 0);
    ASSERT_FALSE(break_editor_doc_is_dirty(break_editor_shell_doc(shell)));

    /* each invalid field alone is rejected and changes nothing */
    {
        const struct { usize slot; f32 v; } bad[] = {
            {0u, NAN}, {3u, INFINITY}, {4u, 1.6f}, {5u, 0.0f},
            {5u, 2e4f}, {6u, 0.0f}, {6u, 3.0f}, {1u, 2e6f}};
        usize b;
        for (b = 0u; b < sizeof(bad) / sizeof(bad[0]); b++) {
            u8 r2[28];
            memcpy(r2, req, 28u);
            r2[0] ^= 0u;
            put_cam_f32(r2 + bad[b].slot * 4u, bad[b].v);
            before = *cam;
            remote_client_send(&c, BREAK_EDITOR_MSG_CAMERA_SET, r2, 28u);
            ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
            ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_RESULT);
            ASSERT_EQ(((const u8 *)rsp.payload)[0], BREAK_EDITOR_PROTO_STATUS_INVALID);
            ASSERT_TRUE(memcmp(&before, cam, sizeof(before)) == 0);
        }
    }

    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* HISTORY reports the shared command stack read-only: undo/redo depth, the
 * change revision and the description of the command the next undo would
 * revert, so a remote client can see what UNDO/REDO will do before sending
 * them (and notice local edits by the revision moving). */
TEST(remote_history_reports_the_shared_undo_stack)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    const u8 *p;
    u64 rev0, rev1;
    u16 len;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);

    remote_client_send(&c, BREAK_EDITOR_MSG_HISTORY, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 14u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_HISTORY);
    p = (const u8 *)rsp.payload;
    ASSERT_EQ(rd16(p), 0u);       /* undo */
    ASSERT_EQ(rd16(p + 2u), 0u);  /* redo */
    rev0 = (u64)rd16(p + 4u) | ((u64)rd16(p + 6u) << 16u) | ((u64)rd16(p + 8u) << 32u) |
           ((u64)rd16(p + 10u) << 48u);
    ASSERT_EQ(rd16(p + 12u), 0u); /* no last command */

    /* a local edit shows up */
    emit_click(find(shell, "editor-add-button"));
    remote_client_send(&c, BREAK_EDITOR_MSG_HISTORY, NULL, 0u);
    ASSERT_TRUE(remote_client_recv(&c, &rsp) > 14u);
    p = (const u8 *)rsp.payload;
    ASSERT_EQ(rd16(p), 1u);
    ASSERT_EQ(rd16(p + 2u), 0u);
    rev1 = (u64)rd16(p + 4u) | ((u64)rd16(p + 6u) << 16u) | ((u64)rd16(p + 8u) << 32u) |
           ((u64)rd16(p + 10u) << 48u);
    ASSERT_TRUE(rev1 > rev0);
    len = rd16(p + 12u);
    ASSERT_TRUE(len > 0u && len < 128u);
    ASSERT_EQ(rsp.payload_size, 14u + (u32)len);

    /* remote undo moves it to the redo side */
    remote_client_send(&c, BREAK_EDITOR_MSG_UNDO, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    remote_client_send(&c, BREAK_EDITOR_MSG_HISTORY, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 14u);
    p = (const u8 *)rsp.payload;
    ASSERT_EQ(rd16(p), 0u);
    ASSERT_EQ(rd16(p + 2u), 1u);

    /* a payload is a protocol error: the session closes, no response */
    remote_client_send(&c, BREAK_EDITOR_MSG_HISTORY, (const u8[]){1u}, 1u);
    remote_wait_connection_count(remote, shell, 0u);

    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}


/* RENDER (21): reloaded/u8, rows/u8, then per row len/u8 + text. */
static void render_recv_rows(RemoteClient *c, u8 action, u8 *reload,
                             char rows[16][96], u32 *out_count)
{
    BreakNetEnvelope rsp;
    const u8 *p;
    size_t size, off;
    u32 count, i;
    *out_count = UINT32_MAX;
    remote_client_send(c, BREAK_EDITOR_MSG_RENDER, &action, 1u);
    size = remote_client_recv(c, &rsp);
    ASSERT_TRUE(size != SIZE_MAX && size >= 2u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_RENDER);
    p = (const u8 *)rsp.payload;
    *reload = p[0];
    count = p[1];
    ASSERT_TRUE(count <= 16u);
    off = 2u;
    for (i = 0u; i < count; i++) {
        u8 len;
        ASSERT_TRUE(off < size);
        len = p[off++];
        ASSERT_TRUE(len < 96u && off + len <= size);
        memcpy(rows[i], p + off, len);
        rows[i][len] = '\0';
        off += len;
    }
    ASSERT_EQ(off, size);
    *out_count = count;
}

TEST(remote_render_reports_the_render_debugger_rows)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    char rows[16][96];
    u8 reload = 9u;
    u32 n, i;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);

    render_recv_rows(&c, 0u, &reload, rows, &n);
    ASSERT_EQ(reload, 0u);
    ASSERT_EQ(n, 1u);
    ASSERT_STR_EQ(rows[0], "render: no device");

    g_render_clock_us = UINT64_C(1000000);
    g_render_fake_lost = 0;
    g_render_fake_used = 17u;
    break_editor_shell_set_render_clock_for_test(shell, render_test_clock, NULL);
    break_editor_shell_set_render_source_for_test(shell, &k_render_fake_source);
    break_editor_shell_set_render_device(shell, (RHIDevice *)&g_render_fake_device);
    break_editor_shell_tick(shell);
    render_recv_rows(&c, 0u, &reload, rows, &n);
    ASSERT_EQ(n, break_editor_shell_render_row_count(shell));
    ASSERT_EQ(n, 9u);
    for (i = 0u; i < n; i++) {
        ASSERT_STR_EQ(rows[i], break_editor_shell_render_row_text(shell, i));
    }
    ASSERT_FALSE(break_editor_doc_is_dirty(break_editor_shell_doc(shell)));

    break_editor_shell_set_render_device(shell, NULL);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_render_reload_without_viewport_reports_zero)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    char rows[16][96];
    u8 reload = 9u;
    u32 n;
    ASSERT_NOT_NULL(shell);
    ASSERT_FALSE(break_editor_shell_request_shader_reload(shell));
    ASSERT_FALSE(break_editor_shell_request_shader_reload(NULL));
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    render_recv_rows(&c, 1u, &reload, rows, &n);
    ASSERT_EQ(reload, 0u);
    ASSERT_FALSE(break_editor_doc_is_dirty(break_editor_shell_doc(shell)));
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_render_rejects_unknown_action_and_size)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    char rows[16][96];
    u8 reload = 9u;
    u32 n;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);

    remote_client_send(&c, BREAK_EDITOR_MSG_RENDER, (const u8[]){2u}, 1u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_RESULT);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], BREAK_EDITOR_PROTO_STATUS_INVALID);
    /* the session survives an unknown action */
    render_recv_rows(&c, 0u, &reload, rows, &n);
    ASSERT_EQ(n, 1u);

    /* a wrong-size payload is a protocol error: the session closes */
    remote_client_send(&c, BREAK_EDITOR_MSG_RENDER, (const u8[]){0u, 0u}, 2u);
    remote_wait_connection_count(remote, shell, 0u);

    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* UNDO_OWN / REDO_OWN (19/20): per-client undo. Response: applied/u8,
 * blocked/u8. The local shell is origin 0; every connection gets its own
 * origin; commands of other origins are never touched. */
static void own_send(RemoteClient *c, u16 id, u8 *applied, u8 *blocked)
{
    BreakNetEnvelope rsp;
    remote_client_send(c, id, NULL, 0u);
    ASSERT_EQ(remote_client_recv(c, &rsp), 2u);
    ASSERT_EQ(rsp.message_id, id);
    *applied = ((const u8 *)rsp.payload)[0];
    *blocked = ((const u8 *)rsp.payload)[1];
}

static void own_spawn(RemoteClient *c, const char *name, u64 *out)
{
    BreakNetEnvelope rsp;
    u8 req[2 + 16];
    size_t n = strlen(name);
    wr16(req, (u16)n);
    memcpy(req + 2u, name, n);
    remote_client_send(c, BREAK_EDITOR_MSG_SPAWN, req, 2u + n);
    ASSERT_EQ(remote_client_recv(c, &rsp), 8u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SPAWN);
    {
        const u8 *p = (const u8 *)rsp.payload;
        *out = (u64)p[0] | ((u64)p[1] << 8u) | ((u64)p[2] << 16u) |
               ((u64)p[3] << 24u) | ((u64)p[4] << 32u) | ((u64)p[5] << 40u) |
               ((u64)p[6] << 48u) | ((u64)p[7] << 56u);
    }
}

static void own_rename(RemoteClient *c, u64 id, const char *name)
{
    BreakNetEnvelope rsp;
    u8 req[10 + 16];
    size_t n = strlen(name);
    wr32(req, (u32)id);
    wr32(req + 4u, (u32)(id >> 32u));
    wr16(req + 8u, (u16)n);
    memcpy(req + 10u, name, n);
    remote_client_send(c, BREAK_EDITOR_MSG_RENAME, req, 10u + n);
    ASSERT_EQ(remote_client_recv(c, &rsp), 1u);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
}

static bool own_has_name(BreakEditorDoc *doc, const char *name)
{
    for (usize i = 0u; i < break_editor_doc_entity_count(doc); i++) {
        BreakEditorEntityId id;
        const char *nm = NULL;
        if (break_editor_doc_entity_at(doc, i, &id, &nm) && strcmp(nm, name) == 0) {
            return true;
        }
    }
    return false;
}

TEST(remote_undo_own_only_reverts_this_clients_commands)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient a, b;
    BreakEditorDoc *doc;
    u8 applied, blocked;
    u64 e = 0u;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect_nth(&a, shell, remote, 1u);
    remote_client_connect_nth(&b, shell, remote, 2u);
    doc = break_editor_shell_doc(shell);

    own_spawn(&a, "from-a", &e);
    own_spawn(&b, "from-b", &e);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);

    /* A undoes ITS spawn although B's command is newer */
    own_send(&a, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 1u);
    ASSERT_EQ(blocked, 0u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_FALSE(own_has_name(doc, "from-a"));
    ASSERT_TRUE(own_has_name(doc, "from-b"));

    /* nothing more of A's to undo; B has nothing undone to redo */
    own_send(&a, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 0u);
    ASSERT_EQ(blocked, 0u);
    own_send(&b, BREAK_EDITOR_MSG_REDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 0u);
    ASSERT_EQ(blocked, 0u);

    /* A redoes its own */
    own_send(&a, BREAK_EDITOR_MSG_REDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_TRUE(own_has_name(doc, "from-a"));
    ASSERT_TRUE(own_has_name(doc, "from-b"));

    remote_client_close(&a);
    remote_client_close(&b);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_undo_own_is_blocked_by_another_clients_edit_of_the_same_entity)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient a, b;
    BreakEditorDoc *doc;
    u8 applied, blocked;
    u64 e;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect_nth(&a, shell, remote, 1u);
    remote_client_connect_nth(&b, shell, remote, 2u);
    doc = break_editor_shell_doc(shell);

    own_spawn(&a, "shared", &e);
    own_rename(&b, e, "renamed-by-b");

    own_send(&a, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 0u);
    ASSERT_EQ(blocked, 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_TRUE(own_has_name(doc, "renamed-by-b"));

    /* B undoes its rename; A is still blocked while that rename waits on
     * the redo side, then freed once B redoes and nobody touches it ... */
    own_send(&b, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 1u);
    ASSERT_TRUE(own_has_name(doc, "shared"));
    own_send(&a, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 0u);
    ASSERT_EQ(blocked, 1u);
    /* the global UNDO is unchanged: it reverts the newest command, whoever's */
    remote_client_send(&a, BREAK_EDITOR_MSG_REDO, NULL, 0u);
    {
        BreakNetEnvelope rsp;
        ASSERT_EQ(remote_client_recv(&a, &rsp), 1u);
        ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    }
    ASSERT_TRUE(own_has_name(doc, "renamed-by-b"));

    remote_client_close(&a);
    remote_client_close(&b);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_undo_own_never_touches_local_shell_edits_and_origin_resets)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient a;
    BreakEditorDoc *doc;
    const BreakEditorCmdStack *st;
    u8 applied, blocked;
    u64 e = 0u;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&a, shell, remote);
    doc = break_editor_shell_doc(shell);
    st = break_editor_doc_stack(doc);

    emit_click(find(shell, "editor-add-button")); /* local edit, origin 0 */
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_EQ(break_editor_cmd_stack_undo_count_origin(st, 0u), 1u);

    /* the remote has no commands of its own: UNDO_OWN is a no-op */
    own_send(&a, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 0u);
    ASSERT_EQ(blocked, 0u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);

    /* after a remote command ran, the doc origin is back to the shell's 0:
     * a following local edit is a local command */
    own_spawn(&a, "remote", &e);
    ASSERT_EQ(break_editor_doc_origin(doc), 0u);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_EQ(break_editor_cmd_stack_undo_count_origin(st, 0u), 2u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 3u);

    /* UNDO_OWN removes exactly the remote's entity */
    own_send(&a, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_FALSE(own_has_name(doc, "remote"));

    /* a payload is a protocol error: the session closes */
    remote_client_send(&a, BREAK_EDITOR_MSG_UNDO_OWN, (const u8[]){1u}, 1u);
    remote_wait_connection_count(remote, shell, 0u);

    remote_client_close(&a);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_undo_origin_is_renewed_when_the_transport_reuses_a_key)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient a;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    uint64_t keys[4];
    uint32_t states[4];
    u32 before, after;
    u8 applied, blocked;
    u64 e = 0u;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&a, shell, remote);
    doc = break_editor_shell_doc(shell);
    ASSERT_EQ(break_editor_remote_connections_snapshot(remote, keys, states, 4u), 1u);
    own_spawn(&a, "by-first-client", &e);
    before = break_editor_remote_origin_for_test(remote, keys[0]);
    ASSERT_TRUE(before != 0u);

    /* the transport hands this key to a NEW connection while the row is live */
    ASSERT_TRUE(break_editor_remote_reopen_key_for_test(remote, keys[0]));
    after = break_editor_remote_origin_for_test(remote, keys[0]);
    ASSERT_TRUE(after != 0u);
    ASSERT_TRUE(after != before);

    /* the newcomer must not be able to undo the previous client's command */
    own_send(&a, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 0u);
    ASSERT_EQ(blocked, 0u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_TRUE(own_has_name(doc, "by-first-client"));
    (void)rsp;
    remote_client_close(&a);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_undo_own_origin_is_per_connection_not_per_slot)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient a, b;
    BreakEditorDoc *doc;
    u8 applied, blocked;
    u64 e = 0u;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&a, shell, remote);
    doc = break_editor_shell_doc(shell);
    own_spawn(&a, "left-behind", &e);
    remote_client_close(&a);
    remote_wait_connection_count(remote, shell, 0u);

    /* the next connection reuses the host's table row (and likely the same
     * slot) but is a different client: it must not inherit A's history */
    remote_client_connect(&b, shell, remote);
    own_send(&b, BREAK_EDITOR_MSG_UNDO_OWN, &applied, &blocked);
    ASSERT_EQ(applied, 0u);
    ASSERT_EQ(blocked, 0u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_TRUE(own_has_name(doc, "left-behind"));

    remote_client_close(&b);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_set_field_maps_component_and_field_names)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    u32 index, generation;
    f32 value = 0.0f;
    BreakEditorEntityId id;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    doc = break_editor_shell_doc(shell);
    remote_client_send(&c, BREAK_EDITOR_MSG_SPAWN, (const u8[]){0u, 0u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 8u);
    index = (u32)((const u8 *)rsp.payload)[0] | ((u32)((const u8 *)rsp.payload)[1] << 8u) |
            ((u32)((const u8 *)rsp.payload)[2] << 16u) | ((u32)((const u8 *)rsp.payload)[3] << 24u);
    generation = (u32)((const u8 *)rsp.payload)[4] | ((u32)((const u8 *)rsp.payload)[5] << 8u) |
                 ((u32)((const u8 *)rsp.payload)[6] << 16u) | ((u32)((const u8 *)rsp.payload)[7] << 24u);
    id.index = index;
    id.generation = generation;

    /* SET_FIELD without the component → RESULT status=failed (never a
     * half-applied record: no implicit component add on the wire path) */
    ASSERT_FALSE(break_editor_doc_has_component(doc, id,
                                                BREAK_EDITOR_COMPONENT_TRANSFORM));
    {
        u8 req[8 + 2 + 9 + 2 + 5 + 4];
        size_t n = 0u;
        f32 v = 1.5f;
        wr32(req + n, index); n += 4u;
        wr32(req + n, generation); n += 4u;
        wr16(req + n, 9u); n += 2u;
        memcpy(req + n, "Transform", 9u); n += 9u;
        wr16(req + n, 5u); n += 2u;
        memcpy(req + n, "pos.x", 5u); n += 5u;
        memcpy(req + n, &v, 4u); n += 4u;
        remote_client_send(&c, BREAK_EDITOR_MSG_SET_FIELD, req, n);
    }
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SET_FIELD);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 0u); /* ok=0: bounded failure */
    ASSERT_FALSE(break_editor_doc_has_component(doc, id,
                                                BREAK_EDITOR_COMPONENT_TRANSFORM));

    /* Add the component through the shell UI (the undoable path), then the
     * remote SET_FIELD succeeds and Ctrl+Z reverts it. */
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0u));
    emit_click(find(shell, "editor-component-add-64"));
    ASSERT_TRUE(break_editor_doc_has_component(doc, id,
                                               BREAK_EDITOR_COMPONENT_TRANSFORM));
    {
        u8 req[8 + 2 + 9 + 2 + 5 + 4];
        size_t n = 0u;
        f32 v = 1.5f;
        wr32(req + n, index); n += 4u;
        wr32(req + n, generation); n += 4u;
        wr16(req + n, 9u); n += 2u;
        memcpy(req + n, "Transform", 9u); n += 9u;
        wr16(req + n, 5u); n += 2u;
        memcpy(req + n, "pos.x", 5u); n += 5u;
        memcpy(req + n, &v, 4u); n += 4u;
        remote_client_send(&c, BREAK_EDITOR_MSG_SET_FIELD, req, n);
    }
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SET_FIELD);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 1.5f, 1e-6f);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_doc_get_field_f32(
        doc, id, BREAK_EDITOR_COMPONENT_TRANSFORM, 0u, &value));
    ASSERT_FLOAT_EQ(value, 0.0f, 1e-6f);

    /* A bool field takes the same f32 wire value: 0 = false, any other
     * finite value = true, NaN rejected (ok=0). */
    emit_click(find(shell, "editor-component-add-65"));
    ASSERT_TRUE(break_editor_doc_has_component(doc, id,
                                               BREAK_EDITOR_COMPONENT_LIGHT));
    {
        static const f32 wire[3] = {0.0f, 2.0f, NAN};
        static const u8 want_ok[3] = {1u, 1u, 0u};
        static const bool want_on[3] = {false, true, true};
        u32 t;
        for (t = 0u; t < 3u; t++) {
            u8 req[8 + 2 + 5 + 2 + 7 + 4];
            size_t n = 0u;
            bool on = !want_on[t];
            wr32(req + n, index); n += 4u;
            wr32(req + n, generation); n += 4u;
            wr16(req + n, 5u); n += 2u;
            memcpy(req + n, "Light", 5u); n += 5u;
            wr16(req + n, 7u); n += 2u;
            memcpy(req + n, "enabled", 7u); n += 7u;
            memcpy(req + n, &wire[t], 4u); n += 4u;
            remote_client_send(&c, BREAK_EDITOR_MSG_SET_FIELD, req, n);
            ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
            ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SET_FIELD);
            ASSERT_EQ(((const u8 *)rsp.payload)[0], want_ok[t]);
            ASSERT_TRUE(break_editor_doc_get_field_bool(
                doc, id, BREAK_EDITOR_COMPONENT_LIGHT, 5u, &on));
            ASSERT_EQ(on, want_on[t]);
        }
    }

    /* unknown component name → RESULT invalid */
    {
        u8 req[8 + 2 + 3 + 2 + 5 + 4];
        size_t n = 0u;
        f32 v = 1.0f;
        wr32(req + n, index); n += 4u;
        wr32(req + n, generation); n += 4u;
        wr16(req + n, 3u); n += 2u;
        memcpy(req + n, "Foo", 3u); n += 3u;
        wr16(req + n, 5u); n += 2u;
        memcpy(req + n, "pos.x", 5u); n += 5u;
        memcpy(req + n, &v, 4u); n += 4u;
        remote_client_send(&c, BREAK_EDITOR_MSG_SET_FIELD, req, n);
    }
    ASSERT_EQ(remote_client_recv(&c, &rsp), 1u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_RESULT);
    ASSERT_EQ(((const u8 *)rsp.payload)[0], BREAK_EDITOR_PROTO_STATUS_INVALID);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_eval_runs_on_shell_thread_and_returns_console_tail)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    u16 line_count;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    {
        u8 req[2 + 10];
        wr16(req, 10u);
        memcpy(req + 2u, "return 1+2", 10u);
        remote_client_send(&c, BREAK_EDITOR_MSG_EVAL, req, 12u);
    }
    {
        size_t size = remote_client_recv(&c, &rsp);
        const u8 *p;
        size_t off;
        u16 i;
        bool found = false;
        ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_EVAL);
        ASSERT_TRUE(size >= 4u);
        ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u); /* ok */
        line_count = rd16(((const u8 *)rsp.payload) + 1u);
        ASSERT_TRUE(line_count >= 1u);
        p = ((const u8 *)rsp.payload) + 3u;
        off = 0u;
        for (i = 0u; i < line_count; i++) {
            u16 len = rd16(p + off);
            off += 2u;
            ASSERT_TRUE(off + len <= size - 3u);
            if (len == 6u && memcmp(p + off, "lua| 3", 6u) == 0) {
                found = true;
            }
            off += len;
        }
        ASSERT_TRUE(found);
    }
    /* the shell's own console ring carries the same line (shared ring) */
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "lua| 3") !=
                NULL);
    /* a failing eval returns ok=0 with bounded "lua| error:" lines and
     * ZERO partial record application (the console contract: a failed chunk
     * discards its records). */
    {
        u8 req[2 + 16];
        wr16(req, 16u);
        memcpy(req + 2u, "error('boom', 0)", 16u);
        remote_client_send(&c, BREAK_EDITOR_MSG_EVAL, req, 18u);
    }
    {
        size_t size = remote_client_recv(&c, &rsp);
        const u8 *pl;
        bool has_error_line = false;
        ASSERT_TRUE(size >= 3u);
        pl = (const u8 *)rsp.payload;
        ASSERT_EQ(pl[0], 0u);
        {
            u16 lines = rd16(pl + 1u);
            size_t off = 3u;
            u16 i;
            ASSERT_TRUE(lines >= 1u);
            for (i = 0u; i < lines; i++) {
                u16 len = rd16(pl + off);
                off += 2u;
                if (len >= 11u && memcmp(pl + off, "lua| error:", 11u) == 0) {
                    has_error_line = true;
                }
                off += len;
            }
        }
        ASSERT_TRUE(has_error_line);
        ASSERT_EQ(break_editor_doc_entity_count(break_editor_shell_doc(shell)),
                  0u);
    }
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_eval_at_4096_boundary_and_len_mismatch_closes)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    static u8 req[2 + 4094];
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    /* the largest payload the registry limit admits: 4096 B total = 2 B
     * length + 4094 B text. The console core's own 4096 B input bound
     * accepts it: the eval runs and reports its outcome as bounded lines
     * (ok=1 — a bare 'xxxx' chunk is an expression whose value is
     * unrepresentable, an error LINE, not a failed eval), connection up. */
    wr16(req, 4094u);
    memset(req + 2u, 'x', 4094u);
    remote_client_send_raw(&c, BREAK_EDITOR_MSG_EVAL, req, sizeof(req));
    {
        size_t size = remote_client_recv(&c, &rsp);
        ASSERT_TRUE(size >= 3u);
        ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_EVAL);
        ASSERT_EQ(((const u8 *)rsp.payload)[0], 1u);
        ASSERT_EQ(break_editor_remote_connection_count(remote), 1u);
    }
    /* text_len > shipped bytes (4097 declared, 4094 sent — exact-parse
     * mismatch) is a protocol error: fail closed — the handler returns
     * false, the session manager closes the connection, and the table drops
     * it. The client-side close below delivers the CLOSE event that
     * finalizes the drop (the fail-closed path produces NO response — the
     * authoritative observable is the connection-table count). */
    wr16(req, 4097u);
    remote_client_send_raw(&c, BREAK_EDITOR_MSG_EVAL, req, sizeof(req));
    remote_client_close(&c);
    remote_wait_connection_count(remote, shell, 0u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 0u);
    /* a fresh connection still works (the remote never wedged) */
    remote_client_connect(&c, shell, remote);
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_unknown_id_and_malformed_close_connection)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);

    /* unknown id (77, unregistered): hand-crafted frame (the client-side
     * codec refuses to encode unregistered ids) — the server's frame parser
     * rejects it: fail closed, zero doc effect, connection closes. */
    remote_client_send_raw(&c, 77u, NULL, 0u);
    remote_client_wait_eof(&c);
    ASSERT_TRUE(c.saw_eof);
    remote_wait_connection_count(remote, shell, 0u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 0u);
    ASSERT_EQ(break_editor_doc_entity_count(break_editor_shell_doc(shell)),
              0u);

    /* malformed payload (REMOVE declares 8-byte entity id, ships 3): the
     * handler's exact-layout check fails closed (no response; the
     * connection-table drop is the authoritative observable — the
     * client-side close delivers the final CLOSE event). */
    remote_client_close(&c);
    remote_client_connect(&c, shell, remote);
    remote_client_send(&c, BREAK_EDITOR_MSG_REMOVE,
                       (const u8[]){1u, 2u, 3u}, 3u);
    /* the handler fails closed and the server closes the transport: the
     * client reads EOF without any response bytes */
    c.saw_eof = false;
    remote_client_wait_eof(&c);
    ASSERT_TRUE(c.saw_eof);
    remote_client_close(&c);
    remote_wait_connection_count(remote, shell, 0u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 0u);

    /* oversize payload (5000 B > the 4096 B registry limit): hand-crafted
     * frame — the server's frame parser rejects it against the registry
     * payload_limit, fail closed. */
    remote_client_close(&c);
    remote_client_connect(&c, shell, remote);
    {
        static u8 payload5000[5000];
        memset(payload5000, 0xa5u, sizeof(payload5000));
        remote_client_send_raw(&c, BREAK_EDITOR_MSG_DESCRIBE, payload5000,
                               sizeof(payload5000));
        remote_client_wait_eof(&c);
        ASSERT_TRUE(c.saw_eof);
    }
    /* remote still running; a fresh connection works */
    remote_client_close(&c);
    remote_client_connect(&c, shell, remote);
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_disabled_leaves_shell_untouched)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char status_snapshot[256];
    char console_snapshot[1024];
    ASSERT_NOT_NULL(shell);
    /* never created, never started: ticks and shortcuts behave exactly as
     * today (byte-identical status/console text across ticks) */
    snprintf(status_snapshot, sizeof(status_snapshot), "%s",
             break_editor_shell_status_text(shell));
    snprintf(console_snapshot, sizeof(console_snapshot), "%s",
             break_editor_shell_console_text(shell));
    break_editor_shell_tick(shell);
    break_editor_shell_tick(shell);
    ASSERT_STR_EQ(break_editor_shell_status_text(shell), status_snapshot);
    ASSERT_STR_EQ(break_editor_shell_console_text(shell), console_snapshot);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'w', 0u));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Translate");
    /* created but never started: still untouched */
    {
        BreakEditorRemoteConfig cfg;
        BreakEditorRemote *remote;
        memset(&cfg, 0, sizeof(cfg));
        cfg.bind_host = "127.0.0.1";
        cfg.max_connections = 4u;
        remote = break_editor_remote_create(shell, &cfg);
        ASSERT_NOT_NULL(remote);
        ASSERT_FALSE(break_editor_remote_is_running(remote));
        break_editor_shell_tick(shell);
        ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Translate");
        break_editor_remote_destroy(remote);
    }
    break_editor_shell_destroy(shell);
}

TEST(remote_tick_wiring_polls_adapter_every_frame)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    u64 t0, t1;
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    /* detached: the shell tick leaves the remote alone (default OFF
     * discipline — the host wires it via break_editor_shell_set_remote) */
    break_editor_shell_set_remote(shell, NULL);
    ASSERT_TRUE(break_editor_shell_remote(shell) == NULL);
    t0 = break_editor_remote_poll_count(remote);
    break_editor_shell_tick(shell);
    t1 = break_editor_remote_poll_count(remote);
    ASSERT_EQ(t1, t0);
    /* attached: exactly one poll_adapter cycle per shell tick */
    break_editor_shell_set_remote(shell, remote);
    ASSERT_TRUE(break_editor_shell_remote(shell) == remote);
    break_editor_shell_tick(shell);
    t1 = break_editor_remote_poll_count(remote);
    ASSERT_TRUE(t1 > t0);
    t0 = t1;
    break_editor_shell_tick(shell);
    break_editor_shell_tick(shell);
    t1 = break_editor_remote_poll_count(remote);
    ASSERT_TRUE(t1 >= t0 + 2u);
    /* while a client is connected, each tick keeps polling */
    remote_client_connect(&c, shell, remote);
    t0 = break_editor_remote_poll_count(remote);
    break_editor_shell_tick(shell);
    t1 = break_editor_remote_poll_count(remote);
    ASSERT_TRUE(t1 > t0);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_config_validation_and_snapshot)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemoteConfig cfg;
    BreakEditorRemote *remote;
    RemoteClient c;
    u64 keys[8];
    u32 states[8];
    u32 rows;
    ASSERT_NOT_NULL(shell);
    memset(&cfg, 0, sizeof(cfg));
    cfg.bind_host = "127.0.0.1";
    cfg.max_connections = 33u; /* over the ≤ 32 cap */
    ASSERT_TRUE(break_editor_remote_create(shell, &cfg) == NULL);
    cfg.max_connections = 0u;  /* 0 = default cap */
    remote = break_editor_remote_create(shell, &cfg);
    ASSERT_NOT_NULL(remote);
    /* TLS without cert/key fails closed at start */
    {
        BreakEditorRemoteConfig tls_cfg;
        BreakEditorRemote *tls_remote;
        memset(&tls_cfg, 0, sizeof(tls_cfg));
        tls_cfg.bind_host = "127.0.0.1";
        tls_cfg.max_connections = 4u;
        tls_cfg.use_tls = true;
        tls_remote = break_editor_remote_create(shell, &tls_cfg);
        ASSERT_NOT_NULL(tls_remote);
        ASSERT_FALSE(break_editor_remote_start(tls_remote));
        ASSERT_FALSE(break_editor_remote_is_running(tls_remote));
        break_editor_remote_destroy(tls_remote);
    }
    ASSERT_TRUE(break_editor_remote_start(remote));
    ASSERT_EQ(break_editor_remote_admission_denied(remote), 0u);
    /* attach the remote to the shell's per-frame tick (the host wiring —
     * remote_start_default does this for the other tests) */
    break_editor_shell_set_remote(shell, remote);
    remote_client_connect(&c, shell, remote);
    rows = break_editor_remote_connections_snapshot(remote, keys, states, 8u);
    ASSERT_EQ(rows, 1u);
    ASSERT_NEQ(keys[0], 0u);
    ASSERT_EQ(states[0], (u32)BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(break_editor_remote_session_id(remote, keys[0]), 1u);
    remote_client_close(&c);
    remote_wait_connection_count(remote, shell, 0u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 0u);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_null_and_bounded_calls_are_safe)
{
    break_editor_remote_destroy(NULL);
    break_editor_remote_tick(NULL);
    ASSERT_FALSE(break_editor_remote_is_running(NULL));
    ASSERT_EQ(break_editor_remote_port(NULL), 0u);
    ASSERT_EQ(break_editor_remote_admission_denied(NULL), 0u);
    ASSERT_EQ(break_editor_remote_connection_count(NULL), 0u);
    ASSERT_EQ(break_editor_remote_connections_snapshot(NULL, NULL, NULL, 0u),
              0u);
    ASSERT_EQ(break_editor_remote_poll_count(NULL), 0u);
    ASSERT_EQ(break_editor_remote_session_id(NULL, 1u), 0u);
    ASSERT_TRUE(break_editor_remote_create(NULL, NULL) == NULL);
    ASSERT_FALSE(break_editor_remote_set_psk(NULL, NULL, NULL));
}

/* ---------------- Phase 4 Task 3: network panel over a live remote ------- */

static const char *net_state_name(u32 state) {
    switch (state) {
    case BREAK_SESSION_NEW: return "NEW";
    case BREAK_SESSION_AUTHENTICATING: return "AUTHENTICATING";
    case BREAK_SESSION_AUTHENTICATED: return "AUTHENTICATED";
    case BREAK_SESSION_CLOSING: return "CLOSING";
    case BREAK_SESSION_CLOSED: return "CLOSED";
    default: return "UNKNOWN";
    }
}

/* Expected rows, built from the AUTHORITATIVE sources (manager apply stats
 * + reactor/remote accessors), independent of the panel's own reads. */
static void net_expected_rows(BreakEditorRemote *remote,
                              NetRowsSnapshot *out) {
    BreakSessionApplyStats st;
    u64 keys[32];
    u32 states[32];
    u32 n, i;
    memset(out, 0, sizeof(*out));
    memset(&st, 0, sizeof(st));
    break_session_manager_apply_stats(
        (const BreakSessionManager *)break_editor_remote_manager_for_test(
            remote),
        &st);
    (void)snprintf(out->rows[0], 96u,
                   "reactor: running=%u tls=%u outbound=%llu denied=%llu",
                   break_editor_remote_is_running(remote) ? 1u : 0u,
                   break_editor_remote_is_tls(remote) ? 1u : 0u,
                   (unsigned long long)break_editor_remote_outbound_count(
                       remote),
                   (unsigned long long)break_editor_remote_admission_denied(
                       remote));
    (void)snprintf(out->rows[1], 96u,
                   "session: applied=%llu unknown=%llu stale=%llu",
                   (unsigned long long)st.applied,
                   (unsigned long long)st.unknown,
                   (unsigned long long)st.stale);
    (void)snprintf(out->rows[2], 96u,
                   "session: invalid=%llu phase_rejected=%llu",
                   (unsigned long long)st.invalid,
                   (unsigned long long)st.phase_rejected);
    (void)snprintf(out->rows[3], 96u,
                   "session: duplicate=%llu handler_failed=%llu rate_limited=%llu",
                   (unsigned long long)st.duplicate,
                   (unsigned long long)st.handler_failed,
                   (unsigned long long)st.rate_limited);
    (void)snprintf(out->rows[4], 96u, "connections: %u",
                   break_editor_remote_connection_count(remote));
    n = break_editor_remote_connections_snapshot(remote, keys, states, 32u);
    for (i = 0u; i < n && i < 11u; i++) {
        (void)snprintf(out->rows[5u + i], 96u, "conn: key=%llu state=%s",
                       (unsigned long long)keys[i], net_state_name(states[i]));
    }
    out->count = 5u + i;
}

TEST(network_panel_rows_match_session_stats_and_reactor_accessors)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakSessionApplyStats st;
    NetRowsSnapshot got, want;
    u32 i;
    ASSERT_NOT_NULL(shell);
    g_net_clock_us = UINT64_C(1000000);
    break_editor_shell_set_network_clock_for_test(shell, net_test_clock, NULL);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    remote_client_send(&c, BREAK_EDITOR_MSG_SPAWN, (const u8[]){0u, 0u}, 2u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 8u);
    /* commands really went through the manager (non-trivial counters) */
    memset(&st, 0, sizeof(st));
    break_session_manager_apply_stats(
        (const BreakSessionManager *)break_editor_remote_manager_for_test(
            remote),
        &st);
    ASSERT_TRUE(st.applied >= 2u);
    /* past the throttle window: the panel-only tick re-snapshots (no
     * remote tick runs, so the sources are stable for the comparison) */
    g_net_clock_us += UINT64_C(250000);
    break_editor_shell_network_tick_for_test(shell);
    net_rows_capture(shell, &got);
    net_expected_rows(remote, &want);
    ASSERT_EQ(got.count, want.count);
    ASSERT_EQ(got.count, 6u); /* reactor + 3 session + header + 1 conn */
    for (i = 0u; i < got.count; i++) {
        ASSERT_STR_EQ(got.rows[i], want.rows[i]);
        ASSERT_TRUE(strlen(got.rows[i]) < 96u);
    }
    ASSERT_TRUE(strstr(got.rows[0], "running=1 tls=0") != NULL);
    ASSERT_TRUE(strstr(got.rows[5], "state=AUTHENTICATED") != NULL);
    ASSERT_TRUE(break_editor_shell_network_row_text(shell, got.count) == NULL);
    remote_client_close(&c);
    remote_wait_connection_count(remote, shell, 0u);
    /* destroy detaches the shell borrow AND the panel's: the next refresh
     * renders "remote: off" (no dangling read — ASan lane) */
    break_editor_remote_destroy(remote);
    g_net_clock_us += UINT64_C(250000);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_network_row_count(shell), 1u);
    ASSERT_STR_EQ(break_editor_shell_network_row_text(shell, 0u), "remote: off");
    break_editor_shell_destroy(shell);
}

TEST(network_panel_shell_destroyed_before_attached_remote)
{
    /* reverse teardown: the host destroys the shell while the remote (and
     * a live session) is still attached. The shell severs the remote's
     * back-pointer, so the later remote tick/destroy never touch the freed
     * shell, its network panel, or its doc (ASan lane pins zero reports). */
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    ASSERT_NOT_NULL(shell);
    g_net_clock_us = UINT64_C(2000000);
    break_editor_shell_set_network_clock_for_test(shell, net_test_clock, NULL);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    g_net_clock_us += UINT64_C(250000);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_network_row_count(shell) >= 6u);
    break_editor_shell_destroy(shell);
    /* the orphaned remote is stopped and inert (no handler can reach the
     * freed doc; the tick is a no-op) */
    ASSERT_FALSE(break_editor_remote_is_running(remote));
    break_editor_remote_tick(remote);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 1u);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
}

TEST(network_panel_rows_bounded_with_more_than_11_connections)
{
    /* 13 live connections: 5 fixed rows + 11 connection rows = 16 (the
     * storage cap); the header row still carries the full count */
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemoteConfig cfg;
    BreakEditorRemote *remote;
    RemoteClient c[13];
    u32 i, n;
    ASSERT_NOT_NULL(shell);
    g_net_clock_us = UINT64_C(3000000);
    break_editor_shell_set_network_clock_for_test(shell, net_test_clock, NULL);
    memset(&cfg, 0, sizeof(cfg));
    cfg.bind_host = "127.0.0.1";
    cfg.max_connections = 16u;
    remote = break_editor_remote_create(shell, &cfg);
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_start(remote));
    break_editor_shell_set_remote(shell, remote);
    for (i = 0u; i < 13u; i++) {
        c[i].fd = -1;
    }
    for (i = 0u; i < 13u; i++) {
        /* remote_client_connect only waits for count >= 1: adopt each
         * connection before the next connect so the accept backlog drains */
        remote_client_connect(&c[i], shell, remote);
        remote_wait_connection_count(remote, shell, i + 1u);
    }
    n = break_editor_remote_connection_count(remote);
    g_net_clock_us += UINT64_C(250000);
    break_editor_shell_network_tick_for_test(shell);
    for (i = 0u; i < 13u; i++) {
        remote_client_close(&c[i]);
    }
    ASSERT_EQ(n, 13u);
    ASSERT_EQ(break_editor_shell_network_row_count(shell), 16u);
    ASSERT_STR_EQ(break_editor_shell_network_row_text(shell, 4u),
                  "connections: 13");
    for (i = 5u; i < 16u; i++) {
        const char *t = break_editor_shell_network_row_text(shell, i);
        ASSERT_NOT_NULL(t);
        ASSERT_TRUE(strncmp(t, "conn: key=", 10u) == 0);
        ASSERT_TRUE(strlen(t) < 96u);
    }
    ASSERT_TRUE(break_editor_shell_network_row_text(shell, 16u) == NULL);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(network_panel_throttle_4hz_row_storage_unchanged_within_250ms)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    NetRowsSnapshot first, held, want, after;
    ASSERT_NOT_NULL(shell);
    g_net_clock_us = UINT64_C(5000000);
    break_editor_shell_set_network_clock_for_test(shell, net_test_clock, NULL);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    /* attach forces a re-snapshot on the next tick (the clock is frozen,
     * so this is the ONLY refresh until it advances) */
    remote_client_connect(&c, shell, remote);
    net_rows_capture(shell, &first);
    ASSERT_TRUE(first.count >= 5u);
    /* many ticks inside the window, while the sources DO change */
    g_net_clock_us += UINT64_C(100000);
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    g_net_clock_us += UINT64_C(149999); /* 249,999 us since the refresh */
    break_editor_shell_tick(shell);
    break_editor_shell_tick(shell);
    net_rows_capture(shell, &held);
    ASSERT_TRUE(net_rows_equal(&first, &held));
    net_expected_rows(remote, &want);
    ASSERT_FALSE(net_rows_equal(&want, &held)); /* stats moved underneath */
    /* exactly 250,000 us: refreshes to the live values */
    g_net_clock_us += UINT64_C(1);
    break_editor_shell_network_tick_for_test(shell);
    net_rows_capture(shell, &after);
    net_expected_rows(remote, &want);
    ASSERT_TRUE(net_rows_equal(&want, &after));
    ASSERT_FALSE(net_rows_equal(&first, &after));
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(network_panel_refresh_never_mutates_remote_state)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    RemoteClient c;
    BreakNetEnvelope rsp;
    BreakSessionApplyStats st0, st1;
    const BreakSessionManager *mgr;
    u64 keys0[8], keys1[8];
    u32 states0[8], states1[8];
    u32 n0, n1, i;
    u64 polls0, denied0, outbound0;
    usize entities0;
    static char console0[8192];
    ASSERT_NOT_NULL(shell);
    g_net_clock_us = UINT64_C(9000000);
    break_editor_shell_set_network_clock_for_test(shell, net_test_clock, NULL);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    remote_client_connect(&c, shell, remote);
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    mgr = (const BreakSessionManager *)break_editor_remote_manager_for_test(
        remote);
    memset(&st0, 0, sizeof(st0));
    break_session_manager_apply_stats(mgr, &st0);
    n0 = break_editor_remote_connections_snapshot(remote, keys0, states0, 8u);
    polls0 = break_editor_remote_poll_count(remote);
    denied0 = break_editor_remote_admission_denied(remote);
    outbound0 = (u64)break_editor_remote_outbound_count(remote);
    entities0 = break_editor_doc_entity_count(break_editor_shell_doc(shell));
    (void)snprintf(console0, sizeof(console0), "%s",
                   break_editor_shell_console_text(shell));
    /* 8 panel-only refreshes (each past the window) */
    for (i = 0u; i < 8u; i++) {
        g_net_clock_us += UINT64_C(250000);
        break_editor_shell_network_tick_for_test(shell);
    }
    ASSERT_TRUE(break_editor_shell_network_row_count(shell) >= 6u);
    memset(&st1, 0, sizeof(st1));
    break_session_manager_apply_stats(mgr, &st1);
    ASSERT_EQ(memcmp(&st0, &st1, sizeof(st0)), 0);
    n1 = break_editor_remote_connections_snapshot(remote, keys1, states1, 8u);
    ASSERT_EQ(n1, n0);
    for (i = 0u; i < n0; i++) {
        ASSERT_EQ(keys1[i], keys0[i]);
        ASSERT_EQ(states1[i], states0[i]);
    }
    ASSERT_EQ(break_editor_remote_poll_count(remote), polls0);
    ASSERT_EQ(break_editor_remote_admission_denied(remote), denied0);
    ASSERT_EQ((u64)break_editor_remote_outbound_count(remote), outbound0);
    ASSERT_EQ(break_editor_doc_entity_count(break_editor_shell_doc(shell)),
              entities0);
    ASSERT_STR_EQ(break_editor_shell_console_text(shell), console0);
    ASSERT_TRUE(break_editor_remote_is_running(remote));
    /* the connection is still usable afterwards (no close was issued) */
    remote_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
    ASSERT_EQ(remote_client_recv(&c, &rsp), 7u);
    remote_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

#ifdef BREAK_ENABLE_CRYPTO

/* ---------------- Phase 4 Task 2: TLS + CHALLENGE/AUTH-v2 ----------------
 * In-test TLS client (raw socket + client-role SnowSsl, the
 * test_break_net_tls.c idiom). The host reactor is STEP-mode, so every wait
 * loop ticks the shell (the server only progresses on the shell thread).
 * Fixture PEMs are the pinned Snowflake self-signed test certs (test-only). */

#ifndef BREAK_TEST_SSL_FIXTURE_DIR
#error "BREAK_TEST_SSL_FIXTURE_DIR must be defined by the build system"
#endif
#define EDITOR_TLS_STR2(x) #x
#define EDITOR_TLS_STR(x) EDITOR_TLS_STR2(x)

static const u8 k_tls_psk[32] = {
    0x10u, 0x21u, 0x32u, 0x43u, 0x54u, 0x65u, 0x76u, 0x87u,
    0x98u, 0xa9u, 0xbau, 0xcbu, 0xdcu, 0xedu, 0xfeu, 0x0fu,
    0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u, 0x88u,
    0x99u, 0xaau, 0xbbu, 0xccu, 0xddu, 0xeeu, 0xffu, 0x01u};
static const u8 k_tls_key_id[8] = {'e', 'd', 'i', 't', '0', '0', '0', '1'};

static void tls_fixture_path(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s/%s", EDITOR_TLS_STR(BREAK_TEST_SSL_FIXTURE_DIR),
             name);
}

typedef struct {
    int fd;
    SnowSslCtx *ctx;
    SnowSsl *ssl;
    SnowNetworkBuffer *plain;
    BreakEditorShell *shell;
    u32 next_seq;
    u8 server_nonce[16];
} TlsRemoteClient;

static void tls_client_pump(TlsRemoteClient *c, int poll_ms) {
    struct pollfd pfd = {c->fd, POLLIN, 0};
    break_editor_shell_tick(c->shell);
    (void)poll(&pfd, 1, poll_ms);
}

static bool tls_client_flush(TlsRemoteClient *c, SnowNetworkBuffer *out) {
    size_t size = SnowNetworkBufferLength(out);
    size_t copied = 0u, off = 0u;
    u8 *flat;
    if (size == 0u) {
        return true;
    }
    flat = (u8 *)malloc(size);
    if (flat == NULL ||
        SnowNetworkBufferCopyTo(out, flat, size, &copied) != SNOW_OK ||
        copied != size) {
        free(flat);
        return false;
    }
    SnowNetworkBufferClear(out);
    while (off < size) {
        ssize_t n = write(c->fd, flat + off, size - off);
        if (n <= 0) {
            free(flat);
            return false;
        }
        off += (size_t)n;
    }
    free(flat);
    return true;
}

/* One deadline-bounded read burst: 1 = bytes consumed, 0 = nothing yet,
 * -1 = peer closed / TLS error. */
static int tls_client_read_burst(TlsRemoteClient *c, SnowNetworkBuffer *out,
                                 bool handshake) {
    u8 buf[4096];
    struct pollfd pfd = {c->fd, POLLIN, 0};
    ssize_t got;
    break_editor_shell_tick(c->shell);
    if (poll(&pfd, 1, 5) <= 0) {
        return 0;
    }
    got = read(c->fd, buf, sizeof(buf));
    if (got <= 0) {
        return -1;
    }
    if (handshake) {
        return SnowSslDoHandshake(c->ssl, out, buf, (size_t)got) == 0 ? 1
                                                                         : -1;
    }
    return SnowSslRead(c->ssl, buf, (size_t)got, c->plain) == 0 ? 1 : -1;
}

static bool tls_client_send_wire(TlsRemoteClient *c, const u8 *wire,
                                 size_t size) {
    SnowNetworkBuffer *out = NULL;
    bool ok;
    if (SnowNetworkBufferCreate(&out) != SNOW_OK) {
        return false;
    }
    ok = SnowSslWrite(c->ssl, (const char *)wire, size, out) == 0 &&
         tls_client_flush(c, out);
    SnowNetworkBufferDestroy(out);
    return ok;
}

static bool tls_client_send(TlsRemoteClient *c, u16 id, u16 version,
                            const u8 *payload, size_t size) {
    BreakNetEnvelope env;
    u8 wire[BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_EDITOR_PROTO_MAX_PAYLOAD];
    size_t wire_size = 0u;
    memset(&env, 0, sizeof(env));
    env.protocol_version = version;
    env.message_id = id;
    env.sequence = c->next_seq++;
    env.payload = payload;
    env.payload_size = size;
    if (break_net_envelope_encode(&env, wire, sizeof(wire), &wire_size) !=
        BREAK_NET_ENVELOPE_OK) {
        return false;
    }
    return tls_client_send_wire(c, wire, wire_size);
}

/* Reads one decrypted envelope; payload copied into the static buffer. */
static bool tls_client_recv_timeout(TlsRemoteClient *c, BreakNetEnvelope *out_env,
                                    u32 timeout_ms) {
    static u8 frame[BREAK_NET_ENVELOPE_HEADER_SIZE +
                    BREAK_EDITOR_PROTO_MAX_PAYLOAD];
    u64 deadline = remote_monotonic_us() + (u64)timeout_ms * UINT64_C(1000);
    while (remote_monotonic_us() < deadline) {
        size_t have = SnowNetworkBufferLength(c->plain);
        if (have >= BREAK_NET_ENVELOPE_HEADER_SIZE) {
            size_t n = 0u, need;
            u32 payload_size;
            if (SnowNetworkBufferGetHeader(c->plain,
                                               BREAK_NET_ENVELOPE_HEADER_SIZE,
                                               frame, sizeof(frame), &n) !=
                SNOW_OK) {
                return false;
            }
            payload_size = (u32)frame[14] | ((u32)frame[15] << 8u) |
                           ((u32)frame[16] << 16u) | ((u32)frame[17] << 24u);
            need = BREAK_NET_ENVELOPE_HEADER_SIZE + (size_t)payload_size;
            if (need > sizeof(frame)) {
                return false;
            }
            if (have >= need) {
                if (SnowNetworkBufferGetHeader(c->plain, need, frame,
                                                   sizeof(frame), &n) !=
                        SNOW_OK ||
                    n != need ||
                    SnowNetworkBufferMoveHeader(c->plain, need) !=
                        SNOW_OK) {
                    return false;
                }
                return break_net_envelope_decode(frame, need, out_env) ==
                       BREAK_NET_ENVELOPE_OK;
            }
        }
        if (tls_client_read_burst(c, NULL, false) < 0) {
            return false;
        }
    }
    return false;
}

static bool tls_client_recv(TlsRemoteClient *c, BreakNetEnvelope *out_env) {
    return tls_client_recv_timeout(c, out_env, 5000u);
}

/* TCP connect + TLS handshake + CHALLENGE receive (server nonce captured). */
static bool tls_client_open(TlsRemoteClient *c, BreakEditorShell *shell,
                            BreakEditorRemote *remote) {
    struct sockaddr_in address;
    SnowSslCtxOpts opts;
    SnowNetworkBuffer *out = NULL;
    BreakNetEnvelope challenge;
    u64 deadline;
    bool ok = false;
    memset(c, 0, sizeof(*c));
    c->shell = shell;
    c->next_seq = 1u;
    c->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (c->fd < 0) {
        return false;
    }
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(break_editor_remote_port(remote));
    if (connect(c->fd, (const struct sockaddr *)&address, sizeof(address)) !=
        0) {
        return false;
    }
    memset(&opts, 0, sizeof(opts));
    c->ctx = SnowSslCtxNew(&opts, NULL);
    c->ssl = c->ctx != NULL ? SnowSslNew(c->ctx) : NULL;
    if (c->ssl == NULL || SnowSslInit(c->ssl, false) != SNOW_OK ||
        SnowNetworkBufferCreate(&c->plain) != SNOW_OK ||
        SnowNetworkBufferCreate(&out) != SNOW_OK) {
        goto done;
    }
    if (SnowSslDoHandshake(c->ssl, out, NULL, 0u) != 0 ||
        !tls_client_flush(c, out)) {
        goto done;
    }
    deadline = remote_monotonic_us() + UINT64_C(5000000);
    while (!SnowSslIsHandshaked(c->ssl) &&
           remote_monotonic_us() < deadline) {
        if (tls_client_read_burst(c, out, true) < 0 ||
            !tls_client_flush(c, out)) {
            goto done;
        }
    }
    if (!SnowSslIsHandshaked(c->ssl) || !tls_client_recv(c, &challenge) ||
        challenge.message_id != BREAK_NET_MESSAGE_ID_CHALLENGE ||
        challenge.protocol_version != 1u || challenge.payload_size != 16u) {
        goto done;
    }
    memcpy(c->server_nonce, challenge.payload, 16u);
    ok = true;
done:
    SnowNetworkBufferDestroy(out);
    return ok;
}

/* Pumps until the server closes the stream (EOF / reset / TLS error) or
 * 5 s pass. Any decrypted bytes stay in c->plain for the caller to check. */
static bool tls_client_wait_eof(TlsRemoteClient *c) {
    u64 deadline = remote_monotonic_us() + UINT64_C(5000000);
    while (remote_monotonic_us() < deadline) {
        if (tls_client_read_burst(c, NULL, false) < 0) {
            return true;
        }
    }
    return false;
}

static void tls_client_close(TlsRemoteClient *c) {
    SnowNetworkBufferDestroy(c->plain);
    SnowSslFree(c->ssl);
    SnowSslCtxFree(c->ctx);
    if (c->fd >= 0) {
        close(c->fd);
    }
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

/* AUTH v2: key_id[8] || client_nonce[16] || HMAC-SHA256(psk, "BRKAUTH2" ||
 * server_nonce || client_nonce). */
static bool tls_client_send_auth(TlsRemoteClient *c, const u8 key_id[8],
                                 const u8 psk[32], bool tamper) {
    u8 payload[56];
    u8 context[40];
    u32 i;
    memcpy(payload, key_id, 8u);
    for (i = 0u; i < 16u; i++) {
        payload[8u + i] = (u8)(0x5au + i);
    }
    memcpy(context, "BRKAUTH2", 8u);
    memcpy(context + 8u, c->server_nonce, 16u);
    memcpy(context + 24u, payload + 8u, 16u);
    if (!break_crypto_hmac_sha256(psk, 32u, context, sizeof(context),
                                  payload + 24u)) {
        return false;
    }
    if (tamper) {
        payload[24u] ^= 0x80u;
    }
    return tls_client_send(c, BREAK_NET_MESSAGE_ID_AUTH, 2u, payload,
                           sizeof(payload));
}

static bool tls_wait_first_state(BreakEditorRemote *remote,
                                 BreakEditorShell *shell, u32 want) {
    u64 deadline = remote_monotonic_us() + UINT64_C(5000000);
    while (remote_monotonic_us() < deadline) {
        u64 keys[4];
        u32 states[4];
        if (break_editor_remote_connections_snapshot(remote, keys, states, 4u) >=
                1u &&
            states[0] == want) {
            return true;
        }
        break_editor_shell_tick(shell);
        {
            struct timespec ts = {0, 1000000L};
            nanosleep(&ts, NULL);
        }
    }
    return false;
}

static BreakEditorRemoteConfig tls_remote_config(char *cert, char *key,
                                                 size_t cap) {
    BreakEditorRemoteConfig cfg;
    tls_fixture_path(cert, cap, "snow_test_cert.pem");
    tls_fixture_path(key, cap, "snow_test_key.pem");
    memset(&cfg, 0, sizeof(cfg));
    cfg.bind_host = "127.0.0.1";
    cfg.bind_port = 0u;
    cfg.max_connections = 8u;
    cfg.use_tls = true;
    cfg.tls_cert_file = cert;
    cfg.tls_key_file = key;
    return cfg;
}

static BreakEditorRemote *tls_remote_start_timeout(BreakEditorShell *shell,
                                                   u32 auth_timeout_ms) {
    char cert[512], key[512];
    BreakEditorRemoteConfig cfg = tls_remote_config(cert, key, sizeof(cert));
    cfg.auth_timeout_ms = auth_timeout_ms;
    BreakEditorRemote *remote = break_editor_remote_create(shell, &cfg);
    if (remote == NULL || !break_editor_remote_set_psk(remote, k_tls_key_id,
                                                       k_tls_psk) ||
        !break_editor_remote_start(remote)) {
        printf("  FAIL: %s:%d: TLS remote start failed\n", __FILE__, __LINE__);
        g_test_fail++;
        break_editor_remote_destroy(remote);
        return NULL;
    }
    break_editor_shell_set_remote(shell, remote);
    return remote;
}

static BreakEditorRemote *tls_remote_start(BreakEditorShell *shell) {
    return tls_remote_start_timeout(shell, 0u);
}

TEST(remote_tls_auth_v2_client_describe_and_spawn)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    remote = tls_remote_start(shell);
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(tls_client_open(&c, shell, remote));
    /* TLS mode never auto-authenticates: the session waits in NEW */
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&c, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(
        tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_AUTHENTICATED));
    ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&c, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    ASSERT_EQ(rsp.payload_size, 7u);
    ASSERT_EQ(rd16(rsp.payload), BREAK_EDITOR_PROTO_VERSION);
    {
        u8 req[2 + 4];
        wr16(req, 4u);
        memcpy(req + 2u, "hero", 4u);
        ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_SPAWN,
                                    BREAK_EDITOR_PROTO_VERSION, req,
                                    sizeof(req)));
    }
    ASSERT_TRUE(tls_client_recv(&c, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SPAWN);
    ASSERT_EQ(rsp.payload_size, 8u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    /* the remote spawn stays undoable from the local shell */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    tls_client_close(&c);
    remote_wait_connection_count(remote, shell, 0u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 0u);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* Keyring: several per-device keys authenticate side by side; revoking one
 * refuses new AUTH with it and closes the sessions that authenticated with
 * it, while sessions on other keys stay up. */
TEST(remote_tls_keyring_add_and_revoke)
{
    static const u8 k_dev2_id[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', '2'};
    static const u8 k_dev2_psk[32] = {
        0xa0u, 0xa1u, 0xa2u, 0xa3u, 0xa4u, 0xa5u, 0xa6u, 0xa7u,
        0xa8u, 0xa9u, 0xaau, 0xabu, 0xacu, 0xadu, 0xaeu, 0xafu,
        0xb0u, 0xb1u, 0xb2u, 0xb3u, 0xb4u, 0xb5u, 0xb6u, 0xb7u,
        0xb8u, 0xb9u, 0xbau, 0xbbu, 0xbcu, 0xbdu, 0xbeu, 0xbfu};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient a, b, c2;
    BreakNetEnvelope rsp;
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start(shell);
    ASSERT_NOT_NULL(remote);
    /* a second device key added while running */
    ASSERT_TRUE(break_editor_remote_add_key(remote, k_dev2_id, k_dev2_psk));
    ASSERT_EQ(break_editor_remote_key_count(remote), 2u);
    /* duplicate key id refused */
    ASSERT_FALSE(break_editor_remote_add_key(remote, k_dev2_id, k_tls_psk));

    ASSERT_TRUE(tls_client_open(&a, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&a, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(tls_client_send(&a, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&a, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);

    ASSERT_TRUE(tls_client_open(&b, shell, remote));
    remote_wait_connection_count(remote, shell, 2u);
    ASSERT_TRUE(tls_client_send_auth(&b, k_dev2_id, k_dev2_psk, false));
    ASSERT_TRUE(tls_client_send(&b, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&b, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);

    /* revoke device 2: its session is closed, device 1 keeps working */
    ASSERT_TRUE(break_editor_remote_revoke_key(remote, k_dev2_id));
    ASSERT_FALSE(break_editor_remote_revoke_key(remote, k_dev2_id));
    ASSERT_EQ(break_editor_remote_key_count(remote), 1u);
    ASSERT_TRUE(tls_client_wait_eof(&b));
    remote_wait_connection_count(remote, shell, 1u);
    ASSERT_TRUE(tls_client_send(&a, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&a, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);

    /* a new connection with the revoked key is refused */
    ASSERT_TRUE(tls_client_open(&c2, shell, remote));
    remote_wait_connection_count(remote, shell, 2u);
    ASSERT_TRUE(tls_client_send_auth(&c2, k_dev2_id, k_dev2_psk, false));
    ASSERT_TRUE(tls_client_wait_eof(&c2));
    ASSERT_EQ(SnowNetworkBufferLength(c2.plain), 0u);

    tls_client_close(&c2);
    tls_client_close(&b);
    tls_client_close(&a);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* A connection slot freed by a disconnect must not carry its key
 * attribution into the next connection: a new session on the same slot that
 * authenticates with key B is closed when B is revoked, and revoking the
 * first connection's key A leaves it alone. */
TEST(remote_tls_keyring_attribution_does_not_leak_across_reused_slots)
{
    static const u8 k_b_id[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'b'};
    u8 b_psk[32];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient a, b;
    BreakNetEnvelope rsp;
    usize i;
    for (i = 0u; i < 32u; i++) b_psk[i] = (u8)(0x90u + i);
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start(shell); /* key A = edit0001 */
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_add_key(remote, k_b_id, b_psk));

    /* connection 1 authenticates with key A, then disconnects */
    ASSERT_TRUE(tls_client_open(&a, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&a, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(tls_client_send(&a, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&a, &rsp));
    tls_client_close(&a);
    remote_wait_connection_count(remote, shell, 0u);

    /* connection 2 reuses the freed slot and authenticates with key B */
    ASSERT_TRUE(tls_client_open(&b, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&b, k_b_id, b_psk, false));
    ASSERT_TRUE(tls_client_send(&b, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&b, &rsp));

    /* revoking A must not touch connection 2 */
    ASSERT_TRUE(break_editor_remote_revoke_key(remote, k_tls_key_id));
    ASSERT_TRUE(tls_client_send(&b, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&b, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    /* revoking B closes it */
    ASSERT_TRUE(break_editor_remote_revoke_key(remote, k_b_id));
    ASSERT_TRUE(tls_client_wait_eof(&b));
    tls_client_close(&b);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* Reloading the keyring file applies the difference: keys no longer listed
 * are revoked (their sessions closed), new keys are added, unchanged keys
 * keep their sessions. A malformed file changes nothing. */
TEST(remote_tls_keyring_reload_revokes_removed_keys)
{
    static const char *k_ring = "editor_remote_reload_test.keyring";
    static const u8 k_two_id[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', '2'};
    u8 two_psk[32];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient a, b;
    BreakNetEnvelope rsp;
    FILE *f;
    usize i;
    for (i = 0u; i < 32u; i++) two_psk[i] = (u8)(0x40u + i);
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start(shell); /* key edit0001 */
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_add_key(remote, k_two_id, two_psk));

    ASSERT_TRUE(tls_client_open(&a, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&a, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(tls_client_send(&a, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&a, &rsp));
    ASSERT_TRUE(tls_client_open(&b, shell, remote));
    remote_wait_connection_count(remote, shell, 2u);
    ASSERT_TRUE(tls_client_send_auth(&b, k_two_id, two_psk, false));
    ASSERT_TRUE(tls_client_send(&b, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&b, &rsp));

    /* malformed file: rejected, both keys stay */
    f = fopen(k_ring, "wb");
    ASSERT_NOT_NULL(f);
    fputs("not a key line\n", f);
    fclose(f);
    ASSERT_FALSE(break_editor_remote_reload_keyring(remote, k_ring));
    ASSERT_EQ(break_editor_remote_key_count(remote), 2u);

    /* the file now lists only edit0001 (same psk) plus a new device03 */
    f = fopen(k_ring, "wb");
    ASSERT_NOT_NULL(f);
    fprintf(f, "6564697430303031 ");
    for (i = 0u; i < 32u; i++) fprintf(f, "%02x", k_tls_psk[i]);
    fprintf(f, "\n6465766963653033 ");
    for (i = 0u; i < 32u; i++) fprintf(f, "%02x", (unsigned)(0x70u + i));
    fprintf(f, "\n");
    fclose(f);
    ASSERT_TRUE(break_editor_remote_reload_keyring(remote, k_ring));
    remove(k_ring);
    ASSERT_EQ(break_editor_remote_key_count(remote), 2u);
    ASSERT_TRUE(tls_client_wait_eof(&b)); /* device02 removed: closed */
    remote_wait_connection_count(remote, shell, 1u);
    ASSERT_TRUE(tls_client_send(&a, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&a, &rsp)); /* edit0001 unchanged: still up */
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    tls_client_close(&b);
    tls_client_close(&a);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* Writes `key_line` + "\n" followed by one '#' comment line so the file is
 * exactly `total` bytes (total >= strlen(key_line) + 3). */
static bool remote_write_padded_keyring(const char *path, const char *key_line,
                                        usize total)
{
    static char buf[4096];
    usize n = strlen(key_line);
    FILE *f;
    bool ok;
    if (total > sizeof(buf) || total < n + 3u) return false;
    memcpy(buf, key_line, n);
    buf[n] = '\n';
    buf[n + 1u] = '#';
    memset(buf + n + 2u, 'x', total - n - 3u);
    buf[total - 1u] = '\n';
    f = fopen(path, "wb");
    if (f == NULL) return false;
    ok = fwrite(buf, 1u, total, f) == total;
    return fclose(f) == 0 && ok;
}

/* Reload keeps the editor's 2047-byte keyring limit (it reads through the
 * editor's own reader, not break_keyring_load_file's 512 KiB one), and a
 * re-keyed id (same key id, new secret) revokes the session that used the
 * old secret while the new secret authenticates. */
TEST(remote_tls_keyring_reload_enforces_the_size_limit_and_rekeys)
{
    static const char *k_ring = "editor_remote_rekey_test.keyring";
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient a, c;
    BreakNetEnvelope rsp;
    u8 new_psk[32];
    char line[96];
    FILE *f;
    usize i;
    bool oversize_rejected, at_limit_ok, rekeyed, a_closed, c_auth;
    u32 after_oversize, after_rekey;
    for (i = 0u; i < 32u; i++) new_psk[i] = (u8)(0x90u + i);
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start(shell); /* key edit0001 */
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(tls_client_open(&a, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&a, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(tls_client_send(&a, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&a, &rsp));

    /* one valid key line padded with a comment line to exactly 2048 bytes is
     * over the editor limit: rejected, ring unchanged; 2047 bytes is accepted */
    snprintf(line, sizeof(line), "6564697430303031 ");
    for (i = 0u; i < 32u; i++) {
        snprintf(line + 17u + 2u * i, sizeof(line) - 17u - 2u * i, "%02x",
                 (unsigned)k_tls_psk[i]);
    }
    oversize_rejected = !remote_write_padded_keyring(k_ring, line, 2048u) ||
                        !break_editor_remote_reload_keyring(remote, k_ring);
    after_oversize = break_editor_remote_key_count(remote);
    at_limit_ok = remote_write_padded_keyring(k_ring, line, 2047u) &&
                  break_editor_remote_reload_keyring(remote, k_ring);

    /* re-key edit0001: same id, new secret */
    f = fopen(k_ring, "wb");
    ASSERT_NOT_NULL(f);
    fprintf(f, "6564697430303031 ");
    for (i = 0u; i < 32u; i++) fprintf(f, "%02x", (unsigned)new_psk[i]);
    fprintf(f, "\n");
    fclose(f);
    rekeyed = break_editor_remote_reload_keyring(remote, k_ring);
    remove(k_ring);
    after_rekey = break_editor_remote_key_count(remote);
    a_closed = tls_client_wait_eof(&a); /* old secret's session is revoked */
    remote_wait_connection_count(remote, shell, 0u);
    c_auth = tls_client_open(&c, shell, remote) &&
             tls_client_send_auth(&c, k_tls_key_id, new_psk, false) &&
             tls_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE,
                             BREAK_EDITOR_PROTO_VERSION, NULL, 0u) &&
             tls_client_recv(&c, &rsp) &&
             rsp.message_id == BREAK_EDITOR_MSG_DESCRIBE;
    tls_client_close(&c);
    tls_client_close(&a);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
    ASSERT_TRUE(oversize_rejected);
    ASSERT_EQ(after_oversize, 1u);
    ASSERT_TRUE(at_limit_ok);
    ASSERT_TRUE(rekeyed);
    ASSERT_EQ(after_rekey, 1u);
    ASSERT_TRUE(a_closed);
    ASSERT_TRUE(c_auth);
}

/* The keyring file watcher compares whole-second mtimes. A truncate followed by
 * the finished rewrite inside one second raises ONE event, the reader sees the
 * empty file, rejects it, and nothing ever looks again, so a revocation is
 * lost. The periodic content re-read closes that: no change event is delivered
 * in this test at all. */
TEST(remote_tls_keyring_revocation_survives_a_missed_change_event)
{
    static const char *k_ring = "editor_remote_resync_test.keyring";
    static const u8 k_two_id[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', '2'};
    u8 two_psk[32];
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient a, b;
    BreakNetEnvelope rsp;
    FILE *f;
    usize i;
    u64 checks0, rejects0;
    for (i = 0u; i < 32u; i++) two_psk[i] = (u8)(0x40u + i);
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start(shell); /* key edit0001 */
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_add_key(remote, k_two_id, two_psk));
    ASSERT_TRUE(tls_client_open(&a, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&a, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(tls_client_send(&a, BREAK_EDITOR_MSG_DESCRIBE, BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&a, &rsp));
    ASSERT_TRUE(tls_client_open(&b, shell, remote));
    remote_wait_connection_count(remote, shell, 2u);
    ASSERT_TRUE(tls_client_send_auth(&b, k_two_id, two_psk, false));
    ASSERT_TRUE(tls_client_send(&b, BREAK_EDITOR_MSG_DESCRIBE, BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&b, &rsp));

    /* the operator's editor truncated the file: it is empty for a moment */
    f = fopen(k_ring, "wb");
    ASSERT_NOT_NULL(f);
    fclose(f);
    ASSERT_TRUE(break_editor_remote_watch_keyring(remote, k_ring, 1u));
    checks0 = break_editor_remote_keyring_checks(remote);
    rejects0 = break_editor_remote_keyring_rejects(remote);
    for (int n = 0; n < 40; n++) {
        break_editor_shell_tick(shell);
        time_sleep_us(2000u);
    }
    ASSERT_TRUE(break_editor_remote_keyring_checks(remote) > checks0);
    ASSERT_TRUE(break_editor_remote_keyring_rejects(remote) > rejects0);   /* seen and refused */
    ASSERT_EQ(break_editor_remote_key_count(remote), 2u);                 /* the ring is unchanged */

    /* the write finishes: only edit0001 is left. No change event is raised here. */
    f = fopen(k_ring, "wb");
    ASSERT_NOT_NULL(f);
    fprintf(f, "6564697430303031 ");
    for (i = 0u; i < 32u; i++) fprintf(f, "%02x", k_tls_psk[i]);
    fprintf(f, "\n");
    fclose(f);
    for (int n = 0; n < 200 && break_editor_remote_key_count(remote) != 1u; n++) {
        break_editor_shell_tick(shell);
        time_sleep_us(2000u);
    }
    remove(k_ring);
    ASSERT_EQ(break_editor_remote_key_count(remote), 1u);
    ASSERT_TRUE(tls_client_wait_eof(&b));            /* device02 was revoked and its session closed */
    ASSERT_TRUE(tls_client_send(&a, BREAK_EDITOR_MSG_DESCRIBE, BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&a, &rsp));          /* edit0001 is still up */
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    tls_client_close(&b);
    tls_client_close(&a);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_keyring_watch_is_off_by_default_and_validates_its_arguments)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    char longp[600];
    ASSERT_NOT_NULL(shell);
    remote = remote_start_default(shell);
    ASSERT_NOT_NULL(remote);
    ASSERT_EQ(break_editor_remote_keyring_checks(remote), 0u);
    for (int n = 0; n < 20; n++) {
        break_editor_shell_tick(shell);
        time_sleep_us(2000u);
    }
    ASSERT_EQ(break_editor_remote_keyring_checks(remote), 0u);      /* nothing is read unless asked */
    ASSERT_FALSE(break_editor_remote_watch_keyring(NULL, "x", 10u));
    memset(longp, 'a', sizeof(longp) - 1u);
    longp[sizeof(longp) - 1u] = '\0';
    ASSERT_FALSE(break_editor_remote_watch_keyring(remote, longp, 10u));  /* does not fit: refused, not cut */
    ASSERT_TRUE(break_editor_remote_watch_keyring(remote, "x", 0u));      /* 0 turns it off */
    ASSERT_TRUE(break_editor_remote_watch_keyring(remote, NULL, 10u));
    ASSERT_EQ(break_editor_remote_keyring_checks(NULL), 0u);
    ASSERT_EQ(break_editor_remote_keyring_rejects(NULL), 0u);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* A keyring file parsed by the CLI installs every key: a device using the
 * second key of the file authenticates. */
TEST(remote_tls_cli_keyring_file_installs_all_keys)
{
    static const char *k_ring = "editor_remote_tls_test.keyring";
    static const u8 k_second_id[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', '2'};
    u8 second_psk[32];
    char cert[512], key[512];
    BreakEditorRemoteConfig cfg = tls_remote_config(cert, key, sizeof(cert));
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    BreakEditorRemoteCli cli;
    TlsRemoteClient c;
    BreakNetEnvelope rsp;
    FILE *f;
    usize i;
    const char *argv[] = {"editor", "--remote", "--remote-cert", "c.pem",
                          "--remote-key", "k.pem", "--remote-keyring-file",
                          k_ring};
    for (i = 0u; i < 32u; i++) second_psk[i] = (u8)(0xc0u + i);
    f = fopen(k_ring, "wb");
    ASSERT_NOT_NULL(f);
    fprintf(f, "6564697430303031 ");
    for (i = 0u; i < 32u; i++) fprintf(f, "%02x", k_tls_psk[i]);
    fprintf(f, "\n6465766963653032 ");
    for (i = 0u; i < 32u; i++) fprintf(f, "%02x", second_psk[i]);
    fprintf(f, "\n");
    fclose(f);
    ASSERT_TRUE(break_editor_remote_cli_parse(8, (char **)argv, &cli, NULL, 0u));
    remove(k_ring);
    ASSERT_EQ(cli.key_count, 2u);
    ASSERT_NOT_NULL(shell);
    remote = break_editor_remote_create(shell, &cfg);
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_cli_install_keys(&cli, remote));
    break_editor_remote_cli_wipe(&cli);
    ASSERT_EQ(break_editor_remote_key_count(remote), 2u);
    ASSERT_TRUE(break_editor_remote_start(remote));
    break_editor_shell_set_remote(shell, remote);
    ASSERT_TRUE(tls_client_open(&c, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&c, k_second_id, second_psk, false));
    ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&c, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    tls_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

static u32 rd32le(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8u) | ((u32)p[2] << 16u) |
           ((u32)p[3] << 24u);
}

/* Phase 4 closeout end-to-end: one scripted client over TLS + AUTH-v2 runs
 * connect -> auth -> describe -> spawn -> remote undo -> disconnect and
 * prints an "E2E|" transcript line per step (captured into
 * docs/design/editor_remote.md). */
TEST(remote_tls_e2e_connect_auth_describe_spawn_undo_disconnect)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient c;
    BreakNetEnvelope rsp;
    BreakEditorDoc *doc;
    const u8 *pl;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    remote = tls_remote_start(shell);
    ASSERT_NOT_NULL(remote);
    printf("  E2E| listen 127.0.0.1:<ephemeral> tls=%d\n",
           break_editor_remote_is_tls(remote) ? 1 : 0);
    ASSERT_TRUE(tls_client_open(&c, shell, remote));
    printf("  E2E| connect: TLS handshake ok; <- CHALLENGE id=%u v1 16B "
           "server_nonce\n", (unsigned)BREAK_NET_MESSAGE_ID_CHALLENGE);
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    printf("  E2E| session state=%s\n",
           break_editor_remote_state_name((u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&c, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(
        tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_AUTHENTICATED));
    printf("  E2E| -> AUTH id=%u v2 56B (key_id||client_nonce||hmac) ; "
           "session state=%s\n", (unsigned)BREAK_NET_MESSAGE_ID_AUTH,
           break_editor_remote_state_name((u32)BREAK_SESSION_AUTHENTICATED));
    ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&c, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    ASSERT_EQ(rsp.payload_size, 7u);
    pl = (const u8 *)rsp.payload;
    ASSERT_EQ(rd16(pl), BREAK_EDITOR_PROTO_VERSION);
    ASSERT_EQ(rd32le(pl + 2u), 0u);
    printf("  E2E| -> DESCRIBE id=%u 0B ; <- DESCRIBE id=%u %uB version=%u "
           "entity_count=%u dirty=%u\n", (unsigned)BREAK_EDITOR_MSG_DESCRIBE,
           (unsigned)rsp.message_id, (unsigned)rsp.payload_size,
           (unsigned)rd16(pl), (unsigned)rd32le(pl + 2u), (unsigned)pl[6]);
    {
        u8 req[2 + 4];
        wr16(req, 4u);
        memcpy(req + 2u, "hero", 4u);
        ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_SPAWN,
                                    BREAK_EDITOR_PROTO_VERSION, req,
                                    sizeof(req)));
        ASSERT_TRUE(tls_client_recv(&c, &rsp));
        ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_SPAWN);
        ASSERT_EQ(rsp.payload_size, 8u);
        ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
        pl = (const u8 *)rsp.payload;
        printf("  E2E| -> SPAWN id=%u 6B name=\"hero\" ; <- SPAWN id=%u %uB "
               "entity={index=%u,generation=%u} ; doc entity_count=%u\n",
               (unsigned)BREAK_EDITOR_MSG_SPAWN, (unsigned)rsp.message_id,
               (unsigned)rsp.payload_size, (unsigned)rd32le(pl),
               (unsigned)rd32le(pl + 4u),
               (unsigned)break_editor_doc_entity_count(doc));
    }
    ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_UNDO,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&c, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_UNDO);
    ASSERT_EQ(rsp.payload_size, 1u);
    pl = (const u8 *)rsp.payload;
    ASSERT_EQ(pl[0], 1u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    printf("  E2E| -> UNDO id=%u 0B ; <- UNDO id=%u %uB applied=%u ; doc "
           "entity_count=%u\n", (unsigned)BREAK_EDITOR_MSG_UNDO,
           (unsigned)rsp.message_id, (unsigned)rsp.payload_size,
           (unsigned)pl[0], (unsigned)break_editor_doc_entity_count(doc));
    tls_client_close(&c);
    remote_wait_connection_count(remote, shell, 0u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 0u);
    printf("  E2E| disconnect: client closed ; remote connection_count=%u "
           "admission_denied=%llu\n",
           (unsigned)break_editor_remote_connection_count(remote),
           (unsigned long long)break_editor_remote_admission_denied(remote));
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

/* mode 0 = no AUTH (command straight after the handshake), 1 = tampered
 * tag, 2 = unknown key id, 3 = AUTH v1 while v2 auth is configured. */
static void tls_unauthenticated_case(int mode) {
    static const u8 k_unknown_id[8] = {'n', 'o', 's', 'u', 'c', 'h', 'k', 'y'};
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient c;
    BreakSessionApplyStats before, after;
    BreakSessionManager *manager;
    u8 spawn_req[2] = {0u, 0u};
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start(shell);
    ASSERT_NOT_NULL(remote);
    manager = (BreakSessionManager *)break_editor_remote_manager_for_test(remote);
    ASSERT_TRUE(tls_client_open(&c, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    if (mode == 1) {
        ASSERT_TRUE(tls_client_send_auth(&c, k_tls_key_id, k_tls_psk, true));
    } else if (mode == 2) {
        ASSERT_TRUE(tls_client_send_auth(&c, k_unknown_id, k_tls_psk, false));
    } else if (mode == 3) {
        ASSERT_TRUE(tls_client_send(&c, BREAK_NET_MESSAGE_ID_AUTH, 1u,
                                    (const u8 *)"plain", 5u));
    }
    /* the first editor command: refused, session closed (fail closed) */
    ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_SPAWN,
                                BREAK_EDITOR_PROTO_VERSION, spawn_req,
                                sizeof(spawn_req)));
    remote_wait_connection_count(remote, shell, 0u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 0u);
    ASSERT_EQ(break_editor_doc_entity_count(break_editor_shell_doc(shell)), 0u);
    /* the server now closes the transport too: the client reads EOF and
     * never receives a response byte; the session saw no applied command */
    break_session_manager_apply_stats(manager, &before);
    ASSERT_TRUE(tls_client_wait_eof(&c));
    ASSERT_EQ(SnowNetworkBufferLength(c.plain), 0u);
    break_session_manager_apply_stats(manager, &after);
    ASSERT_EQ(after.applied, before.applied);
    ASSERT_EQ(break_editor_doc_entity_count(break_editor_shell_doc(shell)), 0u);
    ASSERT_TRUE(break_editor_remote_server_closes(remote) >= 1u);
    tls_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_tls_unauthenticated_clients_closed_zero_doc_effect)
{
    int mode;
    for (mode = 0; mode < 4; mode++) {
        int fail_before = g_test_fail;
        tls_unauthenticated_case(mode);
        if (g_test_fail != fail_before) {
            printf("  (unauthenticated mode %d)\n", mode);
            return;
        }
    }
}

TEST(remote_tls_auth_deadline_closes_idle_unauthenticated_client)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient c;
    u64 started;
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start_timeout(shell, 300u);
    ASSERT_NOT_NULL(remote);
    /* taken before connecting: the host starts its deadline clock when it
     * first sees the connection, which is later, so the gap is >= 300 ms */
    started = remote_monotonic_us();
    ASSERT_TRUE(tls_client_open(&c, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    /* the client completes TLS but never sends AUTH: evicted by deadline */
    ASSERT_TRUE(tls_client_wait_eof(&c));
    ASSERT_TRUE(remote_monotonic_us() - started >= UINT64_C(300000));
    ASSERT_EQ(SnowNetworkBufferLength(c.plain), 0u);
    remote_wait_connection_count(remote, shell, 0u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 0u);
    ASSERT_EQ(break_editor_remote_auth_timeouts(remote), 1u);
    ASSERT_EQ(break_editor_doc_entity_count(break_editor_shell_doc(shell)), 0u);
    tls_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_tls_auth_deadline_spares_authenticated_client)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient c;
    BreakNetEnvelope rsp;
    u64 until;
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start_timeout(shell, 300u);
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(tls_client_open(&c, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    ASSERT_TRUE(tls_client_send_auth(&c, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(
        tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_AUTHENTICATED));
    /* well past the deadline the session is still served */
    until = remote_monotonic_us() + UINT64_C(700000);
    while (remote_monotonic_us() < until) {
        tls_client_pump(&c, 5);
    }
    ASSERT_EQ(break_editor_remote_connection_count(remote), 1u);
    ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE,
                                BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    ASSERT_TRUE(tls_client_recv(&c, &rsp));
    ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
    ASSERT_EQ(break_editor_remote_auth_timeouts(remote), 0u);
    tls_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_tls_start_fails_closed_on_missing_certs_or_auth)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char cert[512], key[512], missing[512];
    BreakEditorRemoteConfig cfg;
    BreakEditorRemote *remote;
    ASSERT_NOT_NULL(shell);
    tls_fixture_path(missing, sizeof(missing), "no_such_cert.pem");
    /* TLS + PSK but unreadable cert file */
    cfg = tls_remote_config(cert, key, sizeof(cert));
    cfg.tls_cert_file = missing;
    remote = break_editor_remote_create(shell, &cfg);
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_set_psk(remote, k_tls_key_id, k_tls_psk));
    ASSERT_FALSE(break_editor_remote_start(remote));
    ASSERT_FALSE(break_editor_remote_is_running(remote));
    break_editor_remote_destroy(remote);
    /* TLS + PSK but no key file */
    cfg = tls_remote_config(cert, key, sizeof(cert));
    cfg.tls_key_file = NULL;
    remote = break_editor_remote_create(shell, &cfg);
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_set_psk(remote, k_tls_key_id, k_tls_psk));
    ASSERT_FALSE(break_editor_remote_start(remote));
    break_editor_remote_destroy(remote);
    /* valid TLS certs but no auth configured: no unauthenticated TLS path */
    cfg = tls_remote_config(cert, key, sizeof(cert));
    remote = break_editor_remote_create(shell, &cfg);
    ASSERT_NOT_NULL(remote);
    ASSERT_FALSE(break_editor_remote_start(remote));
    ASSERT_FALSE(break_editor_remote_is_running(remote));
    /* the PSK seam is configure-before-start only */
    ASSERT_FALSE(break_editor_remote_set_psk(remote, NULL, k_tls_psk));
    ASSERT_FALSE(break_editor_remote_set_psk(remote, k_tls_key_id, NULL));
    break_editor_remote_destroy(remote);
    /* a started remote refuses a late PSK change; destroy clears the
     * process-global session auth (a plaintext remote afterwards
     * auto-authenticates again — pinned by the Task 1 suite order too) */
    remote = tls_remote_start(shell);
    ASSERT_NOT_NULL(remote);
    ASSERT_FALSE(break_editor_remote_set_psk(remote, k_tls_key_id, k_tls_psk));
    break_editor_remote_destroy(remote);
    ASSERT_TRUE(break_session_set_auth(NULL, NULL));
    {
        RemoteClient pc;
        BreakNetEnvelope rsp;
        BreakEditorRemote *plain = remote_start_default(shell);
        ASSERT_NOT_NULL(plain);
        remote_client_connect(&pc, shell, plain);
        remote_client_send(&pc, BREAK_EDITOR_MSG_DESCRIBE, NULL, 0u);
        ASSERT_EQ(remote_client_recv(&pc, &rsp), 7u);
        remote_client_close(&pc);
        break_editor_remote_destroy(plain);
    }
    break_editor_shell_destroy(shell);
}

TEST(remote_tls_rate_limit_denials_observable)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char cert[512], key[512];
    BreakEditorRemoteConfig cfg;
    BreakEditorRemote *remote;
    struct sockaddr_in address;
    int fds[2] = {-1, -1};
    u64 deadline;
    int i;
    ASSERT_NOT_NULL(shell);
    cfg = tls_remote_config(cert, key, sizeof(cert));
    cfg.rate_per_ip_per_minute = 1u;
    remote = break_editor_remote_create(shell, &cfg);
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_set_psk(remote, k_tls_key_id, k_tls_psk));
    ASSERT_TRUE(break_editor_remote_start(remote));
    break_editor_shell_set_remote(shell, remote);
    ASSERT_EQ(break_editor_remote_admission_denied(remote), 0u);
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(break_editor_remote_port(remote));
    for (i = 0; i < 2; i++) {
        fds[i] = socket(AF_INET, SOCK_STREAM, 0);
        ASSERT_TRUE(fds[i] >= 0);
        ASSERT_EQ(connect(fds[i], (const struct sockaddr *)&address,
                          sizeof(address)),
                  0);
        if (i == 0) {
            /* The listener runs backlog=1 and accepts only on shell ticks
             * (STEP mode): a second connect before the first accept cannot
             * complete the TCP handshake (macOS drops the SYN and the
             * connect eventually times out). Drain the first connection
             * before dialing the second. */
            u64 accept_deadline = remote_monotonic_us() + UINT64_C(5000000);
            while (remote_monotonic_us() < accept_deadline &&
                   break_editor_remote_connection_count(remote) < 1u) {
                break_editor_shell_tick(shell);
                {
                    struct timespec ts = {0, 1000000L};
                    nanosleep(&ts, NULL);
                }
            }
            ASSERT_EQ(break_editor_remote_connection_count(remote), 1u);
        }
    }
    deadline = remote_monotonic_us() + UINT64_C(5000000);
    while (remote_monotonic_us() < deadline &&
           (break_editor_remote_admission_denied(remote) < 1u ||
            break_editor_remote_connection_count(remote) < 1u)) {
        break_editor_shell_tick(shell);
        {
            struct timespec ts = {0, 1000000L};
            nanosleep(&ts, NULL);
        }
    }
    /* per-IP 1/min: the first connect is admitted, the second denied */
    ASSERT_EQ(break_editor_remote_admission_denied(remote), 1u);
    ASSERT_EQ(break_editor_remote_connection_count(remote), 1u);
    close(fds[0]);
    close(fds[1]);
    remote_wait_connection_count(remote, shell, 0u);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_tls_message_rate_limits_an_authenticated_flood)
{
    /* Admission limits only count connects; a client that is already in can still send as fast
     * as it likes. The per-connection message budget bounds that: with a burst of 4 and 1/s, a
     * flood of 20 DESCRIBEs gets about 4 answers and the rest are dropped before any handler. */
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char cert[512], key[512];
    BreakEditorRemoteConfig cfg;
    BreakEditorRemote *remote;
    BreakEditorRemoteSessionStats st;
    TlsRemoteClient c;
    BreakNetEnvelope rsp;
    u32 answered = 0u;
    u64 deadline;
    int i;
    ASSERT_NOT_NULL(shell);
    cfg = tls_remote_config(cert, key, sizeof(cert));
    cfg.msg_per_sec = 1u;
    cfg.msg_burst = 4u;
    cfg.byte_per_sec = 4096u;
    cfg.byte_burst = 65536u;
    remote = break_editor_remote_create(shell, &cfg);
    ASSERT_NOT_NULL(remote);
    ASSERT_TRUE(break_editor_remote_set_psk(remote, k_tls_key_id, k_tls_psk));
    ASSERT_TRUE(break_editor_remote_start(remote));
    break_editor_shell_set_remote(shell, remote);
    ASSERT_TRUE(tls_client_open(&c, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    /* AUTH itself is a message and spends one token */
    ASSERT_TRUE(tls_client_send_auth(&c, k_tls_key_id, k_tls_psk, false));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_AUTHENTICATED));
    for (i = 0; i < 20; i++) {
        ASSERT_TRUE(tls_client_send(&c, BREAK_EDITOR_MSG_DESCRIBE, BREAK_EDITOR_PROTO_VERSION, NULL, 0u));
    }
    deadline = remote_monotonic_us() + UINT64_C(2000000);
    while (remote_monotonic_us() < deadline) {
        ASSERT_TRUE(break_editor_remote_session_stats(remote, &st));
        if (st.rate_limited + answered >= 16u) break;
        break_editor_shell_tick(shell);
        {
            struct timespec ts = {0, 1000000L};
            nanosleep(&ts, NULL);
        }
    }
    ASSERT_TRUE(break_editor_remote_session_stats(remote, &st));
    ASSERT_TRUE(st.rate_limited >= 14u);           /* most of the flood never reached a handler */
    /* Drain answers while still ticking: a message admitted but not yet
     * parsed by the server is neither answered nor rate-limited, so the
     * total only converges once every flood message has been processed.
     * Stop as soon as all 20 are accounted for (refills admit stragglers
     * as answers, which is also progress), with a hard deadline. */
    deadline = remote_monotonic_us() + UINT64_C(2000000);
    for (;;) {
        while (tls_client_recv_timeout(&c, &rsp, 50u)) {
            ASSERT_EQ(rsp.message_id, BREAK_EDITOR_MSG_DESCRIBE);
            answered++;
        }
        ASSERT_TRUE(break_editor_remote_session_stats(remote, &st));
        if ((u64)answered + st.rate_limited >= 20u) {
            break;
        }
        if (remote_monotonic_us() >= deadline) {
            break;
        }
        break_editor_shell_tick(shell);
        {
            struct timespec ts = {0, 1000000L};
            nanosleep(&ts, NULL);
        }
    }
    ASSERT_TRUE(answered >= 1u && answered <= 5u);  /* the burst (minus AUTH), plus at most one refill */
    ASSERT_EQ((u64)answered + st.rate_limited, 20u);
    tls_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_a_connection_without_a_table_row_is_refused_not_served_as_the_local_shell)
{
    /* With every row taken, a newly seen key has no auth deadline and no undo origin of its own
     * (origin 0 is the local shell). Such a connection must be closed, never served. The
     * reactor's own cap normally keeps this from happening; the hook makes it happen. */
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorRemote *remote;
    TlsRemoteClient c;
    struct sockaddr_in address;
    int fd;
    u64 deadline;
    bool closed = false;
    ASSERT_NOT_NULL(shell);
    remote = tls_remote_start(shell);
    ASSERT_NOT_NULL(remote);
    ASSERT_EQ(break_editor_remote_fill_table_for_test(remote), (u32)8u);   /* tls_remote_config: 8 rows */
    fd = socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_TRUE(fd >= 0);
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(break_editor_remote_port(remote));
    ASSERT_EQ(connect(fd, (const struct sockaddr *)&address, sizeof(address)), 0);
    deadline = remote_monotonic_us() + UINT64_C(3000000);
    while (remote_monotonic_us() < deadline && !closed) {
        struct pollfd pfd = {fd, POLLIN, 0};
        break_editor_shell_tick(shell);
        if (poll(&pfd, 1, 5) > 0) {
            u8 sink[256];
            ssize_t n = read(fd, sink, sizeof(sink));
            if (n <= 0) closed = true;               /* EOF or reset: the server let go */
        }
    }
    ASSERT_TRUE(closed);
    ASSERT_TRUE(break_editor_remote_table_full_refusals(remote) >= 1u);
    ASSERT_EQ(break_editor_doc_entity_count(break_editor_shell_doc(shell)), 0u);
    close(fd);
    /* the fake rows are gone after the sync, and a real client is served again */
    ASSERT_TRUE(tls_client_open(&c, shell, remote));
    ASSERT_TRUE(tls_wait_first_state(remote, shell, (u32)BREAK_SESSION_NEW));
    tls_client_close(&c);
    break_editor_remote_destroy(remote);
    break_editor_shell_destroy(shell);
}

TEST(remote_message_rate_is_off_unless_configured_and_on_by_default_under_the_cli)
{
    BreakEditorRemoteConfig cfg;
    BreakEditorRemoteCli cli;
    memset(&cli, 0, sizeof(cli));
    break_editor_remote_cli_to_config(&cli, &cfg);
    ASSERT_EQ(cfg.msg_per_sec, BREAK_EDITOR_REMOTE_DEFAULT_MSG_PER_SEC);
    ASSERT_EQ(cfg.msg_burst, BREAK_EDITOR_REMOTE_DEFAULT_MSG_BURST);
    ASSERT_EQ(cfg.byte_per_sec, BREAK_EDITOR_REMOTE_DEFAULT_BYTE_PER_SEC);
    ASSERT_EQ(cfg.byte_burst, BREAK_EDITOR_REMOTE_DEFAULT_BYTE_BURST);
    ASSERT_TRUE(BREAK_EDITOR_REMOTE_DEFAULT_MSG_BURST > 0u && BREAK_EDITOR_REMOTE_DEFAULT_MSG_PER_SEC > 0u);
    /* a burst no larger than one full-size message would refuse legal traffic */
    ASSERT_TRUE(BREAK_EDITOR_REMOTE_DEFAULT_BYTE_BURST >= BREAK_EDITOR_PROTO_MAX_PAYLOAD);
    /* half a configuration is refused rather than silently ignored */
    {
        BreakEditorShell *shell = break_editor_shell_create_for_test();
        BreakEditorRemoteConfig half;
        ASSERT_NOT_NULL(shell);
        memset(&half, 0, sizeof(half));
        half.max_connections = 2u;
        half.msg_per_sec = 5u;                       /* the other three left at 0 */
        ASSERT_TRUE(break_editor_remote_create(shell, &half) == NULL);
        /* only the message rate left out: create must not quietly run without a limit */
        memset(&half, 0, sizeof(half));
        half.max_connections = 2u;
        half.msg_burst = 5u;
        half.byte_per_sec = 5u;
        half.byte_burst = 5u;
        ASSERT_TRUE(break_editor_remote_create(shell, &half) == NULL);
        half.msg_per_sec = 5u;                       /* now all four are set */
        {
            BreakEditorRemote *r = break_editor_remote_create(shell, &half);
            ASSERT_NOT_NULL(r);
            break_editor_remote_destroy(r);
        }
        memset(&half, 0, sizeof(half));
        half.max_connections = 2u;                   /* all four 0: no limit, still valid */
        {
            BreakEditorRemote *r = break_editor_remote_create(shell, &half);
            ASSERT_NOT_NULL(r);
            break_editor_remote_destroy(r);
        }
        break_editor_shell_destroy(shell);
    }
}

#endif /* BREAK_ENABLE_CRYPTO */

#endif /* BREAK_EDITOR_REMOTE_TESTS */


/* ---------------- editor asset hot reload ---------------- */

/* The legacy single-file watcher compares mtimes at one-second resolution,
 * so every simulated external edit forces a distinct future mtime instead of
 * relying on wall-clock gaps. */
static void hr_bump_mtime(const char *path) {
    static long bump = 100;
    struct stat st;
    struct utimbuf times;
    bump += 10;
    ASSERT_EQ(stat(path, &st), 0);
    times.actime = st.st_atime;
    times.modtime = time(NULL) + bump;
    ASSERT_EQ(utime(path, &times), 0);
}

static void hr_write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    ASSERT_NOT_NULL(f);
    fputs(text, f);
    fclose(f);
}

/* Simulates an external tool replacing the scene with `n` entities. */
static void hr_external_scene(const char *path, u32 n) {
    save_fixture_scene(path, n);
    hr_bump_mtime(path);
}

#define HR_WAIT(shell_, cond_)                                              \
    do {                                                                    \
        int hr_i_;                                                          \
        for (hr_i_ = 0; hr_i_ < 3000 && !(cond_); hr_i_++) {                \
            break_editor_shell_tick(shell_);                                \
            time_sleep_us(2000u);                                           \
        }                                                                   \
    } while (0)

static void hr_settle(BreakEditorShell *shell, int ticks) {
    int i;
    for (i = 0; i < ticks; i++) {
        break_editor_shell_tick(shell);
        time_sleep_us(2000u);
    }
}

/* ---------------- viewport shader reload ---------------- */

typedef struct ShaderReloadLogCapture {
    u32 calls;
    char last[160];
} ShaderReloadLogCapture;

static void shader_reload_capture_log(void *user, const char *line) {
    ShaderReloadLogCapture *capture = (ShaderReloadLogCapture *)user;
    if (capture == NULL || line == NULL) {
        return;
    }
    capture->calls++;
    snprintf(capture->last, sizeof(capture->last), "%s", line);
}

typedef struct ShaderReloadFixture {
    BreakEditorShell *shell;
    BreakEditorViewport3D *vp;
    int device;
    char root[512];
    char shaders[600];
    char vert[700];
    char frag[700];
    ShaderReloadLogCapture log;
} ShaderReloadFixture;

static void shader_reload_fixture_close(ShaderReloadFixture *fx) {
    if (fx->shell != NULL) {
        break_editor_shell_set_render_device(fx->shell, NULL);
        break_editor_shell_destroy(fx->shell);
        fx->shell = NULL;
        fx->vp = NULL;
    }
    remove(fx->vert);
    remove(fx->frag);
    if (fx->shaders[0] != '\0') {
        TEST_RMDIR(fx->shaders);
    }
    if (fx->root[0] != '\0') {
        TEST_RMDIR(fx->root);
    }
}

static void shader_reload_fixture_open(ShaderReloadFixture *fx,
                                       const char *name,
                                       const char *initial_vert,
                                       const char *initial_frag) {
    memset(fx, 0, sizeof(*fx));
    test_tmp(fx->root, sizeof(fx->root), name);
    snprintf(fx->shaders, sizeof(fx->shaders), "%s/shaders", fx->root);
    snprintf(fx->vert, sizeof(fx->vert), "%s/editor_color.vert", fx->shaders);
    snprintf(fx->frag, sizeof(fx->frag), "%s/editor_color.frag", fx->shaders);
    ASSERT_EQ(TEST_MKDIR(fx->root), 0);
    ASSERT_EQ(TEST_MKDIR(fx->shaders), 0);
    hr_write_text(fx->vert, initial_vert);
    hr_write_text(fx->frag, initial_frag);
    ASSERT_TRUE(shader_env_set(fx->root));
    fx->shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(fx->shell);
    fx->vp = break_editor_shell_viewport3d(fx->shell);
    ASSERT_NOT_NULL(fx->vp);
    break_editor_shell_set_render_device(fx->shell,
                                         (RHIDevice *)&fx->device);
}

static BreakEditorShaderReloadStats shader_reload_stats(
    const ShaderReloadFixture *fx) {
    BreakEditorShaderReloadStats stats;
    memset(&stats, 0, sizeof(stats));
    (void)break_editor_viewport3d_shader_reload_stats(fx->vp, &stats);
    return stats;
}

static u32 shader_reload_revision(const ShaderReloadFixture *fx) {
    BreakEditorViewport3DGpuState state;
    break_editor_viewport3d_gpu_state_for_test(fx->vp, &state);
    return editor_rhi_fake_pipeline_revision(state.pipeline);
}

static void shader_reload_assert_stage_revisions(
    const ShaderReloadFixture *fx, u32 vertex, u32 fragment) {
    BreakEditorViewport3DGpuState state;
    u32 got_vertex, got_fragment;
    break_editor_viewport3d_gpu_state_for_test(fx->vp, &state);
    got_vertex = editor_rhi_fake_pipeline_stage_revision(state.pipeline, false);
    got_fragment = editor_rhi_fake_pipeline_stage_revision(state.pipeline, true);
    ASSERT_EQ(got_vertex, vertex);
    ASSERT_EQ(got_fragment, fragment);
}

static void shader_reload_write_pair(ShaderReloadFixture *fx, u32 revision,
                                     const char *marker, bool bump) {
    char vert[128], frag[128];
    snprintf(vert, sizeof(vert), "REV=%u vertex%s\n", revision, marker);
    snprintf(frag, sizeof(frag), "REV=%u fragment%s\n", revision, marker);
    hr_write_text(fx->vert, vert);
    hr_write_text(fx->frag, frag);
    if (bump) {
        hr_bump_mtime(fx->vert);
        hr_bump_mtime(fx->frag);
    }
}

static void shader_reload_manual_shortcut_body(ShaderReloadFixture *fx) {
    BreakEditorShaderReloadStats stats;
    EditorRhiFakeStats before, after;
    shader_reload_fixture_open(fx, "editor_shader_reload_manual",
                               "REV=1 vertex\n", "REV=1 fragment\n");
    ASSERT_NOT_NULL(fx->shell);
    ASSERT_TRUE(shader_reload_stats(fx).watching);
    ASSERT_EQ(shader_reload_revision(fx), 1u);
    shader_reload_write_pair(fx, 5u, "", false);

    ASSERT_TRUE(break_editor_shell_dispatch_key(fx->shell, 'r',
                                                 MY_KEYMOD_SHIFT));
    ASSERT_STR_EQ(break_editor_shell_tool_text(fx->shell), "Tool: Scale");
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx->shell, 'r',
                                                 MY_KEYMOD_NONE));
    ASSERT_STR_EQ(break_editor_shell_tool_text(fx->shell), "Tool: Scale");
    stats = shader_reload_stats(fx);
    ASSERT_EQ(stats.attempts, 0u);
    ASSERT_FALSE(stats.busy);

    editor_rhi_fake_stats(&before);
    ASSERT_TRUE(break_editor_shell_dispatch_key(
        fx->shell, 'r', MY_KEYMOD_CTRL | MY_KEYMOD_SHIFT));
    stats = shader_reload_stats(fx);
    ASSERT_TRUE(stats.busy);
    ASSERT_EQ(stats.attempts, 0u);
    editor_rhi_fake_stats(&after);
    ASSERT_TRUE(editor_fake_stats_equal(&before, &after));
    ASSERT_EQ(shader_reload_revision(fx), 1u);

    HR_WAIT(fx->shell, shader_reload_stats(fx).reloads == 1u);
    stats = shader_reload_stats(fx);
    ASSERT_EQ(stats.attempts, 1u);
    ASSERT_EQ(stats.reloads, 1u);
    ASSERT_EQ(stats.failed, 0u);
    ASSERT_FALSE(stats.busy);
    ASSERT_EQ(stats.last_result, BREAK_EDITOR_SHADER_RELOAD_APPLIED);
    ASSERT_EQ(shader_reload_revision(fx), 5u);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(fx->shell)),
                  "shader reload: applied shader pair\n");
}

TEST(shader_reload_ctrl_shift_r_queues_without_sync_rhi)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_manual_shortcut_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_reload_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_watcher_body(ShaderReloadFixture *fx) {
    BreakEditorShaderReloadStats stats;
    BreakEditorViewport3DStats render_stats;
    BreakEditorViewport3DGpuState before_bad, after_bad;
    EditorRhiFakeStats fake_before_bad, fake_after_bad;
    int cmd = 0;
    shader_reload_fixture_open(fx, "editor_shader_reload_watcher",
                               "REV=1 vertex\n", "REV=1 fragment\n");
    ASSERT_NOT_NULL(fx->shell);
    break_editor_viewport3d_set_shader_reload_logger(
        fx->vp, shader_reload_capture_log, &fx->log);
    break_editor_viewport3d_render(
        fx->vp, break_editor_shell_doc(fx->shell), &fx->device, &cmd, 800, 480);
    ASSERT_TRUE(break_editor_viewport3d_last_stats(fx->vp, &render_stats));
    ASSERT_EQ(render_stats.skipped, BREAK_EDITOR_VIEWPORT3D_SKIP_NONE);
    ASSERT_EQ(render_stats.fbo_w, 800u);
    ASSERT_EQ(render_stats.fbo_h, 480u);
    ASSERT_EQ(shader_reload_revision(fx), 1u);
    shader_reload_assert_stage_revisions(fx, 1u, 1u);
    stats = shader_reload_stats(fx);
    ASSERT_TRUE(stats.watching);
    ASSERT_FALSE(stats.busy);
    ASSERT_EQ(stats.attempts, 0u);

    shader_reload_write_pair(fx, 2u, "", true);
    HR_WAIT(fx->shell, shader_reload_stats(fx).reloads == 1u);
    stats = shader_reload_stats(fx);
    ASSERT_EQ(stats.reloads, 1u);
    ASSERT_EQ(stats.attempts, 1u);
    ASSERT_EQ(stats.failed, 0u);
    ASSERT_TRUE(stats.events >= 1u);
    ASSERT_EQ(stats.last_result, BREAK_EDITOR_SHADER_RELOAD_APPLIED);
    ASSERT_EQ(shader_reload_revision(fx), 2u);
    shader_reload_assert_stage_revisions(fx, 2u, 2u);
    ASSERT_TRUE(fx->log.calls >= 1u);
    {
        EditorRhiFakeStats fake;
        editor_rhi_fake_stats(&fake);
        ASSERT_EQ(fake.pipeline_destroys, 1u);
        ASSERT_EQ(fake.binding_destroys, 1u);
        ASSERT_EQ(fake.buffer_creates, 1u);
    }

    break_editor_viewport3d_gpu_state_for_test(fx->vp, &before_bad);
    editor_rhi_fake_stats(&fake_before_bad);
    shader_reload_write_pair(fx, 3u, " COMPILE_FAIL", true);
    HR_WAIT(fx->shell, shader_reload_stats(fx).failed == 1u);
    stats = shader_reload_stats(fx);
    ASSERT_EQ(stats.failed, 1u);
    ASSERT_EQ(stats.reloads, 1u);
    ASSERT_EQ(stats.last_result, BREAK_EDITOR_SHADER_RELOAD_FAILED_KEEP_OLD);
    break_editor_viewport3d_gpu_state_for_test(fx->vp, &after_bad);
    editor_rhi_fake_stats(&fake_after_bad);
    ASSERT_TRUE(viewport_gpu_state_equal(&before_bad, &after_bad));
    ASSERT_EQ(shader_reload_revision(fx), 2u);
    shader_reload_assert_stage_revisions(fx, 2u, 2u);
    ASSERT_TRUE(editor_fake_stats_equal(&fake_before_bad, &fake_after_bad));

    shader_reload_write_pair(fx, 4u, "", true);
    HR_WAIT(fx->shell, shader_reload_stats(fx).reloads == 2u);
    stats = shader_reload_stats(fx);
    ASSERT_EQ(stats.reloads, 2u);
    ASSERT_EQ(stats.failed, 1u);
    ASSERT_EQ(stats.attempts, 3u);
    ASSERT_EQ(shader_reload_revision(fx), 4u);
    shader_reload_assert_stage_revisions(fx, 4u, 4u);
    editor_rhi_fake_stats(&fake_after_bad);
    ASSERT_EQ(fake_after_bad.pipeline_destroys,
              fake_before_bad.pipeline_destroys + 1u);
    ASSERT_EQ(fake_after_bad.binding_destroys,
              fake_before_bad.binding_destroys + 1u);
    ASSERT_EQ(fake_after_bad.buffer_creates, 1u);

    break_editor_shell_set_render_device(fx->shell,
                                         (RHIDevice *)&fx->device);
    break_editor_shell_tick(fx->shell);
    ASSERT_EQ(break_editor_shell_render_row_count(fx->shell), 9u);
    ASSERT_STR_EQ(break_editor_shell_render_row_text(fx->shell, 8u),
                  "shader reload: watching busy=0 applied=2 failed=1");
}

/* Editing only an included file reloads the shader; the pipeline sees the
 * expanded source (the fake reads REV= from it). */
static void shader_reload_include_body(ShaderReloadFixture *fx) {
    char common[700];
    int cmd = 0;
    shader_reload_fixture_open(fx, "editor_shader_reload_include",
                               "REV=1 vertex\n", "REV=1 fragment\n");
    snprintf(common, sizeof(common), "%s/common.glsl", fx->shaders);
    ASSERT_NOT_NULL(fx->shell);
    break_editor_viewport3d_render(
        fx->vp, break_editor_shell_doc(fx->shell), &fx->device, &cmd, 800, 480);
    shader_reload_assert_stage_revisions(fx, 1u, 1u);
    ASSERT_TRUE(shader_reload_stats(fx).watching);

    /* the fragment starts including common.glsl */
    hr_write_text(common, "REV=2 fragment\n");
    hr_write_text(fx->frag, "#include \"common.glsl\"\n");
    hr_bump_mtime(fx->frag);
    HR_WAIT(fx->shell, shader_reload_stats(fx).reloads == 1u);
    ASSERT_EQ(shader_reload_stats(fx).reloads, 1u);
    shader_reload_assert_stage_revisions(fx, 1u, 2u);

    /* editing only the included file reloads */
    hr_write_text(common, "REV=3 fragment\n");
    hr_bump_mtime(common);
    HR_WAIT(fx->shell, shader_reload_stats(fx).reloads == 2u);
    ASSERT_EQ(shader_reload_stats(fx).reloads, 2u);
    shader_reload_assert_stage_revisions(fx, 1u, 3u);

    /* a missing include keeps the old pipeline, and recovers */
    remove(common);
    HR_WAIT(fx->shell, shader_reload_stats(fx).failed >= 1u);
    ASSERT_TRUE(shader_reload_stats(fx).failed >= 1u);
    shader_reload_assert_stage_revisions(fx, 1u, 3u);
    hr_write_text(common, "REV=4 fragment\n");
    hr_bump_mtime(common);
    HR_WAIT(fx->shell, shader_reload_stats(fx).reloads == 3u);
    shader_reload_assert_stage_revisions(fx, 1u, 4u);
    remove(common);
}

TEST(shader_reload_follows_included_files)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    shader_reload_include_body(&fx);
    shader_reload_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

TEST(grid_lines_cover_the_ground_plane)
{
    f32 lines[64][16];
    u32 n, along_x = 0u, along_z = 0u;
    /* half extent 2, spacing 1: x = -2..2 and z = -2..2 -> 5 + 5 lines */
    n = break_editor_viewport3d_grid_lines(2.0f, 1.0f, 0.02f, lines, 64u);
    ASSERT_EQ(n, 10u);
    for (u32 i = 0u; i < n; i++) {
        const f32 *m = lines[i];
        /* flat boxes on y = 0, 4 units long, thin across */
        ASSERT_FLOAT_EQ(m[13], 0.0f, 1e-6f);
        ASSERT_FLOAT_EQ(m[5], 0.02f, 1e-6f);
        if (m[0] > 1.0f) {
            along_x++;
            ASSERT_FLOAT_EQ(m[0], 4.0f + 0.02f, 1e-6f);
            ASSERT_FLOAT_EQ(m[10], 0.02f, 1e-6f);
            ASSERT_FLOAT_EQ(m[12], 0.0f, 1e-6f);
            ASSERT_TRUE(fabsf(m[14] - roundf(m[14])) < 1e-6f);
        } else {
            along_z++;
            ASSERT_FLOAT_EQ(m[10], 4.0f + 0.02f, 1e-6f);
            ASSERT_FLOAT_EQ(m[14], 0.0f, 1e-6f);
        }
    }
    ASSERT_EQ(along_x, 5u);
    ASSERT_EQ(along_z, 5u);
    /* capacity bounds the output; bad input gives nothing */
    ASSERT_EQ(break_editor_viewport3d_grid_lines(2.0f, 1.0f, 0.02f, lines, 3u), 3u);
    ASSERT_EQ(break_editor_viewport3d_grid_lines(2.0f, 0.0f, 0.02f, lines, 64u), 0u);
    ASSERT_EQ(break_editor_viewport3d_grid_lines(-1.0f, 1.0f, 0.02f, lines, 64u), 0u);
    ASSERT_EQ(break_editor_viewport3d_grid_lines(NAN, 1.0f, 0.02f, lines, 64u), 0u);
    ASSERT_EQ(break_editor_viewport3d_grid_lines(2.0f, 1.0f, 0.02f, NULL, 64u), 0u);
}

/* The grid is on by default, drawn by the real render path (fake RHI), and
 * the palette toggles it; the choice persists. */
static void console_run(BreakEditorShell *shell, const char *line)
{
    my_widget_t *edit = find(shell, "editor-console-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, line), MY_RET_OK);
    emit_activate(edit);
}

/* View toggles are CVars too: the console sets them, and every other path
 * (palette, remote VIEW) writes the CVar back. */
TEST(view_cvars_follow_and_drive_the_viewport_toggles)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char path[256];
    ASSERT_NOT_NULL(shell);
    test_tmp(path, sizeof(path), "editor_shell_view_cvars.ini");
    remove(path);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    ASSERT_TRUE(break_editor_shell_grid_visible(shell));
    console_run(shell, "view.grid");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "view.grid = true") != NULL);
    console_run(shell, "view.grid false");
    ASSERT_FALSE(break_editor_shell_grid_visible(shell));
    console_run(shell, "view.wireframe true");
    ASSERT_TRUE(break_editor_shell_wireframe(shell));
    console_run(shell, "view.stats false");
    ASSERT_FALSE(break_editor_shell_viewport_stats_visible(shell));
    console_run(shell, "view.snap true");
    ASSERT_TRUE(break_editor_shell_snap_enabled(shell));
    /* the palette toggles the grid back on; the CVar follows */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "grid"));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_TRUE(break_editor_shell_grid_visible(shell));
    editor_shell_console_clear(shell);
    console_run(shell, "view.grid");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "view.grid = true") != NULL);
    /* remote VIEW clears the wireframe bit; the CVar follows */
    ASSERT_TRUE(break_editor_shell_apply_view(shell, BREAK_EDITOR_VIEW_WIREFRAME, 0u));
    editor_shell_console_clear(shell);
    console_run(shell, "view.wireframe");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "view.wireframe = false") != NULL);
    break_editor_shell_destroy(shell);
    /* console changes persisted like the other paths */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    ASSERT_TRUE(break_editor_shell_grid_visible(shell));
    ASSERT_FALSE(break_editor_shell_viewport_stats_visible(shell));
    ASSERT_TRUE(break_editor_shell_snap_enabled(shell));
    ASSERT_FALSE(break_editor_shell_wireframe(shell));
    break_editor_shell_destroy(shell);
    remove(path);
}

typedef struct {
    char *value;
} EditorAssetEnv;

static void asset_env_save(EditorAssetEnv *env) {
    const char *value = getenv("BREAK_ASSET_DIR");
    env->value = NULL;
    if (value != NULL) {
        env->value = (char *)malloc(strlen(value) + 1u);
        if (env->value != NULL) {
            memcpy(env->value, value, strlen(value) + 1u);
        }
    }
}

static void asset_env_restore(EditorAssetEnv *env) {
    if (env->value != NULL) {
        TEST_SETENV("BREAK_ASSET_DIR", env->value);
        free(env->value);
    } else {
        TEST_UNSETENV("BREAK_ASSET_DIR");
    }
    env->value = NULL;
}

/* view.preset switches all four toggles at once; loading it at startup never
 * overrides saved settings. The shipped file is found through
 * BREAK_ASSET_DIR so the test does not depend on the build directory. */
TEST(view_preset_group_switches_every_toggle_and_keeps_saved_settings)
{
    EditorAssetEnv env;
    BreakEditorShell *shell;
    char path[256];
    asset_env_save(&env);
    ASSERT_EQ(TEST_SETENV("BREAK_ASSET_DIR", BREAK_TEST_ENGINE_SOURCE_DIR), 0);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    test_tmp(path, sizeof(path), "editor_shell_view_preset.ini");
    remove(path);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    console_run(shell, "group.status");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "view.preset = 1 (real 1)") != NULL);
    console_run(shell, "view.preset 2");
    ASSERT_TRUE(break_editor_shell_grid_visible(shell));
    ASSERT_TRUE(break_editor_shell_viewport_stats_visible(shell));
    ASSERT_TRUE(break_editor_shell_wireframe(shell));
    ASSERT_TRUE(break_editor_shell_snap_enabled(shell));
    console_run(shell, "view.preset 0");
    ASSERT_FALSE(break_editor_shell_grid_visible(shell));
    ASSERT_FALSE(break_editor_shell_viewport_stats_visible(shell));
    ASSERT_FALSE(break_editor_shell_wireframe(shell));
    ASSERT_FALSE(break_editor_shell_snap_enabled(shell));
    /* one toggle off the preset: real level -1 */
    console_run(shell, "view.grid true");
    editor_shell_console_clear(shell);
    console_run(shell, "group.status");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "view.preset = 0 (real -1)") != NULL);
    break_editor_shell_destroy(shell);
    /* restart: the saved state (grid on, rest off) survives the group, and
     * applying the saved settings writes no group member */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    ASSERT_TRUE(break_editor_shell_grid_visible(shell));
    ASSERT_FALSE(break_editor_shell_viewport_stats_visible(shell));
    editor_shell_console_clear(shell);
    console_run(shell, "group.status");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "(real -1)") != NULL);
    /* a saved state that matches a level: group.status reports it */
    console_run(shell, "view.preset 0");
    break_editor_shell_destroy(shell);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
    ASSERT_FALSE(break_editor_shell_grid_visible(shell));
    editor_shell_console_clear(shell);
    console_run(shell, "group.status");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "(real 0)") != NULL);
    /* a later statement on the same line overrides the group's write */
    console_run(shell, "view.preset 2; view.grid false");
    ASSERT_FALSE(break_editor_shell_grid_visible(shell));
    ASSERT_TRUE(break_editor_shell_wireframe(shell));
    /* group.apply re-applies the current level */
    console_run(shell, "group.apply view.preset");
    ASSERT_TRUE(break_editor_shell_grid_visible(shell));
    editor_shell_console_clear(shell);
    console_run(shell, "group.apply no.such");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "no cvar group no.such") != NULL);
    break_editor_shell_destroy(shell);
    remove(path);
    asset_env_restore(&env);
}

/* A group file whose initial level differs from the shell's state: with
 * KEEP_MEMBERS the shell keeps its state and the group takes the matching
 * level; nothing in the file is written at startup. */
TEST(view_preset_load_never_writes_members_at_startup)
{
    EditorAssetEnv env;
    BreakEditorShell *shell;
    char dir[256];
    char sub[300];
    char file[360];
    asset_env_save(&env);
    test_tmp(dir, sizeof(dir), "editor_view_preset_assets");
    (void)snprintf(sub, sizeof(sub), "%s/assets", dir);
    (void)TEST_MKDIR(dir);
    (void)TEST_MKDIR(sub);
    (void)snprintf(sub, sizeof(sub), "%s/assets/editor", dir);
    (void)TEST_MKDIR(sub);
    (void)snprintf(file, sizeof(file), "%s/view.preset.cfg", sub);
    ASSERT_TRUE(write_text_file(file,
        "[default]\n= 0\nview.grid = true\nview.stats = true\n"
        "[0]\nview.grid = false\n[1]\n"));
    ASSERT_EQ(TEST_SETENV("BREAK_ASSET_DIR", dir), 0);
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_grid_visible(shell));
    console_run(shell, "group.status");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell), "view.preset = 1 (real 1)") != NULL);
    break_editor_shell_destroy(shell);
    remove(file);
    (void)TEST_RMDIR(sub);
    (void)snprintf(sub, sizeof(sub), "%s/assets", dir);
    (void)TEST_RMDIR(sub);
    (void)TEST_RMDIR(dir);
    asset_env_restore(&env);
}

TEST(viewport_grid_renders_toggles_and_persists)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    BreakEditorViewport3DStats st;
    char path[256];
    int cmd = 0;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    test_tmp(path, sizeof(path), "editor_shell_grid.ini");
    remove(path);
    shader_reload_fixture_open(&fx, "editor_viewport_grid", "REV=1 vertex\n",
                               "REV=1 fragment\n");
    ASSERT_TRUE(break_editor_shell_use_settings(fx.shell, path, true));
    break_editor_viewport3d_render(fx.vp, break_editor_shell_doc(fx.shell),
                                   &fx.device, &cmd, 800, 480);
    ASSERT_TRUE(break_editor_viewport3d_last_stats(fx.vp, &st));
    ASSERT_EQ(st.skipped, BREAK_EDITOR_VIEWPORT3D_SKIP_NONE);
    ASSERT_TRUE(st.grid_lines > 0u);
    ASSERT_EQ(st.draws, st.grid_lines);
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(fx.shell, "grid"));
    ASSERT_EQ(break_editor_shell_palette_count(fx.shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, MY_KEY_RETURN, 0u));
    break_editor_viewport3d_render(fx.vp, break_editor_shell_doc(fx.shell),
                                   &fx.device, &cmd, 800, 480);
    ASSERT_TRUE(break_editor_viewport3d_last_stats(fx.vp, &st));
    ASSERT_EQ(st.grid_lines, 0u);
    ASSERT_EQ(st.draws, 0u);
    shader_reload_fixture_close(&fx);
    {
        BreakEditorShell *shell = break_editor_shell_create_for_test();
        ASSERT_NOT_NULL(shell);
        ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
        ASSERT_FALSE(break_editor_shell_grid_visible(shell));
        break_editor_shell_destroy(shell);
    }
    remove(path);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

/* Wireframe view: each proxy is drawn as its 12 outline edges instead of a
 * solid box. View state like the grid: palette toggle, persisted, remote
 * VIEW bit 3; never a document edit. */
TEST(viewport_wireframe_draws_edges_toggles_and_persists)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    BreakEditorViewport3DStats st;
    char path[256];
    int cmd = 0;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    test_tmp(path, sizeof(path), "editor_shell_wire.ini");
    remove(path);
    shader_reload_fixture_open(&fx, "editor_viewport_wire", "REV=1 vertex\n",
                               "REV=1 fragment\n");
    ASSERT_TRUE(break_editor_shell_use_settings(fx.shell, path, true));
    ASSERT_TRUE(break_editor_shell_apply_view(fx.shell, BREAK_EDITOR_VIEW_GRID, 0u));
    emit_click(find(fx.shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(fx.shell, 0u));
    emit_click(find(fx.shell, "editor-component-add-64"));
    ASSERT_FALSE(break_editor_shell_wireframe(fx.shell));

    /* solid: one box per proxy (plus the selection outline when selected) */
    break_editor_viewport3d_render(fx.vp, break_editor_shell_doc(fx.shell),
                                   &fx.device, &cmd, 800, 480);
    ASSERT_TRUE(break_editor_viewport3d_last_stats(fx.vp, &st));
    ASSERT_EQ(st.proxies, 1u);
    ASSERT_EQ(st.wire_edges, 0u);
    {
        u32 solid_draws = st.draws;
        /* palette toggle → wireframe */
        ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, 'p', MY_KEYMOD_CTRL));
        ASSERT_TRUE(break_editor_shell_palette_set_filter(fx.shell, "wireframe"));
        ASSERT_EQ(break_editor_shell_palette_count(fx.shell), 1u);
        ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, MY_KEY_RETURN, 0u));
        ASSERT_TRUE(break_editor_shell_wireframe(fx.shell));
        break_editor_viewport3d_render(fx.vp, break_editor_shell_doc(fx.shell),
                                       &fx.device, &cmd, 800, 480);
        ASSERT_TRUE(break_editor_viewport3d_last_stats(fx.vp, &st));
        ASSERT_EQ(st.proxies, 1u);
        ASSERT_EQ(st.wire_edges, 12u);
        /* the solid box is replaced by 12 edges */
        ASSERT_EQ(st.draws, solid_draws - 1u + 12u);
    }
    /* VIEW bit 3 turns it off again */
    ASSERT_TRUE(break_editor_shell_apply_view(fx.shell, BREAK_EDITOR_VIEW_WIREFRAME, 0u));
    ASSERT_FALSE(break_editor_shell_wireframe(fx.shell));
    /* Z toggles it from the keyboard (Ctrl+Z stays undo) */
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, 'z', 0u));
    ASSERT_TRUE(break_editor_shell_wireframe(fx.shell));
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, 'Z', MY_KEYMOD_SHIFT));
    ASSERT_FALSE(break_editor_shell_wireframe(fx.shell));
    ASSERT_TRUE(break_editor_shell_apply_view(fx.shell, BREAK_EDITOR_VIEW_WIREFRAME,
                                              BREAK_EDITOR_VIEW_WIREFRAME));
    shader_reload_fixture_close(&fx);
    {
        BreakEditorShell *shell = break_editor_shell_create_for_test();
        ASSERT_NOT_NULL(shell);
        ASSERT_TRUE(break_editor_shell_use_settings(shell, path, true));
        ASSERT_TRUE(break_editor_shell_wireframe(shell));
        break_editor_shell_destroy(shell);
    }
    remove(path);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

TEST(shader_reload_watcher_applies_pair_keeps_old_and_recovers)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_watcher_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_reload_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_initial_recovery_body(ShaderReloadFixture *fx) {
    BreakEditorShaderReloadStats stats;
    EditorRhiFakeStats fake;
    shader_reload_fixture_open(fx, "editor_shader_reload_initial",
                               "REV=1 COMPILE_FAIL\n", "REV=1 fragment\n");
    ASSERT_NOT_NULL(fx->shell);
    ASSERT_EQ(shader_reload_revision(fx), 0u);
    stats = shader_reload_stats(fx);
    ASSERT_TRUE(stats.watching);
    ASSERT_EQ(stats.attempts, 0u);
    hr_settle(fx->shell, 20);
    ASSERT_EQ(shader_reload_stats(fx).attempts, 0u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.pipeline_creates, 0u);
    ASSERT_EQ(fake.buffer_creates, 0u);

    shader_reload_write_pair(fx, 2u, "", true);
    HR_WAIT(fx->shell, shader_reload_stats(fx).reloads == 1u);
    stats = shader_reload_stats(fx);
    ASSERT_EQ(stats.attempts, 1u);
    ASSERT_EQ(stats.reloads, 1u);
    ASSERT_EQ(stats.failed, 0u);
    ASSERT_EQ(shader_reload_revision(fx), 2u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.pipeline_creates, 1u);
    ASSERT_EQ(fake.buffer_creates, 1u);
    ASSERT_EQ(fake.live_pipelines, 1u);
    ASSERT_EQ(fake.live_bindings, 1u);
    ASSERT_EQ(fake.live_buffers, 1u);
}

TEST(shader_reload_initial_failure_recovers_without_implicit_retry)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_initial_recovery_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_reload_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_trailing_body(ShaderReloadFixture *fx) {
    BreakEditorShaderReloadStats stats;
    EditorRhiFakeStats fake;
    u64 popped;
    shader_reload_fixture_open(fx, "editor_shader_reload_trailing",
                               "REV=1 vertex\n", "REV=1 fragment\n");
    ASSERT_NOT_NULL(fx->shell);
    break_editor_viewport3d_set_shader_reload_logger(
        fx->vp, shader_reload_capture_log, &fx->log);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.pipeline_creates, 1u);
    popped = atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                  memory_order_acquire);
    break_runtime_test_reload_set_gates(0u, 1u);
    shader_reload_write_pair(fx, 2u, "", false);
    ASSERT_TRUE(break_editor_viewport3d_request_shader_reload(fx->vp));
    break_editor_shell_tick(fx->shell);
    HR_WAIT(fx->shell,
            atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                 memory_order_acquire) > popped);
    stats = shader_reload_stats(fx);
    ASSERT_TRUE(stats.busy);
    ASSERT_EQ(stats.attempts, 1u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.pipeline_creates, 1u);
    ASSERT_EQ(fx->log.calls, 0u);

    shader_reload_write_pair(fx, 3u, "", false);
    ASSERT_TRUE(break_editor_viewport3d_request_shader_reload(fx->vp));
    break_editor_shell_tick(fx->shell);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.pipeline_creates, 1u);
    break_runtime_test_reload_set_gates(0u, 0u);
    HR_WAIT(fx->shell, shader_reload_stats(fx).reloads == 2u);
    stats = shader_reload_stats(fx);
    ASSERT_EQ(stats.reloads, 2u);
    ASSERT_TRUE(stats.attempts >= 2u);
    ASSERT_FALSE(stats.busy);
    ASSERT_EQ(shader_reload_revision(fx), 3u);
    shader_reload_assert_stage_revisions(fx, 3u, 3u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.buffer_creates, 1u);
}

TEST(shader_reload_worker_stages_off_rhi_and_trailing_uses_latest)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_trailing_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_reload_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

typedef struct ShaderDirectFixture {
    ShaderReloadFixture base;
    BreakEditorShaderSource source;
    BreakEditorShaderReload *reload;
    bool reload_in_viewport;
} ShaderDirectFixture;

static bool shader_direct_apply(void *user, const void *vert, usize vert_size,
                                const void *frag, usize frag_size) {
    ShaderDirectFixture *fx = (ShaderDirectFixture *)user;
    return break_editor_viewport3d_reload_shader_source(
        fx->base.vp, vert, vert_size, frag, frag_size);
}

static void shader_direct_open_pair(ShaderDirectFixture *fx, const char *name,
                                    const char *initial_vert,
                                    const char *initial_frag) {
    size_t root_len;
    memset(fx, 0, sizeof(*fx));
    shader_reload_fixture_open(&fx->base, name, initial_vert, initial_frag);
    ASSERT_NOT_NULL(fx->base.shell);
    ASSERT_TRUE(break_editor_shader_source_configure(
        &fx->source, RHI_SHADER_VARIANT_GLSL));
    root_len = strlen(fx->base.root);
    ASSERT_TRUE(root_len < sizeof(fx->source.roots[0]));
    fx->source.root_count = 1u;
    memcpy(fx->source.roots[0], fx->base.root, root_len + 1u);
    fx->reload = break_editor_shader_reload_create(
        &fx->source, shader_direct_apply, fx);
    ASSERT_NOT_NULL(fx->reload);
}

static void shader_direct_open(ShaderDirectFixture *fx, const char *name) {
    shader_direct_open_pair(fx, name, "REV=1 vertex\n", "REV=1 fragment\n");
}

static void shader_direct_close(ShaderDirectFixture *fx) {
    if (fx->reload != NULL) {
        break_editor_shader_reload_set_shutdown_timeout_for_test(fx->reload,
                                                                 2000u);
        if (!fx->reload_in_viewport) {
            break_editor_shader_reload_destroy(fx->reload);
        }
        fx->reload = NULL;
    }
    shader_reload_fixture_close(&fx->base);
}

static BreakEditorShaderReloadStats shader_direct_stats(
    const ShaderDirectFixture *fx) {
    BreakEditorShaderReloadStats stats;
    memset(&stats, 0, sizeof(stats));
    (void)break_editor_shader_reload_stats(fx->reload, &stats);
    return stats;
}

#define SHADER_DIRECT_WAIT(fx_, cond_)                                       \
    do {                                                                     \
        int shader_i_;                                                       \
        for (shader_i_ = 0; shader_i_ < 3000 && !(cond_); shader_i_++) {     \
            break_editor_shader_reload_tick((fx_)->reload);                  \
            time_sleep_us(2000u);                                            \
        }                                                                    \
    } while (0)

typedef struct ShaderPromotionFixture {
    ShaderDirectFixture direct;
    char root[512];
    char shaders[600];
    char vert[700];
    char frag[700];
} ShaderPromotionFixture;

static void shader_promotion_open(ShaderPromotionFixture *fx) {
    size_t high_len, low_len;
    memset(fx, 0, sizeof(*fx));
    shader_direct_open_pair(&fx->direct, "editor_shader_reload_two_root_low",
                            "REV=1 vertex\n", "REV=2 fragment\n");
    ASSERT_NOT_NULL(fx->direct.base.shell);
    test_tmp(fx->root, sizeof(fx->root), "editor_shader_reload_two_root_high");
    snprintf(fx->shaders, sizeof(fx->shaders), "%s/shaders", fx->root);
    snprintf(fx->vert, sizeof(fx->vert), "%s/editor_color.vert", fx->shaders);
    snprintf(fx->frag, sizeof(fx->frag), "%s/editor_color.frag", fx->shaders);
    ASSERT_EQ(TEST_MKDIR(fx->root), 0);
    ASSERT_EQ(TEST_MKDIR(fx->shaders), 0);
    break_editor_shader_reload_destroy(fx->direct.reload);
    fx->direct.reload = NULL;
    high_len = strlen(fx->root);
    low_len = strlen(fx->direct.base.root);
    ASSERT_TRUE(high_len < sizeof(fx->direct.source.roots[0]));
    ASSERT_TRUE(low_len < sizeof(fx->direct.source.roots[1]));
    fx->direct.source.root_count = 2u;
    memcpy(fx->direct.source.roots[0], fx->root, high_len + 1u);
    memcpy(fx->direct.source.roots[1], fx->direct.base.root, low_len + 1u);
    fx->direct.reload = break_editor_shader_reload_create(
        &fx->direct.source, shader_direct_apply, &fx->direct);
    ASSERT_NOT_NULL(fx->direct.reload);
}

static void shader_promotion_close(ShaderPromotionFixture *fx) {
    shader_direct_close(&fx->direct);
    remove(fx->vert);
    remove(fx->frag);
    if (fx->shaders[0] != '\0') {
        TEST_RMDIR(fx->shaders);
    }
    if (fx->root[0] != '\0') {
        TEST_RMDIR(fx->root);
    }
}

static void shader_reload_two_root_body(ShaderPromotionFixture *fx) {
    BreakEditorShaderReloadStats stats;
    shader_promotion_open(fx);
    ASSERT_NOT_NULL(fx->direct.reload);
    stats = shader_direct_stats(&fx->direct);
    ASSERT_TRUE(stats.watching);
    ASSERT_EQ(stats.attempts, 0u);
    ASSERT_EQ(shader_reload_revision(&fx->direct.base), 1u);

    shader_reload_assert_stage_revisions(&fx->direct.base, 1u, 2u);

    /* the higher-priority pair appears: the watcher promotes both stages */
    hr_write_text(fx->vert, "REV=4 vertex\n");
    hr_write_text(fx->frag, "REV=3 fragment\n");
    hr_bump_mtime(fx->vert);
    hr_bump_mtime(fx->frag);
    SHADER_DIRECT_WAIT(&fx->direct,
                       shader_direct_stats(&fx->direct).reloads >= 1u &&
                           !shader_direct_stats(&fx->direct).busy);
    stats = shader_direct_stats(&fx->direct);
    ASSERT_TRUE(stats.events >= 1u);
    ASSERT_EQ(stats.failed, 0u);
    ASSERT_FALSE(stats.busy);
    shader_reload_assert_stage_revisions(&fx->direct.base, 4u, 3u);

    /* deleting it alone (no manual request) falls back to the lower root */
    {
        u64 events_before = stats.events;
        u64 reloads_before = stats.reloads;
        ASSERT_EQ(remove(fx->vert), 0);
        ASSERT_EQ(remove(fx->frag), 0);
        SHADER_DIRECT_WAIT(&fx->direct,
                           shader_direct_stats(&fx->direct).reloads >
                                   reloads_before &&
                               !shader_direct_stats(&fx->direct).busy);
        stats = shader_direct_stats(&fx->direct);
        ASSERT_TRUE(stats.events > events_before);
        ASSERT_EQ(stats.failed, 0u);
        ASSERT_FALSE(stats.busy);
        shader_reload_assert_stage_revisions(&fx->direct.base, 1u, 2u);
    }
}

TEST(shader_reload_two_root_watch_promotes_and_delete_falls_back)
{
    EditorShaderEnv env;
    ShaderPromotionFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_two_root_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_promotion_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_one_sided_body(ShaderDirectFixture *fx) {
    BreakEditorViewport3DGpuState before, after;
    EditorRhiFakeStats fake;
    shader_direct_open(fx, "editor_shader_reload_one_sided");
    ASSERT_NOT_NULL(fx->reload);
    break_editor_viewport3d_gpu_state_for_test(fx->base.vp, &before);
    ASSERT_EQ(remove(fx->base.frag), 0);
    ASSERT_TRUE(break_editor_shader_reload_request(fx->reload));
    SHADER_DIRECT_WAIT(fx, shader_direct_stats(fx).failed == 1u);
    ASSERT_EQ(shader_direct_stats(fx).attempts, 1u);
    ASSERT_EQ(shader_direct_stats(fx).failed, 1u);
    break_editor_viewport3d_gpu_state_for_test(fx->base.vp, &after);
    ASSERT_TRUE(viewport_gpu_state_equal(&before, &after));
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.pipeline_creates, 1u);

    /* the delete above is itself a watcher event (opt-in missing notify), so
     * an automatic attempt may also run; pin the outcome, not the count */
    shader_reload_write_pair(&fx->base, 2u, "", false);
    ASSERT_TRUE(break_editor_shader_reload_request(fx->reload));
    SHADER_DIRECT_WAIT(fx, shader_direct_stats(fx).reloads >= 1u &&
                               !shader_direct_stats(fx).busy);
    ASSERT_TRUE(shader_direct_stats(fx).attempts >= 2u);
    ASSERT_TRUE(shader_direct_stats(fx).reloads >= 1u);
    ASSERT_EQ(shader_direct_stats(fx).last_result,
              BREAK_EDITOR_SHADER_RELOAD_APPLIED);
    shader_reload_assert_stage_revisions(&fx->base, 2u, 2u);
}

TEST(shader_reload_one_sided_failure_preserves_pipeline)
{
    EditorShaderEnv env;
    ShaderDirectFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_one_sided_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_direct_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_second_admission_body(ShaderDirectFixture *fx) {
    char fragment_path[96];
    u32 i;
    shader_direct_open(fx, "editor_shader_reload_second_admission");
    ASSERT_NOT_NULL(fx->reload);
    memcpy(fragment_path, fx->source.logical[BREAK_EDITOR_SHADER_FRAGMENT],
           sizeof(fragment_path));
    fx->source.logical[BREAK_EDITOR_SHADER_FRAGMENT][0] = '\0';
    for (i = 1u; i <= 8u; i++) {
        BreakEditorShaderReloadStats stats;
        u32 settle;
        ASSERT_TRUE(break_editor_shader_reload_request(fx->reload));
        break_editor_shader_reload_tick(fx->reload);
        SHADER_DIRECT_WAIT(fx, shader_direct_stats(fx).failed == i);
        stats = shader_direct_stats(fx);
        ASSERT_EQ(stats.attempts, i);
        ASSERT_EQ(stats.failed, i);
        ASSERT_FALSE(stats.busy);
        for (settle = 0u; settle < 4u; settle++) {
            break_editor_shader_reload_tick(fx->reload);
            time_sleep_us(2000u);
        }
        stats = shader_direct_stats(fx);
        ASSERT_EQ(stats.attempts, i);
        ASSERT_EQ(stats.failed, i);
        ASSERT_FALSE(stats.busy);
    }
    memcpy(fx->source.logical[BREAK_EDITOR_SHADER_FRAGMENT], fragment_path,
           sizeof(fragment_path));
    ASSERT_TRUE(break_editor_shader_reload_request(fx->reload));
    SHADER_DIRECT_WAIT(fx, shader_direct_stats(fx).reloads == 1u);
    {
        /* ASSERT_EQ prints only the expression; keep the counters in the log
         * so a CI-only failure of this case can be diagnosed. */
        BreakEditorShaderReloadStats final_stats = shader_direct_stats(fx);
        if (final_stats.attempts != 9u || final_stats.failed != 8u) {
            printf("  second_admission final: attempts=%llu reloads=%llu failed=%llu busy=%d last_result=%d events=%llu\n",
                   (unsigned long long)final_stats.attempts,
                   (unsigned long long)final_stats.reloads,
                   (unsigned long long)final_stats.failed,
                   (int)final_stats.busy, (int)final_stats.last_result,
                   (unsigned long long)final_stats.events);
        }
    }
    ASSERT_EQ(shader_direct_stats(fx).attempts, 9u);
    ASSERT_EQ(shader_direct_stats(fx).failed, 8u);
    ASSERT_EQ(shader_reload_revision(&fx->base), 1u);
}

/* Deterministic form of the CI-only failure of the case below. An attempt
 * whose fragment admission fails cancels the vertex request; if the worker
 * already published that request's commit command, the command stays in the
 * bounded owner queue (capacity 4) until the owner pump reclaims it. The pump
 * used to run only while an attempt was active, so dead commands from
 * back-to-back failed attempts were never reclaimed and the next valid reload
 * was rejected as a commit overload. The seam lets the worker reach the
 * commit publish between the two admissions (what a preempted owner thread
 * does on a loaded CI runner). */
static void shader_dead_commit_let_worker_run(void *user) {
    (void)user;
    time_sleep_us(30000u);
}

static void shader_reload_dead_commit_body(ShaderDirectFixture *fx) {
    char fragment_path[96];
    u32 i;
    shader_direct_open(fx, "editor_shader_reload_dead_commit");
    ASSERT_NOT_NULL(fx->reload);
    memcpy(fragment_path, fx->source.logical[BREAK_EDITOR_SHADER_FRAGMENT],
           sizeof(fragment_path));
    fx->source.logical[BREAK_EDITOR_SHADER_FRAGMENT][0] = '\0';
    break_editor_shader_reload_set_between_requests_for_test(
        fx->reload, shader_dead_commit_let_worker_run, NULL);
    for (i = 1u; i <= 6u; i++) {
        ASSERT_TRUE(break_editor_shader_reload_request(fx->reload));
        break_editor_shader_reload_tick(fx->reload); /* fails at once */
        ASSERT_EQ(shader_direct_stats(fx).failed, i);
        ASSERT_FALSE(shader_direct_stats(fx).busy);
    }
    break_editor_shader_reload_set_between_requests_for_test(fx->reload, NULL,
                                                             NULL);
    memcpy(fx->source.logical[BREAK_EDITOR_SHADER_FRAGMENT], fragment_path,
           sizeof(fragment_path));
    ASSERT_TRUE(break_editor_shader_reload_request(fx->reload));
    SHADER_DIRECT_WAIT(fx, !shader_direct_stats(fx).busy &&
                               shader_direct_stats(fx).attempts == 7u);
    ASSERT_EQ(shader_direct_stats(fx).reloads, 1u);
    ASSERT_EQ(shader_direct_stats(fx).failed, 6u);
    ASSERT_EQ(shader_reload_revision(&fx->base), 1u);
}

TEST(shader_reload_dead_commit_commands_do_not_block_next_reload)
{
    EditorShaderEnv env;
    ShaderDirectFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_dead_commit_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_direct_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

TEST(shader_reload_second_request_admission_failure_recovers)
{
    EditorShaderEnv env;
    ShaderDirectFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_second_admission_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_direct_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_direct_recreate_without_watch(ShaderDirectFixture *fx) {
    ASSERT_NOT_NULL(fx->reload);
    memset(fx->source.roots[0], 'x', 240u);
    fx->source.roots[0][240] = '\0';
    break_editor_shader_reload_destroy(fx->reload);
    fx->reload = break_editor_shader_reload_create(
        &fx->source, shader_direct_apply, fx);
    ASSERT_NOT_NULL(fx->reload);
}

static void shader_reload_watch_unavailable_body(ShaderDirectFixture *fx) {
    BreakEditorShaderReloadStats stats;
    EditorRhiFakeStats fake;
    shader_direct_open(fx, "editor_shader_reload_no_watch");
    shader_direct_recreate_without_watch(fx);
    stats = shader_direct_stats(fx);
    ASSERT_FALSE(stats.watching);
    ASSERT_EQ(stats.last_result, BREAK_EDITOR_SHADER_RELOAD_UNAVAILABLE);
    ASSERT_TRUE(break_editor_shader_reload_request(fx->reload));
    SHADER_DIRECT_WAIT(fx, shader_direct_stats(fx).failed == 1u);
    stats = shader_direct_stats(fx);
    ASSERT_EQ(stats.attempts, 1u);
    ASSERT_EQ(stats.failed, 1u);
    ASSERT_FALSE(stats.busy);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.pipeline_creates, 1u);
    ASSERT_EQ(shader_reload_revision(&fx->base), 1u);
}

TEST(shader_reload_manual_request_survives_watch_unavailable)
{
    EditorShaderEnv env;
    ShaderDirectFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_watch_unavailable_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_direct_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_manual_only_diagnostic_body(ShaderDirectFixture *fx) {
    BreakEditorShaderReloadStats stats;
    u64 popped;
    shader_direct_open(fx, "editor_shader_reload_manual_only_panel");
    shader_direct_recreate_without_watch(fx);
    stats = shader_direct_stats(fx);
    ASSERT_FALSE(stats.watching);
    ASSERT_EQ(stats.attempts, 0u);
    ASSERT_TRUE(break_editor_viewport3d_replace_shader_reload_for_test(
        fx->base.vp, fx->reload));
    fx->reload_in_viewport = true;
    g_render_clock_us = UINT64_C(3000000);
    break_editor_shell_set_render_clock_for_test(fx->base.shell,
                                                  render_test_clock, NULL);
    break_editor_shell_tick(fx->base.shell);
    ASSERT_STR_EQ(break_editor_shell_render_row_text(fx->base.shell, 8u),
                  "shader reload: manual-only busy=0 applied=0 failed=0");

    popped = atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                  memory_order_acquire);
    break_runtime_test_reload_set_gates(0u, 1u);
    ASSERT_TRUE(break_editor_viewport3d_request_shader_reload(fx->base.vp));
    break_editor_shell_tick(fx->base.shell);
    HR_WAIT(fx->base.shell,
            atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                 memory_order_acquire) > popped);
    stats = shader_direct_stats(fx);
    ASSERT_FALSE(stats.watching);
    ASSERT_TRUE(stats.busy);
    ASSERT_EQ(stats.attempts, 1u);
    g_render_clock_us += UINT64_C(250000);
    break_editor_shell_tick(fx->base.shell);
    ASSERT_STR_EQ(break_editor_shell_render_row_text(fx->base.shell, 8u),
                  "shader reload: manual-only busy=1 applied=0 failed=0");

    break_runtime_test_reload_set_gates(0u, 0u);
    HR_WAIT(fx->base.shell, shader_direct_stats(fx).failed == 1u);
    stats = shader_direct_stats(fx);
    ASSERT_FALSE(stats.watching);
    ASSERT_FALSE(stats.busy);
    ASSERT_EQ(stats.attempts, 1u);
    ASSERT_EQ(stats.reloads, 0u);
    ASSERT_EQ(stats.failed, 1u);
    g_render_clock_us += UINT64_C(250000);
    break_editor_shell_tick(fx->base.shell);
    ASSERT_STR_EQ(break_editor_shell_render_row_text(fx->base.shell, 8u),
                  "shader reload: manual-only busy=0 applied=0 failed=1");
}

TEST(shader_reload_manual_only_diagnostic_keeps_busy_and_counts)
{
    EditorShaderEnv env;
    ShaderDirectFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_manual_only_diagnostic_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_direct_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_claim_teardown_body(ShaderReloadFixture *fx) {
    EditorRhiFakeStats fake;
    shader_reload_fixture_open(fx, "editor_shader_reload_claim_stop",
                               "REV=1 vertex\n", "REV=1 fragment\n");
    ASSERT_NOT_NULL(fx->shell);
    break_runtime_test_reload_set_gates(1u, 0u);
    ASSERT_TRUE(break_editor_viewport3d_request_shader_reload(fx->vp));
    break_editor_shell_tick(fx->shell);
    ASSERT_TRUE(shader_reload_stats(fx).busy);
    ASSERT_EQ(shader_reload_stats(fx).attempts, 1u);
    shader_reload_fixture_close(fx);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_shaders, 0u);
    ASSERT_EQ(fake.live_pipelines, 0u);
    ASSERT_EQ(fake.live_bindings, 0u);
    ASSERT_EQ(fake.live_buffers, 0u);
}

TEST(shader_reload_inflight_claim_teardown_is_bounded)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_claim_teardown_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_reload_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_shutdown_retry_body(ShaderDirectFixture *fx) {
    u64 popped;
    shader_direct_open(fx, "editor_shader_reload_stop_retry");
    ASSERT_NOT_NULL(fx->reload);
    popped = atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                  memory_order_acquire);
    break_runtime_test_reload_set_gates(0u, 1u);
    ASSERT_TRUE(break_editor_shader_reload_request(fx->reload));
    break_editor_shader_reload_tick(fx->reload);
    SHADER_DIRECT_WAIT(fx,
        atomic_load_explicit(&g_break_runtime_test_reload_popped,
                             memory_order_acquire) > popped);
    break_editor_shader_reload_set_shutdown_timeout_for_test(fx->reload, 0u);
    ASSERT_FALSE(break_editor_shader_reload_shutdown(fx->reload));
    break_runtime_test_reload_set_gates(0u, 0u);
    break_editor_shader_reload_set_shutdown_timeout_for_test(fx->reload,
                                                             2000u);
    ASSERT_TRUE(break_editor_shader_reload_shutdown(fx->reload));
    break_editor_shader_reload_destroy(fx->reload);
    fx->reload = NULL;
    ASSERT_EQ(shader_reload_revision(&fx->base), 1u);
}

TEST(shader_reload_shutdown_timeout_can_retry)
{
    EditorShaderEnv env;
    ShaderDirectFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_shutdown_retry_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    shader_direct_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

static void shader_reload_shell_timeout_retry_body(ShaderReloadFixture *fx) {
    BreakEditorShell *shell;
    BreakEditorViewport3D *vp;
    BreakEditorDoc *doc;
    BreakEditorShaderReloadStats stats;
    BreakRuntimeBus *bus = NULL;
    BreakRuntimeMainLoop *ml = NULL;
    BreakRuntimeMainLoopFacts facts;
    BreakEditorMainLoopStats mainloop_stats;
    BreakRuntimeBusSubscriberStats subscriber_stats;
    EditorRhiFakeStats fake;
    u32 subscriber_id;
    u64 popped;
    shader_reload_fixture_open(fx, "editor_shader_reload_shell_stop_retry",
                               "REV=1 vertex\n", "REV=1 fragment\n");
    ASSERT_NOT_NULL(fx->shell);
    shell = fx->shell;
    vp = fx->vp;
    doc = break_editor_shell_doc(shell);
    ASSERT_EQ(break_runtime_bus_create(&bus), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_mainloop_create(bus, &ml), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_editor_shell_attach_mainloop_bus(shell, bus));
    subscriber_id = mainloop_editor_subscriber_id(bus);
    ASSERT_NEQ(subscriber_id, 0u);
    popped = atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                  memory_order_acquire);
    break_runtime_test_reload_set_gates(0u, 1u);
    ASSERT_TRUE(break_editor_viewport3d_request_shader_reload(vp));
    break_editor_shell_tick(shell);
    HR_WAIT(shell,
            atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                 memory_order_acquire) > popped);
    break_editor_viewport3d_set_shader_reload_shutdown_timeout_for_test(vp, 0u);
    break_editor_shell_set_render_device(shell, NULL);

    ASSERT_FALSE(break_editor_viewport3d_destroy(vp));
    ASSERT_TRUE(break_editor_shell_viewport3d(shell) == vp);
    ASSERT_FALSE(break_editor_shell_destroy(shell));
    /* the failed destroy registered the log sink again */
    ASSERT_EQ(break_editor_shell_log_pending(shell), 0u);
    LOG_WARN("routed after a failed destroy");
    ASSERT_EQ(break_editor_shell_log_pending(shell), 1u);
    ASSERT_EQ(break_runtime_bus_subscriber_stats(bus, subscriber_id, &subscriber_stats),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(fx->shell == shell);
    ASSERT_TRUE(fx->vp == vp);
    ASSERT_TRUE(break_editor_shell_viewport3d(shell) == vp);
    ASSERT_TRUE(break_editor_shell_doc(shell) == doc);
    ASSERT_EQ(shader_reload_revision(fx), 1u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_pipelines, 1u);
    ASSERT_EQ(fake.live_bindings, 1u);
    ASSERT_EQ(fake.live_buffers, 1u);
    stats = shader_reload_stats(fx);
    ASSERT_EQ(stats.last_result, BREAK_EDITOR_SHADER_RELOAD_UNAVAILABLE);
    ASSERT_FALSE(stats.busy);
    ASSERT_FALSE(break_editor_viewport3d_request_shader_reload(vp));
    break_editor_shell_set_render_device(shell, (RHIDevice *)&fx->device);
    memset(&facts, 0, sizeof(facts));
    facts.frame = 1u;
    facts.drawable_width = 640u;
    facts.drawable_height = 480u;
    facts.content_scale = 1.0f;
    facts.wsi_state = 1u;
    ASSERT_EQ(break_runtime_mainloop_observe(ml, &facts), BREAK_RUNTIME_OK);
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_shell_mainloop_stats(shell, &mainloop_stats));
    ASSERT_EQ(mainloop_stats.received, 3u);
    ASSERT_EQ(mainloop_stats.last_frame, 1u);
    ASSERT_STR_EQ(break_editor_shell_render_row_text(shell, 8u),
                  "shader reload: shutdown-pending busy=0 applied=0 failed=0");
    break_editor_shell_set_render_device(shell, NULL);
    memset(&fx->log, 0, sizeof(fx->log));
    break_editor_viewport3d_set_shader_reload_logger(
        vp, shader_reload_capture_log, &fx->log);
    ASSERT_TRUE(fx->log.calls == 0u ||
                strstr(fx->log.last, "manual reload remains available") == NULL);
    break_editor_shell_tick(shell);

    break_runtime_test_reload_set_gates(0u, 0u);
    break_editor_viewport3d_set_shader_reload_shutdown_timeout_for_test(
        vp, 2000u);
    ASSERT_TRUE(break_editor_shell_destroy(shell));
    fx->shell = NULL;
    fx->vp = NULL;
    assert_mainloop_editor_detached(bus, subscriber_id);
    break_runtime_mainloop_destroy(ml);
    break_runtime_bus_destroy(bus);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_shaders, 0u);
    ASSERT_EQ(fake.live_pipelines, 0u);
    ASSERT_EQ(fake.live_bindings, 0u);
    ASSERT_EQ(fake.live_buffers, 0u);
}

TEST(shader_reload_viewport_and_shell_shutdown_retry_same_owner)
{
    EditorShaderEnv env;
    ShaderReloadFixture fx;
    ASSERT_TRUE(shader_env_save(&env));
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    memset(&fx, 0, sizeof(fx));
    shader_reload_shell_timeout_retry_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    if (fx.vp != NULL) {
        break_editor_viewport3d_set_shader_reload_shutdown_timeout_for_test(
            fx.vp, 2000u);
    }
    shader_reload_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
    shader_env_restore(&env);
}

TEST(ctrl_shift_diagnostic_shortcuts_do_not_fall_through)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    my_widget_t *edit;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "a")));
    break_editor_shell_refresh(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'a', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 1u, 2u));

    ASSERT_TRUE(break_editor_shell_dispatch_key(
        shell, 'P', MY_KEYMOD_CTRL | MY_KEYMOD_SHIFT));
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    ASSERT_EQ(break_editor_shell_active_tab(shell, 1u), 0u);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "profiler: shown\n");

    ASSERT_TRUE(break_editor_shell_dispatch_key(
        shell, 'd', MY_KEYMOD_CTRL | MY_KEYMOD_SHIFT));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_EQ(break_editor_shell_active_tab(shell, 1u), 1u);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "remote debug: off\n");

    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 2u));
    ASSERT_TRUE(break_editor_shell_dispatch_key(
        shell, 'l', MY_KEYMOD_CTRL | MY_KEYMOD_SHIFT));
    ASSERT_EQ(break_editor_shell_active_tab(shell, 0u), 1u);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "lua: reloaded\n");
    edit = find(shell, "editor-lua-edit");
    ASSERT_NOT_NULL(edit);
    ASSERT_EQ(my_edit_set_text(edit, "return 1+2"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "lua| 3\n");
    ASSERT_FALSE(break_editor_shell_palette_is_open(shell));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    break_editor_shell_destroy(shell);
}

TEST(play_mode_f5_to_f8_runs_pauses_and_restores_the_scene)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    ASSERT_NOT_NULL(shell);
    doc = break_editor_shell_doc(shell);
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "a")));
    break_editor_shell_refresh(shell);
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_EDIT);

    /* F6 needs a current scene path */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F6, MY_KEYMOD_NONE));
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_EDIT);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "play: no current scene\n");
    /* F7/F8 outside play mode are bounded no-ops */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F7, MY_KEYMOD_NONE));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F8, MY_KEYMOD_NONE));
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_EDIT);

    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F5, MY_KEYMOD_NONE));
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_PLAYING);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "play: started\n");
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "play=playing") != NULL);
    ASSERT_EQ(break_editor_shell_play_frames(shell), 0u);
    break_editor_shell_tick(shell);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_play_frames(shell), 2u);
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "b")));
    break_editor_shell_refresh(shell);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);

    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F7, MY_KEYMOD_NONE));
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_PAUSED);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "play: paused\n");
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "play=paused") != NULL);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_play_frames(shell), 2u);

    /* save and new scene are refused until play stops */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 's', MY_KEYMOD_CTRL));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "play: stop first\n");
    ASSERT_FALSE(break_editor_shell_save(shell));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'n', MY_KEYMOD_CTRL));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "play: stop first\n");
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);

    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F7, MY_KEYMOD_NONE));
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_PLAYING);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "play: resumed\n");
    /* F5 while playing does not re-mark */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F5, MY_KEYMOD_NONE));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F8, MY_KEYMOD_NONE));
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_EDIT);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "play: stopped\n");
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_EQ(break_editor_shell_outliner_count(shell), 1u);
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "play=") == NULL);
    /* the pre-play history is intact */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'z', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 0u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'y', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);

    /* F6 with a scene path; history lost mid-play keeps the changes */
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, "/tmp/break_play_mode_unused.bscn"));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F6, MY_KEYMOD_NONE));
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_PLAYING);
    ASSERT_TRUE(break_editor_doc_reset(doc));
    ASSERT_TRUE(break_editor_entity_id_valid(break_editor_doc_add_entity(doc, "c")));
    break_editor_shell_refresh(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_F8, MY_KEYMOD_NONE));
    ASSERT_EQ((int)break_editor_shell_play_state(shell), (int)BREAK_EDITOR_PLAY_EDIT);
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "play: stopped, changes kept (history lost)\n");
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);

    ASSERT_EQ((int)break_editor_shell_play_state(NULL), (int)BREAK_EDITOR_PLAY_EDIT);
    ASSERT_EQ(break_editor_shell_play_frames(NULL), 0u);
    break_editor_shell_destroy(shell);
}

TEST(shader_reload_shortcut_without_owner_is_bounded)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorViewport3D *vp;
    BreakEditorShaderReloadStats stats;
    ASSERT_NOT_NULL(shell);
    vp = break_editor_shell_viewport3d(shell);
    ASSERT_NOT_NULL(vp);
    ASSERT_TRUE(break_editor_viewport3d_shader_reload_stats(vp, &stats));
    ASSERT_EQ(stats.last_result, BREAK_EDITOR_SHADER_RELOAD_UNAVAILABLE);
    ASSERT_EQ(stats.attempts, 0u);
    ASSERT_FALSE(stats.busy);

    ASSERT_TRUE(break_editor_shell_dispatch_key(
        shell, 'r', MY_KEYMOD_CTRL | MY_KEYMOD_SHIFT));
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "shader reload: unavailable\n");
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Select");
    break_editor_shell_tick(shell);
    ASSERT_TRUE(break_editor_viewport3d_shader_reload_stats(vp, &stats));
    ASSERT_EQ(stats.attempts, 0u);
    ASSERT_EQ(stats.reloads, 0u);
    ASSERT_EQ(stats.failed, 0u);
    ASSERT_FALSE(stats.busy);
    ASSERT_FALSE(break_editor_shell_dispatch_key(
        NULL, 'r', MY_KEYMOD_CTRL | MY_KEYMOD_SHIFT));
    break_editor_shell_destroy(shell);
}

TEST(shader_reload_unavailable_stats_and_null_calls)
{
    BreakEditorViewport3D *vp = break_editor_viewport3d_create();
    BreakEditorShaderReloadStats stats;
    ASSERT_NOT_NULL(vp);
    ASSERT_TRUE(break_editor_viewport3d_shader_reload_stats(vp, &stats));
    ASSERT_FALSE(stats.watching);
    ASSERT_FALSE(stats.busy);
    ASSERT_EQ(stats.last_result, BREAK_EDITOR_SHADER_RELOAD_UNAVAILABLE);
    ASSERT_EQ(stats.attempts, 0u);
    ASSERT_FALSE(break_editor_viewport3d_request_shader_reload(vp));
    break_editor_viewport3d_tick(vp);
    break_editor_viewport3d_set_shader_reload_logger(vp, NULL, NULL);
    break_editor_viewport3d_tick(NULL);
    ASSERT_FALSE(break_editor_viewport3d_request_shader_reload(NULL));
    ASSERT_FALSE(break_editor_viewport3d_shader_reload_stats(NULL, &stats));
    ASSERT_FALSE(break_editor_viewport3d_shader_reload_stats(vp, NULL));
    break_editor_viewport3d_destroy(vp);
}

typedef struct HrFixture {
    BreakEditorShell *shell;
    BreakEditorHotReload *hr;
    BreakEditorDoc *doc;
    char dir[512];
    char scene[600];
    char sidecar[700];
} HrFixture;

static BreakEditorHotReloadStats hr_stats(const HrFixture *fx) {
    BreakEditorHotReloadStats st;
    memset(&st, 0, sizeof(st));
    (void)break_editor_hot_reload_stats(fx->hr, &st);
    return st;
}

/* Opens a shell with a hot-reload host watching <dir>/scene.bscn. When
 * `file_entities` > 0 the scene file exists first and is loaded into the
 * document (clean), so the watcher baseline matches the document. */
static void hr_open(HrFixture *fx, const char *name, u32 file_entities) {
    memset(fx, 0, sizeof(*fx));
    test_tmp(fx->dir, sizeof(fx->dir), name);
    TEST_MKDIR(fx->dir);
    snprintf(fx->scene, sizeof(fx->scene), "%s/scene.bscn", fx->dir);
    snprintf(fx->sidecar, sizeof(fx->sidecar), "%s" BREAK_EDITOR_SIDECAR_SUFFIX,
             fx->scene);
    fx->shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(fx->shell);
    fx->doc = break_editor_shell_doc(fx->shell);
    if (file_entities > 0u) {
        save_fixture_scene(fx->scene, file_entities);
        ASSERT_TRUE(break_editor_doc_load(fx->doc, fx->scene));
        break_editor_shell_refresh(fx->shell);
        ASSERT_FALSE(break_editor_doc_is_dirty(fx->doc));
    }
    fx->hr = break_editor_hot_reload_create(fx->shell);
    ASSERT_NOT_NULL(fx->hr);
    break_editor_shell_set_hot_reload(fx->shell, fx->hr);
    ASSERT_TRUE(break_editor_shell_set_scene_path(fx->shell, fx->scene));
}

static void hr_close(HrFixture *fx) {
    break_editor_shell_set_hot_reload(fx->shell, NULL);
    break_editor_hot_reload_destroy(fx->hr);
    break_editor_shell_destroy(fx->shell);
    remove(fx->scene);
    remove(fx->sidecar);
    TEST_RMDIR(fx->dir);
}

TEST(hot_reload_valid_external_edit_replaces_document)
{
    HrFixture fx;
    BreakEditorHotReloadStats st;
    hr_open(&fx, "editor_hr_valid", 1u);
    st = hr_stats(&fx);
    ASSERT_TRUE(st.watching);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 1u);

    hr_external_scene(fx.scene, 3u);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 3u);

    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 3u);
    ASSERT_EQ(break_editor_shell_outliner_count(fx.shell), 3u);
    st = hr_stats(&fx);
    ASSERT_EQ(st.reloads, 1u);
    ASSERT_EQ(st.failed, 0u);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(fx.shell),
                       "hot reload") != NULL);
    hr_close(&fx);
}

TEST(hot_reload_creation_of_missing_scene_loads_it)
{
    HrFixture fx;
    hr_open(&fx, "editor_hr_create", 0u);
    ASSERT_TRUE(hr_stats(&fx).watching);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 0u);

    hr_external_scene(fx.scene, 2u);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 2u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 2u);
    ASSERT_EQ(hr_stats(&fx).reloads, 1u);
    hr_close(&fx);
}

TEST(hot_reload_invalid_external_edit_keeps_document_and_undo)
{
    HrFixture fx;
    BreakEditorHotReloadStats st;
    hr_open(&fx, "editor_hr_invalid", 2u);
    /* one undoable edit, saved so the document is clean again */
    emit_click(find(fx.shell, "editor-add-button"));
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 3u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, 's', MY_KEYMOD_CTRL));
    ASSERT_FALSE(break_editor_doc_is_dirty(fx.doc));
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(fx.doc)),
              1u);

    hr_write_text(fx.scene, "this is not a scene");
    hr_bump_mtime(fx.scene);
    HR_WAIT(fx.shell, hr_stats(&fx).failed == 1u);

    st = hr_stats(&fx);
    ASSERT_EQ(st.failed, 1u);
    ASSERT_EQ(st.reloads, 0u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 3u);
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(fx.doc)),
              1u);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(fx.shell),
                       "keeping current") != NULL);
    hr_close(&fx);
}

TEST(hot_reload_dirty_document_is_not_overwritten)
{
    HrFixture fx;
    BreakEditorHotReloadStats st;
    hr_open(&fx, "editor_hr_dirty", 2u);
    emit_click(find(fx.shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_doc_is_dirty(fx.doc));
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 3u);

    hr_external_scene(fx.scene, 5u);
    HR_WAIT(fx.shell, hr_stats(&fx).skipped_dirty == 1u);

    st = hr_stats(&fx);
    ASSERT_EQ(st.skipped_dirty, 1u);
    ASSERT_EQ(st.reloads, 0u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 3u);
    ASSERT_TRUE(break_editor_doc_is_dirty(fx.doc));
    ASSERT_TRUE(strstr(break_editor_shell_console_text(fx.shell), "skipped") !=
                NULL);
    hr_close(&fx);
}

TEST(hot_reload_own_save_does_not_reload_or_erase_undo)
{
    HrFixture fx;
    BreakEditorHotReloadStats st;
    hr_open(&fx, "editor_hr_ownsave", 0u);
    emit_click(find(fx.shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, 's', MY_KEYMOD_CTRL));
    ASSERT_TRUE(file_exists(fx.scene));
    hr_settle(fx.shell, 40);
    ASSERT_EQ(hr_stats(&fx).reloads, 0u);

    /* worst case: the filesystem reports a new mtime for the saved file; the
     * content hash proves it is our own bytes, so nothing is reloaded */
    hr_bump_mtime(fx.scene);
    HR_WAIT(fx.shell, hr_stats(&fx).skipped_same == 1u);
    st = hr_stats(&fx);
    ASSERT_EQ(st.skipped_same, 1u);
    ASSERT_EQ(st.reloads, 0u);
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(fx.doc)),
              1u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 1u);
    hr_close(&fx);
}

TEST(hot_reload_external_edit_after_local_save_still_reloads)
{
    HrFixture fx;
    hr_open(&fx, "editor_hr_after_save", 0u);
    /* the save replaces the file by rename, which retires the inotify watch;
     * the watcher must keep seeing later external edits */
    emit_click(find(fx.shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, 's', MY_KEYMOD_CTRL));
    hr_settle(fx.shell, 20);
    ASSERT_EQ(hr_stats(&fx).reloads, 0u);

    hr_external_scene(fx.scene, 4u);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 4u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 4u);
    ASSERT_EQ(hr_stats(&fx).reloads, 1u);

    hr_external_scene(fx.scene, 2u);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 2u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 2u);
    ASSERT_EQ(hr_stats(&fx).reloads, 2u);
    hr_close(&fx);
}

TEST(hot_reload_scene_without_sidecar_keeps_following_external_edits)
{
    HrFixture fx;
    hr_open(&fx, "editor_hr_nosidecar", 0u);

    /* an external tool writes only the .bscn: the load generates names and
     * the document equals the file, so it must stay clean enough to follow
     * the next external edit */
    save_fixture_scene(fx.scene, 2u);
    remove(fx.sidecar);
    hr_bump_mtime(fx.scene);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 2u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 2u);
    /* names were generated (dirty flag), but there is no user history */
    ASSERT_EQ(break_editor_cmd_stack_size(break_editor_doc_stack(fx.doc)), 0u);

    save_fixture_scene(fx.scene, 5u);
    remove(fx.sidecar);
    hr_bump_mtime(fx.scene);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 5u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 5u);
    ASSERT_EQ(hr_stats(&fx).reloads, 2u);
    ASSERT_EQ(hr_stats(&fx).skipped_dirty, 0u);
    hr_close(&fx);
}

TEST(hot_reload_request_in_flight_during_save_is_dropped_as_stale)
{
    HrFixture fx;
    BreakEditorHotReloadStats st;
    hr_open(&fx, "editor_hr_stale", 2u);

    hr_external_scene(fx.scene, 4u);
    break_editor_shell_tick(fx.shell); /* detects the change, issues the request */
    ASSERT_EQ(hr_stats(&fx).requests, 1u);

    /* the user saves before the staged bytes are committed */
    emit_click(find(fx.shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_dispatch_key(fx.shell, 's', MY_KEYMOD_CTRL));

    HR_WAIT(fx.shell, hr_stats(&fx).skipped_stale == 1u);
    hr_settle(fx.shell, 20);
    st = hr_stats(&fx);
    ASSERT_EQ(st.skipped_stale, 1u);
    ASSERT_EQ(st.reloads, 0u);
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 3u);
    ASSERT_FALSE(break_editor_doc_is_dirty(fx.doc));
    hr_close(&fx);
}

TEST(hot_reload_scene_switch_via_asset_browser_rewatches)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorHotReload *hr;
    BreakEditorDoc *doc;
    BreakEditorHotReloadStats st;
    char dir_a[512], dir_b[512], scene_a[600], scene_b[600];
    char side_a[700], side_b[700];
    my_widget_t *list;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir_a, sizeof(dir_a), "editor_hr_switch_a");
    test_tmp(dir_b, sizeof(dir_b), "editor_hr_switch_b");
    TEST_MKDIR(dir_a);
    TEST_MKDIR(dir_b);
    snprintf(scene_a, sizeof(scene_a), "%s/a.bscn", dir_a);
    snprintf(scene_b, sizeof(scene_b), "%s/b.bscn", dir_b);
    snprintf(side_a, sizeof(side_a), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, scene_a);
    snprintf(side_b, sizeof(side_b), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, scene_b);
    save_fixture_scene(scene_a, 1u);
    save_fixture_scene(scene_b, 2u);
    doc = break_editor_shell_doc(shell);
    hr = break_editor_hot_reload_create(shell);
    ASSERT_NOT_NULL(hr);
    break_editor_shell_set_hot_reload(shell, hr);

    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir_a));
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    emit_click(list_row_by_text(list, "a.bscn"));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), scene_a);

    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir_b));
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    emit_click(list_row_by_text(list, "b.bscn"));
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), scene_b);
    ASSERT_TRUE(break_editor_hot_reload_stats(hr, &st));
    ASSERT_TRUE(st.watching);

    /* the previous scene is no longer watched */
    hr_external_scene(scene_a, 6u);
    hr_settle(shell, 60);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 2u);

    /* the new one is */
    hr_external_scene(scene_b, 4u);
    HR_WAIT(shell, break_editor_doc_entity_count(doc) == 4u);
    ASSERT_EQ(break_editor_doc_entity_count(doc), 4u);

    break_editor_shell_set_hot_reload(shell, NULL);
    break_editor_hot_reload_destroy(hr);
    break_editor_shell_destroy(shell);
    remove(scene_a);
    remove(side_a);
    remove(scene_b);
    remove(side_b);
    TEST_RMDIR(dir_a);
    TEST_RMDIR(dir_b);
}

static u64 g_assets_clock_us;
static u64 assets_clock(void *user) {
    (void)user;
    return g_assets_clock_us;
}

TEST(assets_panel_live_refresh_shows_external_create_and_delete)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorDoc *doc;
    char dir[512], f_a[600], f_b[600];
    my_widget_t *list;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_live");
    TEST_MKDIR(dir);
    snprintf(f_a, sizeof(f_a), "%s/a.txt", dir);
    snprintf(f_b, sizeof(f_b), "%s/b.txt", dir);
    hr_write_text(f_a, "a");
    doc = break_editor_shell_doc(shell);
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_doc_is_dirty(doc));

    g_assets_clock_us = 1000000u;
    break_editor_shell_set_assets_clock_for_test(shell, assets_clock, NULL);
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 2u); /* ".." + a.txt */

    hr_write_text(f_b, "b");
    /* within the throttle interval nothing is re-listed */
    break_editor_shell_tick(shell);
    g_assets_clock_us += 500000u;
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 2u);

    g_assets_clock_us += 600000u; /* 1.1 s since the root was set */
    break_editor_shell_tick(shell);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 3u);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    ASSERT_NOT_NULL(list_row_by_text(list, "b.txt"));

    remove(f_a);
    g_assets_clock_us += 1100000u;
    break_editor_shell_tick(shell);
    shell_paint(shell);
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 2u);

    /* a directory-only change never touches the document */
    ASSERT_EQ(break_editor_doc_entity_count(doc), 1u);
    ASSERT_TRUE(break_editor_doc_is_dirty(doc));

    break_editor_shell_destroy(shell);
    remove(f_b);
    TEST_RMDIR(dir);
}

TEST(assets_panel_live_refresh_survives_vanished_directory)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    char dir[512], sub[600], keep[600];
    my_widget_t *list;
    ASSERT_NOT_NULL(shell);
    test_tmp(dir, sizeof(dir), "editor_shell_assets_gone");
    TEST_MKDIR(dir);
    snprintf(sub, sizeof(sub), "%s/sub", dir);
    snprintf(keep, sizeof(keep), "%s/keep.txt", dir);
    TEST_MKDIR(sub);
    hr_write_text(keep, "k");

    g_assets_clock_us = 5000000u;
    break_editor_shell_set_assets_clock_for_test(shell, assets_clock, NULL);
    ASSERT_TRUE(break_editor_shell_set_assets_root(shell, dir));
    shell_paint(shell);
    list = find(shell, "editor-assets-list");
    ASSERT_NOT_NULL(list);
    emit_click(list_row_by_text(list, "sub/"));
    ASSERT_TRUE(strstr(break_editor_shell_assets_path_text(shell), "/sub") !=
                NULL);

    break_editor_shell_tick(shell); /* the first tick only starts the interval */
    TEST_RMDIR(sub);
    g_assets_clock_us += 1100000u;
    break_editor_shell_tick(shell);
    shell_paint(shell);
    ASSERT_STR_EQ(break_editor_shell_assets_path_text(shell), "assets: /");
    ASSERT_EQ(break_editor_shell_assets_row_count(shell), 2u);

    break_editor_shell_destroy(shell);
    remove(keep);
    TEST_RMDIR(dir);
}

TEST(hot_reload_overlong_scene_path_disables_watch_without_truncating)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    BreakEditorHotReload *hr;
    BreakEditorHotReloadStats st;
    char path[400];
    usize used;
    ASSERT_NOT_NULL(shell);
    hr = break_editor_hot_reload_create(shell);
    ASSERT_NOT_NULL(hr);
    break_editor_shell_set_hot_reload(shell, hr);

    used = (usize)snprintf(path, sizeof(path), "/tmp/");
    memset(path + used, 'a', 300u);
    path[used + 300u] = '\0';
    strcat(path, ".bscn");
    /* the save target is still accepted (it has its own, larger bound) */
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, path));
    ASSERT_STR_EQ(break_editor_shell_scene_path(shell), path);
    ASSERT_TRUE(break_editor_hot_reload_stats(hr, &st));
    ASSERT_FALSE(st.watching);
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell),
                       "hot reload disabled") != NULL);

    break_editor_shell_set_hot_reload(shell, NULL);
    break_editor_hot_reload_destroy(hr);
    break_editor_shell_destroy(shell);
}

TEST(hot_reload_teardown_in_either_order_is_safe)
{
    char dir[512];
    char scene[600];
    char sidecar[700];
    BreakEditorShell *shell;
    BreakEditorHotReload *hr;
    test_tmp(dir, sizeof(dir), "editor_hr_teardown");
    TEST_MKDIR(dir);
    snprintf(scene, sizeof(scene), "%s/scene.bscn", dir);
    snprintf(sidecar, sizeof(sidecar), "%s" BREAK_EDITOR_SIDECAR_SUFFIX, scene);

    /* host destroys the hot-reload object while it is still attached */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    hr = break_editor_hot_reload_create(shell);
    ASSERT_NOT_NULL(hr);
    break_editor_shell_set_hot_reload(shell, hr);
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, scene));
    break_editor_hot_reload_destroy(hr);
    ASSERT_TRUE(break_editor_shell_hot_reload(shell) == NULL);
    break_editor_shell_tick(shell);
    break_editor_shell_destroy(shell);

    /* host destroys the shell first, then the orphaned hot-reload object */
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    hr = break_editor_hot_reload_create(shell);
    ASSERT_NOT_NULL(hr);
    break_editor_shell_set_hot_reload(shell, hr);
    ASSERT_TRUE(break_editor_shell_set_scene_path(shell, scene));
    break_editor_shell_destroy(shell);
    break_editor_hot_reload_tick(hr);
    break_editor_hot_reload_destroy(hr);

    remove(scene);
    remove(sidecar);
    TEST_RMDIR(dir);
}

/* When a reload_deps object is attached to the hot-reload host, a successful
 * external scene reload forwards committed_path so dependent assets are
 * queued for rebuild. The deps object re-registers paths whenever the scene
 * changes. */
TEST(hot_reload_with_deps_queues_dependents_after_scene_commit)
{
    /* Use a custom asset graph: kChild depends on kRoot.
     * kRoot is registered for the scene's absolute path (committed_path is
     * called with hr->scene_path which is absolute).
     * kChild is registered with the VFS-relative name "scene.bscn" (pump
     * issues the reload via hr->reload whose VFS is mounted on the scene dir).
     * After the hot reload commits, committed_path(scene_path) finds kRoot
     * → queues kChild.  Pump then issues a reload for kChild; since the
     * scene content hasn't changed, hr_commit returns FAILED (skipped_same)
     * and deps.failed becomes 1. */
    HrFixture fx;
    BreakEditorHotReloadStats st;
    BreakRuntimeReloadDepsStats dep_st;
    BreakRuntimeReloadDeps *deps;
    BreakAssetGraph *graph;
    BreakAssetGraphConfig gc;
    static const BreakAssetId kRoot = 42u;
    static const BreakAssetId kChild = 43u;
    static const BreakAssetId kRoot_as_dep[1] = {42u}; /* kChild depends on kRoot */

    hr_open(&fx, "editor_hr_deps", 1u);

    memset(&gc, 0, sizeof(gc));
    gc.capacity = 4u;
    gc.max_edges = 4u;
    ASSERT_EQ(break_asset_graph_create(&gc, &graph), BREAK_ASSET_GRAPH_OK);
    ASSERT_EQ(break_asset_graph_add(graph, kRoot, NULL, 0u), BREAK_ASSET_GRAPH_OK);
    ASSERT_EQ(break_asset_graph_add(graph, kChild, kRoot_as_dep, 1u), BREAK_ASSET_GRAPH_OK);

    deps = break_editor_hot_reload_attach_reload_deps(fx.hr, graph, 32u);
    ASSERT_NOT_NULL(deps);
    /* kRoot uses the absolute path so committed_path(hr->scene_path) finds it */
    ASSERT_EQ(break_runtime_reload_deps_set_path(deps, kRoot, fx.scene), BREAK_RUNTIME_OK);
    /* kChild uses the VFS-relative name so pump can reload it */
    ASSERT_EQ(break_runtime_reload_deps_set_path(deps, kChild, "scene.bscn"), BREAK_RUNTIME_OK);

    hr_external_scene(fx.scene, 3u);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 3u);
    st = hr_stats(&fx);
    ASSERT_EQ(st.reloads, 1u);

    /* committed_path was forwarded: kRoot matched → kChild queued.
     * chains == 1 kills mutants 0 (committed_path not called) and 3
     * (hr->reload_deps not assigned, so hr_commit never sees it). */
    ASSERT_EQ(break_runtime_reload_deps_stats(deps, &dep_st), BREAK_RUNTIME_OK);
    ASSERT_EQ(dep_st.chains, 1u);

    /* Pump runs every tick.  After kChild's reload finishes (same content →
     * FAILED_KEEP_OLD), queued drops to 0.  queued == 0 kills mutant 1
     * (pump not called). */
    hr_settle(fx.shell, 100);
    ASSERT_EQ(break_runtime_reload_deps_stats(deps, &dep_st), BREAK_RUNTIME_OK);
    ASSERT_EQ(dep_st.queued, 0u);
    ASSERT_FALSE(dep_st.in_flight);

    /* NULL inputs are rejected */
    ASSERT_TRUE(break_editor_hot_reload_attach_reload_deps(NULL, graph, 32u) == NULL);
    ASSERT_TRUE(break_editor_hot_reload_attach_reload_deps(fx.hr, NULL, 32u) == NULL);

    /* Switching the watched scene calls hr_stop, which must destroy and
     * detach the deps (it borrows the coordinator hr_stop tears down). The
     * test-only getter confirms the pointer is cleared, killing the mutant
     * that skips the destroy. */
    ASSERT_TRUE(break_editor_hot_reload_reload_deps_for_test(fx.hr) == deps);
    ASSERT_TRUE(break_editor_hot_reload_set_scene(fx.hr, NULL));
    ASSERT_TRUE(break_editor_hot_reload_reload_deps_for_test(fx.hr) == NULL);

    break_asset_graph_destroy(graph);
    hr_close(&fx);
}

/* The shell rebuilds its scene dependency graph on every scene reload. A
 * reload_deps attached to the shell's graph must follow it, not keep reading
 * the freed one (checked under ASan): after a hot reload the attached deps
 * looks the scene up in the new graph. */
TEST(hot_reload_deps_follow_the_rebuilt_scene_graph)
{
    HrFixture fx;
    BreakRuntimeReloadDepsStats dep_st;
    BreakRuntimeReloadDeps *deps;
    const BreakEditorSceneDeps *scene_deps;

    hr_open(&fx, "editor_hr_deps_rebuilt", 1u);
    scene_deps = break_editor_shell_scene_deps(fx.shell);
    ASSERT_NOT_NULL(scene_deps->graph);
    deps = break_editor_hot_reload_attach_reload_deps(fx.hr, scene_deps->graph, 32u);
    ASSERT_NOT_NULL(deps);
    ASSERT_EQ(break_runtime_reload_deps_set_path(deps, scene_deps->scene_id, fx.scene),
              BREAK_RUNTIME_OK);

    hr_external_scene(fx.scene, 3u);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 3u);
    ASSERT_EQ(hr_stats(&fx).reloads, 1u);
    scene_deps = break_editor_shell_scene_deps(fx.shell);
    /* the graph was freed and rebuilt (the allocator may reuse its address,
     * so only ASan tells a stale read apart); the deps reads the shell's current graph: the scene is declared there */
    ASSERT_EQ(break_runtime_reload_deps_committed(deps, scene_deps->scene_id), BREAK_RUNTIME_OK);
    hr_settle(fx.shell, 20);
    ASSERT_EQ(break_runtime_reload_deps_stats(deps, &dep_st), BREAK_RUNTIME_OK);
    ASSERT_EQ(dep_st.queued, 0u);
    ASSERT_TRUE(break_editor_hot_reload_reload_deps_for_test(fx.hr) == deps);

    /* destroying the shell frees its graph: the attached deps goes with it,
     * while the hot-reload object (destroyed later by its host) survives */
    break_editor_shell_destroy(fx.shell);
    ASSERT_TRUE(break_editor_hot_reload_reload_deps_for_test(fx.hr) == NULL);
    break_editor_hot_reload_tick(fx.hr);
    break_editor_hot_reload_destroy(fx.hr);
    remove(fx.scene);
    remove(fx.sidecar);
    TEST_RMDIR(fx.dir);
}

/* A rebuild that leaves the shell without a graph (the manifest builder
 * rejected the new chunk) gives an attached reload_deps nothing to follow:
 * it is dropped rather than left reading the freed graph. A rebuild of
 * some other graph leaves it alone. */
TEST(hot_reload_deps_are_dropped_when_the_scene_graph_goes_away)
{
    HrFixture fx;
    BreakRuntimeReloadDeps *deps;
    const BreakEditorSceneDeps *scene_deps;
    BreakAssetGraph *other = NULL;
    BreakAssetGraphConfig gc;

    hr_open(&fx, "editor_hr_deps_gone", 1u);
    scene_deps = break_editor_shell_scene_deps(fx.shell);
    ASSERT_NOT_NULL(scene_deps->graph);
    deps = break_editor_hot_reload_attach_reload_deps(fx.hr, scene_deps->graph, 32u);
    ASSERT_NOT_NULL(deps);
    memset(&gc, 0, sizeof(gc));
    gc.capacity = 2u;
    gc.max_edges = 2u;
    ASSERT_EQ(break_asset_graph_create(&gc, &other), BREAK_ASSET_GRAPH_OK);
    editor_hot_reload_scene_graph_rebuilt(fx.hr, other, NULL);
    ASSERT_TRUE(break_editor_hot_reload_reload_deps_for_test(fx.hr) == deps);
    editor_hot_reload_scene_graph_rebuilt(fx.hr, scene_deps->graph, NULL);
    ASSERT_TRUE(break_editor_hot_reload_reload_deps_for_test(fx.hr) == NULL);
    break_asset_graph_destroy(other);
    hr_close(&fx);
}

/* A dependent reload of another file in the scene directory goes through the
 * same coordinator, so it reaches the same commit hook. Only the watched
 * scene may replace the document: another file is never loaded into it, and
 * the dependent ends as failed (old version kept). */
TEST(hot_reload_dependent_of_another_file_never_replaces_the_document)
{
    HrFixture fx;
    BreakRuntimeReloadDepsStats dep_st;
    BreakRuntimeReloadDeps *deps;
    BreakAssetGraph *graph;
    BreakAssetGraphConfig gc;
    char other[700];
    static const BreakAssetId kRoot = 42u;
    static const BreakAssetId kChild = 43u;
    static const BreakAssetId kRoot_as_dep[1] = {42u};

    hr_open(&fx, "editor_hr_deps_other", 1u);
    snprintf(other, sizeof(other), "%s/other.bscn", fx.dir);
    save_fixture_scene(other, 5u);

    memset(&gc, 0, sizeof(gc));
    gc.capacity = 4u;
    gc.max_edges = 4u;
    ASSERT_EQ(break_asset_graph_create(&gc, &graph), BREAK_ASSET_GRAPH_OK);
    ASSERT_EQ(break_asset_graph_add(graph, kRoot, NULL, 0u), BREAK_ASSET_GRAPH_OK);
    ASSERT_EQ(break_asset_graph_add(graph, kChild, kRoot_as_dep, 1u), BREAK_ASSET_GRAPH_OK);
    deps = break_editor_hot_reload_attach_reload_deps(fx.hr, graph, 32u);
    ASSERT_NOT_NULL(deps);
    ASSERT_EQ(break_runtime_reload_deps_set_path(deps, kRoot, fx.scene), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_reload_deps_set_path(deps, kChild, "other.bscn"), BREAK_RUNTIME_OK);

    hr_external_scene(fx.scene, 3u);
    HR_WAIT(fx.shell, break_editor_doc_entity_count(fx.doc) == 3u);
    ASSERT_EQ(break_runtime_reload_deps_stats(deps, &dep_st), BREAK_RUNTIME_OK);
    ASSERT_EQ(dep_st.chains, 1u);
    hr_settle(fx.shell, 100);
    ASSERT_EQ(break_runtime_reload_deps_stats(deps, &dep_st), BREAK_RUNTIME_OK);
    ASSERT_EQ(dep_st.requested, 1u);
    ASSERT_EQ(dep_st.queued, 0u);
    ASSERT_FALSE(dep_st.in_flight);
    ASSERT_EQ(dep_st.rebuilt, 0u);
    ASSERT_EQ(dep_st.failed, 1u);
    /* still the watched scene's content, not other.bscn's five entities */
    ASSERT_EQ(break_editor_doc_entity_count(fx.doc), 3u);
    ASSERT_EQ(hr_stats(&fx).reloads, 1u);

    ASSERT_TRUE(break_editor_hot_reload_set_scene(fx.hr, NULL));
    break_asset_graph_destroy(graph);
    remove(other);
    hr_close(&fx);
}

/* ---------------- i18n ---------------- */

static const char *label_text(BreakEditorShell *shell, const char *name) {
    my_widget_t *w = find(shell, name);
    return w != NULL ? ((const my_label_t *)w)->text : NULL;
}

static const char *button_text(BreakEditorShell *shell, const char *name) {
    my_widget_t *w = find(shell, name);
    return w != NULL ? ((const my_button_t *)w)->text : NULL;
}

/* a shell created while zh-CN is current shows Chinese chrome */
TEST(i18n_shell_created_in_chinese_shows_chinese_text)
{
    BreakEditorShell *shell;
    ASSERT_TRUE(break_editor_i18n_set_lang(BREAK_EDITOR_LANG_ZH_CN));
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "工具：选择");
    ASSERT_STR_EQ(button_text(shell, "editor-add-button"), "添加");
    ASSERT_STR_EQ(button_text(shell, "editor-remove-button"), "删除");
    ASSERT_STR_EQ(label_text(shell, "editor-outliner-label"), "大纲");
    ASSERT_STR_EQ(label_text(shell, "editor-profiler-label"),
                  "性能分析（前 16 项，4 Hz）");
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "编辑器已就绪\n");
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "实体=") != NULL);
    break_editor_shell_destroy(shell);
    ASSERT_TRUE(break_editor_i18n_set_lang(BREAK_EDITOR_LANG_EN_US));
}

/* runtime switch through the palette: chrome follows immediately, earlier
 * console lines keep their language */
TEST(i18n_palette_switches_language_at_runtime)
{
    BreakEditorShell *shell;
    ASSERT_TRUE(break_editor_i18n_set_lang(BREAK_EDITOR_LANG_EN_US));
    shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'e', 0u));
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Rotate");

    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "Language"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 2u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "Chinese"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));

    ASSERT_EQ(break_editor_i18n_lang(), BREAK_EDITOR_LANG_ZH_CN);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "工具：旋转");
    ASSERT_STR_EQ(button_text(shell, "editor-add-button"), "添加");
    ASSERT_STR_EQ(label_text(shell, "editor-outliner-label"), "大纲");
    ASSERT_STR_EQ(label_text(shell, "editor-render-label"), "渲染（4 Hz）");
    ASSERT_STR_EQ(label_text(shell, "editor-network-label"), "网络（4 Hz）");
    ASSERT_STR_EQ(label_text(shell, "editor-lua-label"), "Lua 控制台");
    ASSERT_STR_EQ(label_text(shell, "editor-console-label"), "控制台");
    ASSERT_TRUE(strncmp(label_text(shell, "editor-assets-path"), "资源：", 9u) == 0);
    ASSERT_TRUE(strstr(break_editor_shell_status_text(shell), "实体=") != NULL);
    /* the line announcing the switch is already in the new language; the
     * ready line written earlier stays English */
    ASSERT_STR_EQ(last_console_line(break_editor_shell_console_text(shell)),
                  "语言：中文\n");
    ASSERT_TRUE(strstr(break_editor_shell_console_text(shell),
                       "editor shell ready") != NULL);

    /* palette now lists and filters Chinese command names */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'p', MY_KEYMOD_CTRL));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 21u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "保存"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_palette_set_filter(shell, "English"));
    ASSERT_EQ(break_editor_shell_palette_count(shell), 1u);
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, MY_KEY_RETURN, 0u));
    ASSERT_EQ(break_editor_i18n_lang(), BREAK_EDITOR_LANG_EN_US);
    ASSERT_STR_EQ(break_editor_shell_tool_text(shell), "Tool: Rotate");
    ASSERT_STR_EQ(button_text(shell, "editor-remove-button"), "Remove");
    ASSERT_STR_EQ(label_text(shell, "editor-outliner-label"), "Outliner");
    break_editor_shell_destroy(shell);
}

TEST(i18n_set_language_api_is_bounded)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_FALSE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_COUNT));
    ASSERT_EQ(break_editor_i18n_lang(), BREAK_EDITOR_LANG_EN_US);
    ASSERT_FALSE(break_editor_shell_set_language(NULL, BREAK_EDITOR_LANG_ZH_CN));
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    /* the inspector is rebuilt in the new language on selection change */
    emit_click(find(shell, "editor-add-button"));
    ASSERT_TRUE(break_editor_shell_select_index(shell, 0u));
    ASSERT_STR_EQ(label_text(shell, "editor-inspector-name-label"), "名称");
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));
    ASSERT_STR_EQ(label_text(shell, "editor-inspector-name-label"), "Name");
    break_editor_shell_destroy(shell);
}

/* ---------------- asset-browser image preview + texture hot reload ------- */

typedef struct {
    char root[512];
    char a[700];
    char b[700];
    BreakEditorImagePreview *preview;
    char log[8][160];
    u32 log_count;
} ImagePreviewFixture;

static void img_mem_write(void *context, void *data, int size) {
    FILE *f = (FILE *)context;
    if (size > 0) {
        (void)fwrite(data, 1u, (size_t)size, f);
    }
}

/* Writes a w x h PNG whose pixels are all (shade, 0, 0, 255). */
static void img_write_png(const char *path, int w, int h, u8 shade) {
    static u8 px[64 * 64 * 4];
    FILE *f;
    int i;
    ASSERT_TRUE(w > 0 && h > 0 && w <= 64 && h <= 64);
    for (i = 0; i < w * h; i++) {
        px[i * 4 + 0] = shade;
        px[i * 4 + 1] = 0u;
        px[i * 4 + 2] = 0u;
        px[i * 4 + 3] = 255u;
    }
    f = fopen(path, "wb");
    ASSERT_NOT_NULL(f);
    ASSERT_TRUE(stbi_write_png_to_func(img_mem_write, f, w, h, 4, px, w * 4) != 0);
    fclose(f);
    hr_bump_mtime(path);
}

static void img_log(void *user, const char *line) {
    ImagePreviewFixture *fx = (ImagePreviewFixture *)user;
    if (fx->log_count < 8u) {
        snprintf(fx->log[fx->log_count], sizeof(fx->log[0]), "%s", line);
    }
    fx->log_count++;
}

static void img_fixture_open(ImagePreviewFixture *fx, const char *name) {
    memset(fx, 0, sizeof(*fx));
    test_tmp(fx->root, sizeof(fx->root), name);
    ASSERT_EQ(TEST_MKDIR(fx->root), 0);
    snprintf(fx->a, sizeof(fx->a), "%s/a.png", fx->root);
    snprintf(fx->b, sizeof(fx->b), "%s/b.png", fx->root);
    fx->preview = break_editor_image_preview_create();
    ASSERT_NOT_NULL(fx->preview);
    break_editor_image_preview_set_logger(fx->preview, img_log, fx);
}

static void img_fixture_close(ImagePreviewFixture *fx) {
    if (fx->preview != NULL) {
        break_editor_image_preview_set_shutdown_timeout_for_test(fx->preview,
                                                                 2000u);
        break_editor_image_preview_destroy(fx->preview);
        fx->preview = NULL;
    }
    remove(fx->a);
    remove(fx->b);
    TEST_RMDIR(fx->root);
}

static BreakEditorImagePreviewStats img_stats(const ImagePreviewFixture *fx) {
    BreakEditorImagePreviewStats s;
    memset(&s, 0, sizeof(s));
    (void)break_editor_image_preview_stats(fx->preview, &s);
    return s;
}

#define IMG_WAIT(fx_, cond_)                                                 \
    do {                                                                     \
        int img_i_;                                                          \
        for (img_i_ = 0; img_i_ < 3000 && !(cond_); img_i_++) {              \
            break_editor_image_preview_tick((fx_)->preview);                 \
            time_sleep_us(2000u);                                            \
        }                                                                    \
    } while (0)

static RHIDevice *img_fake_device(void) {
    /* the fake RHI ignores the device pointer; any non-NULL value selects
     * the "has a device" path */
    return (RHIDevice *)(uintptr_t)0x1;
}

static void image_preview_load_reload_body(ImagePreviewFixture *fx) {
    BreakEditorImagePreviewStats s;
    EditorRhiFakeStats fake;
    RHITexture first;
    img_fixture_open(fx, "editor_image_preview_reload");
    break_editor_image_preview_set_device(fx->preview, img_fake_device());
    img_write_png(fx->a, 8, 4, 100u);
    ASSERT_TRUE(break_editor_image_preview_set_path(fx->preview, fx->a));
    ASSERT_TRUE(strcmp(break_editor_image_preview_path(fx->preview), fx->a) == 0);
    IMG_WAIT(fx, img_stats(fx).reloads == 1u);
    s = img_stats(fx);
    ASSERT_EQ(s.reloads, 1u);
    ASSERT_TRUE(s.has_image);
    ASSERT_EQ(s.width, 8u);
    ASSERT_EQ(s.height, 4u);
    ASSERT_TRUE(s.watching);
    ASSERT_EQ(s.last_result, BREAK_EDITOR_IMAGE_PREVIEW_APPLIED);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 1u);
    ASSERT_EQ(fake.last_texture_w, 8u);
    /* 8x4 -> 4x2 -> 2x1 -> 1x1: full chain, levels 1..3 uploaded */
    ASSERT_EQ(fake.last_texture_mips, 4u);
    ASSERT_EQ(fake.mip_uploads, 3u);
    ASSERT_EQ(fake.mip_upload_rejects, 0u);
    first = break_editor_image_preview_texture(fx->preview);
    ASSERT_TRUE(editor_rhi_fake_texture_live(first));

    /* external rewrite with a new size: watcher-driven reload */
    img_write_png(fx->a, 16, 2, 200u);
    IMG_WAIT(fx, img_stats(fx).reloads == 2u);
    s = img_stats(fx);
    ASSERT_EQ(s.reloads, 2u);
    ASSERT_EQ(s.width, 16u);
    ASSERT_EQ(s.height, 2u);
    ASSERT_TRUE(s.events >= 1u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 2u);
    ASSERT_EQ(fake.texture_destroys, 1u);
    ASSERT_EQ(fake.live_textures, 1u);
    ASSERT_FALSE(editor_rhi_fake_texture_live(first));
    ASSERT_TRUE(fx->log_count >= 2u);
}

TEST(image_preview_loads_and_hot_reloads_texture)
{
    ImagePreviewFixture fx;
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    image_preview_load_reload_body(&fx);
    img_fixture_close(&fx);
    {
        EditorRhiFakeStats fake;
        editor_rhi_fake_stats(&fake);
        ASSERT_EQ(fake.live_textures, 0u); /* destroy released it */
    }
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

static void image_preview_failure_keeps_old_body(ImagePreviewFixture *fx) {
    BreakEditorImagePreviewStats s;
    EditorRhiFakeStats fake;
    RHITexture kept;
    img_fixture_open(fx, "editor_image_preview_keep_old");
    break_editor_image_preview_set_device(fx->preview, img_fake_device());
    img_write_png(fx->a, 4, 4, 50u);
    ASSERT_TRUE(break_editor_image_preview_set_path(fx->preview, fx->a));
    IMG_WAIT(fx, img_stats(fx).reloads == 1u);
    kept = break_editor_image_preview_texture(fx->preview);
    ASSERT_TRUE(editor_rhi_fake_texture_live(kept));

    /* garbage: probe fails on the worker */
    hr_write_text(fx->a, "not an image at all");
    hr_bump_mtime(fx->a);
    IMG_WAIT(fx, img_stats(fx).failed == 1u && !img_stats(fx).busy);
    s = img_stats(fx);
    ASSERT_EQ(s.failed, 1u);
    ASSERT_EQ(s.reloads, 1u);
    ASSERT_EQ(s.width, 4u);
    ASSERT_EQ(s.last_result, BREAK_EDITOR_IMAGE_PREVIEW_FAILED_KEEP_OLD);
    ASSERT_TRUE(rhi_handle_valid(break_editor_image_preview_texture(fx->preview)));
    ASSERT_TRUE(editor_rhi_fake_texture_live(kept));

    /* a valid image whose GPU create fails also keeps the old texture */
    editor_rhi_fake_fail_texture_creates(1u);
    img_write_png(fx->a, 6, 6, 90u);
    IMG_WAIT(fx, img_stats(fx).failed == 2u && !img_stats(fx).busy);
    s = img_stats(fx);
    ASSERT_EQ(s.failed, 2u);
    ASSERT_EQ(s.width, 4u);
    ASSERT_TRUE(editor_rhi_fake_texture_live(kept));
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_destroys, 0u);

    /* recovery */
    ASSERT_TRUE(break_editor_image_preview_request(fx->preview));
    IMG_WAIT(fx, img_stats(fx).reloads == 2u);
    ASSERT_EQ(img_stats(fx).width, 6u);
    ASSERT_FALSE(editor_rhi_fake_texture_live(kept));
}

TEST(image_preview_failed_reload_keeps_current_texture)
{
    ImagePreviewFixture fx;
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    image_preview_failure_keeps_old_body(&fx);
    img_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

static void image_preview_switch_body(ImagePreviewFixture *fx) {
    BreakEditorImagePreviewStats s;
    EditorRhiFakeStats fake;
    u64 popped;
    img_fixture_open(fx, "editor_image_preview_switch");
    break_editor_image_preview_set_device(fx->preview, img_fake_device());
    img_write_png(fx->a, 3, 3, 10u);
    img_write_png(fx->b, 5, 7, 20u);
    /* hold the worker on a's request, then switch to b: a's late result
     * must not become the preview */
    popped = atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                  memory_order_acquire);
    break_runtime_test_reload_set_gates(0u, 1u);
    ASSERT_TRUE(break_editor_image_preview_set_path(fx->preview, fx->a));
    IMG_WAIT(fx, atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                      memory_order_acquire) > popped);
    ASSERT_TRUE(img_stats(fx).busy);
    ASSERT_TRUE(break_editor_image_preview_set_path(fx->preview, fx->b));
    break_runtime_test_reload_set_gates(0u, 0u);
    IMG_WAIT(fx, img_stats(fx).reloads == 1u && !img_stats(fx).busy);
    s = img_stats(fx);
    ASSERT_EQ(s.reloads, 1u);
    ASSERT_EQ(s.width, 5u);
    ASSERT_EQ(s.height, 7u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 1u);
    ASSERT_EQ(fake.last_texture_w, 5u);
    ASSERT_TRUE(strcmp(break_editor_image_preview_path(fx->preview), fx->b) == 0);

    /* only b is watched now: editing a does nothing */
    img_write_png(fx->a, 9, 9, 30u);
    {
        int i;
        for (i = 0; i < 300; i++) {
            break_editor_image_preview_tick(fx->preview);
            time_sleep_us(2000u);
        }
    }
    ASSERT_EQ(img_stats(fx).reloads, 1u);
    ASSERT_EQ(img_stats(fx).width, 5u);
}

TEST(image_preview_switching_files_drops_the_old_request)
{
    ImagePreviewFixture fx;
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    image_preview_switch_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    img_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

static void image_preview_headless_and_bounds_body(ImagePreviewFixture *fx) {
    BreakEditorImagePreviewStats s;
    EditorRhiFakeStats fake;
    char long_path[BREAK_EDITOR_IMAGE_PREVIEW_PATH_CAPACITY + 16u];
    img_fixture_open(fx, "editor_image_preview_headless");
    s = img_stats(fx);
    ASSERT_FALSE(s.has_image);
    ASSERT_EQ(s.last_result, BREAK_EDITOR_IMAGE_PREVIEW_EMPTY);
    ASSERT_FALSE(break_editor_image_preview_request(fx->preview));
    ASSERT_FALSE(break_editor_image_preview_set_path(fx->preview, NULL));
    ASSERT_FALSE(break_editor_image_preview_set_path(fx->preview, ""));
    ASSERT_FALSE(break_editor_image_preview_set_path(fx->preview, "noslash.png"));
    memset(long_path, 'x', sizeof(long_path) - 1u);
    long_path[0] = '/';
    long_path[sizeof(long_path) - 1u] = '\0';
    ASSERT_FALSE(break_editor_image_preview_set_path(fx->preview, long_path));
    ASSERT_TRUE(break_editor_image_preview_path(fx->preview)[0] == '\0');

    /* no device: decodes and reports, creates no texture */
    img_write_png(fx->a, 2, 3, 70u);
    ASSERT_TRUE(break_editor_image_preview_set_path(fx->preview, fx->a));
    IMG_WAIT(fx, img_stats(fx).reloads == 1u);
    s = img_stats(fx);
    ASSERT_TRUE(s.has_image);
    ASSERT_EQ(s.width, 2u);
    ASSERT_EQ(s.height, 3u);
    ASSERT_FALSE(rhi_handle_valid(break_editor_image_preview_texture(fx->preview)));
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 0u);

    /* attaching a device uploads the current image once */
    break_editor_image_preview_set_device(fx->preview, img_fake_device());
    break_editor_image_preview_tick(fx->preview);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 1u);
    ASSERT_TRUE(rhi_handle_valid(break_editor_image_preview_texture(fx->preview)));
    /* detaching destroys it */
    break_editor_image_preview_set_device(fx->preview, NULL);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 0u);
    ASSERT_TRUE(img_stats(fx).has_image);

    /* bounded shutdown with a held worker: false, then retry succeeds */
    break_runtime_test_reload_set_gates(0u, 1u);
    ASSERT_TRUE(break_editor_image_preview_request(fx->preview));
    {
        u64 popped = atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                          memory_order_acquire);
        IMG_WAIT(fx, atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                          memory_order_acquire) > popped);
    }
    break_editor_image_preview_set_shutdown_timeout_for_test(fx->preview, 50u);
    ASSERT_FALSE(break_editor_image_preview_shutdown(fx->preview));
    ASSERT_EQ(img_stats(fx).last_result, BREAK_EDITOR_IMAGE_PREVIEW_UNAVAILABLE);
    ASSERT_FALSE(break_editor_image_preview_set_path(fx->preview, fx->b));
    break_runtime_test_reload_set_gates(0u, 0u);
    break_editor_image_preview_set_shutdown_timeout_for_test(fx->preview, 2000u);
    ASSERT_TRUE(break_editor_image_preview_shutdown(fx->preview));
}

TEST(image_preview_headless_device_switch_and_bounded_shutdown)
{
    ImagePreviewFixture fx;
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    image_preview_headless_and_bounds_body(&fx);
    break_runtime_test_reload_set_gates(0u, 0u);
    img_fixture_close(&fx);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}


/* ---------------- scene textures: owner of up to 8 hot-reloading images ---- */

typedef struct {
    char root[512];
    char scene[700];
    BreakEditorSceneTextures *st;
    BreakEditorDoc *doc;
} SceneTexFixture;

/* Saves a scene whose RESOURCES chunk names `n` textures (uris tex0.png ...)
 * and returns the loaded doc. Texture i is the albedo of material i. */
static BreakEditorDoc *scenetex_make_doc(const char *scene_path, const char *const *uris,
                                         u32 n)
{
    World *w = world_create();
    Scene sc;
    SerializeOptions opts;
    BreakEditorDoc *doc;
    bool ok;
    if (w == NULL) return NULL;
    memset(&sc, 0, sizeof(sc));
    sc.material_count = n;
    sc.materials = (Material *)calloc(n ? n : 1u, sizeof(Material));
    sc.texture_source_count = n;
    sc.texture_sources = (SceneTextureSource *)calloc(n ? n : 1u, sizeof(SceneTextureSource));
    if (sc.materials == NULL || sc.texture_sources == NULL) return NULL;
    for (u32 i = 0; i < n; i++) {
        sc.texture_sources[i].handle_index = 10u + i;
        snprintf(sc.texture_sources[i].uri, sizeof(sc.texture_sources[i].uri), "%s", uris[i]);
        sc.materials[i].albedo.index = 10u + i;
        sc.materials[i].albedo.generation = 1u;
        for (int k = 0; k < 4; k++) sc.materials[i].base_color[k] = 1.0f;
        sc.materials[i].metallic_factor = sc.materials[i].roughness_factor = 1.0f;
        sc.materials[i].occlusion_strength = 1.0f;
        sc.materials[i].alpha_cutoff = 0.5f;
    }
    memset(&opts, 0, sizeof(opts));
    opts.include_resources = true;
    ok = scene_save_binary(w, &sc, scene_path, &opts);
    free(sc.materials);
    free(sc.texture_sources);
    world_destroy(w);
    if (!ok) return NULL;
    doc = break_editor_doc_create();
    if (doc != NULL && !break_editor_doc_load(doc, scene_path)) {
        break_editor_doc_destroy(doc);
        return NULL;
    }
    return doc;
}

static void scenetex_open(SceneTexFixture *fx, const char *name)
{
    memset(fx, 0, sizeof(*fx));
    test_tmp(fx->root, sizeof(fx->root), name);
    ASSERT_EQ(TEST_MKDIR(fx->root), 0);
    snprintf(fx->scene, sizeof(fx->scene), "%s/level.bscn", fx->root);
    fx->st = break_editor_scene_textures_create();
    ASSERT_NOT_NULL(fx->st);
}

static void scenetex_close(SceneTexFixture *fx, const char *const *files, u32 nfiles)
{
    char p[800];
    if (fx->st != NULL) {
        break_editor_scene_textures_set_shutdown_timeout_for_test(fx->st, 2000u);
        break_editor_scene_textures_destroy(fx->st);
        fx->st = NULL;
    }
    if (fx->doc != NULL) {
        break_editor_doc_destroy(fx->doc);
        fx->doc = NULL;
    }
    for (u32 i = 0; i < nfiles; i++) {
        snprintf(p, sizeof(p), "%s/%s", fx->root, files[i]);
        remove(p);
    }
    remove(fx->scene);
    snprintf(p, sizeof(p), "%s.editor.json", fx->scene);
    remove(p);
    TEST_RMDIR(fx->root);
}

static BreakEditorSceneTextureInfo scenetex_info(const SceneTexFixture *fx, u32 i)
{
    BreakEditorSceneTextureInfo info;
    memset(&info, 0, sizeof(info));
    info.state = -1;
    (void)break_editor_scene_textures_info(fx->st, i, &info);
    return info;
}

#define SCENETEX_WAIT(fx_, cond_)                                            \
    do {                                                                     \
        int st_i_;                                                           \
        for (st_i_ = 0; st_i_ < 3000 && !(cond_); st_i_++) {                 \
            break_editor_scene_textures_tick((fx_)->st);                     \
            time_sleep_us(2000u);                                            \
        }                                                                    \
    } while (0)

/* True once the first n slots have each completed one load. */
static bool scenetex_all_loaded(const SceneTexFixture *fx, u32 n)
{
    for (u32 i = 0; i < n; i++) {
        if (scenetex_info(fx, i).reloads < 1u) return false;
    }
    return true;
}

static void scenetex_png(const SceneTexFixture *fx, const char *name, int w, int h, u8 shade)
{
    char p[800];
    snprintf(p, sizeof(p), "%s/%s", fx->root, name);
    img_write_png(p, w, h, shade);
}

TEST(scene_textures_load_list_and_hot_reload)
{
    SceneTexFixture fx;
    static const char *const uris[2] = {"tex0.png", "tex1.png"};
    EditorRhiFakeStats fake;
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    scenetex_open(&fx, "editor_scene_textures_reload");
    scenetex_png(&fx, "tex0.png", 4, 4, 40u);
    scenetex_png(&fx, "tex1.png", 8, 2, 90u);
    fx.doc = scenetex_make_doc(fx.scene, uris, 2u);
    ASSERT_NOT_NULL(fx.doc);
    break_editor_scene_textures_set_device(fx.st, img_fake_device());
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, fx.doc, fx.scene));
    ASSERT_EQ(break_editor_scene_textures_count(fx.st), 2u);
    SCENETEX_WAIT(&fx, scenetex_info(&fx, 0).reloads == 1u && scenetex_info(&fx, 1).reloads == 1u);

    {
        BreakEditorSceneTextureInfo a = scenetex_info(&fx, 0), b = scenetex_info(&fx, 1);
        ASSERT_STR_EQ(a.path, "tex0.png");
        ASSERT_STR_EQ(b.path, "tex1.png");
        ASSERT_EQ(a.state, BREAK_EDITOR_SCENE_TEXTURE_STATE_READY);
        ASSERT_EQ(b.state, BREAK_EDITOR_SCENE_TEXTURE_STATE_READY);
        ASSERT_EQ(a.width, 4u);
        ASSERT_EQ(b.width, 8u);
        ASSERT_EQ(b.height, 2u);
        ASSERT_EQ(a.used_by_materials, 1u);
        ASSERT_TRUE(rhi_handle_valid(break_editor_scene_textures_texture(fx.st, 0u)));
        ASSERT_TRUE(rhi_handle_valid(break_editor_scene_textures_texture(fx.st, 1u)));
    }
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 2u);

    /* editing tex0 on disk replaces its texture; tex1 is untouched */
    {
        u64 rev = break_editor_scene_textures_revision(fx.st);
        RHITexture old0 = break_editor_scene_textures_texture(fx.st, 0u);
        RHITexture old1 = break_editor_scene_textures_texture(fx.st, 1u);
        scenetex_png(&fx, "tex0.png", 6, 6, 200u);
        SCENETEX_WAIT(&fx, scenetex_info(&fx, 0).reloads == 2u);
        ASSERT_EQ(scenetex_info(&fx, 0).width, 6u);
        ASSERT_EQ(scenetex_info(&fx, 1).reloads, 1u);
        ASSERT_FALSE(editor_rhi_fake_texture_live(old0));
        ASSERT_TRUE(editor_rhi_fake_texture_live(old1));
        ASSERT_TRUE(break_editor_scene_textures_revision(fx.st) > rev);
    }

    scenetex_close(&fx, uris, 2u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 0u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

TEST(scene_textures_bad_file_keeps_the_previous_image)
{
    SceneTexFixture fx;
    static const char *const uris[1] = {"tex0.png"};
    char path[800];
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    scenetex_open(&fx, "editor_scene_textures_badfile");
    scenetex_png(&fx, "tex0.png", 4, 4, 40u);
    fx.doc = scenetex_make_doc(fx.scene, uris, 1u);
    ASSERT_NOT_NULL(fx.doc);
    break_editor_scene_textures_set_device(fx.st, img_fake_device());
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, fx.doc, fx.scene));
    SCENETEX_WAIT(&fx, scenetex_info(&fx, 0).reloads == 1u);
    {
        RHITexture kept = break_editor_scene_textures_texture(fx.st, 0u);
        snprintf(path, sizeof(path), "%s/tex0.png", fx.root);
        hr_write_text(path, "this is not an image");
        hr_bump_mtime(path);
        SCENETEX_WAIT(&fx, scenetex_info(&fx, 0).failed == 1u);
        ASSERT_EQ(scenetex_info(&fx, 0).failed, 1u);
        ASSERT_EQ(scenetex_info(&fx, 0).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_FAILED);
        ASSERT_EQ(scenetex_info(&fx, 0).width, 4u);        /* still the old size */
        ASSERT_TRUE(editor_rhi_fake_texture_live(kept));   /* and the old texture */
        ASSERT_TRUE(rhi_handle_valid(break_editor_scene_textures_texture(fx.st, 0u)));
    }
    /* a good file brings it back to READY */
    scenetex_png(&fx, "tex0.png", 5, 5, 99u);
    SCENETEX_WAIT(&fx, scenetex_info(&fx, 0).reloads == 2u);
    ASSERT_EQ(scenetex_info(&fx, 0).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_READY);
    ASSERT_EQ(scenetex_info(&fx, 0).width, 5u);
    scenetex_close(&fx, uris, 1u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

TEST(scene_textures_unsafe_paths_are_listed_but_never_opened)
{
    SceneTexFixture fx;
    static const char *const uris[3] = {"../outside.png", "/etc/hostname", "ok.png"};
    char outside[800];
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    scenetex_open(&fx, "editor_scene_textures_unsafe");
    scenetex_png(&fx, "ok.png", 3, 3, 10u);
    /* a real image just outside the scene directory: a '..' uri must not reach it */
    snprintf(outside, sizeof(outside), "%s/../outside.png", fx.root);
    img_write_png(outside, 7, 7, 77u);
    fx.doc = scenetex_make_doc(fx.scene, uris, 3u);
    ASSERT_NOT_NULL(fx.doc);
    break_editor_scene_textures_set_device(fx.st, img_fake_device());
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, fx.doc, fx.scene));
    ASSERT_EQ(break_editor_scene_textures_count(fx.st), 3u);
    SCENETEX_WAIT(&fx, scenetex_info(&fx, 2).reloads == 1u);
    ASSERT_EQ(scenetex_info(&fx, 0).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_UNSAFE);
    ASSERT_EQ(scenetex_info(&fx, 1).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_UNSAFE);
    ASSERT_EQ(scenetex_info(&fx, 2).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_READY);
    ASSERT_EQ(scenetex_info(&fx, 0).width, 0u);
    ASSERT_FALSE(rhi_handle_valid(break_editor_scene_textures_texture(fx.st, 0u)));
    ASSERT_FALSE(rhi_handle_valid(break_editor_scene_textures_texture(fx.st, 1u)));
    {
        EditorRhiFakeStats fake;
        editor_rhi_fake_stats(&fake);
        ASSERT_EQ(fake.texture_creates, 1u); /* only ok.png */
    }
    remove(outside);
    scenetex_close(&fx, (const char *const[]){"ok.png"}, 1u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

TEST(scene_textures_relative_scene_path_has_no_base)
{
    SceneTexFixture fx;
    static const char *const uris[1] = {"tex0.png"};
    editor_rhi_fake_reset();
    scenetex_open(&fx, "editor_scene_textures_nobase");
    fx.doc = scenetex_make_doc(fx.scene, uris, 1u);
    ASSERT_NOT_NULL(fx.doc);
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, fx.doc, "level.bscn"));
    ASSERT_EQ(break_editor_scene_textures_count(fx.st), 1u);
    ASSERT_EQ(scenetex_info(&fx, 0).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_NO_BASE);
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, fx.doc, NULL));
    ASSERT_EQ(scenetex_info(&fx, 0).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_NO_BASE);
    scenetex_close(&fx, uris, 0u);
}

TEST(scene_textures_more_than_eight_are_listed_and_only_eight_load)
{
    SceneTexFixture fx;
    static char names[10][16];
    const char *uris[10];
    EditorRhiFakeStats fake;
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    scenetex_open(&fx, "editor_scene_textures_limit");
    for (u32 i = 0; i < 10u; i++) {
        snprintf(names[i], sizeof(names[i]), "t%u.png", i);
        uris[i] = names[i];
        scenetex_png(&fx, names[i], 2, 2, (u8)(20u + i));
    }
    fx.doc = scenetex_make_doc(fx.scene, uris, 10u);
    ASSERT_NOT_NULL(fx.doc);
    break_editor_scene_textures_set_device(fx.st, img_fake_device());
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, fx.doc, fx.scene));
    ASSERT_EQ(break_editor_scene_textures_count(fx.st), 10u);
    /* each of the eight previews loads on its own worker, in no fixed order: wait for all */
    SCENETEX_WAIT(&fx, scenetex_all_loaded(&fx, 8u));
    for (u32 i = 0; i < 8u; i++) {
        ASSERT_EQ(scenetex_info(&fx, i).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_READY);
    }
    ASSERT_EQ(scenetex_info(&fx, 8).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_SKIPPED);
    ASSERT_EQ(scenetex_info(&fx, 9).state, BREAK_EDITOR_SCENE_TEXTURE_STATE_SKIPPED);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 8u);
    ASSERT_EQ(fake.live_textures, 8u);
    ASSERT_FALSE(break_editor_scene_textures_info(fx.st, 10u, &(BreakEditorSceneTextureInfo){0}));
    scenetex_close(&fx, (const char *const *)uris, 10u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

TEST(scene_textures_set_scene_keeps_surviving_textures_and_drops_the_rest)
{
    SceneTexFixture fx;
    static const char *const first[3] = {"a.png", "b.png", "c.png"};
    static const char *const second[2] = {"b.png", "d.png"};
    BreakEditorDoc *doc2;
    EditorRhiFakeStats fake;
    RHITexture b_before;
    char scene2[800];
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    scenetex_open(&fx, "editor_scene_textures_swap");
    scenetex_png(&fx, "a.png", 2, 2, 11u);
    scenetex_png(&fx, "b.png", 3, 3, 22u);
    scenetex_png(&fx, "c.png", 4, 4, 33u);
    scenetex_png(&fx, "d.png", 5, 5, 44u);
    fx.doc = scenetex_make_doc(fx.scene, first, 3u);
    ASSERT_NOT_NULL(fx.doc);
    break_editor_scene_textures_set_device(fx.st, img_fake_device());
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, fx.doc, fx.scene));
    SCENETEX_WAIT(&fx, scenetex_info(&fx, 2).reloads == 1u && scenetex_info(&fx, 1).reloads == 1u && scenetex_info(&fx, 0).reloads == 1u);
    b_before = break_editor_scene_textures_texture(fx.st, 1u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 3u);

    snprintf(scene2, sizeof(scene2), "%s/level2.bscn", fx.root);
    doc2 = scenetex_make_doc(scene2, second, 2u);
    ASSERT_NOT_NULL(doc2);
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, doc2, scene2));
    ASSERT_EQ(break_editor_scene_textures_count(fx.st), 2u);
    ASSERT_STR_EQ(scenetex_info(&fx, 0).path, "b.png");
    /* b.png survives with its texture; a and c are gone; d starts loading */
    ASSERT_TRUE(editor_rhi_fake_texture_live(b_before));
    ASSERT_TRUE(break_editor_scene_textures_texture(fx.st, 0u).index == b_before.index);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 1u);
    SCENETEX_WAIT(&fx, scenetex_info(&fx, 1).reloads == 1u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 2u);

    /* NULL doc clears everything */
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, NULL, fx.scene));
    ASSERT_EQ(break_editor_scene_textures_count(fx.st), 0u);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 0u);
    break_editor_doc_destroy(doc2);
    remove(scene2);
    {
        char side[820];
        snprintf(side, sizeof(side), "%s.editor.json", scene2);
        remove(side);
    }
    scenetex_close(&fx, (const char *const[]){"a.png", "b.png", "c.png", "d.png"}, 4u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

TEST(scene_textures_headless_then_device_and_bounded_shutdown)
{
    SceneTexFixture fx;
    static const char *const uris[1] = {"tex0.png"};
    EditorRhiFakeStats fake;
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    scenetex_open(&fx, "editor_scene_textures_headless");
    scenetex_png(&fx, "tex0.png", 3, 5, 66u);
    fx.doc = scenetex_make_doc(fx.scene, uris, 1u);
    ASSERT_NOT_NULL(fx.doc);
    /* no device: decodes and reports the size, creates nothing */
    ASSERT_TRUE(break_editor_scene_textures_set_scene(fx.st, fx.doc, fx.scene));
    SCENETEX_WAIT(&fx, scenetex_info(&fx, 0).reloads == 1u);
    ASSERT_EQ(scenetex_info(&fx, 0).width, 3u);
    ASSERT_EQ(scenetex_info(&fx, 0).height, 5u);
    ASSERT_FALSE(rhi_handle_valid(break_editor_scene_textures_texture(fx.st, 0u)));
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 0u);
    break_editor_scene_textures_set_device(fx.st, img_fake_device());
    break_editor_scene_textures_tick(fx.st);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.texture_creates, 1u);
    break_editor_scene_textures_set_device(fx.st, NULL);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 0u);

    /* NULL owner is bounded */
    ASSERT_FALSE(break_editor_scene_textures_set_scene(NULL, fx.doc, fx.scene));
    ASSERT_EQ(break_editor_scene_textures_count(NULL), 0u);
    ASSERT_FALSE(break_editor_scene_textures_info(NULL, 0u, &(BreakEditorSceneTextureInfo){0}));
    ASSERT_FALSE(rhi_handle_valid(break_editor_scene_textures_texture(NULL, 0u)));
    ASSERT_EQ(break_editor_scene_textures_revision(NULL), 0u);
    break_editor_scene_textures_tick(NULL);
    break_editor_scene_textures_destroy(NULL);

    /* a held worker makes shutdown fail (everything kept), then it retries */
    break_runtime_test_reload_set_gates(0u, 1u);
    {
        u64 popped = atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                          memory_order_acquire);
        scenetex_png(&fx, "tex0.png", 4, 4, 70u);
        SCENETEX_WAIT(&fx, atomic_load_explicit(&g_break_runtime_test_reload_popped,
                                                memory_order_acquire) > popped);
    }
    break_editor_scene_textures_set_shutdown_timeout_for_test(fx.st, 50u);
    ASSERT_FALSE(break_editor_scene_textures_shutdown(fx.st));
    break_runtime_test_reload_set_gates(0u, 0u);
    break_editor_scene_textures_set_shutdown_timeout_for_test(fx.st, 2000u);
    ASSERT_TRUE(break_editor_scene_textures_shutdown(fx.st));
    scenetex_close(&fx, uris, 1u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}


/* The render debugger lists the scene's textures after its fixed rows:
 * "textures: N" (+ "(only the first 8 are loaded)" past the limit) and one
 * row per texture: name WxH state, in the current language. */
static u32 shell_row_index_of(BreakEditorShell *shell, const char *needle)
{
    u32 n = break_editor_shell_render_row_count(shell);
    for (u32 i = 0u; i < n; i++) {
        const char *t = break_editor_shell_render_row_text(shell, i);
        if (t != NULL && strstr(t, needle) != NULL) return i;
    }
    return 0xffffffffu;
}

static void shell_textures_scratch_scene(SceneTexFixture *fx, const char *const *uris, u32 n)
{
    BreakEditorDoc *scratch = scenetex_make_doc(fx->scene, uris, n);
    ASSERT_NOT_NULL(scratch);
    break_editor_doc_destroy(scratch);
}

static void shell_textures_cleanup(SceneTexFixture *fx, const char *const *files, u32 nfiles)
{
    char side[820];
    snprintf(side, sizeof(side), "%s.editor.json", fx->scene);
    remove(side);
    scenetex_close(fx, files, nfiles);
}

/* Opening a scene declares its RESOURCES manifest in the shell's dependency
 * graph (docs/design/runtime_asset_streaming.md "编辑器的场景依赖图"): the
 * texture files resolve against the scene directory, and the next scene
 * replaces the graph. */
TEST(open_scene_builds_the_scene_dependency_graph)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    SceneTexFixture fx;
    static const char *const two[2] = {"tex0.png", "tex1.png"};
    static const char *const one[1] = {"tex0.png"};
    const BreakEditorSceneDeps *deps;
    char tex1[820];
    BreakAssetId ids[4];
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_scene_deps(NULL) == NULL);
    deps = break_editor_shell_scene_deps(shell);
    ASSERT_NOT_NULL(deps);
    ASSERT_TRUE(deps->graph == NULL); /* no scene yet */

    scenetex_open(&fx, "editor_scene_deps_shell");
    shell_textures_scratch_scene(&fx, two, 2u);
    ASSERT_TRUE(break_editor_shell_open_scene(shell, fx.scene));
    deps = break_editor_shell_scene_deps(shell);
    ASSERT_NOT_NULL(deps->graph);
    ASSERT_EQ(deps->stats.textures, 2u);
    ASSERT_EQ(deps->stats.materials, 2u);
    snprintf(tex1, sizeof(tex1), "%s/tex1.png", fx.root);
    ASSERT_EQ(break_editor_scene_deps_ids_for_path(deps, tex1, ids, 4), 1u);
    /* the materials and the scene reload from the scene file */
    ASSERT_EQ(break_editor_scene_deps_ids_for_path(deps, fx.scene, ids, 4), 3u);

    /* the next scene replaces the graph */
    shell_textures_scratch_scene(&fx, one, 1u);
    ASSERT_TRUE(break_editor_shell_open_scene(shell, fx.scene));
    deps = break_editor_shell_scene_deps(shell);
    ASSERT_NOT_NULL(deps->graph);
    ASSERT_EQ(deps->stats.textures, 1u);
    ASSERT_EQ(break_editor_scene_deps_ids_for_path(deps, tex1, ids, 4), 0u);

    break_editor_shell_destroy(shell);
    shell_textures_cleanup(&fx, NULL, 0u);
}

TEST(render_panel_lists_scene_textures_with_state_and_follows_hot_reload)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    SceneTexFixture fx;
    static const char *const uris[2] = {"tex0.png", "../evil.png"};
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    ASSERT_NOT_NULL(shell);
    scenetex_open(&fx, "editor_scene_textures_panel");
    scenetex_png(&fx, "tex0.png", 4, 4, 40u);
    shell_textures_scratch_scene(&fx, uris, 2u);
    g_render_clock_us = UINT64_C(1000000);
    break_editor_shell_set_render_clock_for_test(shell, render_test_clock, NULL);
    break_editor_shell_set_render_source_for_test(shell, &k_render_fake_source);
    break_editor_shell_set_render_device(shell, (RHIDevice *)&g_render_fake_device);
    ASSERT_TRUE(break_editor_shell_open_scene(shell, fx.scene));
    for (int i = 0; i < 400 && shell_row_index_of(shell, "tex0.png 4x4 ready") == 0xffffffffu; i++) {
        break_editor_shell_tick(shell);
        g_render_clock_us += 300000u;
        time_sleep_us(2000u);
    }
    ASSERT_TRUE(shell_row_index_of(shell, "textures: 2") != 0xffffffffu);
    ASSERT_TRUE(shell_row_index_of(shell, "tex0.png 4x4 ready") != 0xffffffffu);
    ASSERT_TRUE(shell_row_index_of(shell, "../evil.png unsafe path") != 0xffffffffu);
    for (u32 i = 0u; i < break_editor_shell_render_row_count(shell); i++) {
        ASSERT_TRUE(strlen(break_editor_shell_render_row_text(shell, i)) < 96u);
    }

    /* editing the file updates the row */
    scenetex_png(&fx, "tex0.png", 6, 6, 200u);
    for (int i = 0; i < 400 && shell_row_index_of(shell, "tex0.png 6x6 ready") == 0xffffffffu; i++) {
        break_editor_shell_tick(shell);
        g_render_clock_us += 300000u;
        time_sleep_us(2000u);
    }
    ASSERT_TRUE(shell_row_index_of(shell, "tex0.png 6x6 ready") != 0xffffffffu);

    /* the language follows */
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_ZH_CN));
    g_render_clock_us += 300000u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(shell_row_index_of(shell, "纹理：2") != 0xffffffffu);
    ASSERT_TRUE(shell_row_index_of(shell, "tex0.png 6x6（就绪）") != 0xffffffffu);
    ASSERT_TRUE(shell_row_index_of(shell, "../evil.png（路径不安全）") != 0xffffffffu);
    ASSERT_TRUE(break_editor_shell_set_language(shell, BREAK_EDITOR_LANG_EN_US));

    break_editor_shell_set_render_device(shell, NULL);
    break_editor_shell_destroy(shell);
    shell_textures_cleanup(&fx, (const char *const[]){"tex0.png"}, 1u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

/* A texture change refreshes the debugger rows on the very next tick, not
 * after the 4 Hz timer: the clock is frozen, so only the revision signal can
 * redraw them. */
TEST(render_panel_texture_change_refreshes_without_waiting_for_the_timer)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    SceneTexFixture fx;
    static const char *const uris[1] = {"tex0.png"};
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    ASSERT_NOT_NULL(shell);
    scenetex_open(&fx, "editor_scene_textures_frozen");
    scenetex_png(&fx, "tex0.png", 4, 4, 40u);
    shell_textures_scratch_scene(&fx, uris, 1u);
    g_render_clock_us = UINT64_C(5000000);
    break_editor_shell_set_render_clock_for_test(shell, render_test_clock, NULL);
    break_editor_shell_set_render_source_for_test(shell, &k_render_fake_source);
    break_editor_shell_set_render_device(shell, (RHIDevice *)&g_render_fake_device);
    ASSERT_TRUE(break_editor_shell_open_scene(shell, fx.scene));
    for (int i = 0; i < 400 && shell_row_index_of(shell, "tex0.png 4x4 ready") == 0xffffffffu; i++) {
        break_editor_shell_tick(shell);
        time_sleep_us(2000u);
    }
    ASSERT_TRUE(shell_row_index_of(shell, "tex0.png 4x4 ready") != 0xffffffffu);
    scenetex_png(&fx, "tex0.png", 7, 3, 99u);
    for (int i = 0; i < 400 && shell_row_index_of(shell, "tex0.png 7x3 ready") == 0xffffffffu; i++) {
        break_editor_shell_tick(shell);
        time_sleep_us(2000u);
    }
    ASSERT_TRUE(shell_row_index_of(shell, "tex0.png 7x3 ready") != 0xffffffffu);
    break_editor_shell_set_render_device(shell, NULL);
    break_editor_shell_destroy(shell);
    shell_textures_cleanup(&fx, (const char *const[]){"tex0.png"}, 1u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

TEST(new_scene_drops_the_scene_textures)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    SceneTexFixture fx;
    static const char *const uris[1] = {"tex0.png"};
    EditorRhiFakeStats fake;
    editor_rhi_fake_reset();
    editor_rhi_fake_set_enabled(true);
    ASSERT_NOT_NULL(shell);
    scenetex_open(&fx, "editor_scene_textures_newscene");
    scenetex_png(&fx, "tex0.png", 4, 4, 40u);
    shell_textures_scratch_scene(&fx, uris, 1u);
    g_render_clock_us = UINT64_C(1000000);
    break_editor_shell_set_render_clock_for_test(shell, render_test_clock, NULL);
    break_editor_shell_set_render_source_for_test(shell, &k_render_fake_source);
    break_editor_shell_set_render_device(shell, (RHIDevice *)&g_render_fake_device);
    ASSERT_TRUE(break_editor_shell_open_scene(shell, fx.scene));
    for (int i = 0; i < 400 && shell_row_index_of(shell, "tex0.png 4x4 ready") == 0xffffffffu; i++) {
        break_editor_shell_tick(shell);
        g_render_clock_us += 300000u;
        time_sleep_us(2000u);
    }
    ASSERT_TRUE(shell_row_index_of(shell, "textures: 1") != 0xffffffffu);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 1u);
    /* a scene loaded without a sidecar is dirty (generated names), so Ctrl+N
     * warns first and a repeat discards, like the existing guard */
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'n', MY_KEYMOD_CTRL));
    ASSERT_TRUE(break_editor_shell_dispatch_key(shell, 'n', MY_KEYMOD_CTRL));
    g_render_clock_us += 300000u;
    break_editor_shell_tick(shell);
    ASSERT_TRUE(shell_row_index_of(shell, "textures:") == 0xffffffffu);
    editor_rhi_fake_stats(&fake);
    ASSERT_EQ(fake.live_textures, 0u);
    break_editor_shell_set_render_device(shell, NULL);
    break_editor_shell_destroy(shell);
    shell_textures_cleanup(&fx, (const char *const[]){"tex0.png"}, 1u);
    editor_rhi_fake_set_enabled(false);
    editor_rhi_fake_reset();
}

TEST(render_panel_without_scene_textures_keeps_its_nine_rows)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    g_render_clock_us = UINT64_C(1000000);
    g_render_fake_lost = 0;
    break_editor_shell_set_render_clock_for_test(shell, render_test_clock, NULL);
    break_editor_shell_set_render_source_for_test(shell, &k_render_fake_source);
    break_editor_shell_set_render_device(shell, (RHIDevice *)&g_render_fake_device);
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_render_row_count(shell), 9u);
    ASSERT_TRUE(shell_row_index_of(shell, "textures:") == 0xffffffffu);
    break_editor_shell_set_render_device(shell, NULL);
    break_editor_shell_destroy(shell);
}

TEST(flow_panel_emitters_edit_connections_properties_and_undo)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 2u));
    emit_click(find(shell, "editor-flow-add-event"));
    my_widget_t *name = find(shell, "editor-flow-name");
    ASSERT_EQ(my_edit_set_text(name, "start"), MY_RET_OK);
    emit_activate(name);
    my_widget_t *key = find(shell, "editor-flow-key");
    ASSERT_EQ(my_edit_set_text(key, "7"), MY_RET_OK);
    emit_activate(key);
    emit_click(find(shell, "editor-flow-add-sequence"));
    ASSERT_EQ(my_edit_set_text(name, "main"), MY_RET_OK);
    emit_activate(name);
    BreakEditorDoc *doc = break_editor_shell_doc(shell);
    BreakFlowGraph *graph = break_editor_doc_flow_graph(doc);
    ASSERT_EQ(break_flow_graph_node_count(graph), 2u);
    BreakFlowNodeDesc desc;
    ASSERT_EQ(break_flow_node_get(graph, 1u, &desc), BREAK_FLOW_OK);
    ASSERT_EQ(desc.event_key, 7u);
    ASSERT_STR_EQ(desc.name, "start");
    ASSERT_EQ(break_flow_node_get(graph, 2u, &desc), BREAK_FLOW_OK);
    ASSERT_STR_EQ(desc.name, "main");
    const char *const names[5] = {
        "editor-flow-source-node", "editor-flow-source-port",
        "editor-flow-target-node", "editor-flow-target-port", "editor-flow-kind"};
    const char *const values[5] = {"1", "1", "2", "0", "1"};
    for (u32 i = 0u; i < 5u; i++) {
        ASSERT_EQ(my_edit_set_text(find(shell, names[i]), values[i]), MY_RET_OK);
    }
    emit_click(find(shell, "editor-flow-connect"));
    graph = break_editor_doc_flow_graph(doc);
    ASSERT_EQ(break_flow_graph_link_count(graph), 1u);
    BreakEditorCmdStack *stack = break_editor_doc_stack(doc);
    ASSERT_EQ(break_editor_cmd_stack_undo_count(stack), 6u);
    u64 revision = break_editor_cmd_stack_revision(stack);
    ASSERT_EQ(my_edit_set_text(find(shell, names[1]), "99"), MY_RET_OK);
    emit_click(find(shell, "editor-flow-connect"));
    ASSERT_EQ(break_flow_graph_link_count(break_editor_doc_flow_graph(doc)), 1u);
    ASSERT_EQ(break_editor_cmd_stack_revision(stack), revision);
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_flow_graph_link_count(break_editor_doc_flow_graph(doc)), 0u);
    ASSERT_EQ(break_editor_shell_flow_row_count(shell), 2u);
    ASSERT_TRUE(strstr(break_editor_shell_flow_row_text(shell, 1u), "main") != NULL);
    ASSERT_TRUE(break_editor_redo(doc));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_flow_graph_link_count(break_editor_doc_flow_graph(doc)), 1u);
    my_widget_t *disconnect = find(shell, "editor-flow-disconnect-id");
    ASSERT_EQ(my_edit_set_text(disconnect, "1"), MY_RET_OK);
    emit_click(find(shell, "editor-flow-disconnect"));
    ASSERT_EQ(break_flow_graph_link_count(break_editor_doc_flow_graph(doc)), 0u);
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_flow_graph_link_count(break_editor_doc_flow_graph(doc)), 1u);
    emit_click(find(shell, "editor-flow-delete"));
    ASSERT_EQ(break_flow_graph_node_count(break_editor_doc_flow_graph(doc)), 1u);
    ASSERT_TRUE(break_editor_undo(doc));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_flow_row_count(shell), 2u);
    ASSERT_TRUE(break_editor_doc_reset(doc));
    break_editor_shell_tick(shell);
    ASSERT_EQ(break_editor_shell_flow_row_count(shell), 0u);
    break_editor_shell_destroy(shell);
}

TEST(flow_panel_delay_and_action_properties_emit_undo_and_redo)
{
    BreakEditorShell *shell = break_editor_shell_create_for_test();
    ASSERT_NOT_NULL(shell);
    ASSERT_TRUE(break_editor_shell_select_tab(shell, 0u, 2u));
    BreakEditorDoc *doc = break_editor_shell_doc(shell);
    BreakFlowNodeDesc delay;
    memset(&delay, 0, sizeof(delay));
    delay.type = BREAK_FLOW_NODE_DELAY;
    delay.delay_ticks = 2u;
    u32 delay_id = 0u;
    ASSERT_EQ(break_editor_flow_add_node(doc, &delay, &delay_id), BREAK_FLOW_OK);
    BreakFlowNodeDesc action;
    memset(&action, 0, sizeof(action));
    action.type = BREAK_FLOW_NODE_ENTITY_SET_POSITION;
    action.entity.index = 12u;
    action.entity.generation = 34u;
    u32 action_id = 0u;
    ASSERT_EQ(break_editor_flow_add_node(doc, &action, &action_id), BREAK_FLOW_OK);
    break_editor_shell_tick(shell);
    shell_paint(shell);
    my_widget_t *list = find(shell, "editor-flow-list");
    ASSERT_NOT_NULL(list);
    ASSERT_TRUE(my_widget_child_count(list) >= 2u);
    emit_click(my_widget_get_child(list, 0u));
    my_widget_t *edit = find(shell, "editor-flow-delay");
    ASSERT_EQ(my_edit_set_text(edit, "5"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), delay_id, &delay), BREAK_FLOW_OK);
    ASSERT_EQ(delay.delay_ticks, 5u);
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), delay_id, &delay), BREAK_FLOW_OK);
    ASSERT_EQ(delay.delay_ticks, 2u);
    ASSERT_TRUE(break_editor_redo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), delay_id, &delay), BREAK_FLOW_OK);
    ASSERT_EQ(delay.delay_ticks, 5u);

    emit_click(my_widget_get_child(list, 1u));
    edit = find(shell, "editor-flow-a");
    ASSERT_EQ(my_edit_set_text(edit, "7"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.a, 7.0f, 0.0f);
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.a, 0.0f, 0.0f);
    ASSERT_TRUE(break_editor_redo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.a, 7.0f, 0.0f);
    edit = find(shell, "editor-flow-b");
    ASSERT_EQ(my_edit_set_text(edit, "8"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.b, 8.0f, 0.0f);
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.b, 0.0f, 0.0f);
    ASSERT_TRUE(break_editor_redo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.b, 8.0f, 0.0f);
    edit = find(shell, "editor-flow-c");
    ASSERT_EQ(my_edit_set_text(edit, "9"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.c, 9.0f, 0.0f);
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.c, 0.0f, 0.0f);
    ASSERT_TRUE(break_editor_redo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(action.c, 9.0f, 0.0f);
    edit = find(shell, "editor-flow-entity");
    ASSERT_EQ(my_edit_set_text(edit, "56:78"), MY_RET_OK);
    emit_activate(edit);
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_EQ(action.entity.index, 56u);
    ASSERT_EQ(action.entity.generation, 78u);
    ASSERT_TRUE(break_editor_undo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_EQ(action.entity.index, 12u);
    ASSERT_EQ(action.entity.generation, 34u);
    ASSERT_TRUE(break_editor_redo(doc));
    ASSERT_EQ(break_flow_node_get(break_editor_doc_flow_graph(doc), action_id, &action), BREAK_FLOW_OK);
    ASSERT_EQ(action.entity.index, 56u);
    ASSERT_EQ(action.entity.generation, 78u);
    ASSERT_EQ(break_editor_cmd_stack_undo_count(break_editor_doc_stack(doc)), 7u);
    break_editor_shell_destroy(shell);
}

TEST_MAIN_BEGIN()
    RUN_TEST(flow_panel_delay_and_action_properties_emit_undo_and_redo);
    RUN_TEST(flow_panel_emitters_edit_connections_properties_and_undo);
    RUN_TEST(shell_create_and_destroy);
    RUN_TEST(open_scene_builds_the_scene_dependency_graph);
    RUN_TEST(scene_textures_load_list_and_hot_reload);
    RUN_TEST(scene_textures_bad_file_keeps_the_previous_image);
    RUN_TEST(scene_textures_unsafe_paths_are_listed_but_never_opened);
    RUN_TEST(scene_textures_relative_scene_path_has_no_base);
    RUN_TEST(scene_textures_more_than_eight_are_listed_and_only_eight_load);
    RUN_TEST(scene_textures_set_scene_keeps_surviving_textures_and_drops_the_rest);
    RUN_TEST(scene_textures_headless_then_device_and_bounded_shutdown);
    RUN_TEST(render_panel_lists_scene_textures_with_state_and_follows_hot_reload);
    RUN_TEST(render_panel_texture_change_refreshes_without_waiting_for_the_timer);
    RUN_TEST(new_scene_drops_the_scene_textures);
    RUN_TEST(render_panel_without_scene_textures_keeps_its_nine_rows);
    RUN_TEST(i18n_shell_created_in_chinese_shows_chinese_text);
    RUN_TEST(i18n_palette_switches_language_at_runtime);
    RUN_TEST(i18n_set_language_api_is_bounded);
    RUN_TEST(add_entity_via_panel_button_increments_outliner);
    RUN_TEST(add_entity_via_palette_and_ctrl_z_removes_row);
    RUN_TEST(remove_selected_via_panel_button);
    RUN_TEST(remove_selected_console_line_names_removed_entity);
    RUN_TEST(rename_via_name_edit_then_undo_reverts_displayed_name);
    RUN_TEST(tool_keys_update_tool_label);
    RUN_TEST(focus_key_records_intent_note);
    RUN_TEST(palette_opens_filters_and_escape_closes);
    RUN_TEST(palette_executes_tool_command_on_activate);
    RUN_TEST(palette_arrow_keys_move_the_highlight_and_enter_runs_it);
    RUN_TEST(palette_lists_and_runs_plugin_commands);
    RUN_TEST(inspector_shows_plugin_sections);
    RUN_TEST(plugin_text_follows_the_language);
    RUN_TEST(inspector_edits_a_registered_component_type);
    RUN_TEST(plugins_page_lists_plugin_panels);
    RUN_TEST(plugins_page_panel_buttons_press_and_log);
    RUN_TEST(plugins_page_panel_inputs_submit_and_keep_drafts);
    RUN_TEST(plugins_page_tick_is_throttled_and_only_runs_when_shown);
    RUN_TEST(ctrl_s_saves_to_configured_path);
    RUN_TEST(outliner_row_click_selects);
    RUN_TEST(rename_then_undo_reverts_outliner_row_text);
    RUN_TEST(inspector_field_edit_routes_through_command_stack);
    RUN_TEST(inspector_bool_field_is_a_checkbox_routed_through_undo);
    RUN_TEST(console_ring_is_bounded_at_64_entries);
    RUN_TEST(ppm_smoke_paints_expected_theme_colors);
    RUN_TEST(viewport_widget_present_and_laid_out);
    RUN_TEST(tool_keys_set_gizmo_mode_and_label);
    RUN_TEST(focus_key_moves_camera_target_to_selection);
    RUN_TEST(pointer_down_on_viewport_picks_entity);
    RUN_TEST(gizmo_drag_via_pointer_events_then_single_undo);
    RUN_TEST(second_button_mid_gizmo_drag_commits_the_drag);
    RUN_TEST(inspector_edit_mid_gizmo_drag_ends_the_drag_first);
    RUN_TEST(mid_drag_ctrl_z_commits_then_undoes_the_drag);
    RUN_TEST(camera_orbit_pan_zoom_via_pointer_and_wheel);
    RUN_TEST(viewport_render_without_device_is_bounded_noop);
    RUN_TEST(viewport_shell_wrapper_records_no_device);
    RUN_TEST(model_matrix_known_answers);
    RUN_TEST(outline_edges_follow_the_proxy_box);
    RUN_TEST(light_entities_draw_their_proxy_in_the_light_color);
    RUN_TEST(viewport_last_stats_report_skip_reasons_headless);
    RUN_TEST(shader_source_resolves_variant_paths_bytes_and_cleanup);
    RUN_TEST(shader_source_expands_includes_with_bounds);
    RUN_TEST(shader_source_empty_file_succeeds_and_missing_root_falls_back);
    RUN_TEST(shader_source_all_missing_returns_no_partial_bytes);
    RUN_TEST(shader_source_overlong_root_is_skipped_not_truncated);
    RUN_TEST(viewport_shader_candidate_failures_preserve_live_state);
    RUN_TEST(viewport_shader_initial_failure_recovers_through_explicit_reload);
    RUN_TEST(assets_panel_lists_fixture_root);
    RUN_TEST(assets_panel_pak_activation_lists_entries);
    RUN_TEST(shell_applies_the_new_ui_dark_theme);
    RUN_TEST(outliner_highlights_the_selected_row);
    RUN_TEST(palette_paints_with_focused_edit_ring);
    RUN_TEST(palette_row_click_via_pointer_switches_language);
    RUN_TEST(palette_escape_via_event_dispatcher_closes);
    RUN_TEST(theme_switches_between_dark_and_light);
    RUN_TEST(tool_window_tabs_show_one_page_per_area);
    RUN_TEST(inspector_field_edits_through_real_key_events);
    RUN_TEST(delete_and_ctrl_d_shortcuts);
    RUN_TEST(open_scene_loads_existing_and_targets_missing);
    RUN_TEST(close_request_guards_unsaved_changes);
    RUN_TEST(outliner_ctrl_click_multi_select_and_group_delete);
    RUN_TEST(outliner_shift_click_selects_a_range);
    RUN_TEST(gizmo_drag_moves_every_selected_entity);
    RUN_TEST(viewport_box_drag_selects_entities_inside);
    RUN_TEST(viewport_right_drag_flies_with_wasd);
    RUN_TEST(viewport_stats_overlay_text_toggles_and_persists);
    RUN_TEST(focus_key_frames_every_selected_entity);
    RUN_TEST(ctrl_a_selects_all_and_escape_clears);
    RUN_TEST(arrow_keys_walk_the_outliner_selection);
    RUN_TEST(ctrl_d_duplicates_every_selected_entity);
    RUN_TEST(focus_without_selection_frames_the_whole_scene);
    RUN_TEST(f2_renames_the_selected_entity);
    RUN_TEST(home_and_palette_reset_the_view);
    RUN_TEST(digit_keys_snap_to_front_right_top_views);
    RUN_TEST(h_hides_the_selection_alt_h_shows_all);
    RUN_TEST(hidden_entities_are_dimmed_in_the_outliner);
    RUN_TEST(window_title_names_the_scene_and_marks_unsaved_changes);
    RUN_TEST(snap_toggle_sets_gizmo_steps_and_persists);
    RUN_TEST(settings_persist_theme_language_and_tabs_across_shells);
    RUN_TEST(assets_panel_filter_box_narrows_the_listing);
    RUN_TEST(assets_panel_navigation_updates_rows);
    RUN_TEST(assets_panel_image_row_opens_the_preview);
    RUN_TEST(audio_page_opens_wav_assets_and_follows_edits);
    RUN_TEST(audio_page_uses_one_column_per_pixel_and_follows_the_width);
    RUN_TEST(audio_page_plays_the_attachment_through_the_sink);
    RUN_TEST(audio_page_seeks_from_the_waveform);
    RUN_TEST(audio_page_selects_and_trims_or_cuts);
    RUN_TEST(audio_page_fades_and_normalizes_the_selection_or_clip);
    RUN_TEST(audio_page_selects_by_dragging_the_waveform);
    RUN_TEST(audio_page_shows_a_timeline_ruler);
    RUN_TEST(audio_page_loops_the_playing_range);
    RUN_TEST(audio_page_zooms_with_the_wheel_around_the_pointer);
    RUN_TEST(audio_page_follows_the_playing_position);
    RUN_TEST(audio_page_zooms_and_scrolls_from_the_keyboard);
    RUN_TEST(audio_page_scroll_bar_mirrors_and_moves_the_view);
    RUN_TEST(audio_page_amplitude_zoom_scales_the_drawn_columns);
    RUN_TEST(audio_page_draws_one_lane_per_channel);
    RUN_TEST(audio_page_fits_the_gain_to_the_visible_peak);
    RUN_TEST(audio_page_solos_one_channel_in_the_preview);
    RUN_TEST(audio_page_mutes_one_channel_in_the_preview);
    RUN_TEST(audio_page_reports_peak_and_rms_in_db);
    RUN_TEST(audio_page_draws_a_db_grid_on_each_lane);
    RUN_TEST(audio_page_normalizes_to_the_loudness_target);
    RUN_TEST(audio_page_draws_the_loudness_curve);
    RUN_TEST(audio_page_limits_the_true_peak);
    RUN_TEST(audio_page_limits_dynamically_without_costing_the_quiet_part);
    RUN_TEST(audio_page_limits_the_true_peak_dynamically);
    RUN_TEST(audio_page_scales_each_lane_independently);
    RUN_TEST(audio_page_zooms_and_scrolls_the_view);
    RUN_TEST(assets_panel_bscn_activation_loads_doc_and_clears_undo);
    RUN_TEST(assets_panel_load_guards_unsaved_changes);
    RUN_TEST(palette_save_as_writes_the_typed_path);
    RUN_TEST(palette_open_loads_the_typed_path_with_the_guard);
    RUN_TEST(new_scene_starts_empty_and_guards_unsaved_changes);
    RUN_TEST(recent_scenes_are_listed_in_the_palette);
    RUN_TEST(lua_panel_eval_routes_result_to_console_ring);
    RUN_TEST(lua_panel_spawn_updates_outliner_and_ctrl_z_reverts);
    RUN_TEST(lua_panel_history_up_down_recall);
    RUN_TEST(console_panel_runs_commands_into_console_ring);
    RUN_TEST(console_panel_tab_completes_and_history_recalls);
    RUN_TEST(console_panel_tab_through_real_dispatch_completes_and_keeps_focus);
    RUN_TEST(console_panel_tab_logs_every_shown_candidate_in_full);
    RUN_TEST(console_ring_cuts_long_lines_on_utf8_boundaries);
    RUN_TEST(console_panel_without_core_leaves_tab_to_focus_traversal);
    RUN_TEST(console_panel_scene_save_command_reports_like_ctrl_s);
    RUN_TEST(log_warn_reaches_console_ring_after_drain);
    RUN_TEST(log_tick_drains_staged_records_in_order);
    RUN_TEST(log_long_message_is_cut_on_a_utf8_boundary);
    RUN_TEST(log_stage_overflow_reports_dropped_count);
    RUN_TEST(console_log_level_commands_filter_routing);
    RUN_TEST(console_log_level_command_sets_the_global_level);
    RUN_TEST(log_sinks_are_released_by_shell_destroy);
    RUN_TEST(log_routing_degrades_when_the_sink_table_is_full);
#ifdef BREAK_EDITOR_SHELL_THREAD_TESTS
    RUN_TEST(log_from_another_thread_reaches_console_after_drain);
#endif
    RUN_TEST(console_panel_mem_reports_process_and_lua_memory);
    RUN_TEST(console_panel_mem_without_lua_core_prints_only_the_process_line);
    RUN_TEST(console_panel_sits_under_the_console_log);
    RUN_TEST(profiler_panel_populates_rows_after_pumped_frame);
    RUN_TEST(phase3_layout_assets_lua_profiler_panels_present);
    RUN_TEST(network_panel_remote_off_row);
    RUN_TEST(network_panel_layout_in_diagnostics_column_under_profiler);
    RUN_TEST(network_panel_source_never_calls_send_close_transition);
    RUN_TEST(render_panel_no_device_row);
    RUN_TEST(render_panel_diag_attach_failure_does_not_leave_dangling_lists);
    RUN_TEST(render_panel_layout_beside_network_in_diagnostics_row);
    RUN_TEST(render_panel_rows_from_device_source_and_viewport_stats);
    RUN_TEST(render_panel_throttle_4hz_and_device_lost);
    RUN_TEST(render_panel_source_is_read_only);
    RUN_TEST(render_panel_shows_main_loop_window_notices);
    RUN_TEST(main_loop_shell_destroy_detaches_bus);
    RUN_TEST(shader_reload_ctrl_shift_r_queues_without_sync_rhi);
    RUN_TEST(shader_reload_watcher_applies_pair_keeps_old_and_recovers);
    RUN_TEST(shader_reload_follows_included_files);
    RUN_TEST(grid_lines_cover_the_ground_plane);
    RUN_TEST(view_cvars_follow_and_drive_the_viewport_toggles);
    RUN_TEST(view_preset_group_switches_every_toggle_and_keeps_saved_settings);
    RUN_TEST(view_preset_load_never_writes_members_at_startup);
    RUN_TEST(viewport_grid_renders_toggles_and_persists);
    RUN_TEST(viewport_wireframe_draws_edges_toggles_and_persists);
    RUN_TEST(shader_reload_initial_failure_recovers_without_implicit_retry);
    RUN_TEST(shader_reload_worker_stages_off_rhi_and_trailing_uses_latest);
    RUN_TEST(shader_reload_two_root_watch_promotes_and_delete_falls_back);
    RUN_TEST(shader_reload_one_sided_failure_preserves_pipeline);
    RUN_TEST(shader_reload_dead_commit_commands_do_not_block_next_reload);
    RUN_TEST(image_preview_loads_and_hot_reloads_texture);
    RUN_TEST(image_preview_failed_reload_keeps_current_texture);
    RUN_TEST(image_preview_switching_files_drops_the_old_request);
    RUN_TEST(image_preview_headless_device_switch_and_bounded_shutdown);
    RUN_TEST(shader_reload_second_request_admission_failure_recovers);
    RUN_TEST(shader_reload_manual_request_survives_watch_unavailable);
    RUN_TEST(shader_reload_manual_only_diagnostic_keeps_busy_and_counts);
    RUN_TEST(shader_reload_inflight_claim_teardown_is_bounded);
    RUN_TEST(shader_reload_shutdown_timeout_can_retry);
    RUN_TEST(shader_reload_viewport_and_shell_shutdown_retry_same_owner);
    RUN_TEST(ctrl_shift_diagnostic_shortcuts_do_not_fall_through);
    RUN_TEST(play_mode_f5_to_f8_runs_pauses_and_restores_the_scene);
    RUN_TEST(shader_reload_shortcut_without_owner_is_bounded);
    RUN_TEST(shader_reload_unavailable_stats_and_null_calls);
    RUN_TEST(hot_reload_valid_external_edit_replaces_document);
    RUN_TEST(hot_reload_creation_of_missing_scene_loads_it);
    RUN_TEST(hot_reload_invalid_external_edit_keeps_document_and_undo);
    RUN_TEST(hot_reload_dirty_document_is_not_overwritten);
    RUN_TEST(hot_reload_own_save_does_not_reload_or_erase_undo);
    RUN_TEST(hot_reload_external_edit_after_local_save_still_reloads);
    RUN_TEST(hot_reload_scene_without_sidecar_keeps_following_external_edits);
    RUN_TEST(hot_reload_request_in_flight_during_save_is_dropped_as_stale);
    RUN_TEST(hot_reload_scene_switch_via_asset_browser_rewatches);
    RUN_TEST(assets_panel_live_refresh_shows_external_create_and_delete);
    RUN_TEST(assets_panel_live_refresh_survives_vanished_directory);
    RUN_TEST(hot_reload_overlong_scene_path_disables_watch_without_truncating);
    RUN_TEST(hot_reload_teardown_in_either_order_is_safe);
    RUN_TEST(hot_reload_with_deps_queues_dependents_after_scene_commit);
    RUN_TEST(hot_reload_dependent_of_another_file_never_replaces_the_document);
    RUN_TEST(hot_reload_deps_follow_the_rebuilt_scene_graph);
    RUN_TEST(hot_reload_deps_are_dropped_when_the_scene_graph_goes_away);
    RUN_TEST(camera_pose_whose_eye_collapses_onto_the_target_is_rejected);
    RUN_TEST(remote_cli_default_off_and_fail_closed_flags);
#ifdef BREAK_EDITOR_REMOTE_TESTS
    RUN_REMOTE_TEST(remote_protocol_ids_live_in_default_registry);
    RUN_REMOTE_TEST(remote_describe_returns_version_entity_count_dirty);
    RUN_REMOTE_TEST(remote_response_echoes_request_correlation_id);
    RUN_REMOTE_TEST(remote_spawn_list_rename_remove_roundtrip_and_ctrl_z_pin);
    RUN_REMOTE_TEST(remote_spawn_then_remote_undo_redo);
    RUN_REMOTE_TEST(remote_save_writes_configured_path_only);
    RUN_REMOTE_TEST(remote_load_reverts_configured_path_and_refuses_when_dirty);
    RUN_REMOTE_TEST(remote_view_toggles_view_state_without_touching_the_doc);
    RUN_REMOTE_TEST(remote_camera_set_applies_a_validated_pose);
    RUN_REMOTE_TEST(remote_history_reports_the_shared_undo_stack);
    RUN_REMOTE_TEST(remote_render_reports_the_render_debugger_rows);
    RUN_REMOTE_TEST(remote_render_reload_without_viewport_reports_zero);
    RUN_REMOTE_TEST(remote_render_rejects_unknown_action_and_size);
    RUN_REMOTE_TEST(remote_undo_own_only_reverts_this_clients_commands);
    RUN_REMOTE_TEST(remote_undo_own_is_blocked_by_another_clients_edit_of_the_same_entity);
    RUN_REMOTE_TEST(remote_undo_own_never_touches_local_shell_edits_and_origin_resets);
    RUN_REMOTE_TEST(remote_undo_own_origin_is_per_connection_not_per_slot);
    RUN_REMOTE_TEST(remote_undo_origin_is_renewed_when_the_transport_reuses_a_key);
    RUN_REMOTE_TEST(remote_keyring_watch_is_off_by_default_and_validates_its_arguments);
    RUN_REMOTE_TEST(remote_set_field_maps_component_and_field_names);
    RUN_REMOTE_TEST(remote_eval_runs_on_shell_thread_and_returns_console_tail);
    RUN_REMOTE_TEST(remote_eval_at_4096_boundary_and_len_mismatch_closes);
    RUN_REMOTE_TEST(remote_unknown_id_and_malformed_close_connection);
    RUN_REMOTE_TEST(remote_disabled_leaves_shell_untouched);
    RUN_REMOTE_TEST(remote_tick_wiring_polls_adapter_every_frame);
    RUN_REMOTE_TEST(remote_config_validation_and_snapshot);
    RUN_REMOTE_TEST(remote_null_and_bounded_calls_are_safe);
    RUN_REMOTE_TEST(network_panel_rows_match_session_stats_and_reactor_accessors);
    RUN_REMOTE_TEST(network_panel_shell_destroyed_before_attached_remote);
    RUN_REMOTE_TEST(network_panel_rows_bounded_with_more_than_11_connections);
    RUN_REMOTE_TEST(network_panel_throttle_4hz_row_storage_unchanged_within_250ms);
    RUN_REMOTE_TEST(network_panel_refresh_never_mutates_remote_state);
#ifdef BREAK_ENABLE_CRYPTO
    RUN_REMOTE_TEST(remote_tls_auth_v2_client_describe_and_spawn);
    RUN_REMOTE_TEST(remote_tls_keyring_add_and_revoke);
    RUN_REMOTE_TEST(remote_tls_cli_keyring_file_installs_all_keys);
    RUN_REMOTE_TEST(remote_tls_keyring_reload_revokes_removed_keys);
    RUN_REMOTE_TEST(remote_tls_keyring_reload_enforces_the_size_limit_and_rekeys);
    RUN_REMOTE_TEST(remote_tls_keyring_revocation_survives_a_missed_change_event);
    RUN_REMOTE_TEST(remote_tls_keyring_attribution_does_not_leak_across_reused_slots);
    RUN_REMOTE_TEST(remote_tls_e2e_connect_auth_describe_spawn_undo_disconnect);
    RUN_REMOTE_TEST(remote_tls_unauthenticated_clients_closed_zero_doc_effect);
    RUN_REMOTE_TEST(remote_tls_auth_deadline_closes_idle_unauthenticated_client);
    RUN_REMOTE_TEST(remote_tls_auth_deadline_spares_authenticated_client);
    RUN_REMOTE_TEST(remote_tls_start_fails_closed_on_missing_certs_or_auth);
    RUN_REMOTE_TEST(remote_tls_rate_limit_denials_observable);
    RUN_REMOTE_TEST(remote_tls_message_rate_limits_an_authenticated_flood);
    RUN_REMOTE_TEST(remote_a_connection_without_a_table_row_is_refused_not_served_as_the_local_shell);
    RUN_REMOTE_TEST(remote_message_rate_is_off_unless_configured_and_on_by_default_under_the_cli);
#endif
#endif
TEST_MAIN_END()
