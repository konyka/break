#include "ui/myui_break.h"
#include "ui/myui_break_input.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/shader_io.h"
#include "mypal/break/my_pal_break.h"
#include "mypal/my_event.h"
#include "myr/my_vgcanvas_break_rhi.h"
#include "myr/my_vgcanvas_break_rhi_internal.h"
#include "myr/my_ui_metrics.h"
#include "myui/my_window.h"
#include "myui/my_window_manager.h"
#include "platform/input.h"
#include "platform/platform_text.h"
#include "ui/myui_break_damage.h"

struct BreakUI {
  Platform *platform;
  RHIDevice *device;
  my_pal_t *pal;
  my_pal_main_loop_t *loop;
  my_window_manager_t *wm;
  my_vgcanvas_t *vg;
  my_window_t *window;
  my_font_t *font;
  RHIOffscreenFBO surface_fbo;
  RHIPipeline composite_pipeline;
  RHISampler composite_sampler;
  u32 font_size;
  u32 logical_width, logical_height;
  u32 width, height; /* drawable pixels */
  u8 prev_keys[INPUT_MAX_KEYS];
  u64 prev_frame_number; /* InputState.frame_number seen by the last pump */
  f32 prev_mouse_x, prev_mouse_y;
  bool prev_has_mouse;
  bool surface_valid;
  bool present_partial_active;
  bool frame_partial_active;
  bool metrics_frame_open;
  u64 media_generation;
  RHICapabilities rhi_caps;
  my_dirty_rects_t *dirty_snapshots;
  size_t dirty_snapshot_capacity;
};

static char *break_ui_read_shader(const char *path, usize *out_len) {
  static const char *prefixes[] = {"", "engine/", "../engine/",
                                    "../../engine/"};
  const char *env = getenv("BREAK_SHADER_DIR");
  size_t i;
  if (env != NULL && env[0] != '\0') {
    char full_path[1024];
    snprintf(full_path, sizeof(full_path), "%s/%s", env, path);
    {
      char *source = shader_read_file(full_path, out_len);
      if (source != NULL) return source;
    }
  }
  for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
    char full_path[1024];
    snprintf(full_path, sizeof(full_path), "%s%s", prefixes[i], path);
    {
      char *source = shader_read_file(full_path, out_len);
      if (source != NULL) return source;
    }
  }
  return NULL;
}

static void break_ui_finish_metrics(BreakUI *ui, bool success) {
  if (ui == NULL || !ui->metrics_frame_open) return;
  if (success) {
    my_ui_metrics_end_frame();
  } else {
    my_ui_metrics_abort_frame();
  }
  ui->metrics_frame_open = false;
}

static RHIPipeline break_ui_create_composite_pipeline(RHIDevice *device) {
  usize vertex_len = 0;
  usize fragment_len = 0;
  char *vertex_source;
  char *fragment_source;
  RHIShader vertex_shader;
  RHIShader fragment_shader;
  RHIPipeline pipeline;
  RHIPipelineDesc desc;
  RHICapabilities caps;
  char vs_path[96], fs_path[96];
  /* 计划 E Task 7 F2：shader 源变体由 caps.shader_variant 契约决定。 */
  if (!rhi_device_get_capabilities(device, &caps) ||
      !shader_variant_path("shaders/post.vert", (RHIShaderVariant)caps.shader_variant, vs_path, sizeof(vs_path)) ||
      !shader_variant_path("shaders/post_tex.frag", (RHIShaderVariant)caps.shader_variant, fs_path, sizeof(fs_path))) {
    return RHI_HANDLE_NULL;
  }
  if (caps.shader_sidecar_paths) {
    /* D3D12: precompiled post_hlsl.vert + post_tex_hlsl.frag sidecars. */
    vertex_shader = rhi_shader_create_path(device, vs_path, false);
    fragment_shader = rhi_shader_create_path(device, fs_path, true);
  } else {
    vertex_source = break_ui_read_shader(vs_path, &vertex_len);
    fragment_source = break_ui_read_shader(fs_path, &fragment_len);
    if (vertex_source == NULL || fragment_source == NULL) {
      free(vertex_source);
      free(fragment_source);
      return RHI_HANDLE_NULL;
    }
    vertex_shader =
        rhi_shader_create(device, vertex_source, vertex_len, false);
    fragment_shader =
        rhi_shader_create(device, fragment_source, fragment_len, true);
    free(vertex_source);
    free(fragment_source);
  }
  if (!rhi_handle_valid(vertex_shader) || !rhi_handle_valid(fragment_shader)) {
    if (rhi_handle_valid(vertex_shader))
      rhi_shader_destroy(device, vertex_shader);
    if (rhi_handle_valid(fragment_shader))
      rhi_shader_destroy(device, fragment_shader);
    return RHI_HANDLE_NULL;
  }
  memset(&desc, 0, sizeof(desc));
  desc.vert = vertex_shader;
  desc.frag = fragment_shader;
  desc.no_vertex_input = true;
  desc.uses_textures = true;
  desc.depth_write_disable = true;
  desc.disable_culling = true;
  pipeline = rhi_pipeline_create(device, &desc);
  rhi_shader_destroy(device, vertex_shader);
  rhi_shader_destroy(device, fragment_shader);
  return pipeline;
}

