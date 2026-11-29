/**
 * @file my_css.h
 * @brief CSS subset parser + theme bridge (M18a).
 *
 * Subset (boundaries are deliberate; everything else is an error or a
 * skip-with-warning in compatibility mode, see docs/css.md):
 *  - Rules: `selector[, selector...] { key: value; ... }`, C comments.
 *    `@media all` and `@media screen` are flattened while parsing; bounded
 *    conditional media is evaluated by my_css_parse_media_ex(), including
 *    `width >= 800px` and `400px <= width < 800px` range predicates, while all
 *    bounded quoted `@import` can be expanded through an explicit resolver;
 *    other @rules are skipped whole with a warning by the default parser and
 *    bounded `@supports` boolean expressions are evaluated while parsing for
 *    supported style keys; strict mode rejects unsupported at-rules.
 *  - Selector items: `type` / `.class` / `#id` / `type.class` /
 *    `type#id`; optional pseudo `:hover`/`:pressed`/`:disabled` (none =
 *    all four states); `type type2...` descendant is SIMPLIFIED to
 *    bounded descendant paths (up to MY_CSS_MAX_ANCESTORS); comma groups.
 *    `>` direct-child combinators may be chained, and ancestor components
 *    support type/class/id. Multiple classes are stored as a required class
 *    set. Pseudos other than the three above are rejected; ancestor pseudos
 *    are rejected because ancestor state is not part of the theme lookup key.
 *  - Declaration values: colors `#rgb`/`#rrggbb`/`#rrggbbaa`/
 *    `rgb(r,g,b)`/`rgba(r,g,b,a)` (alpha 0-1 float or 0-255 int), named
 *    colors (red green blue white black gray/grey orange yellow purple
 *    pink cyan transparent), sizes `Npx`/integers, floats, quoted strings;
 *    other identifiers pass through as strings.
 *  - Cascade: selector specificity is compared before source order. A bare
 *    rule writes only the NORMAL slot; state lookups use that slot only when
 *    the requested state has no property, and retain the normal rule's
 *    specificity. Same-specificity later writes override earlier ones.
 *  - A malformed declaration is SKIPPED with a warning (lenient mode);
 *    a malformed selector/rule structure is a hard error with line/col.
 */
#ifndef MY_CSS_H
#define MY_CSS_H

#include <stdint.h>

#include "myc/my_value.h"
#include "myui/my_style.h"
#include "myui/my_theme.h"

#define MY_CSS_TYPE_LEN 24
#define MY_CSS_NAME_LEN 32
#define MY_CSS_MAX_BYTES (4u * 1024u * 1024u)
#define MY_CSS_MAX_ANCESTORS 4u
#define MY_CSS_MAX_AT_RULE_NESTING 4u
#define MY_CSS_MAX_MEDIA_QUERY_BYTES 256u
#define MY_CSS_MAX_SUPPORTS_QUERY_BYTES 256u
#define MY_CSS_MAX_SUPPORTS_NESTING 4u
#define MY_CSS_MAX_LAYERS 64u
#define MY_CSS_MAX_LAYER_NAME_BYTES 128u
#define MY_CSS_MAX_IMPORT_DEPTH 8u
#define MY_CSS_MAX_IMPORTS 64u
#define MY_CSS_MAX_IMPORT_PATH_BYTES 256u
#define MY_CSS_MAX_SCOPE_NESTING 4u
#define MY_CSS_SCOPE_ROOT_IMPLICIT MY_CSS_MAX_ANCESTORS
#define MY_CSS_LAYER_SPECIFICITY_STRIDE 100000
#define MY_CSS_UNLAYERED_ORDER UINT32_MAX
#define MY_CSS_MAX_KEYFRAMES 64u
#define MY_CSS_MAX_KEYFRAME_STOPS 32u
#define MY_CSS_MAX_ANIMATIONS MY_THEME_ANIMATION_GROUPS
#define MY_CSS_MAX_FONT_FACES 64u
#define MY_CSS_MAX_FONT_FAMILY_BYTES 64u
#define MY_CSS_MAX_FONT_RANGES 16u
#define MY_CSS_MAX_FONT_FAMILIES 16u
#define MY_CSS_MAX_FONT_REGISTRY 64u

typedef enum my_css_parse_flags_t {
  MY_CSS_PARSE_DEFAULT = 0u,
  MY_CSS_PARSE_STRICT_AT_RULES = 1u << 0
} my_css_parse_flags_t;

