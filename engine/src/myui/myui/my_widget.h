/**
 * @file my_widget.h
 * @brief Widget base class: tree, geometry, painting, event hooks.
 *
 * Subclassing (mirrors my_object conventions):
 *  - embed my_widget_t as the FIRST member;
 *  - in the factory: allocate, then my_widget_init(), then override
 *    base.destroy with your own destructor that frees subclass resources
 *    and finally calls my_widget_destroy() (widget cleanup) followed by
 *    my_object_destroy() (frees name + struct);
 *  - vtable entries on_paint/on_event/on_layout are all optional.
 *
 * Ownership: add_child() takes over ONE reference of the child (the
 * caller keeps its own and should my_widget_unref() it when done);
 * remove_child() releases the tree's reference.
 *
 * Coordinates: widget->rect is in the PARENT's coordinate space; the
 * root's parent space is the window/global space.
 */
#ifndef MY_WIDGET_H
#define MY_WIDGET_H

#include "myc/my_darray.h"
#include "myc/my_emitter.h"
#include "myc/my_object.h"
#include "myui/my_theme.h"
#include "myr/my_dirty_rects.h"
#include "myr/my_vgcanvas.h"
#include "mypal/my_event.h"

typedef struct my_widget_t my_widget_t;

/** @brief Sizing mode of one layout axis. */
typedef enum my_layout_mode_t {
  MY_LAYOUT_AUTO = 0, /**< keep current size */
  MY_LAYOUT_PX,       /**< fixed pixels */
  MY_LAYOUT_PERCENT,  /**< percent of the parent's content size */
  MY_LAYOUT_FLEX      /**< share of remaining space (weight) */
} my_layout_mode_t;

/**
 * @brief Parsed layout params (syntax: "w:100 h:30", "w:50%", "w:1f").
 * Parsed by my_layout_params_parse() (my_layout.h).
 */
typedef struct my_layout_params_t {
  my_layout_mode_t w_mode;
  float w_value;
  my_layout_mode_t h_mode;
  float h_value;
} my_layout_params_t;

/** @brief Widget vtable; every entry is optional (NULL = no-op). */
typedef struct my_widget_vtable_t {
  /** @brief Paint self (children are painted afterwards by the framework). */
  void (*on_paint)(my_widget_t* widget, my_vgcanvas_t* vg);
  /**
   * @brief Handle a dispatched event. Return MY_RET_OK to consume it
   * (stops bubbling), anything else to let it bubble to the parent.
   */
  my_ret_t (*on_event)(my_widget_t* widget, const my_event_t* event);
  /** @brief Optional custom layout hook (layouters usually suffice). */
  void (*on_layout)(my_widget_t* widget);
  /**
   * @brief Optional content-driven measurement (M24c). Called by
   * my_widget_relayout() BEFORE the layouter/on_layout of the same
   * widget, so auto-sizing widgets (node auto-size, scroll_view
   * re-clamp) settle their own rect/state first. NULL = keep as is.
   */
  void (*on_measure)(my_widget_t* widget);
} my_widget_vtable_t;

/** @brief Optional per-widget pressed query (see my_widget_pressed). */
typedef bool (*my_widget_pressed_fn_t)(const my_widget_t* widget);

struct my_layouter_t;

/** @brief Root-only hook: a subtree is about to be removed (M3b). */
typedef void (*my_widget_removed_hook_t)(my_widget_t* root,
                                         my_widget_t* removed);

/** @brief Font a widget paints with for `state`, or NULL to keep the font
 * the canvas already has. See my_widget_set_font_resolver. */
typedef my_font_t* (*my_widget_font_resolver_fn_t)(void* user,
                                                    my_widget_t* widget,
                                                    my_widget_state_t state);

/** @brief Parent-local hook invoked by explicit removal notification;
 * remove_child invokes it before detaching. */
typedef void (*my_widget_child_removed_hook_t)(my_widget_t* parent,
                                               my_widget_t* child);