static bool break_ui_create_surface_resources(BreakUI *ui, u32 width,
                                              u32 height, u32 sample_count) {
  RHISamplerDesc sampler_desc;
  ui->surface_fbo = rhi_offscreen_fbo_create_desc(
      ui->device, &(RHIOffscreenFBODesc){
          .width = width,
          .height = height,
          .color_format = RHI_FORMAT_R8G8B8A8_UNORM,
          .sample_count = sample_count});
  if (!rhi_handle_valid(ui->surface_fbo.fb)) {
    return false;
  }
  if (!rhi_handle_valid(ui->composite_pipeline)) {
    ui->composite_pipeline = break_ui_create_composite_pipeline(ui->device);
  }
  if (!rhi_handle_valid(ui->composite_sampler)) {
    memset(&sampler_desc, 0, sizeof(sampler_desc));
    sampler_desc.min_filter = RHI_FILTER_LINEAR;
    sampler_desc.mag_filter = RHI_FILTER_LINEAR;
    sampler_desc.wrap_u = RHI_WRAP_CLAMP_TO_EDGE;
    sampler_desc.wrap_v = RHI_WRAP_CLAMP_TO_EDGE;
    sampler_desc.wrap_w = RHI_WRAP_CLAMP_TO_EDGE;
    ui->composite_sampler = rhi_sampler_create(ui->device, &sampler_desc);
  }
  if (!rhi_handle_valid(ui->composite_pipeline) ||
      !rhi_handle_valid(ui->composite_sampler)) {
    if (rhi_handle_valid(ui->surface_fbo.fb)) {
      rhi_offscreen_fbo_destroy(ui->device, &ui->surface_fbo);
    }
    return false;
  }
  my_vgcanvas_break_rhi_set_target(ui->vg, &ui->surface_fbo);
  ui->surface_valid = false;
  return true;
}

static void break_ui_destroy_surface_resources(BreakUI *ui) {
  if (rhi_handle_valid(ui->surface_fbo.fb)) {
    rhi_offscreen_fbo_destroy(ui->device, &ui->surface_fbo);
  }
  if (rhi_handle_valid(ui->composite_pipeline)) {
    rhi_pipeline_destroy(ui->device, ui->composite_pipeline);
    ui->composite_pipeline = RHI_HANDLE_NULL;
  }
  if (rhi_handle_valid(ui->composite_sampler)) {
    rhi_sampler_destroy(ui->device, ui->composite_sampler);
    ui->composite_sampler = RHI_HANDLE_NULL;
  }
  ui->surface_valid = false;
}

static bool break_ui_ensure_dirty_snapshots(BreakUI *ui, size_t count) {
  my_dirty_rects_t *snapshots;
  if (ui == NULL) {
    return false;
  }
  if (count <= ui->dirty_snapshot_capacity) {
    return true;
  }
  if (count > SIZE_MAX / sizeof(*snapshots)) {
    return false;
  }
  snapshots = (my_dirty_rects_t *)realloc(
      ui->dirty_snapshots, count * sizeof(my_dirty_rects_t));
  if (snapshots == NULL) {
    return false;
  }
  ui->dirty_snapshots = snapshots;
  ui->dirty_snapshot_capacity = count;
  return true;
}

static void break_ui_invalidate_all_windows(my_window_manager_t *wm) {
  size_t i;
  if (wm == NULL) {
    return;
  }
  for (i = 0; i < my_darray_size(wm->windows); i++) {
    my_window_t *win = (my_window_t *)my_darray_get(wm->windows, i);
    my_widget_invalidate((my_widget_t *)win, NULL);
  }
}

static bool break_input_key_down(void *user, u32 key) {
  return input_key_down((InputState *)user, (i32)key);
}

static uint8_t break_modifiers(InputState *input) {
  return (uint8_t)break_ui_modifiers_from(break_input_key_down, input);
}

static void send_event(BreakUI *ui, my_event_t event) {
  if (ui->wm != NULL) {
    (void)my_window_manager_dispatch_surface_event(ui->wm, &event);
  } else {
    (void)my_window_on_pal_event(ui->window, &event);
  }
}

