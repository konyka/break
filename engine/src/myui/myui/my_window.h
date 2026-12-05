/**
 * @file my_window.h
 * @brief Top-level window: a root widget bound to a PAL window.
 *
 * A window owns its PAL window and a vgcanvas (software backend over the
 * PAL window's lcd by default; injectable for tests). Dirty rects from
 * my_widget_invalidate() collect here (the root's dirty_sink); painting
 * redraws only the dirty regions.
 */
#ifndef MY_WINDOW_H
#define MY_WINDOW_H

#include "mypal/my_pal.h"
#include "myui/my_event_dispatch.h"
#include "myui/my_css.h"

struct my_window_manager_t;
struct my_ui_command_scope_t;

typedef void (*my_window_close_listener_t)(void* ctx);
typedef void (*my_window_close_context_destroy_fn_t)(void* ctx);

/** @brief GPU backends selectable through my_window_enable_gpu (M25a). */
typedef enum my_gpu_backend_t {
  MY_GPU_AUTO = 0, /**< try GLES2 -> OPENGL -> VULKAN, else stay soft */
  MY_GPU_SOFT,     /**< CPU rasterizer (always available) */
  MY_GPU_GLES2,    /**< OpenGL ES 2.0 (most mature GL path) */
  MY_GPU_OPENGL,   /**< desktop OpenGL (compat profile, GLSL 1.20) */
  MY_GPU_VULKAN    /**< Vulkan canvas: WSI, or offscreen -> lcd on surfaceless PALs */
} my_gpu_backend_t;

/** @brief Top-level window (IS-A widget: embed as first member). */
typedef struct my_window_t {
  my_widget_t base;                  /**< root widget of the window */
  const my_allocator_t* allocator;
  my_pal_t* pal;                     /**< borrowed */
  my_pal_main_loop_t* loop;          /**< borrowed; set by wm open (M8c) */
  my_pal_window_t* pal_window;       /**< owned */
  my_vgcanvas_t* vg;                 /**< soft backend, or injected (tests) */
  bool vg_owned;
  my_pal_gl_t* gl;                   /**< GL mount when GL enabled (M10c) */
  bool gl_owned;
  void* undo_manager;      /**< retained my_undo_manager_t (M11b) */
  float scale;             /**< cached display scale (M12c HiDPI) */
  my_color_t bg_color;
  my_theme_t* theme;                 /**< active theme */
  bool theme_owned;
  my_theme_t* css_base_theme;        /**< baseline before responsive CSS */
  char* css_source;                  /**< owned responsive CSS source */
  my_css_media_context_ex_t css_media_context;
  bool css_media_context_valid;
  my_font_t* font;                   /**< borrowed default font */
  int32_t font_size;
  my_dirty_rects_t dirty;            /**< frame dirty collector (sink) */
  my_event_dispatcher_t dispatcher;
  bool modal;
  bool scrim; /**< paint a translucent veil (modal dialog above, M13c) */
  my_widget_t* tip_target;  /**< weak: hovered widget owning a tooltip */
  my_widget_t* tip_widget;  /**< ours while shown (floating tip, M13c) */
  uint32_t tip_timer;       /**< pending hover timer id, 0 = none */
  int32_t tip_x;            /**< cursor pos at hover start (window space) */
  int32_t tip_y;
  my_cursor_t cursor; /**< last shape applied via the pal (M21a; the
                       * dispatcher's hover tracking drives it) */
  char* title;       /**< owned copy (M16: CSD bar text) */
  struct my_window_manager_t* wm; /**< weak: set by wm open (M16) */
  my_darray_t* close_listeners; /**< owned lifecycle listener records */
  uint32_t close_listener_next_id;
  bool close_notified;
  bool csd;                 /**< client-side decoration active (M16) */
  my_widget_t* csd_content; /**< CSD content container (weak; the root
                             * holds the tree ref) */
  my_gpu_backend_t gpu_backend; /**< active backend (M25a/b; SOFT init) */
  struct my_ui_command_scope_t* command_scope; /**< owned async lifetime */
} my_window_t;