/** @brief Widget base "class". */
struct my_widget_t {
  my_object_t base;                 /**< ref counting + destroy chain */
  const my_widget_vtable_t* vtable;
  my_widget_t* parent;              /**< weak reference */
  my_darray_t* children;            /**< owned references (my_widget_t*) */
  my_rect_t rect;                   /**< in parent coordinates */
  bool visible;
  bool enable;
  bool focusable;
  bool dirty;                       /**< needs repaint */
  bool hovered;  /**< pointer is over (dispatcher-maintained, M14a);
                  * drives the MY_STATE_HOVER style slot */
  bool need_layout;                 /**< this widget needs layout callbacks */
  bool subtree_need_layout; /**< a descendant has pending layout work */
  bool floating;  /**< overlay/popup child: layouters skip it, rect is
                       * set absolutely by the owner (M13c) */
  const char* widget_type;          /**< static type name for theming */
  my_emitter_t* emitter;            /**< my_widget_on() convenience */
  my_layout_params_t layout_params; /**< parsed "w:.. h:.." spec */
  struct my_layouter_t* layouter;   /**< owned, NULL = absolute */
  my_dirty_rects_t* dirty_sink;     /**< root only: frame dirty collector */
  my_style_t* local_style;          /**< owned local overrides (M3b) */
  my_theme_t* theme;                /**< weak; lookup climbs ancestors */
  void* user_data;  /**< app/owner pointer, unused by the core (M13c) */
  char* tooltip;    /**< owned hover hint text, NULL = none (M13c) */
  char* style_class; /**< owned: space-separated CSS classes (M18a) */
  char* bind_rules;                 /**< owned: MVVM rules (M4b), ";" separated */
  void* anim_mgr;                   /**< root only, weak (my_animator) */
  /** @brief Owned CSS animation/transition clock and driver state; NULL
   * until my_widget_set_style_clock (see there). */
  struct my_widget_style_motion_t* style_motion;
  /** @brief Whether the widget is in its pressed state (button press,
   * checkbox press, slider or scroll bar drag), for code outside the
   * widget such as the CSS motion tick; set by those widgets' factories,
   * NULL = never pressed. */
  my_widget_pressed_fn_t is_pressed;
  my_widget_removed_hook_t removed_hook; /**< root only: subtree removed */
  my_widget_child_removed_hook_t child_removed_hook; /**< optional parent hook */
  my_widget_font_resolver_fn_t font_resolver; /**< weak; climbs ancestors */
  void* font_resolver_user;                   /**< borrowed */
};

/** @brief Initialize an already-allocated widget (subclass factories). */
my_ret_t my_widget_init(my_widget_t* widget, const my_allocator_t* allocator,
                        const my_widget_vtable_t* vtable, const char* name);

/** @brief Return true for a plain widget instance. */
bool my_widget_is_instance(const my_widget_t* widget);

/**
 * @brief Lightweight anonymous subclassing (M24c): replace the vtable of
 * an already-created widget. Contract: only for subclasses with NO own
 * resources that merely customize paint/event — the destroy chain stays
 * the plain widget one (a subclass needing its own destructor must use
 * the full factory pattern described at the top of this file). Replaces
 * the former ad-hoc `w->vtable = &vt;` overrides.
 */
my_ret_t my_widget_subclass_init(my_widget_t* widget,
                                 const my_widget_vtable_t* vtable);

/** @brief Create a plain container widget. */
my_widget_t* my_widget_create(const my_allocator_t* allocator, const char* name);

/**
 * @brief Widget-level destructor for the destroy chain: frees children,
 * emitter, layout params and layouter. Does NOT free name/struct — call
 * my_object_destroy() after it (subclass destructors chain this way).
 */
void my_widget_destroy(my_widget_t* widget);

static inline my_widget_t* my_widget_ref(my_widget_t* widget) {
  return widget != NULL ? (my_widget_t*)my_object_ref((my_object_t*)widget)
                        : NULL;
}