static void pump_keys(BreakUI *ui, InputState *input, bool new_frame) {
  u32 i;
  uint8_t modifiers = break_modifiers(input);
  bool ime_enabled = platform_ime_is_enabled(ui->platform);
  for (i = 0; i < INPUT_MAX_KEYS; i++) {
    uint8_t now = input->keys[i];
    uint8_t prev = ui->prev_keys[i];
    bool down[2];
    u32 n;
    u32 k;
    uint32_t key;
    /* skip BEFORE recording the edge: pump_mouse owns the mouse slots'
     * prev state, and updating it here hid every press and release */
    if (!break_ui_key_slot_is_keyboard(i)) continue;
    n = break_ui_key_edge_events(prev, now, new_frame, down);
    ui->prev_keys[i] = now;
    if (n == 0u ||
        !break_ui_should_dispatch_key((i32)i, modifiers, ime_enabled)) {
      continue;
    }
    key = break_ui_map_key((i32)i);
    if (key == MY_KEY_UNKNOWN) continue;
    for (k = 0u; k < n; k++) {
      my_event_t e =
          my_event_init(down[k] ? MY_EVENT_KEY_DOWN : MY_EVENT_KEY_UP);
      e.u.key.key = key;
      e.u.key.modifiers = modifiers;
      send_event(ui, e);
    }
  }
}

static void pump_mouse(BreakUI *ui, InputState *input, u64 last_frame) {
  bool new_frame = input->frame_number != last_frame;
  int32_t wheel_rows;
  float scale = platform_get_input_scale(ui->platform);
  float mouse_x;
  float mouse_y;
  uint8_t mods = break_modifiers(input);
  if (scale <= 0.0f) scale = 1.0f;
  mouse_x = input->mouse_x / scale;
  mouse_y = input->mouse_y / scale;
  if (!ui->prev_has_mouse) {
    ui->prev_has_mouse = input->has_mouse_pos;
    ui->prev_mouse_x = mouse_x;
    ui->prev_mouse_y = mouse_y;
  }
  if (input->has_mouse_pos &&
      (mouse_x != ui->prev_mouse_x || mouse_y != ui->prev_mouse_y ||
       !ui->prev_has_mouse)) {
    my_event_t e = my_event_init(MY_EVENT_POINTER_MOVE);
    e.u.pointer.x = (int32_t)mouse_x;
    e.u.pointer.y = (int32_t)mouse_y;
    e.u.pointer.modifiers = mods;
    send_event(ui, e);
    ui->prev_mouse_x = mouse_x;
    ui->prev_mouse_y = mouse_y;
    ui->prev_has_mouse = true;
  }
  for (u32 i = 0; i < 5; i++) {
    u32 key = INPUT_MOUSE_LEFT + i;
    bool down[2];
    u32 n = break_ui_key_edge_events(ui->prev_keys[key], input->keys[key],
                                     new_frame, down);
    u32 k;
    ui->prev_keys[key] = input->keys[key];
    for (k = 0u; k < n; k++) {
      my_event_t e = my_event_init(down[k] ? MY_EVENT_POINTER_DOWN
                                           : MY_EVENT_POINTER_UP);
      e.u.pointer.x = (int32_t)mouse_x;
      e.u.pointer.y = (int32_t)mouse_y;
      e.u.pointer.button = break_ui_map_mouse_button(key);
      e.u.pointer.modifiers = mods;
      send_event(ui, e);
    }
  }
  wheel_rows = break_ui_wheel_event_rows(&last_frame, input->frame_number,
                                         input->scroll_dx, input->scroll_dy);
  if (wheel_rows != 0) {
    my_event_t e = my_event_init(MY_EVENT_POINTER_WHEEL);
    e.u.pointer.x = (int32_t)mouse_x;
    e.u.pointer.y = (int32_t)mouse_y;
    e.u.pointer.delta = wheel_rows;
    e.u.pointer.modifiers = mods;
    send_event(ui, e);
  }
}

/* BreakUI on-open hook: the shared RHI vgcanvas is borrowed, so every
 * window the manager opens paints into the same buffer (paint order =
 * stack order, bottom first). Dialogs also inherit the main font and are
 * centered over the window below (Break PAL move is a no-op). */
static void break_ui_on_window_open(struct my_window_manager_t *wm,
                                    struct my_window_t *win, void *ctx) {
  BreakUI *ui = (BreakUI *)ctx;
  size_t n;
  (void)wm;
  if (ui == NULL || win == NULL) {
    return;
  }
  my_window_set_vgcanvas(win, ui->vg);
  if (ui->font != NULL) {
    my_window_set_font(win, ui->font, ui->font_size);
  }
  n = my_darray_size(wm->windows);
  if (win->modal && n >= 2) {
    my_window_t *below = (my_window_t *)my_darray_get(wm->windows, n - 2);
    my_widget_t *below_root = (my_widget_t *)below;
    my_widget_t *root = (my_widget_t *)win;
    my_rect_t bounds = root->rect;
    bounds.x = my_rect_center_axis_i32(
        below_root->rect.x, below_root->rect.w, root->rect.w);
    bounds.y = my_rect_center_axis_i32(
        below_root->rect.y, below_root->rect.h, root->rect.h);
    (void)my_widget_set_rect(root, &bounds);
    (void)my_pal_window_move(win->pal_window, bounds.x, bounds.y);
  }
}