/** @brief Create a window (hidden) of w x h with the given title. */
my_window_t* my_window_create(const my_allocator_t* allocator, my_pal_t* pal,
                              int32_t w, int32_t h, const char* title);

/** @brief Retain the window scope for commands tied to its lifetime. */
struct my_ui_command_scope_t* my_window_command_scope_ref(my_window_t* win);

uint32_t my_window_add_close_listener(my_window_t* win,
                                      my_window_close_listener_t callback,
                                      void* ctx);
/** @brief Register a close listener whose context is released exactly once. */
uint32_t my_window_add_close_listener_owned(
    my_window_t* win, my_window_close_listener_t callback, void* ctx,
    my_window_close_context_destroy_fn_t destroy_ctx);
/** @brief Register a close listener guarded by an invalidatable lease. */
uint32_t my_window_add_close_listener_lease(
    my_window_t* win, my_window_close_listener_t callback,
    my_emitter_context_lease_t* lease);
my_ret_t my_window_remove_close_listener(my_window_t* win, uint32_t id);
void my_window_notify_closed(my_window_t* win);

/**
 * @brief The widget apps add children to. In CSD mode (M16: the port's
 * compositor provides no decoration) this is the borrowed content container
 * BELOW the built-in title bar; otherwise the window root itself.
 * Window internals (paint/hit/dispatch) always operate on the root. Callers
 * must not unref the returned widget.
 */
static inline my_widget_t* my_window_widget(my_window_t* win) {
  return win->csd && win->csd_content != NULL ? win->csd_content
                                              : (my_widget_t*)win;
}

/** @brief my_widget_tick_style_clocks over the window's widget tree. */
size_t my_window_tick_style_clocks(my_window_t* win, double now_ms);

/**
 * @brief Paint if dirty: relayout when needed, then for each dirty rect
 * clip and repaint the tree; commits dirty consumption only after the canvas
 * frame succeeds. No-op when clean.
 */
void my_window_paint(my_window_t* win);

/**
 * @brief Synchronize the canvas with the PAL's current content scale.
 *
 * A scale change preserves logical layout coordinates, reapplies the canvas
 * configuration, and invalidates the full logical window. The caller owns
 * resizing any injected drawable target before the next paint.
 * @return true only when the effective scale changed.
 */
bool my_window_refresh_scale(my_window_t* win);

/**
 * @brief Settle pending measurement/layout passes before damage collection.
 *
 * Layout callbacks may request one follow-up pass when content-driven geometry
 * changes affect an ancestor. Shared-surface compositors must call this before
 * collecting cross-window damage.
 */
my_ret_t my_window_prepare_layout(my_window_t* win);

/**
 * @brief Record this window's dirty regions into an already-open vgcanvas
 * frame, then clear them. Used by shared-surface compositors to batch a whole
 * logical window stack into one GPU submission. The compositor must call
 * my_window_refresh_scale() and my_window_prepare_layout() before collecting
 * damage when scale or content-driven geometry may have changed. On failure,
 * the window keeps its dirty regions pending.
 */
my_ret_t my_window_record_dirty(my_window_t* win);

/**
 * @brief Merge a previously staged dirty snapshot back into this window.
 *
 * Existing dirty regions are preserved, so invalidation raised while a
 * previous frame was being painted is not lost during compositor rollback.
 */
void my_window_restore_dirty(my_window_t* win,
                             const my_dirty_rects_t* snapshot);

/**
 * @brief Route one PAL event (PAINT/RESIZE/POINTER_x/KEY_x) into the
 * window. Paints immediately when the dispatch left the window dirty.
 */
my_ret_t my_window_on_pal_event(my_window_t* win, const my_event_t* event);

/**
 * @brief The pal of the window at the root of widget's tree (NULL when
 * the widget is not under a my_window root).
 */
my_pal_t* my_window_pal_of_widget(my_widget_t* widget);

/** @brief The main loop of the window at the root (NULL when unknown). */
my_pal_main_loop_t* my_window_loop_of_widget(my_widget_t* widget);