static inline void my_widget_unref(my_widget_t* widget) {
  if (widget != NULL) {
    my_object_unref((my_object_t*)widget);
  }
}

/**
 * @brief Add a detached child (takes over one reference of child).
 *
 * The parent becomes fully dirty and layout is requested through the root
 * because sibling layout may change. A child already attached elsewhere, or
 * an operation that would create a cycle, is rejected.
 */
my_ret_t my_widget_add_child(my_widget_t* parent, my_widget_t* child);

/** @brief Move a direct child to its final zero-based index without removal
 * notification or any parent/reference change. */
my_ret_t my_widget_reorder_child(my_widget_t* parent, my_widget_t* child,
                                 size_t index);

/** @brief Insert a detached child at index (index <= count), consuming the
 * reference supplied by the caller only on success. */
my_ret_t my_widget_insert_child(my_widget_t* parent, my_widget_t* child,
                                size_t index);

/** @brief Detach a direct child without removal notification, transferring
 * the tree's reference to *detached on success. */
my_ret_t my_widget_detach_child(my_widget_t* parent, my_widget_t* child,
                                my_widget_t** detached);

/** @brief Run the parent-local and root removal hooks without changing the
 * children array or references. A child attached to a different parent is
 * ignored. A staged child receives its former parent as hook context so
 * existing blur/IME cleanup can find the window, then is restored to detached. */
void my_widget_notify_child_removed(my_widget_t* parent, my_widget_t* child);

/**
 * @brief Remove child (notify, detach, then release the tree's reference).
 *
 * The parent is invalidated and layout is requested through the root, so both
 * the old child pixels and the post-layout arrangement are covered by damage.
 */
my_ret_t my_widget_remove_child(my_widget_t* parent, my_widget_t* child);
/** @brief Find a direct child by name (NULL when absent). */
my_widget_t* my_widget_find_child(my_widget_t* parent, const char* name);
/**
 * @brief Find any descendant by name (depth-first, direct children
 * first; the widget itself is not matched). NULL when absent. Plain
 * recursion — the widget tree is acyclic by construction (M24c).
 */
my_widget_t* my_widget_find_descendant(my_widget_t* parent, const char* name);
/** @brief Number of direct children. */
size_t my_widget_child_count(my_widget_t* parent);
/** @brief Get the i-th direct child (borrowed). */
my_widget_t* my_widget_get_child(my_widget_t* parent, size_t index);

/**
 * @brief Set application-owned geometry and schedule a root relayout.
 *
 * A changed rect invalidates both its old and new coverage, which is required
 * for retained shared render targets.
 */
my_ret_t my_widget_set_rect(my_widget_t* widget, const my_rect_t* rect);

/**
 * @brief Apply geometry during a layout callback without scheduling relayout.
 *
 * The old and new coverage are still recorded in the root dirty sink.
 */
my_ret_t my_widget_set_layout_rect(my_widget_t* widget,
                                   const my_rect_t* rect);

/**
 * @brief Request this widget's layout callbacks and mark its ancestor path.
 *
 * The pending frame walker revisits only this widget and dirty descendant
 * paths; use the parent when a child's layout params or geometry affect the
 * parent's layouter.
 */
void my_widget_request_layout(my_widget_t* widget);
my_ret_t my_widget_set_visible(my_widget_t* widget, bool visible);

/**
 * @brief Single point of the enable/hover/pressed -> style state
 * derivation (M24b): !enable -> MY_STATE_DISABLED, else pressed ->
 * MY_STATE_PRESSED, else hovered -> MY_STATE_HOVER, else MY_STATE_NORMAL.
 * Each widget keeps owning its `pressed` flag (button press, slider or
 * scroll_bar drag) and passes it in. Widgets whose state derivation
 * deliberately differs (edit/text_area borrow the HOVER slot for the
 * focused border) do NOT use this helper.
 */