static void pump_text(BreakUI *ui) {
  PlatformTextEvent events[8];
  u32 n = platform_poll_text(ui->platform, events, 8);
  for (u32 i = 0; i < n; i++) {
    my_event_t e;
    if (events[i].type == PLATFORM_TEXT_COMMIT) {
      e = my_event_init(MY_EVENT_IME_COMMIT);
      e.u.ime.text = platform_text_event_utf8(&events[i]);
      e.u.ime.cursor = events[i].cursor;
      send_event(ui, e);
    } else if (events[i].type == PLATFORM_TEXT_DELETE_SURROUNDING) {
      e = my_event_init(MY_EVENT_IME_DELETE_SURROUNDING);
      e.u.ime.before = events[i].before;
      e.u.ime.after = events[i].after;
      send_event(ui, e);
    } else {
      e = my_event_init(MY_EVENT_IME_PREEDIT);
      e.u.ime.text = platform_text_event_utf8(&events[i]);
      e.u.ime.cursor = events[i].cursor;
      send_event(ui, e);
    }
    platform_text_event_destroy(&events[i]);
  }
}

bool break_ui_init_with_fonts(BreakUI *ui, Platform *platform,
                              RHIDevice *device,
                              const my_font_source_t *font_sources,
                              size_t font_source_count, u32 width,
                              u32 height) {
  if (ui == NULL || platform == NULL || device == NULL ||
      !break_ui_dimensions_fit_myui(width, height)) {
    return false;
  }
  memset(ui, 0, sizeof(*ui));
  ui->platform = platform;
  ui->device = device;
  (void)rhi_device_get_capabilities(device, &ui->rhi_caps);
  ui->logical_width = width;
  ui->logical_height = height;
  platform_get_drawable_size(platform, &ui->width, &ui->height);
  if (ui->width == 0 || ui->height == 0) {
    ui->width = width;
    ui->height = height;
  }
  ui->pal = my_pal_break_create(NULL, platform, device);
  if (ui->pal == NULL) {
    break_ui_shutdown(ui);
    return false;
  }
  ui->loop = my_pal_main_loop_create(ui->pal);
  if (ui->loop == NULL) {
    break_ui_shutdown(ui);
    return false;
  }
  ui->window = my_window_create(NULL, ui->pal, (int32_t)width, (int32_t)height,
                                "break-ui");
  if (ui->window == NULL) {
    break_ui_shutdown(ui);
    return false;
  }
  ui->vg = my_vgcanvas_break_rhi_create(NULL, device, ui->width, ui->height);
  if (ui->vg == NULL) {
    break_ui_shutdown(ui);
    return false;
  }
  if (!break_ui_create_surface_resources(ui, ui->width, ui->height, 1u)) {
    break_ui_shutdown(ui);
    return false;
  }
  my_window_set_vgcanvas(ui->window, ui->vg);
  if (font_sources != NULL && font_source_count > 0) {
    ui->font = my_font_create_chain_ex(NULL, font_sources, font_source_count,
                                       256);
  }
  if (ui->font == NULL) {
    /* Only printable ASCII renders with this font; make the downgrade
     * visible instead of silently showing placeholder glyphs. */
    if (font_sources != NULL && font_source_count > 0) {
      LOG_WARN("UI: no font in the chain could be loaded; using the built-in "
               "8x8 ASCII bitmap font (non-ASCII text will not render)");
    } else {
      LOG_WARN("UI: no font given; using the built-in 8x8 ASCII bitmap font "
               "(non-ASCII text will not render)");
    }
    ui->font = my_font_bitmap_create(NULL);
  }
  if (ui->font != NULL) {
    my_window_set_font(ui->window, ui->font, 16);
    ui->font_size = 16;
  }
  ui->wm = my_window_manager_create(NULL, ui->pal, ui->loop);
  if (ui->wm == NULL) {
    break_ui_shutdown(ui);
    return false;
  }
  my_window_manager_set_auto_paint(ui->wm, false);
  my_window_manager_set_on_open(ui->wm, break_ui_on_window_open, ui);
  if (my_window_manager_open(ui->wm, ui->window) != MY_RET_OK) {
    break_ui_shutdown(ui);
    return false;
  }
  ui->media_generation = platform_get_media_generation(platform);
  return true;
}