/** @brief The window's default font for a widget (see my_window.c). */
void my_window_font_of_widget(my_widget_t* widget, my_font_t** font,
                              int32_t* font_size);

/**
 * @brief Attach a shared undo manager (M11b, borrowed; the app owns and
 * destroys it). Widgets can then find it via
 * my_window_undo_manager_of_widget.
 */
/** @brief Attach a shared undo manager; the window retains one reference. */
void my_window_set_undo_manager(my_window_t* win, void* mgr);

/** @brief The undo manager of the window at the root of widget's tree
 * (NULL when none / not under a window). */
void* my_window_undo_manager_of_widget(my_widget_t* widget);

/** @brief Test hook: use this vgcanvas instead of creating a soft one. */
void my_window_set_vgcanvas(my_window_t* win, my_vgcanvas_t* vg);

/**
 * @brief Switch this window to GLES rendering (M10c): enables the PAL
 * window's GL mount and replaces the vgcanvas with the GLES2 backend.
 * Painting then makes the context current and swaps buffers at frame
 * end; resizes update the GL viewport. Returns MY_RET_NOT_SUPPORTED
 * when the port/build has no GL support, MY_RET_FAIL when context or
 * backend creation fails (the window keeps the soft path then).
 */
my_ret_t my_window_enable_gl(my_window_t* win);

/**
 * @brief Unified GPU backend selection (M25a). GLES2/OPENGL mount the
 * PAL window's GL context for that API and switch the vgcanvas to the
 * GLES2 backend (the desktop path adapts the shaders via the my_gl_t
 * header seam). SOFT tears down any GL mount and returns to the CPU
 * rasterizer. AUTO tries GLES2 first (the most mature path), then
 * OPENGL, then VULKAN, and stays soft (returning OK) when all fail.
 * The candidate backend is created and validated before the current backend
 * is replaced, so a creation failure preserves the previous active state.
 * Returns MY_RET_NOT_SUPPORTED when the requested backend is unavailable
 * on this port/build, MY_RET_FAIL when context/backend creation fails.
 * Resize events use logical pixels for widget layout. GPU canvas viewport,
 * swapchain and framebuffer sizes use the PAL-reported drawable pixels.
 * VULKAN on a PAL whose Vulkan provider reports zero instance extensions
 * (no native surface, e.g. QNX Screen) renders with the offscreen Vulkan
 * canvas and copies each frame's dirty bounds from its readback into the
 * window lcd, which the PAL presents (damage, buffer reuse and software
 * cursor stay the PAL's); logical damage is scaled to drawable pixels. If
 * that canvas cannot be created (no ICD/device, non-BGRA8888 lcd) the call
 * logs one warning, keeps the current canvas and returns
 * MY_RET_NOT_SUPPORTED. A device failure after mounting drops back to the
 * software canvas once (one warning) and repaints the whole window; a GPU
 * timeout keeps the submitted frame and posts it on a later paint.
 */
my_ret_t my_window_enable_gpu(my_window_t* win, my_gpu_backend_t backend);
/**
 * @brief Set the window's default font (borrowed ref; the caller keeps
 * and eventually destroys it). Applied to the window's vgcanvas.
 */
void my_window_set_font(my_window_t* win, my_font_t* font, int32_t size);

/**
 * @brief Switch the window's theme (and apply it to the widget tree).
 * When take_ownership is true the window destroys it on replace/destroy.
 */
void my_window_set_theme(my_window_t* win, my_theme_t* theme,
                         bool take_ownership);

/** @brief Apply CSS and retain its source for logical viewport re-evaluation. */
my_ret_t my_window_set_css_style(my_window_t* win, const char* css);

/** @brief Re-evaluate retained CSS against a new logical viewport. */
my_ret_t my_window_refresh_css_style(my_window_t* win, int32_t width,
                                     int32_t height);

/** @brief Re-evaluate retained CSS after platform media facts change.
 * Returns MY_RET_NOT_FOUND when no CSS is retained or the effective media
 * snapshot is unchanged. The active theme remains intact on failure. */
my_ret_t my_window_refresh_media_style(my_window_t* win);

#endif /* MY_WINDOW_H */