my_widget_state_t my_widget_current_state(const my_widget_t* widget,
                                          bool pressed);

/** @brief The widget's is_pressed hook; false without one. */
bool my_widget_pressed(const my_widget_t* widget);

/** @brief Rename a widget (name is used by theme [name] selectors). */
my_ret_t my_widget_set_name(my_widget_t* widget, const char* name);

/** @brief Store an app/owner pointer on the widget (not owned, unused by the core). */
my_ret_t my_widget_set_user_data(my_widget_t* widget, void* user_data);

/** @brief Read back the pointer stored with my_widget_set_user_data(). */
void* my_widget_get_user_data(const my_widget_t* widget);

/** @brief Set the hover hint text (copied; NULL clears). Shown by the
 * window after a short hover delay (M13c). */
my_ret_t my_widget_set_tooltip(my_widget_t* widget, const char* text);

/** @brief The tooltip text (NULL when none). */
const char* my_widget_get_tooltip(const my_widget_t* widget);

/** @brief Set the space-separated CSS class list (copied; NULL clears).
 * Drives .class theme rules (M18a). */
my_ret_t my_widget_set_style_class(my_widget_t* widget, const char* cls);

/** @brief The style class string (NULL when none). */
const char* my_widget_get_style_class(const my_widget_t* widget);

/** @brief Attach MVVM binding rules (";"-separated, see docs/mvvm.md). */
my_ret_t my_widget_set_bind_rules(my_widget_t* widget, const char* rules);

/**
 * @brief Mark a local rect (NULL = whole widget) dirty; bubbles the dirty
 * flag up and records the rect (global space) into the root's dirty_sink.
 */
void my_widget_invalidate(my_widget_t* widget, const my_rect_t* rect);

/** @brief Local point -> global (root) coordinates. */
void my_widget_local_to_global(my_widget_t* widget, int32_t* x, int32_t* y);
/** @brief Global (root) point -> local coordinates. */
void my_widget_global_to_local(my_widget_t* widget, int32_t* x, int32_t* y);

/**
 * @brief Deepest visible widget at point (x,y given in widget's PARENT
 * space; for the root this is the global space). Z-order: later children
 * are on top. Returns NULL when the point is outside.
 */
my_widget_t* my_widget_hit_test(my_widget_t* widget, int32_t x, int32_t y);

/**
 * @brief Paint the subtree: invisible -> skip; otherwise
 * save/translate-to-origin/clip-to-rect/on_paint/children/restore.
 */
void my_widget_paint(my_widget_t* widget, my_vgcanvas_t* vg);

/** @brief Register an emitter listener ("click", "pointer_down", ...). */
uint32_t my_widget_on(my_widget_t* widget, const char* event_name,
                      my_event_callback_t callback, void* ctx);
/** @brief Register a listener with an invalidatable context lease. */
uint32_t my_widget_on_lease(my_widget_t* widget, const char* event_name,
                            my_event_callback_t callback,
                            my_emitter_context_lease_t* lease);
/** @brief Unregister a listener by id. */
my_ret_t my_widget_off(my_widget_t* widget, uint32_t id);

/* layouter-related setters live in my_layout.h */

/* style/theme API (implemented in my_theme.c) */

/** @brief Set a local style override (highest priority). */
my_ret_t my_widget_style_set(my_widget_t* widget, my_widget_state_t state,
                             const char* key, const my_value_t* value);

/** @brief Remove a local override, invalidating its old and resolved
 * coverage; missing keys return MY_RET_NOT_FOUND. */
my_ret_t my_widget_style_unset(my_widget_t* widget, my_widget_state_t state,
                               const char* key);

/** @brief Resolve a style value: local > theme name match > theme type
 * match; state falls back to normal. NULL when unresolved. */
const my_value_t* my_widget_style_get(my_widget_t* widget,
                                      my_widget_state_t state, const char* key);