bool break_ui_init(BreakUI *ui, Platform *platform, RHIDevice *device,
                   const char *font_path, u32 width, u32 height) {
  my_font_source_t source;

  if (font_path == NULL) {
    return break_ui_init_with_fonts(ui, platform, device, NULL, 0, width,
                                    height);
  }
  source.path = font_path;
  source.face_index = 0;
  return break_ui_init_with_fonts(ui, platform, device, &source, 1, width,
                                  height);
}

void break_ui_shutdown(BreakUI *ui) {
  if (ui == NULL) return;
  break_ui_finish_metrics(ui, false);
  if (ui->wm != NULL) {
    my_window_manager_destroy(ui->wm);
    ui->wm = NULL;
  }
  if (ui->window != NULL) {
    my_object_unref((void *)ui->window);
    ui->window = NULL;
  }
  if (ui->vg != NULL) {
    my_vgcanvas_destroy(ui->vg);
    ui->vg = NULL;
  }
  free(ui->dirty_snapshots);
  ui->dirty_snapshots = NULL;
  ui->dirty_snapshot_capacity = 0;
  break_ui_destroy_surface_resources(ui);
  if (ui->font != NULL) {
    my_font_destroy(ui->font);
    ui->font = NULL;
  }
  if (ui->loop != NULL) {
    my_pal_main_loop_destroy(ui->loop);
    ui->loop = NULL;
  }
  if (ui->pal != NULL) {
    my_pal_destroy(ui->pal);
    ui->pal = NULL;
  }
}

void break_ui_pump(BreakUI *ui) {
  InputState *input;
  u64 last_frame;
  if (ui == NULL || ui->platform == NULL || ui->window == NULL) return;
  (void)my_pal_break_pump(ui->loop);
  break_ui_refresh_media(ui);
  input = platform_input(ui->platform);
  last_frame = ui->prev_frame_number;
  ui->prev_frame_number = input->frame_number;
  pump_keys(ui, input, input->frame_number != last_frame);
  pump_mouse(ui, input, last_frame);
  pump_text(ui);
}

void break_ui_refresh_media(BreakUI *ui) {
  u64 generation;
  bool changed;
  my_ret_t ret;
  if (ui == NULL || ui->platform == NULL || ui->wm == NULL) return;
  generation = platform_get_media_generation(ui->platform);
  if (generation == 0u || generation == ui->media_generation) return;
  ret = my_window_manager_refresh_media_ex(ui->wm, &changed);
  if (ret == MY_RET_OK) ui->media_generation = generation;
}

RHICmdBuffer *break_ui_frame_begin(BreakUI *ui, u32 width, u32 height,
                                   bool *out_skip, bool *out_partial) {
  RHIPresentRect damage[RHI_MAX_PRESENT_DAMAGE_RECTS];
  break_ui_present_frame_decision_t decision;
  u32 damage_count = 0u;
  bool partial = false;
  RHICmdBuffer *cmd;

  if (out_skip != NULL) *out_skip = false;
  if (out_partial != NULL) *out_partial = false;
  if (ui != NULL) break_ui_finish_metrics(ui, false);
  if (ui == NULL || ui->device == NULL ||
      !break_ui_dimensions_fit_myui(width, height)) {
    return NULL;
  }
  if (ui->present_partial_active &&
      !break_ui_get_present_damage(ui, width, height, damage,
                                   RHI_MAX_PRESENT_DAMAGE_RECTS,
                                   &damage_count)) {
    damage[0] = (RHIPresentRect){0, 0, width, height};
    damage_count = 1u;
  }
  if (!ui->present_partial_active) {
    damage[0] = (RHIPresentRect){0, 0, width, height};
    damage_count = 1u;
  }
  if (!break_ui_present_frame_decide(
          ui->present_partial_active, ui->surface_valid,
          ui->rhi_caps.present_target_preserved,
          ui->rhi_caps.present_damage_supported,
          ui->rhi_caps.present_buffer_age_supported, damage, damage_count,
          width, height, &decision)) {
    break_ui_finish_metrics(ui, false);
    return NULL;
  }
  if (decision.mode == BREAK_UI_PRESENT_FRAME_SKIP) {
    break_ui_finish_metrics(ui, false);
    ui->frame_partial_active = false;
    if (out_skip != NULL) *out_skip = true;
    return NULL;
  }
  if (decision.mode == BREAK_UI_PRESENT_FRAME_PARTIAL) {
    cmd = rhi_frame_begin_damage(ui->device, damage, damage_count, &partial);
  } else {
    cmd = rhi_frame_begin(ui->device);
  }
  ui->frame_partial_active = cmd != NULL && partial;
  if (cmd != NULL) {
    /* Keep layout, damage and nested canvas work in one host frame. */
    break_ui_finish_metrics(ui, false);
    my_ui_metrics_begin_frame();
    ui->metrics_frame_open = true;
  } else {
    break_ui_finish_metrics(ui, false);
  }
  if (out_partial != NULL) *out_partial = ui->frame_partial_active;
  return cmd;
}