/** @brief Features implemented by this bounded CSS subset. */
typedef enum my_css_feature_t {
  MY_CSS_FEATURE_RULES = 1u << 0,
  MY_CSS_FEATURE_SELECTORS = 1u << 1,
  MY_CSS_FEATURE_TYPED_VALUES = 1u << 2,
  MY_CSS_FEATURE_CASCADE = 1u << 3,
  MY_CSS_FEATURE_AT_RULES = 1u << 4,
  MY_CSS_FEATURE_CONDITIONAL_MEDIA = 1u << 5,
  MY_CSS_FEATURE_SUPPORTS = 1u << 6,
  MY_CSS_FEATURE_LAYERS = 1u << 7,
  MY_CSS_FEATURE_IMPORTS = 1u << 8,
  MY_CSS_FEATURE_SCOPE = 1u << 9,
  MY_CSS_FEATURE_NESTING = 1u << 10,
  MY_CSS_FEATURE_CONTAINER = 1u << 11,
  MY_CSS_FEATURE_KEYFRAMES = 1u << 12,
  MY_CSS_FEATURE_FONT_FACE = 1u << 13
} my_css_feature_t;

/** @brief Device capabilities available to conditional media evaluation. */
typedef enum my_css_media_capability_t {
  MY_CSS_MEDIA_CAP_HOVER = 1u << 0,
  MY_CSS_MEDIA_CAP_POINTER_COARSE = 1u << 1,
  MY_CSS_MEDIA_CAP_POINTER_FINE = 1u << 2,
  MY_CSS_MEDIA_CAP_ANY_POINTER_COARSE = 1u << 3,
  MY_CSS_MEDIA_CAP_ANY_POINTER_FINE = 1u << 4,
  MY_CSS_MEDIA_CAP_COLOR_SRGB = 1u << 5,
  MY_CSS_MEDIA_CAP_COLOR_P3 = 1u << 6,
  MY_CSS_MEDIA_CAP_COLOR_REC2020 = 1u << 7,
  MY_CSS_MEDIA_CAP_HDR = 1u << 8
} my_css_media_capability_t;

#define MY_CSS_MEDIA_CAP_ALL ((uint32_t)(MY_CSS_MEDIA_CAP_HOVER | \
                                         MY_CSS_MEDIA_CAP_POINTER_COARSE | \
                                         MY_CSS_MEDIA_CAP_POINTER_FINE | \
                                         MY_CSS_MEDIA_CAP_ANY_POINTER_COARSE | \
                                         MY_CSS_MEDIA_CAP_ANY_POINTER_FINE | \
                                         MY_CSS_MEDIA_CAP_COLOR_SRGB | \
                                         MY_CSS_MEDIA_CAP_COLOR_P3 | \
                                         MY_CSS_MEDIA_CAP_COLOR_REC2020 | \
                                         MY_CSS_MEDIA_CAP_HDR))

/* R663: host-injected container size for @container size queries. */
typedef struct my_css_container_context_t {
  uint32_t width_px;
  uint32_t height_px;
} my_css_container_context_t;

/** @brief Media facts for which the platform also knows the negative state. */
typedef enum my_css_media_known_t {
  MY_CSS_MEDIA_KNOWN_HOVER = 1u << 0,
  MY_CSS_MEDIA_KNOWN_POINTER = 1u << 1,
  MY_CSS_MEDIA_KNOWN_ANY_POINTER = 1u << 2,
  MY_CSS_MEDIA_KNOWN_COLOR_GAMUT = 1u << 3,
  MY_CSS_MEDIA_KNOWN_HDR = 1u << 4,
  MY_CSS_MEDIA_KNOWN_COLOR_SCHEME = 1u << 5,
  MY_CSS_MEDIA_KNOWN_REDUCED_MOTION = 1u << 6
} my_css_media_known_t;

#define MY_CSS_MEDIA_KNOWN_ALL ((uint32_t)(MY_CSS_MEDIA_KNOWN_HOVER | \
                                           MY_CSS_MEDIA_KNOWN_POINTER | \
                                           MY_CSS_MEDIA_KNOWN_ANY_POINTER | \
                                           MY_CSS_MEDIA_KNOWN_COLOR_GAMUT | \
                                           MY_CSS_MEDIA_KNOWN_HDR | \
                                           MY_CSS_MEDIA_KNOWN_COLOR_SCHEME | \
                                           MY_CSS_MEDIA_KNOWN_REDUCED_MOTION))

/** @brief Runtime facts captured once before parsing a CSS sheet. */
typedef struct my_css_media_context_t {
  uint32_t viewport_width_px;
  uint32_t viewport_height_px;
  bool screen;
  bool prefers_dark;
  bool prefers_reduced_motion;
  uint32_t capabilities;
} my_css_media_context_t;

/** @brief Extended media context with explicit fact knowledge. */
typedef struct my_css_media_context_ex_t {
  my_css_media_context_t base;
  uint32_t known;
} my_css_media_context_ex_t;