/** @brief Resolve a color (0xRRGGBBAA), fallback when unresolved. */
uint32_t my_widget_style_get_color(my_widget_t* widget, my_widget_state_t state,
                                   const char* key, uint32_t fallback);

/** @brief Set the widget's CSS motion clock (host monotonic ms). While a
 * clock is set, my_widget_style_get_color and my_widget_style_get_int
 * return the theme value as CSS `animation` and `transition` make it at
 * that time (my_theme_animation_step, then my_theme_transition_step);
 * local overrides still win and are not animated. The host advances the
 * clock each frame and repaints while my_widget_style_clock_active is
 * true. Allocates the driver state on first use. */
my_ret_t my_widget_set_style_clock(my_widget_t* widget, double now_ms);

/** @brief Advance the style clock of `root` and every descendant that has
 * one to now_ms. Widget state includes my_widget_pressed. A widget without
 * a clock gets one when its theme (with
 * my_theme_has_motion) gives it an `animation` or `transition` for its
 * current state. A widget whose CSS motion is still running for its
 * current state (my_theme_motion_running) is invalidated so the next
 * frame repaints it; on the tick where its motion stops it is invalidated
 * once more so the settled value replaces the last animated frame. Returns
 * the number of widgets still running; 0 means the host may stop
 * scheduling motion frames. */
size_t my_widget_tick_style_clocks(my_widget_t* root, double now_ms);

/** @brief Drop the motion clock and its driver state; lookups return
 * plain cascade values again. */
void my_widget_clear_style_clock(my_widget_t* widget);

/** @brief Whether a motion clock is set on the widget. */
bool my_widget_style_clock_active(const my_widget_t* widget);

/** @brief Resolve an int, fallback when unresolved. */
int32_t my_widget_style_get_int(my_widget_t* widget, my_widget_state_t state,
                                const char* key, int32_t fallback);

/** @brief R688: resolve a length that may carry a percentage — the
 * explicit reference_px resolves the '%' spelling (50% of 200 = 100);
 * bare numbers and px lengths pass through the engine length model
 * (fractional values round); var() chains resolve first (the R667
 * funnel). Non-length values and unset keys fall back. */
int32_t my_widget_style_get_length(my_widget_t* widget,
                                   my_widget_state_t state, const char* key,
                                   int32_t reference_px, int32_t fallback);

/** @brief R689: the auto-reference length lookup — font-size
 * percentages resolve against the parent's computed font size (the
 * themed-ancestor chain), other length keys against the parent's
 * rect.w (the containing-block inline-size approximation). A missing
 * reference (parentless widget / unset parent font size) makes the
 * percentage fall back; non-percentage values behave like
 * my_widget_style_get_length. */
int32_t my_widget_style_get_length_auto(my_widget_t* widget,
                                        my_widget_state_t state,
                                        const char* key, int32_t fallback);

/** @brief Install a font resolver at this widget (NULL clears it). While
 * painting, each widget looks up the nearest resolver on itself or an
 * ancestor and, if it returns a font, sets it on the canvas at the widget's
 * font_size style (default 16) before the widget's on_paint, so widgets
 * that call my_vgcanvas_set_font(vg, NULL, size) draw with it. The canvas
 * state is saved around each widget, so the font does not leak to siblings.
 * NULL from the resolver keeps the inherited canvas font. `user` is borrowed
 * and must outlive the install. A typical resolver is
 * my_css_font_registry_widget_resolver with the registry as `user`.
 * INVALID_PARAMS for a NULL widget. */
my_ret_t my_widget_set_font_resolver(my_widget_t* widget,
                                     my_widget_font_resolver_fn_t resolver,
                                     void* user);

/** @brief Attach a theme at this widget (weak ref); applies to the
 * subtree at query time (climbs ancestors). Invalidates the subtree. */
my_ret_t my_widget_apply_theme(my_widget_t* widget, my_theme_t* theme);

#endif /* MY_WIDGET_H */