my_ret_t break_ui_set_antialias_level(BreakUI *ui, int level) {
  my_vgcanvas_capabilities_t caps;
  int pending;
  if (ui == NULL || ui->vg == NULL) return MY_RET_INVALID_PARAMS;
  pending = my_vgcanvas_break_rhi_pending_antialias_level(ui->vg);
  if (pending >= 0 && my_vgcanvas_get_capabilities(ui->vg, &caps) == MY_RET_OK &&
      my_vgcanvas_break_rhi_pending_after_request(
          (int)caps.active_antialias_level, pending, level) < 0) {
    my_vgcanvas_break_rhi_cancel_pending_antialias_level(ui->vg);
  }
  return my_vgcanvas_set_antialias_level(ui->vg, level);
}

void break_ui_render(BreakUI *ui, RHICmdBuffer *cmd, u32 width, u32 height) {
  u32 logical_width = 0;
  u32 logical_height = 0;
  bool drawable_changed;
  bool logical_changed;
  bool force_full_composite;
  my_dirty_rects_t composite_damage;
  bool composite_damage_available = false;
  bool metrics_success = true;
  break_ui_surface_composite_decision_t composite_decision;
  /* The injected canvas is resized here; windows only receive the layout
   * resize event and never destroy or resize the shared RHI target. */
  if (ui == NULL || ui->window == NULL || ui->vg == NULL || cmd == NULL ||
      !break_ui_dimensions_fit_myui(width, height)) {
    break_ui_finish_metrics(ui, false);
    return;
  }
  my_dirty_rects_init(&composite_damage);
  force_full_composite = !ui->surface_valid;
  platform_get_logical_size(ui->platform, &logical_width, &logical_height);
  if (logical_width == 0 || logical_height == 0) {
    logical_width = ui->logical_width;
    logical_height = ui->logical_height;
  }
  drawable_changed = width != ui->width || height != ui->height;
  logical_changed = logical_width != ui->logical_width ||
                    logical_height != ui->logical_height;
  if (drawable_changed) {
    u32 sample_count = ui->surface_fbo.sample_count;
    int pending_level =
        my_vgcanvas_break_rhi_pending_antialias_level(ui->vg);
    RHIOffscreenFBO old_fbo = ui->surface_fbo;
    RHIOffscreenFBO candidate = rhi_offscreen_fbo_create_desc(
        ui->device, &(RHIOffscreenFBODesc){
            .width = width,
            .height = height,
            .color_format = RHI_FORMAT_R8G8B8A8_UNORM,
            .sample_count = sample_count});
    if (!rhi_handle_valid(candidate.fb)) {
      break_ui_finish_metrics(ui, false);
      return;
    }
    ui->surface_fbo = candidate;
    my_vgcanvas_break_rhi_set_target_preserve_pending(
        ui->vg, &ui->surface_fbo, pending_level);
    my_vgcanvas_break_rhi_resize(ui->vg, width, height);
    ui->width = width;
    ui->height = height;
    if (rhi_handle_valid(old_fbo.fb)) {
      rhi_offscreen_fbo_destroy(ui->device, &old_fbo);
    }
    ui->surface_valid = false;
    force_full_composite = true;
  }
  {
    int pending_level = my_vgcanvas_break_rhi_pending_antialias_level(ui->vg);
    if (pending_level >= 0) {
      u32 sample_count = my_vgcanvas_break_rhi_sample_count_for_aa_level(
          pending_level);
      RHIOffscreenFBO old_fbo = ui->surface_fbo;
      RHIOffscreenFBO candidate = rhi_offscreen_fbo_create_desc(
          ui->device, &(RHIOffscreenFBODesc){
              .width = ui->width,
              .height = ui->height,
              .color_format = RHI_FORMAT_R8G8B8A8_UNORM,
              .sample_count = sample_count});
      if (rhi_handle_valid(candidate.fb)) {
        ui->surface_fbo = candidate;
        my_vgcanvas_break_rhi_set_target(ui->vg, &ui->surface_fbo);
        ui->surface_valid = false;
        break_ui_invalidate_all_windows(ui->wm);
        force_full_composite = true;
        if (rhi_handle_valid(old_fbo.fb)) {
          rhi_offscreen_fbo_destroy(ui->device, &old_fbo);
        }
      }
    }
  }
  if (logical_changed) {
    ui->logical_width = logical_width;
    ui->logical_height = logical_height;
    {
      my_event_t e = my_event_init(MY_EVENT_RESIZE);
      e.u.resize.w = (int32_t)logical_width;
      e.u.resize.h = (int32_t)logical_height;
      if (ui->wm != NULL) {
        (void)my_window_manager_resize_surface(ui->wm, (int32_t)logical_width,
                                               (int32_t)logical_height);
      } else {
        (void)my_window_on_pal_event(ui->window, &e);
      }
    }
  }
  if (ui->wm != NULL) {
    (void)my_window_manager_refresh_scales(ui->wm);
  } else {
    (void)my_window_refresh_scale(ui->window);
  }
  my_vgcanvas_break_rhi_set_cmd(ui->vg, cmd);
  if (ui->wm != NULL) {
    my_window_t** windows = NULL;
    size_t n = 0;
    uint64_t epoch;
    my_dirty_rects_t damage;
    size_t i;
    if (my_window_manager_snapshot_windows(ui->wm, &windows, &n) !=
        MY_RET_OK) {
      break_ui_finish_metrics(ui, false);
      return;
    }
    if (n == 0) {
      ui->surface_valid = false;
      my_window_manager_release_snapshot(ui->wm, windows, n);
      goto composite_surface;
    }
    epoch = my_window_manager_windows_epoch(ui->wm);
    /* auto-paint is off here, so this frame loop advances CSS motion
     * clocks itself before damage is collected */
    (void)my_window_manager_tick_style_clocks(ui->wm);
    for (i = 0; i < n; i++) {
      if (my_window_prepare_layout(windows[i]) != MY_RET_OK) {
        my_window_manager_release_snapshot(ui->wm, windows, n);
        break_ui_finish_metrics(ui, false);
        return;
      }
      if (my_window_manager_windows_epoch(ui->wm) != epoch) {
        ui->surface_valid = false;
        break_ui_invalidate_all_windows(ui->wm);
        my_window_manager_release_snapshot(ui->wm, windows, n);
        goto composite_surface;
      }
    }
    break_ui_collect_surface_damage_for_windows(windows, n, &damage);
    composite_damage_available = true;
    if (my_dirty_rects_count(&damage) > 0) {
      if (!break_ui_ensure_dirty_snapshots(ui, n)) {
        my_window_manager_release_snapshot(ui->wm, windows, n);
        break_ui_finish_metrics(ui, false);
        return;
      }
      break_ui_expand_surface_damage_for_windows(windows, n, &damage);
      composite_damage = damage;
      for (i = 0; i < n; i++) {
        ui->dirty_snapshots[i] = windows[i]->dirty;
      }
      if (ui->surface_valid) {
        rhi_offscreen_fbo_bind_load(cmd, &ui->surface_fbo);
      } else {
        rhi_offscreen_fbo_bind(cmd, &ui->surface_fbo);
        rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 0.0f);
      }
      if (my_vgcanvas_begin_frame(ui->vg,
                                  my_dirty_rects_get(&damage, 0)) == MY_RET_OK) {
        bool frame_ok = true;
        for (i = 0; i < n; i++) {
          if (my_window_manager_windows_epoch(ui->wm) != epoch ||
              my_window_record_dirty(windows[i]) != MY_RET_OK) {
            frame_ok = false;
            break;
          }
        }
        if (my_window_manager_windows_epoch(ui->wm) != epoch ||
            my_vgcanvas_end_frame(ui->vg) != MY_RET_OK) {
          frame_ok = false;
        }
        if (frame_ok) {
          ui->surface_valid = true;
        } else {
          metrics_success = false;
          break_ui_restore_surface_dirty_for_windows(windows, n,
                                                     ui->dirty_snapshots);
          ui->surface_valid = false;
          break_ui_invalidate_all_windows(ui->wm);
        }
      } else {
        metrics_success = false;
        break_ui_restore_surface_dirty_for_windows(windows, n,
                                                   ui->dirty_snapshots);
        ui->surface_valid = false;
        break_ui_invalidate_all_windows(ui->wm);
      }
      rhi_offscreen_fbo_unbind(cmd, width, height);
    }
    my_window_manager_release_snapshot(ui->wm, windows, n);
  } else {
    my_window_paint(ui->window);
  }