/** @brief Stable machine-readable CSS parse/bridge failure category. */
typedef enum my_css_error_code_t {
  MY_CSS_ERROR_NONE = 0,
  MY_CSS_ERROR_INVALID_PARAMS,
  MY_CSS_ERROR_INPUT_LIMIT,
  MY_CSS_ERROR_UNKNOWN_POLICY,
  MY_CSS_ERROR_UNSUPPORTED_FEATURE,
  MY_CSS_ERROR_SYNTAX,
  MY_CSS_ERROR_OOM,
  MY_CSS_ERROR_IMPORT
} my_css_error_code_t;

/** @brief Imported source returned by a resolver during parsing. */
typedef struct my_css_import_source_t {
  const char* css;
  size_t len;
  void (*release)(void* context, const char* css, size_t len);
  void* release_context;
} my_css_import_source_t;

/** @brief Resolve one quoted @import path on the parser's cold path. */
typedef bool (*my_css_import_resolver_fn_t)(
    void* context, const char* path, size_t path_len,
    my_css_import_source_t* source);

/** @brief Optional parser extensions; all imported sources remain bounded. */
typedef struct my_css_parse_options_t {
  uint32_t flags;
  const my_css_media_context_ex_t* media;
  my_css_import_resolver_fn_t resolve_import;
  void* import_context;
  /* R663: host-injected container size for @container evaluation (NULL =
   * container queries reject in strict mode / skip otherwise). */
  const my_css_container_context_t* container;
} my_css_parse_options_t;

/** @brief Immutable parser capability registry. */
typedef struct my_css_capabilities_t {
  uint32_t supported_features;
  uint32_t supported_parse_flags;
  size_t max_bytes;
  size_t max_ancestors;
} my_css_capabilities_t;


/** @brief Return the process-wide immutable CSS capability registry. */
const my_css_capabilities_t* my_css_capabilities(void);

/** @brief One ancestor component in a bounded selector path. */
typedef struct my_css_ancestor_t {
  char widget_type[MY_CSS_TYPE_LEN];
  char id[MY_CSS_NAME_LEN];
  char style_class[MY_CSS_NAME_LEN];
} my_css_ancestor_t;

/** @brief One @scope limit selector: the subject compound plus a bounded
 * ancestor path above it (nearest-first, per-edge child flags — R621
 * combinator limits). The compound fields hold the limit's rightmost
 * (subject) compound. */
typedef struct my_css_scope_limit_t {
  char widget_type[MY_CSS_TYPE_LEN];
  char id[MY_CSS_NAME_LEN];
  char style_class[MY_CSS_NAME_LEN];
  u32 ancestor_count;
  my_css_ancestor_t ancestors[MY_CSS_MAX_ANCESTORS];
  bool ancestor_direct_path[MY_CSS_MAX_ANCESTORS];
} my_css_scope_limit_t;

/** @brief Parse/bridge error with 1-based position. */
typedef struct my_css_error_t {
  int32_t line;
  int32_t col;
  char msg[96];
  my_css_error_code_t code;
  uint32_t capability; /**< Missing or relevant my_css_feature_t bit. */
} my_css_error_t;

/** @brief One parsed selector (already decomposed). */
typedef struct my_css_selector_t {
  char widget_type[MY_CSS_TYPE_LEN]; /**< "" = any type */
  char id[MY_CSS_NAME_LEN];          /**< "" = none (#id == widget name) */
  char style_class[MY_CSS_NAME_LEN]; /**< space-separated required classes */
  char ancestor_type[MY_CSS_TYPE_LEN]; /**< legacy single-ancestor view */
  bool ancestor_direct; /**< direct-child combinator (`A > B`) */
  u32 ancestor_count; /**< bounded path length; zero keeps legacy fields */
  my_css_ancestor_t ancestors[MY_CSS_MAX_ANCESTORS];
  bool ancestor_direct_path[MY_CSS_MAX_ANCESTORS];
  u32 scope_limit_count;
  my_css_scope_limit_t scope_limits[MY_CSS_MAX_SCOPE_NESTING];
  u32 scope_limit_root_index[MY_CSS_MAX_SCOPE_NESTING];
  int32_t state; /**< -1 = all states; else my_widget_state_t */
  /* R627: parse-time `:scope` markers — set on the subject compound and/or
   * as a bitmask over ancestors[] (bit i marks ancestors[i]). The @scope
   * splice substitutes them with the innermost rooted scope's chosen root
   * item and clears the markers, so STORED selectors never carry them. */
  bool scope_ref;
  u32 ancestor_scope_ref_mask;
  /* R629: parse-time `&` markers for CSS nesting — same substitution
   * discipline as the :scope markers (cleared by the desugar, so STORED
   * selectors never carry them). */
  bool nest_ref;
  u32 ancestor_nest_ref_mask;
} my_css_selector_t;

/** @brief One declaration (value typed: UINT32 color / INT32 / DOUBLE / STR). */
typedef struct my_css_decl_t {
  char key[MY_STYLE_KEY_LEN];
  my_value_t value;
  bool important; /**< R654: declaration had the `!important` flag */
} my_css_decl_t;