composite_surface:
  if (ui->surface_valid) {
    if (ui->frame_partial_active) {
      RHIPresentRect effective_damage[RHI_MAX_PRESENT_DAMAGE_RECTS];
      u32 effective_count = 0u;
      u32 i;
      if (rhi_frame_get_damage(ui->device, effective_damage,
                               RHI_MAX_PRESENT_DAMAGE_RECTS,
                               &effective_count)) {
        for (i = 0u; i < effective_count; ++i) {
          my_rect_t rect;
          if (break_ui_drawable_damage_to_logical(
                  &effective_damage[i], ui->logical_width,
                  ui->logical_height, width, height, &rect)) {
            (void)my_dirty_rects_add(&composite_damage, &rect);
          }
        }
        composite_damage_available = true;
      }
    }
    break_ui_surface_composite_options_t composite_options = {
        .logical_width = ui->logical_width,
        .logical_height = ui->logical_height,
        .drawable_width = width,
        .drawable_height = height,
        .retained_surface_valid = ui->surface_valid,
        .present_target_preserved =
            ui->rhi_caps.present_target_preserved && ui->frame_partial_active &&
            !force_full_composite,
        .present_damage_supported = ui->rhi_caps.present_damage_supported,
        .scissor_supported = ui->rhi_caps.scissor_supported};
    if (!composite_damage_available) {
      my_dirty_rects_init(&composite_damage);
    }
    (void)break_ui_surface_composite_decide(
        &composite_damage, &composite_options, &composite_decision);
    if (composite_decision.mode == BREAK_UI_COMPOSITE_SKIP) goto metrics_done;
    if (composite_decision.mode == BREAK_UI_COMPOSITE_PARTIAL) {
      rhi_cmd_set_scissor_top_left(cmd, composite_decision.scissor.x,
                                   composite_decision.scissor.y,
                                   composite_decision.scissor.w,
                                   composite_decision.scissor.h);
    } else {
      rhi_cmd_set_scissor_top_left(cmd, 0, 0, width, height);
    }
    rhi_cmd_bind_pipeline(cmd, ui->composite_pipeline);
    rhi_cmd_bind_texture(cmd, ui->surface_fbo.color_tex,
                         ui->composite_sampler, 0);
    rhi_cmd_draw(cmd, 3, 1);
    if (composite_decision.mode == BREAK_UI_COMPOSITE_PARTIAL) {
      rhi_cmd_set_scissor_top_left(cmd, 0, 0, width, height);
    }
  }
metrics_done:
  break_ui_finish_metrics(ui, metrics_success);
}

bool break_ui_get_present_damage(BreakUI *ui, u32 width, u32 height,
                                 RHIPresentRect *rects, u32 capacity,
                                 u32 *out_count) {
  my_dirty_rects_t damage;
  break_ui_damage_scissor_t scissor;

  if (out_count == NULL || ui == NULL || ui->platform == NULL ||
      ui->vg == NULL || !break_ui_dimensions_fit_myui(width, height)) {
    return false;
  }
  *out_count = 0u;
  if (rects == NULL && capacity != 0u) return false;
  {
    u32 logical_width = 0u;
    u32 logical_height = 0u;
    platform_get_logical_size(ui->platform, &logical_width, &logical_height);
    if (ui->width != width || ui->height != height ||
        (logical_width != 0u && logical_height != 0u &&
         (logical_width != ui->logical_width ||
          logical_height != ui->logical_height)) ||
        my_vgcanvas_break_rhi_pending_antialias_level(ui->vg) >= 0) {
      if (capacity == 0u || rects == NULL) return false;
      rects[0] = (RHIPresentRect){0, 0, width, height};
      *out_count = 1u;
      return true;
    }
  }
  if (!ui->surface_valid) {
    if (capacity == 0u || rects == NULL) return false;
    rects[0] = (RHIPresentRect){0, 0, width, height};
    *out_count = 1u;
    return true;
  }
  break_ui_collect_surface_damage(ui->wm, &damage);
  if (my_dirty_rects_count(&damage) == 0u) return true;
  break_ui_expand_surface_damage(ui->wm, &damage);
  if (capacity == 0u ||
      !break_ui_damage_to_drawable_scissor(
          &damage, ui->logical_width, ui->logical_height, width, height,
          &scissor)) {
    return false;
  }
  rects[0] = (RHIPresentRect){(i32)scissor.x, (i32)scissor.y, scissor.w,
                              scissor.h};
  *out_count = 1u;
  return true;
}

void break_ui_set_present_partial(BreakUI *ui, bool enabled) {
  if (ui != NULL) ui->present_partial_active = enabled;
}

void *break_ui_window(BreakUI *ui) {
  return ui != NULL ? my_window_widget(ui->window) : NULL;
}

BreakUI *break_ui_create(void) {
  return (BreakUI *)calloc(1, sizeof(BreakUI));
}

void break_ui_destroy(BreakUI *ui) {
  if (ui == NULL) return;
  break_ui_shutdown(ui);
  free(ui);
}

struct my_window_t *break_ui_get_window(BreakUI *ui) {
  return ui != NULL ? ui->window : NULL;
}

struct my_window_manager_t *break_ui_get_window_manager(BreakUI *ui) {
  return ui != NULL ? ui->wm : NULL;
}

struct my_pal_t *break_ui_get_pal(BreakUI *ui) {
  return ui != NULL ? ui->pal : NULL;
}

struct my_pal_main_loop_t *break_ui_get_loop(BreakUI *ui) {
  return ui != NULL ? ui->loop : NULL;
}