/** @brief One rule: selector group + declarations. */
typedef struct my_css_rule_t {
  my_darray_t* selectors; /**< my_css_selector_t* */
  my_darray_t* decls;     /**< my_css_decl_t* */
  uint32_t layer_order; /**< UINT32_MAX for unlayered, otherwise declaration rank */
  /* R670: deferred @container condition ("" = unconditional). The query
   * is the parenthesized query text (a size query, or a style()
   * condition — R673); the name is the optional container name.
   * Evaluated per element at theme lookup time. R675: a nested
   * @container is a conjunction — pair2 carries the outer condition
   * (depth ≥ 3 keeps the innermost two, documented). */
  char container_query[MY_CSS_MAX_MEDIA_QUERY_BYTES + 1u];
  char container_name[MY_STYLE_KEY_LEN];
  char container_query2[MY_CSS_MAX_MEDIA_QUERY_BYTES + 1u];
  char container_name2[MY_STYLE_KEY_LEN];
} my_css_rule_t;

/** @brief Parsed sheet (opaque-ish; use the accessors). */
typedef struct my_css_keyframes_t my_css_keyframes_t;

/** @brief One `@font-face` rule. `src` is the first `url(...)` or quoted
 * source that is a safe relative path (same rules as `@import`: no
 * absolute path, no `.`/`..` segment, no backslash, colon or control
 * byte); `local()` and unsafe sources are skipped. The sheet only records
 * the rule; loading the file is up to the host. */
typedef struct my_css_font_face_t {
  char family[MY_CSS_MAX_FONT_FAMILY_BYTES + 1u];
  char src[MY_CSS_MAX_IMPORT_PATH_BYTES + 1u];
  uint32_t weight; /**< low end of the weight range; 1..1000, 400 when
                    * absent, `bold` is 700 */
  uint32_t weight_max; /**< high end; equals `weight` for a single value.
                        * `font-weight: 100 900` on a variable font sets a
                        * range and any weight within it matches exactly. */
  bool italic;     /**< `italic` or `oblique`; false for `normal`/absent */
  /** `unicode-range` as inclusive [first, last] pairs; range_count 0 means
   * the descriptor was absent and the face covers every code point. */
  uint32_t ranges[MY_CSS_MAX_FONT_RANGES][2];
  size_t range_count;
} my_css_font_face_t;

typedef struct my_css_sheet_t {
  const my_allocator_t* allocator;
  my_darray_t* rules; /**< my_css_rule_t* */
  my_darray_t* property_defs; /**< my_theme_property_def_t* (R671) */
  my_darray_t* keyframes; /**< my_css_keyframes_t*, one per name */
  my_darray_t* font_faces; /**< my_css_font_face_t*, source order */
} my_css_sheet_t;

/** @brief Parse a CSS subset sheet within MY_CSS_MAX_BYTES. NULL on
 * structural or budget error (err filled when non-NULL). Declaration-level
 * problems only warn + skip. */
my_css_sheet_t* my_css_parse(const my_allocator_t* allocator,
                             const char* css, size_t len,
                             my_css_error_t* err);

/** @brief Parse with explicit policy flags. Strict at-rule mode accepts only
 * supported `@media`/`@supports`/`@layer`/`@import`/`@scope` containers,
 * `@keyframes`, `@font-face`, and
 * rejects every other @-rule
 * instead of skipping it with a warning. At-rule nesting is bounded by
 * MY_CSS_MAX_AT_RULE_NESTING. `@supports` accepts bounded `and`/`or`/`not`
 * expressions over parenthesized `property: value` queries and is evaluated
 * while parsing. Bounded `@layer` blocks and order statements are flattened
 * while parsing. A bounded `@scope root-selector [to selector-list] { ... }`
 * form applies descendant rules through the existing fixed ancestor path;
 * the root accepts a bounded LIST of complex selectors (descendant/child
 * combinators, R620/R622 — the cross-product expansion is capped) and so
 * does each `to` limit item (R621); the omitted-root form is represented
 * by a fixed internal boundary sentinel and selector lists are capped by
 * MY_CSS_MAX_SCOPE_NESTING. Inside @scope rules, a bare `:scope` (R627)
 * references the innermost rooted scope's root: as the whole subject it
 * styles the root itself; as the outermost ancestor compound
 * (`:scope > x` / `:scope x`) it pins the parsed edge onto the root. Class
 * qualifiers and one state qualifier may stack on the subject form (R639/
 * R640: `:scope.dark:hover`, either qualification order) — they merge into
 * the substituted root subject (classes AND-ed with the root's own); an id
 * qualifier, a second pseudo, and any qualification on the ancestor form
 * are rejected.
 * CSS nesting (R629): inside a rule's declaration block, a statement
 * holding a top-level `&` is a nested rule — desugared at parse time
 * against the already-resolved parent selectors (one variant per parent
 * selector; `&`/`&:pseudo`/`&.class` merge onto the parent subject,
 * `& path` / `& > path` place the parent at the outermost ancestor slot).
 * The marker may sit at any compound position (R637): at the subject slot
 * the arm compounds ahead of it land outward of the parent's own
 * ancestors; mid-chain the whole parent selector lands in the marker's
 * slot, parent ancestors traveling with it. The prelude
 * is a comma group (R634): each arm desugars independently against every
 * parent variant, bounded by MY_CSS_MAX_NEST_ARMS. Three levels deep
 * (R636/R641): a nested rule's block takes further `&` levels down to
 * depth 3, each desugared against the already-resolved outer form; flush
 * order keeps desugared source order at every depth.
 * A state-qualified parent, an id-qualified marker, and `&` outside a rule
 * are rejected. Conditional groups may also nest inside a declaration
 * block (R638): `@media`/`@supports` statements evaluate their prelude at
 * parse time with the same machinery as the rules-level at-rules (sharing
 * the MY_CSS_MAX_AT_RULE_NESTING budget) — a matching group's statements
 * parse against the enclosing rule (declarations append in source order,
 * `&` rules desugar against the same parent), a non-matching group is
 * skipped whole. */
my_css_sheet_t* my_css_parse_ex(const my_allocator_t* allocator,
                                const char* css, size_t len,
                                uint32_t flags, my_css_error_t* err);

/** @brief Parse with bounded conditional-media evaluation at load time.
 * Supported predicates are media type (`all`/`screen`), width/height
 * min/max/exact in px, CSS range comparisons in px, orientation,
 * prefers-color-scheme, prefers-reduced-motion, hover/pointer, color-gamut
 * and dynamic-range. Matching rules are
 * flattened; nonmatching blocks
 * are discarded, so theme lookup remains independent of viewport state. */
my_css_sheet_t* my_css_parse_media_ex(
    const my_allocator_t* allocator, const char* css, size_t len,
    uint32_t flags, const my_css_media_context_t* media,
    my_css_error_t* err);

/** @brief Extended media parser; supports explicit known/unknown facts. */
my_css_sheet_t* my_css_parse_media_ex2(
    const my_allocator_t* allocator, const char* css, size_t len,
    uint32_t flags, const my_css_media_context_ex_t* media,
    my_css_error_t* err);

/** @brief Parse with conditional media and an optional bounded import resolver. */
my_css_sheet_t* my_css_parse_with_options(
    const my_allocator_t* allocator, const char* css, size_t len,
    const my_css_parse_options_t* options, my_css_error_t* err);

void my_css_sheet_destroy(my_css_sheet_t* sheet);

size_t my_css_rule_count(const my_css_sheet_t* sheet);

/** @brief R685: interpolate two values of a registered property's
 * syntax at progress t (0.0 = from, 1.0 = to), writing the result
 * text into out. Color primitives blend per channel (straight alpha,
 * sRGB linear — premultiplied blending is a documented deferral),
 * number/length/percentage primitives blend numerically (the output
 * adopts the `to` side's unit spelling), integer/string and ident
 * combinations are discrete (from until t >= 1, to at t = 1). Returns
 * false when either side fails to parse as the primitive — callers
 * then jump-cut. */
bool my_css_property_interpolate(const char* syntax, const char* from,
                                 const char* to, double t, char* out,
                                 size_t cap);

/** @brief R692: the straight-alpha interpolation variant — color
 * channels blend without premultiplication (the default API blends
 * in the premultiplied domain per the CSS default). */
bool my_css_property_interpolate_straight(const char* syntax,
                                          const char* from,
                                          const char* to, double t,
                                          char* out, size_t cap);

/** @brief R690: count the items of a list text split on `separator`
 * (whitespace runs collapse for ' ', single characters otherwise);
 * runs of separators produce no empty items, an empty/blank text has
 * zero items. */
size_t my_css_list_count(const char* text, char separator);

/** @brief R690: copy item `index` (0-based) of the list text into out
 * (trimmed); false when the index is out of range. */
bool my_css_list_at(const char* text, char separator, size_t index,
                    char* out, size_t cap);

/** @brief R687: time-stamped var lookup for a transitioning custom
 * property — the host supplies the previous computed value text and
 * the elapsed milliseconds; the engine resolves the widget's
 * `transition: <property> <duration>` configuration and the target
 * value, then blends through my_css_property_interpolate (clamped
 * past the duration). Returns false when the key has no transition
 * configured or no interpolation track (neither an @property
 * registration nor a built-in color/size key, or a discrete syntax) —
 * the caller falls back to my_theme_get_for_widget_var. Snapshotting
 * the start value and clocking elapsed time are host-side duties. */
bool my_theme_get_for_widget_var_transitioning(
    const my_theme_t* theme, const struct my_widget_t* widget,
    my_widget_state_t state, const char* key, const char* from_text,
    double elapsed_ms, my_value_t* out);

/** @brief R671: registered custom properties (@property) on the sheet. */
size_t my_css_property_def_count(const my_css_sheet_t* sheet);
const my_theme_property_def_t* my_css_property_def(
    const my_css_sheet_t* sheet, size_t index);
const my_css_rule_t* my_css_rule(const my_css_sheet_t* sheet, size_t index);
size_t my_css_selector_count(const my_css_rule_t* rule);
const my_css_selector_t* my_css_selector(const my_css_rule_t* rule,
                                         size_t index);
size_t my_css_decl_count(const my_css_rule_t* rule);
const my_css_decl_t* my_css_decl(const my_css_rule_t* rule, size_t index);

/* ---------------- @keyframes ---------------- */

/** @brief Number of distinct `@keyframes` names on the sheet. A later
 * rule with the same name replaces the earlier one, as in CSS. At most
 * MY_CSS_MAX_KEYFRAMES names, each with at most MY_CSS_MAX_KEYFRAME_STOPS
 * stops; larger sheets fail to parse. Offsets are `from`, `to` or a
 * percentage in [0, 100]; a comma list adds one stop per offset. Stop
 * bodies hold declarations only and are not cascaded into the theme. */
size_t my_css_keyframes_count(const my_css_sheet_t* sheet);

/* ---------------- @font-face ---------------- */

/** @brief Number of `@font-face` rules on the sheet, in source order. A rule
 * without `font-family` or without a safe source, or with a `font-weight`
 * outside 1..1000 or an unknown `font-style`, is dropped with a warning.
 * An invalid `unicode-range` drops it too. Other descriptors
 * (`font-display`, ...) are ignored. A
 * rule inside a non-matching `@media` block is skipped with the block.
 * More than MY_CSS_MAX_FONT_FACES rules fail the parse. */
size_t my_css_font_face_count(const my_css_sheet_t* sheet);

/** @brief Font face by index; NULL when out of range or sheet is NULL. */
const my_css_font_face_t* my_css_font_face_at(const my_css_sheet_t* sheet,
                                              size_t index);

/** @brief True when the face's `unicode-range` covers `codepoint` (any
 * code point up to U+10FFFF when the face has no range). `unicode-range`
 * takes a comma list of `U+X`, `U+X-Y` and `U+X??` (trailing wildcards),
 * 1..6 hex digits each, `U+` in either case. An end beyond U+10FFFF is
 * clamped; a start beyond it, start > end, an empty list or more than
 * MY_CSS_MAX_FONT_RANGES ranges drops the rule. my_css_font_face_create_chain
 * applies the range when it builds a chain. */
bool my_css_font_face_covers(const my_css_font_face_t* face,
                             uint32_t codepoint);

/** @brief A parsed `font-family` value. `ptrs[i]` points at `names[i]`, so
 * `ptrs` can be passed straight to my_css_font_face_create_chain. */
typedef struct my_css_font_family_list_t {
  char names[MY_CSS_MAX_FONT_FAMILIES][MY_CSS_MAX_FONT_FAMILY_BYTES + 1u];
  const char* ptrs[MY_CSS_MAX_FONT_FAMILIES];
  size_t count;
} my_css_font_family_list_t;

/** @brief Splits a `font-family` value into names: each comma-separated
 * entry is one quoted string (no escapes) or unquoted identifiers joined
 * by single spaces, the same rules as the `@font-face` descriptor. Generic
 * names such as `sans-serif` are kept as plain names. False (count 0) for
 * an empty value, an empty entry, a quoted string mixed with other text,
 * any byte that is not an identifier character outside quotes, a name over
 * MY_CSS_MAX_FONT_FAMILY_BYTES or more than MY_CSS_MAX_FONT_FAMILIES
 * entries. */
bool my_css_font_family_list_parse(const char* value,
                                   my_css_font_family_list_t* out);

/** @brief Builds a font fallback chain from a `font-family` list: for each
 * family in order, the face chosen by my_css_font_face_match(weight,
 * italic) and every other rule with the same family, style and weight
 * range (rules that differ only in `unicode-range` form one composite
 * face, newest rule first) are loaded from `base_dir` + "/" + their `src`
 * (`src` is always a safe relative path). Families without a face, files that do not exist
 * and paths longer than 1023 bytes are skipped; a family listed twice
 * loads once. Each file is loaded with my_font_load_source; a face whose
 * rule has a `unicode-range` is wrapped with my_font_create_ranged, so the
 * chain (my_font_create_chain_from_fonts) routes code points outside the
 * range to the next face. Every file is loaded before returning (the path
 * buffers are not kept). `loaded`,
 * when non-NULL, receives the number of files handed to the chain on
 * success and 0 otherwise; a file that exists but fails to parse still
 * counts. NULL when a pointer argument is NULL, no file is found (always
 * the case for `family_count` 0) or no face loads. */
struct my_font_t* my_css_font_face_create_chain(
    const my_allocator_t* allocator, const my_css_sheet_t* sheet,
    const char* base_dir, const char* const* families, size_t family_count,
    uint32_t weight, bool italic, size_t cache_capacity, size_t* loaded);

/** @brief Shares loaded fonts between widgets: one font per
 * (normalized family list, weight, italic) key, built with
 * my_css_font_face_create_chain. The registry borrows `sheet` and
 * `base_dir` (both must outlive it) and owns every font it returns. */
typedef struct my_css_font_registry_t my_css_font_registry_t;

/** @brief NULL when `sheet` or `base_dir` is NULL or on OOM. */
my_css_font_registry_t* my_css_font_registry_create(
    const my_allocator_t* allocator, const my_css_sheet_t* sheet,
    const char* base_dir, size_t cache_capacity);

/** @brief Destroys the registry and every font it holds. NULL is a no-op. */
void my_css_font_registry_destroy(my_css_font_registry_t* registry);

/** @brief Font for a `font-family` value at a weight and style. The value
 * is parsed with my_css_font_family_list_parse; names are compared ASCII
 * case-insensitively, so differently spaced or cased lists share a key. A
 * key that loads no font is remembered and returns NULL without trying
 * again. NULL for a malformed value (no entry is made), a NULL argument,
 * or a new key once MY_CSS_MAX_FONT_REGISTRY keys are held; existing keys
 * still resolve. The font stays valid until the registry is destroyed. */
struct my_font_t* my_css_font_registry_get(my_css_font_registry_t* registry,
                                           const char* family_value,
                                           uint32_t weight, bool italic);

/** @brief Font for a widget from its theme cascade: `font-family` (a
 * string; required), `font-weight` (a number 1..1000, `normal` or `bold`;
 * 400 when absent or invalid) and `font-style` (`italic`/`oblique` mean
 * italic, anything else or absent upright), each resolved with
 * my_widget_style_get for `state` (which falls back to the normal state).
 * NULL when the cascade has no usable `font-family`, so the caller keeps
 * the widget's own font. */
struct my_font_t* my_css_font_registry_get_for_widget(
    my_css_font_registry_t* registry, struct my_widget_t* widget,
    my_widget_state_t state);

/** @brief my_widget_font_resolver_fn_t adapter over
 * my_css_font_registry_get_for_widget (user is the registry), for
 * my_widget_set_font_resolver(root, my_css_font_registry_widget_resolver,
 * registry). NULL when user is NULL. */
struct my_font_t* my_css_font_registry_widget_resolver(void* user,
                                                       struct my_widget_t* widget,
                                                       my_widget_state_t state);

/** @brief Number of keys held, including remembered misses. */
size_t my_css_font_registry_count(const my_css_font_registry_t* registry);

/** @brief Best `@font-face` for a family, weight and style, following the
 * CSS Fonts matching order: faces of the family (ASCII case-insensitive)
 * are narrowed to the requested style when any exists, then by weight.
 * A face whose weight range (`weight`..`weight_max`) contains the desired
 * weight is an exact match. Otherwise a face is placed by its nearer edge
 * (its high edge when the desired weight is above the range, else its low
 * edge) and ranked as follows: for a desired weight in 400..500 the heavier
 * faces up to 500 come first (ascending), then lighter ones (descending),
 * then heavier ones above 500 (ascending); below 400 lighter faces come
 * first (descending), then heavier (ascending); above 500 heavier faces
 * come first (ascending), then lighter (descending). Among faces with the
 * same family, style and weight the last one in source order wins. NULL
 * when the sheet has no face of the family or an argument is NULL. */
const my_css_font_face_t* my_css_font_face_match(const my_css_sheet_t* sheet,
                                                 const char* family,
                                                 uint32_t weight,
                                                 bool italic);

/** @brief Keyframes rule by index in first-definition order. */
const my_css_keyframes_t* my_css_keyframes_at(const my_css_sheet_t* sheet,
                                              size_t index);

/** @brief Keyframes rule by name; NULL when absent. */
const my_css_keyframes_t* my_css_keyframes_find(const my_css_sheet_t* sheet,
                                                const char* name);

/** @brief Name of a keyframes rule. */
const char* my_css_keyframes_name(const my_css_keyframes_t* keyframes);

/** @brief Number of stops; stops are sorted by offset (stable for equal
 * offsets, so a later stop at the same offset comes after). */
size_t my_css_keyframes_stop_count(const my_css_keyframes_t* keyframes);

/** @brief Offset of a stop in [0, 1]; -1 for an invalid index. */
double my_css_keyframes_stop_offset(const my_css_keyframes_t* keyframes,
                                    size_t stop);

/** @brief Raw declared text of `key` in a stop; NULL when the stop does
 * not declare it. Later declarations in the same stop win. */
const char* my_css_keyframes_stop_value(const my_css_keyframes_t* keyframes,
                                        size_t stop, const char* key);

/** @brief Sample `key` at progress t: picks the two stops around t among
 * the stops that declare the key and blends them with
 * my_css_property_interpolate(syntax, ...). t below the first or above
 * the last such stop clamps to it. The segment is eased by its starting
 * stop's `animation-timing-function`, linear otherwise. Returns false
 * when no stop declares the key or interpolation fails (the caller then
 * jump-cuts). */
bool my_css_keyframes_sample(const my_css_keyframes_t* keyframes,
                             const char* key, const char* syntax, double t,
                             char* out, size_t cap);

/** @brief Copy only the @keyframes of `source` into a new sheet; NULL on
 * allocation failure. Used by theme cloning. */
my_css_sheet_t* my_css_keyframes_sheet_clone(const my_allocator_t* allocator,
                                             const my_css_sheet_t* source);

/** @brief Keyframes rule the theme loaded under `name`; NULL when absent. */
const my_css_keyframes_t* my_theme_keyframes_find(const my_theme_t* theme,
                                                  const char* name);

/** @brief Time-stamped var lookup driven by the widget's `animation`
 * declaration: `<keyframes-name> <duration>` followed, in any order and
 * each at most once, by an easing (as in `transition`), a delay, an
 * iteration count (positive integer or `infinite`, default 1), a direction
 * (`normal`/`reverse`/`alternate`/`alternate-reverse`) and a fill mode
 * (`none`/`forwards`/`backwards`/`both`, default `none`), and a play state
 * (`running`/`paused`, default `running`; honoured by
 * my_theme_animation_step, ignored here because elapsed_ms is the
 * caller's). A comma list of
 * up to MY_CSS_MAX_ANIMATIONS such groups runs them all at once; for the
 * key, the last group that applies a value at that time wins. An invalid
 * group invalidates the whole declaration.
 * The host supplies the elapsed milliseconds since the animation started.
 * Each iteration runs backwards when the
 * direction says so. During the delay a value exists only with
 * `backwards`/`both`, after the last iteration only with
 * `forwards`/`both`. The key is sampled between the stops that declare it
 * and blended with the property's registered syntax. The group's easing
 * applies to each keyframe segment separately; a stop's own
 * `animation-timing-function` replaces it for the segment starting at that
 * stop. Returns false when no
 * value applies (no animation, unknown keyframes name, no stop declares
 * the key, a key with no interpolation domain, or outside the active
 * period without fill). Built-in keys interpolate without @property:
 * fg/bg/border colors as <color>, border width, radius and font size as
 * <number>;
 * the caller then falls back to my_theme_get_for_widget_var. */
bool my_theme_get_for_widget_var_animating(const my_theme_t* theme,
                                           const struct my_widget_t* widget,
                                           my_widget_state_t state,
                                           const char* key,
                                           double elapsed_ms,
                                           my_value_t* out);

/* ---------------- theme bridge ---------------- */

/**
 * @brief Load a CSS sheet into the theme. Selectors map to extended
 * theme entries (type/id/class/ancestor,state); no-pseudo writes the
 * NORMAL slot and relies on state fallback. Key aliases:
 * background-color→bg_color, color→fg_color,
 * border-color→border_color, border-width→border_width,
 * border-radius→round_radius, font-size→font_size; other keys pass
 * through unchanged. Later rules override earlier ones (source order),
 * and CSS coexists with the text format (same-key later write wins).
 */
my_ret_t my_theme_load_css(my_theme_t* theme, const char* css);

/** @brief Load CSS with the same explicit parser policy used by
 * my_css_parse_ex(). Parsing, cloning, or applying failure leaves the theme
 * untouched. */
my_ret_t my_theme_load_css_ex(my_theme_t* theme, const char* css,
                              uint32_t flags);

/** @brief Load CSS after evaluating conditional media at parse time. */
my_ret_t my_theme_load_css_media_ex(
    my_theme_t* theme, const char* css, uint32_t flags,
    const my_css_media_context_t* media);

/** @brief Extended media theme loader with explicit known/unknown facts. */
my_ret_t my_theme_load_css_media_ex2(
    my_theme_t* theme, const char* css, uint32_t flags,
    const my_css_media_context_ex_t* media);

/** @brief Load CSS with a bounded import resolver transactionally. */
my_ret_t my_theme_load_css_with_options(
    my_theme_t* theme, const char* css,
    const my_css_parse_options_t* options);

#endif /* MY_CSS_H */
