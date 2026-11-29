/**
 * @file my_css.c
 * @brief CSS subset parser + theme bridge (M18a) — subset spec in
 * my_css.h / docs/css.md.
 */
#include "myui/my_css.h"
#include "myui/my_widget.h"

#include <errno.h>
#include <stdio.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "myc/my_str.h"
#include "myr/my_font.h"

/* ---------------- lexer-ish helpers ---------------- */

/* R622: one root item of an @scope selector list — subject compound plus
 * its own ancestor path (leaner than my_css_selector_t: limits live on the
 * frame, not per root item). */
typedef struct css_scope_root_t {
  my_css_ancestor_t subject;
  u32 ancestor_count;
  my_css_ancestor_t ancestors[MY_CSS_MAX_ANCESTORS];
  bool ancestor_direct_path[MY_CSS_MAX_ANCESTORS];
} css_scope_root_t;

/* R622: one active @scope frame — bounded root selector list plus the
 * limits shared by all root items. */
typedef struct css_scope_frame_t {
  u32 root_count; /* 0 = implicit root */
  css_scope_root_t roots[MY_CSS_MAX_SCOPE_NESTING];
  u32 scope_limit_count;
  my_css_scope_limit_t scope_limits[MY_CSS_MAX_SCOPE_NESTING];
} css_scope_frame_t;

/* Cap on the root-list cross-product expansion per rule selector
 * (nested scopes multiply their root counts). */
#define MY_CSS_MAX_SCOPE_VARIANTS 16u

typedef struct css_p_t {
  const my_allocator_t* allocator;
  const char* s;
  size_t len;
  size_t pos;
  int32_t line;
  int32_t col;
  my_css_error_t* err;
  uint32_t flags;
  const my_css_media_context_ex_t* media;
  const my_css_container_context_t* container; /* R663 */
  bool failed;
  my_css_import_resolver_fn_t resolve_import;
  void* import_context;
  size_t import_total_bytes;
  size_t import_count;
  size_t import_depth;
  char import_stack[MY_CSS_MAX_IMPORT_DEPTH]
                   [MY_CSS_MAX_IMPORT_PATH_BYTES + 1u];
  css_scope_frame_t scope_frames[MY_CSS_MAX_SCOPE_NESTING];
  size_t scope_count;
  /* R629: nested `&` rules are collected here during a rule's block and
   * flushed AFTER the parent rule is appended, preserving source order. */
  my_darray_t* nest_pending;
  /* R656: import-position conformance — top-level statement count (for the
   * @charset first-statement rule) and whether the @import window closed
   * (a top-level style rule or conditional at-rule was seen). */
  u32 top_statements;
  bool import_window_closed;
  char layer_names[MY_CSS_MAX_LAYERS][MY_CSS_MAX_LAYER_NAME_BYTES + 1u];
  uint32_t layer_ranks[MY_CSS_MAX_LAYERS];
  size_t layer_count;
} css_p_t;

static my_css_error_code_t css_error_code_for(const char* msg) {
  if (strcmp(msg, "oom") == 0) {
    return MY_CSS_ERROR_OOM;
  }
  if (strcmp(msg, "CSS input exceeds resource budget") == 0) {
    return MY_CSS_ERROR_INPUT_LIMIT;
  }
  if (strcmp(msg, "unknown CSS parse flags") == 0) {
    return MY_CSS_ERROR_UNKNOWN_POLICY;
  }
  if (strcmp(msg, "CSS import resolution failed") == 0 ||
      strcmp(msg, "CSS import cycle detected") == 0 ||
      strcmp(msg, "CSS import depth exceeded") == 0 ||
      strcmp(msg, "CSS import limit exceeded") == 0 ||
      strcmp(msg, "invalid CSS import path") == 0 ||
      strcmp(msg, "CSS import path too long") == 0) {
    return MY_CSS_ERROR_IMPORT;
  }
  if (strcmp(msg, "CSS scope nesting depth exceeded") == 0 ||
      strcmp(msg, "scope ancestor depth exceeded") == 0 ||
      strcmp(msg, "scope selector list expansion exceeded") == 0) {
    return MY_CSS_ERROR_UNSUPPORTED_FEATURE;
  }
  if (strcmp(msg, "unsupported @-rule") == 0 ||
      strcmp(msg, "unsupported nested @-rule") == 0) {
    return MY_CSS_ERROR_UNSUPPORTED_FEATURE;
  }
  return MY_CSS_ERROR_SYNTAX;
}

static void css_fail(css_p_t* p, const char* msg) {
  p->failed = true;
  if (p->err != NULL && p->err->msg[0] == '\0') {
    p->err->line = p->line;
    p->err->col = p->col;
    p->err->code = css_error_code_for(msg);
    if (strcmp(msg, "unsupported @-rule") == 0 ||
        strcmp(msg, "unsupported nested @-rule") == 0) {
      p->err->capability = (uint32_t)MY_CSS_FEATURE_AT_RULES;
    } else if (strcmp(msg, "CSS scope nesting depth exceeded") == 0 ||
               strcmp(msg, "scope ancestor depth exceeded") == 0 ||
               strcmp(msg, "scope selector list expansion exceeded") == 0 ||
               strcmp(msg, "@scope nesting depth exceeded") == 0 ||
               strcmp(msg, "invalid @scope root selector") == 0 ||
               strcmp(msg, "invalid @scope limit selector") == 0 ||
               strcmp(msg, ":scope outside @scope") == 0 ||
               strcmp(msg, ":scope requires an explicit scope root") == 0 ||
               strcmp(msg, ":scope must be unqualified and outermost") == 0 ||
               strcmp(msg, "unsupported @scope syntax") == 0) {
      p->err->capability = (uint32_t)MY_CSS_FEATURE_SCOPE;
    } else if (strcmp(msg, "& outside a rule") == 0 ||
               strcmp(msg, "invalid & nested selector") == 0 ||
               strcmp(msg, "CSS & nesting depth exceeded") == 0) {
      p->err->capability = (uint32_t)MY_CSS_FEATURE_NESTING;
    } else {
      p->err->capability = 0u;
    }
    snprintf(p->err->msg, sizeof(p->err->msg), "%s", msg);
  }
}

static void css_mark_scope_error(css_p_t* p) {
  if (p->err != NULL && p->err->msg[0] != '\0') {
    p->err->capability = (uint32_t)MY_CSS_FEATURE_SCOPE;
  }
}

/* R629: generic variant — pin an already-recorded error to a capability. */
static void css_mark_capability(css_p_t* p, uint32_t capability) {
  if (p->err != NULL && p->err->msg[0] != '\0') {
    p->err->capability = capability;
  }
}

static int c_peek(css_p_t* p) {
  return p->pos < p->len ? (unsigned char)p->s[p->pos] : -1;
}

static int c_next(css_p_t* p) {
  int c = c_peek(p);
  if (c >= 0) {
    p->pos++;
    if (c == '\n') {
      p->line++;
      p->col = 1;
    } else {
      p->col++;
    }
  }
  return c;
}

static bool c_failed(css_p_t* p) {
  return p->failed;
}

/** @brief Whitespace + comments. Returns true for actual whitespace, which
 * is significant as the descendant combinator; comments alone are not. */
static bool c_ws(css_p_t* p) {
  bool separated = false;
  for (;;) {
    int c = c_peek(p);
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      separated = true;
      c_next(p);
      continue;
    }
    if (c == '/' && p->pos + 1 < p->len && p->s[p->pos + 1] == '*') {
      separated = true;
      c_next(p);
      c_next(p);
      while (c_peek(p) >= 0 &&
             !(c_peek(p) == '*' && p->pos + 1 < p->len &&
               p->s[p->pos + 1] == '/')) {
        c_next(p);
      }
      if (c_peek(p) < 0) {
        css_fail(p, "unterminated comment");
        return separated;
      }
      c_next(p);
      c_next(p);
      continue;
    }
    break;
  }
  return separated;
}

static bool c_ident_char(int c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '-';
}

/** @brief Read an identifier into out (NUL-terminated). */
static bool c_ident(css_p_t* p, char* out, size_t cap) {
  size_t n = 0;
  while (c_ident_char(c_peek(p))) {
    if (n + 1 >= cap) {
      css_fail(p, "identifier too long");
      return false;
    }
    out[n++] = (char)c_next(p);
  }
  out[n] = '\0';
  return n > 0;
}

static bool css_number(css_p_t* p, double* out, bool* integral) {
  size_t start = p->pos;
  size_t n;
  size_t digits_before = 0;
  size_t digits_after = 0;
  size_t exponent_digits = 0;
  char token[64];
  char* end;
  int c;

  c = c_peek(p);
  if (c == '+' || c == '-') {
    c_next(p);
  }
  while ((c = c_peek(p)) >= '0' && c <= '9') {
    digits_before++;
    c_next(p);
  }
  if (c_peek(p) == '.') {
    c_next(p);
    while ((c = c_peek(p)) >= '0' && c <= '9') {
      digits_after++;
      c_next(p);
    }
  }
  if (digits_before == 0 && digits_after == 0) {
    p->pos = start;
    return false;
  }
  if (c_peek(p) == 'e' || c_peek(p) == 'E') {
    c_next(p);
    c = c_peek(p);
    if (c == '+' || c == '-') {
      c_next(p);
    }
    while ((c = c_peek(p)) >= '0' && c <= '9') {
      exponent_digits++;
      c_next(p);
    }
    if (exponent_digits == 0) {
      p->pos = start;
      return false;
    }
  }
  n = p->pos - start;
  if (n >= sizeof(token)) {
    p->pos = start;
    return false;
  }
  memcpy(token, p->s + start, n);
  token[n] = '\0';
  errno = 0;
  *out = my_strtod_c(token, &end);
  if (end == token || *end != '\0' || errno == ERANGE || !isfinite(*out)) {
    p->pos = start;
    return false;
  }
  if (integral != NULL) {
    *integral = digits_after == 0 && exponent_digits == 0;
  }
  return true;
}

/* ---------------- selectors ---------------- */

/** @brief One selector item, e.g. `button.primary:hover`. */
static bool c_selector(css_p_t* p, my_css_selector_t* out) {
  bool universal = false;

  memset(out, 0, sizeof(*out));
  out->state = -1;
  /* R629: '&' = the parent-selector marker for CSS nesting (resolved by the
   * css_rule declaration block's nested-rule desugar). */
  if (c_peek(p) == '&') {
    c_next(p);
    out->nest_ref = true;
  }
  if (c_peek(p) == '*') {
    c_next(p);
    universal = true;
  }
  /* type (optional, leading ident) */
  if (c_ident_char(c_peek(p)) && c_peek(p) != '-') {
    /* note: classes start with '.', ids with '#' — plain ident = type */
    if (!c_ident(p, out->widget_type, sizeof(out->widget_type))) {
      css_fail(p, "expected selector");
      return false;
    }
  }
  if (c_peek(p) == '-') { /* idents may not START with '-' here */
    css_fail(p, "bad selector");
    return false;
  }
  /* .class / #id components; classes are stored as a required set.
   * Components are ADJACENT in CSS — no whitespace allowed (whitespace
   * is the descendant combinator, significant). */
  while (c_peek(p) == '.' || c_peek(p) == '#') {
    int kind = c_next(p);
    char buf[MY_CSS_NAME_LEN];
    if (!c_ident(p, buf, sizeof(buf))) {
      css_fail(p, "bad selector component");
      return false;
    }
    if (kind == '.') {
      size_t have = strlen(out->style_class);
      size_t need = strlen(buf);
      if (have > 0) {
        if (have + 1 + need >= sizeof(out->style_class)) {
          css_fail(p, "selector classes too long");
          return false;
        }
        out->style_class[have++] = ' ';
      } else if (need >= sizeof(out->style_class)) {
        css_fail(p, "selector class too long");
        return false;
      }
      memcpy(out->style_class + have, buf, need + 1);
    } else {
      if (out->id[0] != '\0') {
        css_fail(p, "multiple ids on one selector");
        return false;
      }
      snprintf(out->id, sizeof(out->id), "%s", buf);
    }
  }
  if (out->widget_type[0] == '\0' && out->style_class[0] == '\0' &&
      out->id[0] == '\0' && c_peek(p) != ':' && !universal &&
      !out->nest_ref) {
    css_fail(p, "empty selector");
    return false;
  }
  /* pseudo */
  if (c_peek(p) == ':') {
    char pseudo[16];
    c_next(p);
    if (!c_ident(p, pseudo, sizeof(pseudo))) {
      css_fail(p, "bad pseudo class");
      return false;
    }
    if (my_str_eq(pseudo, "hover")) {
      out->state = MY_STATE_HOVER;
    } else if (my_str_eq(pseudo, "pressed")) {
      out->state = MY_STATE_PRESSED;
    } else if (my_str_eq(pseudo, "disabled")) {
      out->state = MY_STATE_DISABLED;
    } else if (my_str_eq(pseudo, "scope")) {
      /* R627: parse-time marker — the @scope splice in css_rule validates
       * and substitutes it. R639/R640: trailing class qualifiers and one
       * state qualifier may stack (`:scope.dark:hover`) — they merge into
       * the substituted root subject. An id or a second pseudo stays
       * rejected. */
      out->scope_ref = true;
      for (;;) {
        if (c_peek(p) == '.') {
          char buf[MY_CSS_NAME_LEN];
          size_t have;
          size_t need;
          c_next(p);
          if (!c_ident(p, buf, sizeof(buf))) {
            css_fail(p, "bad selector component");
            return false;
          }
          have = strlen(out->style_class);
          need = strlen(buf);
          if (have + (have > 0u ? 1u : 0u) + need >=
              sizeof(out->style_class)) {
            css_fail(p, "selector classes too long");
            return false;
          }
          if (have > 0u) {
            out->style_class[have++] = ' ';
          }
          memcpy(out->style_class + have, buf, need + 1u);
          continue;
        }
        if (c_peek(p) == ':' && out->state == -1) {
          char state_pseudo[16];
          c_next(p);
          if (!c_ident(p, state_pseudo, sizeof(state_pseudo))) {
            css_fail(p, "bad pseudo class");
            return false;
          }
          if (my_str_eq(state_pseudo, "hover")) {
            out->state = MY_STATE_HOVER;
          } else if (my_str_eq(state_pseudo, "pressed")) {
            out->state = MY_STATE_PRESSED;
          } else if (my_str_eq(state_pseudo, "disabled")) {
            out->state = MY_STATE_DISABLED;
          } else {
            css_fail(p, ":scope must be unqualified and outermost");
            return false;
          }
          continue;
        }
        break;
      }
      if (c_peek(p) == ':' || c_peek(p) == '#') {
        css_fail(p, ":scope must be unqualified and outermost");
        return false;
      }
    } else {
      css_fail(p, "unsupported pseudo class");
      return false;
    }
  }
  return true;
}

static bool c_ancestor_copy(css_p_t* p, my_css_ancestor_t* ancestor,
                            const my_css_selector_t* selector) {
  if (selector->state != -1 || selector->widget_type[0] == '\0') {
    css_fail(p, "ancestor must have a type and no pseudo class");
    return false;
  }
  if (strlen(selector->id) >= sizeof(ancestor->id) ||
      strlen(selector->style_class) >= sizeof(ancestor->style_class)) {
    css_fail(p, "ancestor selector too long");
    return false;
  }
  snprintf(ancestor->widget_type, sizeof(ancestor->widget_type), "%s",
           selector->widget_type);
  snprintf(ancestor->id, sizeof(ancestor->id), "%s", selector->id);
  snprintf(ancestor->style_class, sizeof(ancestor->style_class), "%s",
           selector->style_class);
  return true;
}

/* ---------------- declaration values ---------------- */

typedef struct css_named_color_t {
  const char* name;
  uint32_t rgba;
} css_named_color_t;

static const css_named_color_t NAMED_COLORS[] = {
    {"red", 0xFF0000FFu},   {"green", 0x008000FFu},
    {"blue", 0x0000FFFFu},  {"white", 0xFFFFFFFFu},
    {"black", 0x000000FFu}, {"gray", 0x808080FFu},
    {"grey", 0x808080FFu},  {"orange", 0xFFA500FFu},
    {"yellow", 0xFFFF00FFu}, {"purple", 0x800080FFu},
    {"pink", 0xFFC0CBFFu},  {"cyan", 0x00FFFFFFu},
    {"transparent", 0x00000000u},
};

static bool css_named_color(const char* name, uint32_t* out) {
  size_t i;
  for (i = 0; i < sizeof(NAMED_COLORS) / sizeof(NAMED_COLORS[0]); i++) {
    if (my_str_eq(name, NAMED_COLORS[i].name)) {
      *out = NAMED_COLORS[i].rgba;
      return true;
    }
  }
  return false;
}

static int hex_digit(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

/** @brief #rgb / #rrggbb / #rrggbbaa -> rgba32. */
static bool css_hex_color(css_p_t* p, uint32_t* out) {
  size_t start;
  size_t n;
  size_t i;
  c_next(p); /* '#' */
  start = p->pos;
  while (hex_digit(c_peek(p)) >= 0) {
    c_next(p);
  }
  n = p->pos - start;
  if (n != 3 && n != 6 && n != 8) {
    return false;
  }
  if (n == 3) {
    uint32_t r = (uint32_t)hex_digit(p->s[start]);
    uint32_t g = (uint32_t)hex_digit(p->s[start + 1]);
    uint32_t b = (uint32_t)hex_digit(p->s[start + 2]);
    *out = (r << 28) | (r << 24) | (g << 20) | (g << 16) | (b << 12) |
           (b << 8) | 0xFFu;
    return true;
  }
  {
    uint32_t v = 0;
    for (i = 0; i < n; i++) {
      v = (v << 4) | (uint32_t)hex_digit(p->s[start + i]);
    }
    if (n == 6) {
      v = (v << 8) | 0xFFu;
    }
    *out = v;
    return true;
  }
}

/** @brief rgb()/rgba() component list (fn already read; alpha: 0-1
 * float or 0-255). */
static bool css_func_color(css_p_t* p, const char* fn, uint32_t* out) {
  bool has_alpha;
  double comp[4] = {0, 0, 0, 1.0};
  int n = 0;
  has_alpha = my_str_eq(fn, "rgba");
  if (c_peek(p) != '(') {
    return false;
  }
  c_next(p);
  for (n = 0; n < (has_alpha ? 4 : 3); n++) {
    bool integral;
    c_ws(p);
    if (!css_number(p, &comp[n], &integral)) {
      return false;
    }
    (void)integral;
    c_ws(p);
    if (n + 1 < (has_alpha ? 4 : 3)) {
      if (c_peek(p) != ',') {
        return false;
      }
      c_next(p);
    }
  }
  if (c_peek(p) != ')') {
    return false;
  }
  c_next(p);
  {
    uint32_t r = comp[0] < 0 ? 0 : comp[0] > 255 ? 255 : (uint32_t)comp[0];
    uint32_t g = comp[1] < 0 ? 0 : comp[1] > 255 ? 255 : (uint32_t)comp[1];
    uint32_t b = comp[2] < 0 ? 0 : comp[2] > 255 ? 255 : (uint32_t)comp[2];
    uint32_t a;
    if (!has_alpha) {
      a = 255;
    } else if (comp[3] <= 0.0) {
      a = 0;
    } else if (comp[3] <= 1.0) {
      a = (uint32_t)(comp[3] * 255.0 + 0.5); /* 0-1 float */
    } else {
      a = comp[3] > 255 ? 255 : (uint32_t)comp[3]; /* 0-255 */
    }
    *out = (r << 24) | (g << 16) | (b << 8) | a;
  }
  return true;
}

/** @brief Parse one declaration value -> my_value_t. Lenient: returns
 * false on garbage (caller skips + warns). */
static bool css_value(css_p_t* p, my_value_t* out) {
  int c = c_peek(p);
  if (c == '#') {
    uint32_t rgba;
    if (!css_hex_color(p, &rgba)) {
      return false;
    }
    my_value_set_uint32(out, rgba);
    return true;
  }
  if (c == '"' || c == '\'') {
    int q = c_next(p);
    size_t start = p->pos;
    size_t n;
    while (c_peek(p) >= 0 && c_peek(p) != q) {
      c_next(p);
    }
    if (c_peek(p) != q) {
      return false;
    }
    n = p->pos - start;
    c_next(p);
    {
      char* buf = (char*)my_mem_alloc(p->allocator, n + 1);
      if (buf == NULL) {
        return false;
      }
      memcpy(buf, p->s + start, n);
      buf[n] = '\0';
      my_value_set_str(out, buf);
      my_mem_free(p->allocator, buf);
    }
    return true;
  }
  if ((c >= '0' && c <= '9') || c == '-' || c == '+') {
    /* number [px] */
    double number;
    bool integral;
    if (!css_number(p, &number, &integral)) {
      return false;
    }
    if (integral) {
      if (number < (double)INT32_MIN || number > (double)INT32_MAX) {
        return false;
      }
      my_value_set_int32(out, (int32_t)number);
    } else {
      my_value_set_double(out, number);
    }
    /* optional px unit */
    if (c_peek(p) == 'p' && p->pos + 1 < p->len && p->s[p->pos + 1] == 'x') {
      c_next(p);
      c_next(p);
    }
    return true;
  }
  if (c_ident_char(c)) {
    char id[24];
    uint32_t rgba;
    if (!c_ident(p, id, sizeof(id))) {
      return false;
    }
    if ((my_str_eq(id, "rgb") || my_str_eq(id, "rgba")) &&
        c_peek(p) == '(') {
      if (!css_func_color(p, id, &rgba)) {
        return false;
      }
      my_value_set_uint32(out, rgba);
      return true;
    }
    if (css_named_color(id, &rgba)) {
      my_value_set_uint32(out, rgba);
      return true;
    }
    my_value_set_str(out, id); /* unknown identifier -> string */
    return true;
  }
  return false;
}

/* R665: custom property (`--*`) value — CSS Custom Properties L1 stores
 * the raw token stream (ws-trimmed; `var()` stays unresolved text until
 * the substitution phase). The capture is quote/escape and ()/[]/{} depth
 * aware; a trailing top-level `!important` sets the flag and is stripped,
 * any other top-level '!' invalidates the declaration. */
static bool css_custom_value(css_p_t* p, my_value_t* out, bool* important) {
  size_t start = p->pos;
  size_t end;
  size_t bang = p->pos;
  unsigned bangs = 0u;
  char quote = '\0';
  unsigned depth = 0u;
  char* buf;
  for (;;) {
    int c = c_peek(p);
    if (c < 0) {
      return false;
    }
    if (quote != '\0') {
      if (c == '\\' && p->pos + 1u < p->len) {
        c_next(p);
        c_next(p);
        continue;
      }
      if (c == quote) {
        quote = '\0';
      }
      c_next(p);
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = (char)c;
    } else if (c == '(' || c == '[' || c == '{') {
      depth++;
    } else if (c == '}' && depth == 0u) {
      break; /* the block's own close */
    } else if (c == ')' || c == ']' || c == '}') {
      if (depth == 0u) {
        return false; /* underflow: top-level ')' or ']' */
      }
      depth--;
    } else if (c == ';' && depth == 0u) {
      break;
    } else if (c == '!' && depth == 0u) {
      bang = p->pos;
      bangs++;
    }
    c_next(p);
  }
  end = p->pos;
  while (end > start &&
         (p->s[end - 1u] == ' ' || p->s[end - 1u] == '\t' ||
          p->s[end - 1u] == '\r' || p->s[end - 1u] == '\n')) {
    end--;
  }
  if (bangs > 0u) {
    /* only a single trailing `!important` (ws allowed after '!') is
     * legal; any other top-level '!' invalidates the declaration. */
    size_t b = bang + 1u;
    char word[16];
    size_t wl = 0u;
    while (b < end && (p->s[b] == ' ' || p->s[b] == '\t' ||
                       p->s[b] == '\r' || p->s[b] == '\n')) {
      b++;
    }
    while (b < end && c_ident_char((unsigned char)p->s[b]) &&
           wl + 1u < sizeof(word)) {
      word[wl++] = p->s[b++];
    }
    word[wl] = '\0';
    if (bangs != 1u || !my_str_eq(word, "important") || b != end) {
      return false;
    }
    *important = true;
    end = bang;
    while (end > start &&
           (p->s[end - 1u] == ' ' || p->s[end - 1u] == '\t' ||
            p->s[end - 1u] == '\r' || p->s[end - 1u] == '\n')) {
      end--;
    }
  }
  buf = (char*)my_mem_alloc(p->allocator, end - start + 1u);
  if (buf == NULL) {
    return false;
  }
  memcpy(buf, p->s + start, end - start);
  buf[end - start] = '\0';
  my_value_set_str(out, buf);
  my_mem_free(p->allocator, buf);
  return true;
}

/* R666: does the value text ahead mention a var( function token (any
 * bracket depth, quotes excluded)? Such declarations are stored as raw
 * text (css_custom_value) for lookup-time substitution instead of the
 * typed css_value path. Read-only scan; p is untouched. */
static bool css_value_mentions_var(const css_p_t* p) {
  size_t i = p->pos;
  char quote = '\0';
  unsigned depth = 0u;
  while (i < p->len) {
    char c = p->s[i];
    if (quote != '\0') {
      if (c == '\\' && i + 1u < p->len) {
        i += 2u;
        continue;
      }
      if (c == quote) {
        quote = '\0';
      }
      i++;
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
    } else if (c == '(' || c == '[' || c == '{') {
      depth++;
    } else if (c == ')' || c == ']' || c == '}') {
      if (depth == 0u) {
        break;
      }
      depth--;
    } else if (c == ';' && depth == 0u) {
      break;
    } else if (c == 'v' &&
               (i == 0u || !c_ident_char((unsigned char)p->s[i - 1u])) &&
               i + 3u < p->len && p->s[i + 1u] == 'a' &&
               p->s[i + 2u] == 'r' && p->s[i + 3u] == '(') {
      return true;
    }
    i++;
  }
  return false;
}

/* R688/R700: does the upcoming value mention a relative length unit —
 * a '%' or a number directly followed by em/rem (word-bounded)? Length
 * keys then capture raw — the generic probe rejects these suffixes. */
static bool css_value_mentions_percent(const css_p_t* p) {
  size_t i = p->pos;
  char quote = '\0';
  unsigned depth = 0u;
  while (i < p->len) {
    char c = p->s[i];
    if (quote != '\0') {
      if (c == '\\' && i + 1u < p->len) {
        i += 2u;
        continue;
      }
      if (c == quote) {
        quote = '\0';
      }
      i++;
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
    } else if (c == '(' || c == '[' || c == '{') {
      depth++;
    } else if (c == ')' || c == ']' || c == '}') {
      if (depth == 0u) {
        break;
      }
      depth--;
    } else if (c == ';' && depth == 0u) {
      break;
    } else if (c == '%') {
      return true;
    } else if (c >= '0' && c <= '9') {
      /* R700: a number followed by em/rem (then not an ident char). */
      if (i + 2u < p->len && p->s[i + 1u] == 'e' &&
          p->s[i + 2u] == 'm' &&
          (i + 3u >= p->len ||
           !c_ident_char((unsigned char)p->s[i + 3u]))) {
        return true;
      }
      if (i + 3u < p->len && p->s[i + 1u] == 'r' &&
          p->s[i + 2u] == 'e' && p->s[i + 3u] == 'm' &&
          (i + 4u >= p->len ||
           !c_ident_char((unsigned char)p->s[i + 4u]))) {
        return true;
      }
    }
    i++;
  }
  return false;
}

/* R688/R700: a relative length's shape — one trimmed token of
 * [sign]number with a '%', 'em' or 'rem' suffix (no trailing
 * garbage). */
static bool css_percent_length_value_ok(const char* text) {
  css_p_t probe;
  char* endp = NULL;
  double number;
  size_t len = strlen(text);
  memset(&probe, 0, sizeof(probe));
  probe.s = text;
  probe.len = len;
  probe.line = 1;
  probe.col = 1;
  c_ws(&probe);
  /* R700: strtod, not css_number — the latter probes "1.5e…" as a
   * scientific-notation prefix and rolls the WHOLE number back when
   * the exponent has no digits (exactly the "1.5em" shape). strtod
   * takes the longest valid prefix ("1.5"), leaving the suffix. */
  number = my_strtod_c(probe.s + probe.pos, &endp);
  (void)number;
  if (endp == NULL || endp == probe.s + probe.pos) {
    return false;
  }
  probe.pos = (size_t)(endp - probe.s);
  if (probe.pos >= probe.len) {
    return false;
  }
  if (probe.s[probe.pos] == '%') {
    probe.pos++;
  } else if (probe.len - probe.pos >= 2u &&
             probe.s[probe.pos] == 'e' && probe.s[probe.pos + 1u] == 'm' &&
             (probe.pos + 2u >= probe.len ||
              !c_ident_char((unsigned char)probe.s[probe.pos + 2u]))) {
    probe.pos += 2u;
  } else if (probe.len - probe.pos >= 3u && probe.s[probe.pos] == 'r' &&
             probe.s[probe.pos + 1u] == 'e' &&
             probe.s[probe.pos + 2u] == 'm' &&
             (probe.pos + 3u >= probe.len ||
              !c_ident_char((unsigned char)probe.s[probe.pos + 3u]))) {
    probe.pos += 3u;
  } else {
    return false;
  }
  c_ws(&probe);
  return probe.pos == probe.len;
}

/* R669: container-type takes its keyword set; container-name is a
 * whitespace-separated ident list with `none` standing alone. */
static bool css_container_property_value_ok(const char* key,
                                            const char* text) {
  if (my_str_eq(key, "container-type")) {
    return my_str_eq(text, "normal") || my_str_eq(text, "size") ||
           my_str_eq(text, "inline-size");
  }
  /* container-name */
  {
    size_t i = 0u;
    size_t len = strlen(text);
    unsigned idents = 0u;
    bool saw_none = false;
    while (i < len) {
      char word[32];
      size_t wl = 0u;
      while (i < len && (text[i] == ' ' || text[i] == '\t' ||
                         text[i] == '\r' || text[i] == '\n')) {
        i++;
      }
      if (i >= len) {
        break;
      }
      if (!c_ident_char((unsigned char)text[i])) {
        return false;
      }
      while (i < len && c_ident_char((unsigned char)text[i])) {
        if (wl + 1u >= sizeof(word)) {
          return false;
        }
        word[wl++] = text[i++];
      }
      word[wl] = '\0';
      if (my_str_eq(word, "none")) {
        saw_none = true;
      }
      idents++;
    }
    if (idents == 0u) {
      return false;
    }
    return !saw_none || idents == 1u;
  }
}

/* R686/R691: the transition declaration's bounded grammar, per
 * comma group — `--name <duration> [easing] [delay]` where easing is
 * linear/ease/ease-in/ease-out/ease-in-out or
 * cubic-bezier(x1,y1,x2,y2) (x in [0,1]), and a bare second time is
 * the delay. Bounded to four groups. */
#define MY_CSS_MAX_TRANSITION_GROUPS 4u

typedef struct {
  char name[MY_STYLE_KEY_LEN];
  double duration_ms;
  double delay_ms;
  double x1, y1, x2, y2; /* the easing curve; (0,0,1,1) is linear */
  int steps_count;       /* R699: >0 = the steps(n) easing (bezier ignored) */
  int steps_pos;         /* R702: 0=end 1=start 2=none 3=both */
} css_transition_spec_t;

/* parse one time token ("100ms"/"0.2s") into milliseconds. */
static bool css_transition_time_token(const char* token, size_t len,
                                      double* ms) {
  css_p_t probe;
  double number;
  bool integral;
  char unit[8];
  size_t ul = 0u;
  memset(&probe, 0, sizeof(probe));
  probe.s = token;
  probe.len = len;
  probe.line = 1;
  probe.col = 1;
  c_ws(&probe);
  if (!css_number(&probe, &number, &integral)) {
    return false;
  }
  while (probe.pos < probe.len && ul + 1u < sizeof(unit)) {
    unit[ul++] = probe.s[probe.pos++];
  }
  unit[ul] = '\0';
  if (probe.pos != probe.len) {
    return false;
  }
  if (my_str_eq(unit, "ms")) {
    *ms = number;
    return true;
  }
  if (my_str_eq(unit, "s")) {
    *ms = number * 1000.0;
    return true;
  }
  return false;
}

/* parse one easing token — a keyword, cubic-bezier(x1,y1,x2,y2) with
 * x in [0,1], or steps(n[, jump-start|jump-end]) (R699; the steps
 * out-params carry n and the position, 0 = not a steps easing). */
static bool css_transition_easing_token(const char* token, size_t len,
                                        double* x1, double* y1, double* x2,
                                        double* y2, int* steps_count,
                                        int* steps_pos) {
  *steps_count = 0;
  *steps_pos = 0;
  if (len > 6u && memcmp(token, "steps(", 6u) == 0 &&
      token[len - 1u] == ')') {
    css_p_t probe;
    double n;
    bool integral;
    char word[16];
    memset(&probe, 0, sizeof(probe));
    probe.s = token + 6u;
    probe.len = len - 7u;
    probe.line = 1;
    probe.col = 1;
    c_ws(&probe);
    if (!css_number(&probe, &n, &integral) || !integral || n < 1.0 ||
        n > 99.0) {
      return false;
    }
    *steps_count = (int)n;
    c_ws(&probe);
    if (probe.pos < probe.len) {
      if (probe.s[probe.pos] != ',') {
        return false;
      }
      probe.pos++;
      c_ws(&probe);
      {
        size_t wl = 0u;
        while (probe.pos < probe.len &&
               c_ident_char((unsigned char)probe.s[probe.pos])) {
          if (wl + 1u >= sizeof(word)) {
            return false;
          }
          word[wl++] = probe.s[probe.pos++];
        }
        word[wl] = '\0';
      }
      if (my_str_eq(word, "jump-start") || my_str_eq(word, "start")) {
        *steps_pos = 1;
      } else if (my_str_eq(word, "jump-end") ||
                 my_str_eq(word, "end")) {
        *steps_pos = 0;
      } else if (my_str_eq(word, "jump-none")) {
        *steps_pos = 2;
        if (*steps_count < 2) {
          return false; /* jump-none needs n >= 2 */
        }
      } else if (my_str_eq(word, "jump-both")) {
        *steps_pos = 3;
      } else {
        return false;
      }
      c_ws(&probe);
    }
    return probe.pos == probe.len;
  }
  if (len >= 2u && token[0] == '-' && token[1] == '-') {
    return false; /* a property name is not an easing */
  }
  if (len == 6u && memcmp(token, "linear", 6u) == 0) {
    /* identity: x(t) == y(t) == t for these control points. */
    *x1 = 1.0 / 3.0; *y1 = 1.0 / 3.0;
    *x2 = 2.0 / 3.0; *y2 = 2.0 / 3.0;
    return true;
  }
  if (len == 4u && memcmp(token, "ease", 4u) == 0) {
    *x1 = 0.25; *y1 = 0.1; *x2 = 0.25; *y2 = 1.0;
    return true;
  }
  if (len == 7u && memcmp(token, "ease-in", 7u) == 0) {
    *x1 = 0.42; *y1 = 0.0; *x2 = 1.0; *y2 = 1.0;
    return true;
  }
  if (len == 8u && memcmp(token, "ease-out", 8u) == 0) {
    *x1 = 0.0; *y1 = 0.0; *x2 = 0.58; *y2 = 1.0;
    return true;
  }
  if (len == 11u && memcmp(token, "ease-in-out", 11u) == 0) {
    *x1 = 0.42; *y1 = 0.0; *x2 = 0.58; *y2 = 1.0;
    return true;
  }
  if (len > 14u && memcmp(token, "cubic-bezier(", 13u) == 0 &&
      token[len - 1u] == ')') {
    css_p_t probe;
    double v[4];
    int i;
    memset(&probe, 0, sizeof(probe));
    probe.s = token + 13u;
    probe.len = len - 14u;
    probe.line = 1;
    probe.col = 1;
    for (i = 0; i < 4; i++) {
      bool integral;
      c_ws(&probe);
      if (!css_number(&probe, &v[i], &integral)) {
        return false;
      }
      c_ws(&probe);
      if (i < 3) {
        if (probe.pos >= probe.len || probe.s[probe.pos] != ',') {
          return false;
        }
        probe.pos++;
      }
    }
    c_ws(&probe);
    if (probe.pos != probe.len) {
      return false;
    }
    if (v[0] < 0.0 || v[0] > 1.0 || v[2] < 0.0 || v[2] > 1.0) {
      return false; /* x coordinates must stay in [0,1] */
    }
    *x1 = v[0]; *y1 = v[1]; *x2 = v[2]; *y2 = v[3];
    return true;
  }
  return false;
}

static void css_key_map(const char* key, char* out, size_t cap);

/* Interpolation domain of the theme's built-in keys; NULL for keys that
 * do not interpolate. */
static const char* css_builtin_key_syntax(const char* key) {
  if (my_str_eq(key, MY_STYLE_FG_COLOR) || my_str_eq(key, MY_STYLE_BG_COLOR) ||
      my_str_eq(key, MY_STYLE_BORDER_COLOR)) {
    return "<color>";
  }
  if (my_str_eq(key, MY_STYLE_BORDER_WIDTH) ||
      my_str_eq(key, MY_STYLE_ROUND_RADIUS) ||
      my_str_eq(key, MY_STYLE_FONT_SIZE)) {
    return "<number>";
  }
  return NULL;
}

/* parse one comma group into a spec (paren-aware tokens). */
static bool css_transition_group_parse(const char* text, size_t len,
                                       css_transition_spec_t* spec) {
  const char* tokens[5];
  size_t token_lens[5];
  size_t count = 0u;
  size_t i = 0u;
  size_t depth = 0u;
  size_t start = 0u;
  memset(spec, 0, sizeof(*spec));
  /* default easing: linear (identity control points). */
  spec->x1 = 1.0 / 3.0;
  spec->y1 = 1.0 / 3.0;
  spec->x2 = 2.0 / 3.0;
  spec->y2 = 2.0 / 3.0;
  while (i <= len) {
    char c = i < len ? text[i] : ',';
    if (depth == 0u && (c == ' ' || c == '\t' || c == '\r' ||
                        c == '\n' || c == ',' || i == len)) {
      size_t end = i;
      while (end > start &&
             (text[end - 1u] == ' ' || text[end - 1u] == '\t' ||
              text[end - 1u] == '\r' || text[end - 1u] == '\n')) {
        end--;
      }
      if (end > start) {
        if (count >= 5u) {
          return false;
        }
        tokens[count] = text + start;
        token_lens[count] = end - start;
        count++;
      }
      if (c == ',' || i == len) {
        break;
      }
      start = i + 1u;
    } else if (c == '(') {
      depth++;
    } else if (c == ')') {
      if (depth == 0u) {
        return false;
      }
      depth--;
    }
    i++;
  }
  if (depth != 0u || count < 2u || count > 4u) {
    return false;
  }
  /* token 0: a custom property name, or a built-in key with an
   * interpolation domain (stored as its theme key). */
  {
    size_t n;
    char raw[MY_STYLE_KEY_LEN];
    if (token_lens[0] >= sizeof(spec->name) || token_lens[0] == 0u) {
      return false;
    }
    for (n = 0u; n < token_lens[0]; n++) {
      if (!c_ident_char((unsigned char)tokens[0][n])) {
        return false;
      }
    }
    memcpy(raw, tokens[0], token_lens[0]);
    raw[token_lens[0]] = '\0';
    if (token_lens[0] >= 3u && raw[0] == '-' && raw[1] == '-') {
      memcpy(spec->name, raw, token_lens[0] + 1u);
    } else {
      css_key_map(raw, spec->name, sizeof(spec->name));
      if (css_builtin_key_syntax(spec->name) == NULL) {
        return false;
      }
    }
  }
  /* token 1: the duration. */
  if (!css_transition_time_token(tokens[1], token_lens[1],
                                 &spec->duration_ms)) {
    return false;
  }
  /* tokens 2/3: an easing and/or the delay (two bare times mean
   * duration then delay). */
  if (count >= 3u) {
    double ms;
    if (css_transition_time_token(tokens[2], token_lens[2], &ms)) {
      if (count == 4u) {
        return false; /* a delay where an easing/eof is due */
      }
      spec->delay_ms = ms;
    } else if (!css_transition_easing_token(tokens[2], token_lens[2],
                                            &spec->x1, &spec->y1, &spec->x2,
                                            &spec->y2, &spec->steps_count,
                                            &spec->steps_pos)) {
      return false;
    }
    if (count == 4u) {
      if (!css_transition_time_token(tokens[3], token_lens[3],
                                     &spec->delay_ms)) {
        return false;
      }
    }
  }
  return true;
}

/* `none` (the initial value) transitions nothing: it is never a group, so
 * css_transition_targets finds no key in it. */
static bool css_transition_value_ok(const char* text) {
  size_t len = strlen(text);
  size_t i = 0u;
  size_t depth = 0u;
  size_t groups = 0u;
  size_t start = 0u;
  if (my_str_eq(text, "none")) {
    return true;
  }
  while (i <= len) {
    char c = i < len ? text[i] : ',';
    if (depth == 0u && (c == ',' || i == len)) {
      css_transition_spec_t spec;
      if (!css_transition_group_parse(text + start, i - start, &spec)) {
        return false;
      }
      groups++;
      if (groups > MY_CSS_MAX_TRANSITION_GROUPS) {
        return false;
      }
      if (i == len) {
        break;
      }
      start = i + 1u;
    } else if (c == '(') {
      depth++;
    } else if (c == ')') {
      if (depth == 0u) {
        return false;
      }
      depth--;
    }
    i++;
  }
  return groups > 0u;
}

/* Parses a whole value text (surrounding whitespace allowed) as one
 * easing into a linear-default spec. */
static bool css_easing_text_parse(const char* text,
                                  css_transition_spec_t* spec) {
  size_t len = strlen(text);
  size_t start = 0u;
  memset(spec, 0, sizeof(*spec));
  spec->x1 = 1.0 / 3.0;
  spec->y1 = 1.0 / 3.0;
  spec->x2 = 2.0 / 3.0;
  spec->y2 = 2.0 / 3.0;
  while (start < len && (text[start] == ' ' || text[start] == '\t')) start++;
  while (len > start && (text[len - 1u] == ' ' || text[len - 1u] == '\t')) {
    len--;
  }
  return len > start &&
         css_transition_easing_token(text + start, len - start, &spec->x1,
                                     &spec->y1, &spec->x2, &spec->y2,
                                     &spec->steps_count, &spec->steps_pos);
}

static bool css_easing_text_ok(const char* text) {
  css_transition_spec_t spec;
  return css_easing_text_parse(text, &spec);
}

/* The `animation` declaration: one group of
 * `<keyframes-name> <duration> [easing] [delay] [<count>|infinite]
 * [direction] [fill-mode]`. The name and duration come first. After them,
 * a time is the delay, `infinite` or a positive integer the count, a
 * direction keyword the direction, a fill keyword the fill mode, anything
 * else must be an easing; each may appear once, in any order. */
enum {
  CSS_ANIMATION_NORMAL = 0,
  CSS_ANIMATION_REVERSE = 1,
  CSS_ANIMATION_ALTERNATE = 2,
  CSS_ANIMATION_ALTERNATE_REVERSE = 3
};
enum {
  CSS_ANIMATION_FILL_NONE = 0,
  CSS_ANIMATION_FILL_FORWARDS = 1,
  CSS_ANIMATION_FILL_BACKWARDS = 2,
  CSS_ANIMATION_FILL_BOTH = 3
};

typedef struct {
  char name[MY_CSS_NAME_LEN];
  css_transition_spec_t timing; /* duration/delay/easing; name unused */
  double iterations;            /* INFINITY for `infinite` */
  int direction;
  int fill;
  bool paused;
} css_animation_spec_t;

static bool css_token_is(const char* token, size_t len, const char* word) {
  return strlen(word) == len && memcmp(token, word, len) == 0;
}

static bool css_animation_parse(const char* text, css_animation_spec_t* spec) {
  const char* tokens[8];
  size_t lens[8];
  size_t count = 0u;
  size_t i = 0u;
  size_t len = strlen(text);
  size_t depth = 0u;
  size_t start = 0u;
  size_t t;
  bool have_easing = false, have_delay = false, have_count = false;
  bool have_direction = false, have_fill = false, have_play = false;
  memset(spec, 0, sizeof(*spec));
  spec->timing.x1 = 1.0 / 3.0;
  spec->timing.y1 = 1.0 / 3.0;
  spec->timing.x2 = 2.0 / 3.0;
  spec->timing.y2 = 2.0 / 3.0;
  spec->iterations = 1.0;
  while (i <= len) {
    char c = i < len ? text[i] : ' ';
    if (c == ',' && depth == 0u) return false;
    if (depth == 0u && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
      if (i > start) {
        if (count >= sizeof(tokens) / sizeof(tokens[0])) return false;
        tokens[count] = text + start;
        lens[count] = i - start;
        count++;
      }
      start = i + 1u;
    } else if (c == '(') {
      depth++;
    } else if (c == ')') {
      if (depth == 0u) return false;
      depth--;
    }
    i++;
  }
  if (depth != 0u || count < 2u) return false;
  if (lens[0] == 0u || lens[0] >= sizeof(spec->name) ||
      (tokens[0][0] >= '0' && tokens[0][0] <= '9') ||
      (lens[0] >= 2u && tokens[0][0] == '-' && tokens[0][1] == '-')) {
    return false;
  }
  for (t = 0u; t < lens[0]; t++) {
    if (!c_ident_char((unsigned char)tokens[0][t])) return false;
  }
  memcpy(spec->name, tokens[0], lens[0]);
  spec->name[lens[0]] = '\0';
  if (!css_transition_time_token(tokens[1], lens[1],
                                 &spec->timing.duration_ms) ||
      spec->timing.duration_ms < 0.0) {
    return false;
  }
  for (t = 2u; t < count; t++) {
    const char* tok = tokens[t];
    size_t tl = lens[t];
    double ms;
    int direction = -1;
    int fill = -1;
    if (css_token_is(tok, tl, "normal")) direction = CSS_ANIMATION_NORMAL;
    if (css_token_is(tok, tl, "reverse")) direction = CSS_ANIMATION_REVERSE;
    if (css_token_is(tok, tl, "alternate")) {
      direction = CSS_ANIMATION_ALTERNATE;
    }
    if (css_token_is(tok, tl, "alternate-reverse")) {
      direction = CSS_ANIMATION_ALTERNATE_REVERSE;
    }
    if (css_token_is(tok, tl, "none")) fill = CSS_ANIMATION_FILL_NONE;
    if (css_token_is(tok, tl, "forwards")) fill = CSS_ANIMATION_FILL_FORWARDS;
    if (css_token_is(tok, tl, "backwards")) {
      fill = CSS_ANIMATION_FILL_BACKWARDS;
    }
    if (css_token_is(tok, tl, "both")) fill = CSS_ANIMATION_FILL_BOTH;
    if (css_token_is(tok, tl, "running") || css_token_is(tok, tl, "paused")) {
      if (have_play) return false;
      have_play = true;
      spec->paused = css_token_is(tok, tl, "paused");
    } else if (direction >= 0) {
      if (have_direction) return false;
      have_direction = true;
      spec->direction = direction;
    } else if (fill >= 0) {
      if (have_fill) return false;
      have_fill = true;
      spec->fill = fill;
    } else if (css_transition_time_token(tok, tl, &ms)) {
      if (have_delay || ms < 0.0) return false;
      have_delay = true;
      spec->timing.delay_ms = ms;
    } else if (css_token_is(tok, tl, "infinite")) {
      if (have_count) return false;
      have_count = true;
      spec->iterations = INFINITY;
    } else if (tok[0] >= '0' && tok[0] <= '9') {
      size_t k;
      double n = 0.0;
      if (have_count) return false;
      for (k = 0u; k < tl; k++) {
        if (tok[k] < '0' || tok[k] > '9') return false;
        n = n * 10.0 + (double)(tok[k] - '0');
        if (n > 1000000.0) return false;
      }
      if (n < 1.0) return false;
      have_count = true;
      spec->iterations = n;
    } else if (!have_easing &&
               css_transition_easing_token(
                   tok, tl, &spec->timing.x1, &spec->timing.y1,
                   &spec->timing.x2, &spec->timing.y2,
                   &spec->timing.steps_count, &spec->timing.steps_pos)) {
      have_easing = true;
    } else {
      return false;
    }
  }
  return true;
}

static double css_transition_ease(const css_transition_spec_t* spec,
                                  double t);

/* Whether iteration `index` (0-based) of the spec runs backwards. */
static bool css_animation_iteration_reversed(const css_animation_spec_t* spec,
                                             double index) {
  bool odd = fmod(index, 2.0) >= 1.0;
  switch (spec->direction) {
    case CSS_ANIMATION_REVERSE: return true;
    case CSS_ANIMATION_ALTERNATE: return odd;
    case CSS_ANIMATION_ALTERNATE_REVERSE: return !odd;
    default: return false;
  }
}

/* Linear keyframe progress (direction applied, easing not) for the spec at
 * `elapsed_ms`, or false when the fill mode applies no animated value at
 * that time. Easing applies per keyframe segment when sampling. */
static bool css_animation_progress(const css_animation_spec_t* spec,
                                   double elapsed_ms, double* progress) {
  double duration = spec->timing.duration_ms;
  double active = elapsed_ms - spec->timing.delay_ms;
  double total;
  double index;
  double t;
  if (!(active >= 0.0)) {
    if (spec->fill != CSS_ANIMATION_FILL_BACKWARDS &&
        spec->fill != CSS_ANIMATION_FILL_BOTH) {
      return false;
    }
    index = 0.0;
    t = 0.0;
  } else {
    total = duration * spec->iterations;
    if (!(duration > 0.0) || active >= total) {
      if (spec->fill != CSS_ANIMATION_FILL_FORWARDS &&
          spec->fill != CSS_ANIMATION_FILL_BOTH) {
        return false;
      }
      /* the end state: progress 1 of the last iteration */
      index = spec->iterations - 1.0;
      if (!(index >= 0.0) || isinf(index)) index = 0.0;
      t = 1.0;
    } else {
      index = floor(active / duration);
      t = (active - index * duration) / duration;
    }
  }
  *progress = css_animation_iteration_reversed(spec, index) ? 1.0 - t : t;
  return true;
}

/* Splits an `animation` value into its top-level comma groups and parses
 * each one into specs[]. False when any group is invalid or there are more
 * than MY_CSS_MAX_ANIMATIONS. */
static bool css_animation_list_parse(const char* text,
                                     css_animation_spec_t* specs,
                                     size_t* count) {
  char group[MY_THEME_MAX_PROPERTY_VALUE_BYTES + 1u];
  size_t len = strlen(text);
  size_t i;
  size_t start = 0u;
  size_t depth = 0u;
  *count = 0u;
  for (i = 0u; i <= len; i++) {
    char c = i < len ? text[i] : ',';
    if (c == '(') {
      depth++;
    } else if (c == ')') {
      if (depth == 0u) return false;
      depth--;
    } else if (c == ',' && depth == 0u) {
      size_t n = i - start;
      if (*count >= MY_CSS_MAX_ANIMATIONS || n >= sizeof(group)) {
        return false;
      }
      memcpy(group, text + start, n);
      group[n] = '\0';
      if (!css_animation_parse(group, &specs[*count])) return false;
      (*count)++;
      start = i + 1u;
    }
  }
  return depth == 0u && *count > 0u;
}

/* `none` is the initial value: no animation applies, so a later rule (for
 * example under prefers-reduced-motion) can switch one off. */
static bool css_animation_value_ok(const char* text) {
  css_animation_spec_t specs[MY_CSS_MAX_ANIMATIONS];
  size_t count;
  return my_str_eq(text, "none") ||
         css_animation_list_parse(text, specs, &count);
}

/* R672: bounded @property syntax primitives — <color>/<length>/
 * <number>/<integer>/<string>/<percentage> and `*` (unknown syntax
 * strings carry no enforcement, documented). The text must parse as one
 * full value of the primitive's type. */
static bool css_container_ws(char c);
static bool css_syntax_is_primitive(const char* s) {
  return my_str_eq(s, "<color>") || my_str_eq(s, "<length>") ||
         my_str_eq(s, "<number>") || my_str_eq(s, "<integer>") ||
         my_str_eq(s, "<string>") || my_str_eq(s, "<percentage>");
}

static bool css_property_syntax_primitive_check(const char* prim,
                                                const char* text) {
  css_p_t probe;
  my_value_t v;
  bool ok;
  if (my_str_eq(prim, "<percentage>")) {
    /* R676: a number immediately followed by '%' — no intervening
     * whitespace, no other unit. Dedicated scan: the generic css_value
     * probe would swallow a `px` suffix before the '%' check. */
    double number;
    bool integral;
    memset(&probe, 0, sizeof(probe));
    probe.s = text;
    probe.len = strlen(text);
    probe.line = 1;
    probe.col = 1;
    c_ws(&probe);
    if (!css_number(&probe, &number, &integral)) {
      return false;
    }
    (void)number;
    (void)integral;
    if (c_peek(&probe) != '%') {
      return false;
    }
    c_next(&probe);
    c_ws(&probe);
    return c_peek(&probe) < 0;
  }
  if (!my_str_eq(prim, "<color>") && !my_str_eq(prim, "<length>") &&
      !my_str_eq(prim, "<number>") && !my_str_eq(prim, "<integer>") &&
      !my_str_eq(prim, "<string>")) {
    return true;
  }
  my_value_init(&v, NULL);
  memset(&probe, 0, sizeof(probe));
  probe.s = text;
  probe.len = strlen(text);
  probe.line = 1;
  probe.col = 1;
  c_ws(&probe);
  ok = css_value(&probe, &v);
  if (ok) {
    c_ws(&probe);
    ok = c_peek(&probe) < 0;
  }
  if (ok) {
    if (my_str_eq(prim, "<color>")) {
      ok = my_value_type(&v) == MY_VALUE_UINT32;
    } else if (my_str_eq(prim, "<length>") ||
               my_str_eq(prim, "<number>")) {
      ok = my_value_type(&v) == MY_VALUE_INT32 ||
           my_value_type(&v) == MY_VALUE_DOUBLE;
    } else if (my_str_eq(prim, "<integer>")) {
      ok = my_value_type(&v) == MY_VALUE_INT32;
    } else { /* <string>: quoted only */
      size_t first = 0u;
      while (text[first] == ' ' || text[first] == '\t' ||
             text[first] == '\r' || text[first] == '\n') {
        first++;
      }
      ok = my_value_type(&v) == MY_VALUE_STR &&
           (text[first] == '"' || text[first] == '\'');
    }
  }
  my_value_reset(&v);
  return ok;
}

/* R678: byte-exact ident alternative — the text trimmed of surrounding
 * whitespace equals the keyword (engine lowercase-exact convention). */
static bool css_syntax_ident_matches(const char* ident, const char* text) {
  const char* start = text;
  const char* end = text + strlen(text);
  size_t ident_len = strlen(ident);
  while (start < end && (*start == ' ' || *start == '\t' ||
                         *start == '\r' || *start == '\n')) {
    start++;
  }
  while (end > start && (end[-1] == ' ' || end[-1] == '\t' ||
                         end[-1] == '\r' || end[-1] == '\n')) {
    end--;
  }
  return (size_t)(end - start) == ident_len &&
         memcmp(start, ident, ident_len) == 0;
}

static bool css_syntax_ident_ok(const char* s, size_t length) {
  size_t i;
  if (length == 0u) {
    return false;
  }
  for (i = 0u; i < length; i++) {
    if (!c_ident_char((unsigned char)s[i])) {
      return false;
    }
  }
  return true;
}

/* R678: `a | b` combinations — the value matches when any trimmed
 * alternative accepts it. Ident alternatives compare byte-exact;
 * primitive alternatives reuse the R672/R676 gates. A combination
 * holding an unrecognized component (unknown primitive, malformed or
 * empty alternative) stays unenforced: the R672 unknown-string
 * deferral, applied per whole combination. */
/* R690/R692: a list component (`+`/`#` multiplier) — every item must
 * satisfy the component gate (the caller strips the suffix and passes
 * the separator). Leading/trailing separators reject; at least one
 * item. */
static bool css_list_multiplier_check(const char* component, char sep,
                                      const char* text) {
  size_t n, i;
  if (sep != ' ') {
    size_t tlen = strlen(text);
    size_t first = 0u;
    size_t last = tlen;
    while (first < tlen && css_container_ws(text[first])) {
      first++;
    }
    while (last > first && css_container_ws(text[last - 1u])) {
      last--;
    }
    if (first >= last || text[first] == sep || text[last - 1u] == sep) {
      return false;
    }
  }
  n = my_css_list_count(text, sep);
  if (n == 0u) {
    return false; /* at least one item */
  }
  for (i = 0u; i < n; i++) {
    char item[MY_THEME_MAX_PROPERTY_VALUE_BYTES + 1u];
    bool ok;
    if (!my_css_list_at(text, sep, i, item, sizeof(item))) {
      return false;
    }
    if (css_syntax_is_primitive(component)) {
      ok = css_property_syntax_primitive_check(component, item);
    } else {
      ok = css_syntax_ident_matches(component, item);
    }
    if (!ok) {
      return false;
    }
  }
  return true;
}

static bool css_property_syntax_multichoice_check(const char* syntax,
                                                  const char* text) {
  char buf[64];
  char* cursor;
  snprintf(buf, sizeof(buf), "%s", syntax);
  cursor = buf;
  for (;;) {
    char* bar = strchr(cursor, '|');
    char* end = bar != NULL ? bar : cursor + strlen(cursor);
    char* start = cursor;
    char sep = 0;
    while (start < end && (*start == ' ' || *start == '\t' ||
                           *start == '\r' || *start == '\n')) {
      start++;
    }
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' ||
                           end[-1] == '\r' || end[-1] == '\n')) {
      end--;
    }
    /* R692: a `+`/`#` multiplier suffix on the alternative. */
    if (end - start >= 2u &&
        (end[-1] == '+' || end[-1] == '#')) {
      sep = end[-1] == '+' ? ' ' : ',';
      end--;
      while (end > start && (end[-1] == ' ' || end[-1] == '\t' ||
                             end[-1] == '\r' || end[-1] == '\n')) {
        end--;
      }
    }
    *end = '\0';
    if (start == end) {
      return true; /* empty alternative: unenforced */
    }
    if (start[0] == '<') {
      if (!css_syntax_is_primitive(start)) {
        return true; /* unknown primitive: unenforced */
      }
      if (sep != 0) {
        if (css_list_multiplier_check(start, sep, text)) {
          return true;
        }
      } else if (css_property_syntax_primitive_check(start, text)) {
        return true;
      }
    } else {
      if (!css_syntax_ident_ok(start, (size_t)(end - start))) {
        return true; /* malformed alternative: unenforced */
      }
      if (sep != 0) {
        if (css_list_multiplier_check(start, sep, text)) {
          return true;
        }
      } else if (css_syntax_ident_matches(start, text)) {
        return true;
      }
    }
    if (bar == NULL) {
      break;
    }
    cursor = bar + 1;
  }
  return false;
}

static bool css_property_syntax_check(const char* syntax, const char* text) {
  size_t slen;
  if (syntax == NULL || syntax[0] == '\0' || my_str_eq(syntax, "*")) {
    return true;
  }
  if (strchr(syntax, '|') != NULL) {
    return css_property_syntax_multichoice_check(syntax, text);
  }
  /* R690: a `+` (space-separated) or `#` (comma-separated) multiplier
   * — every item must satisfy the component gate (a known primitive
   * or a lone ident; anything else stays unenforced). */
  slen = strlen(syntax);
  if (slen >= 2u && (syntax[slen - 1u] == '+' || syntax[slen - 1u] == '#')) {
    char component[64];
    char sep = syntax[slen - 1u] == '+' ? ' ' : ',';
    size_t clen = slen - 1u;
    if (clen >= sizeof(component)) {
      return true; /* unenforced */
    }
    memcpy(component, syntax, clen);
    component[clen] = '\0';
    if (!css_syntax_is_primitive(component) &&
        !css_syntax_ident_ok(component, clen)) {
      return true; /* unknown component: unenforced */
    }
    return css_list_multiplier_check(component, sep, text);
  }
  if (!css_syntax_is_primitive(syntax)) {
    /* R680: a lone ident syntax string ("small") enforces byte-exact
     * — the same gate as an ident alternative inside a combination.
     * Anything else stays unenforced (R672 deferral). */
    if (css_syntax_ident_ok(syntax, strlen(syntax))) {
      return css_syntax_ident_matches(syntax, text);
    }
    return true; /* unknown syntax string: unenforced */
  }
  return css_property_syntax_primitive_check(syntax, text);
}

/* ---------------- key aliases ---------------- */

typedef struct css_alias_t {
  const char* css;
  const char* key;
} css_alias_t;

static const css_alias_t KEY_ALIASES[] = {
    {"background-color", MY_STYLE_BG_COLOR}, {"background", MY_STYLE_BG_COLOR},
    {"color", MY_STYLE_FG_COLOR},           {"border-color", MY_STYLE_BORDER_COLOR},
    {"border-width", MY_STYLE_BORDER_WIDTH}, {"border-radius", MY_STYLE_ROUND_RADIUS},
    {"font-size", MY_STYLE_FONT_SIZE},
    {"container-type", MY_STYLE_CONTAINER_TYPE},
    {"container-name", MY_STYLE_CONTAINER_NAME},
    {"transition", MY_STYLE_TRANSITION},
    {"animation", MY_STYLE_ANIMATION},
};

static void css_key_map(const char* key, char* out, size_t cap) {
  size_t i;
  for (i = 0; i < sizeof(KEY_ALIASES) / sizeof(KEY_ALIASES[0]); i++) {
    if (my_str_eq(key, KEY_ALIASES[i].css)) {
      snprintf(out, cap, "%s", KEY_ALIASES[i].key);
      return;
    }
  }
  snprintf(out, cap, "%s", key);
}

/* ---------------- rule parser ---------------- */

static my_css_rule_t* css_rule_new(const my_allocator_t* allocator,
                                   uint32_t layer_order) {
  my_css_rule_t* r =
      (my_css_rule_t*)my_mem_calloc(allocator, 1, sizeof(my_css_rule_t));
  if (r == NULL) {
    return NULL;
  }
  r->layer_order = layer_order;
  r->selectors = my_darray_create(allocator, 0);
  r->decls = my_darray_create(allocator, 0);
  if (r->selectors == NULL || r->decls == NULL) {
    if (r->selectors != NULL) {
      my_darray_destroy(r->selectors);
    }
    if (r->decls != NULL) {
      my_darray_destroy(r->decls);
    }
    my_mem_free(allocator, r);
    return NULL;
  }
  return r;
}

static void css_rule_destroy(const my_allocator_t* allocator,
                             my_css_rule_t* r) {
  size_t i, n;
  if (r == NULL) {
    return;
  }
  n = my_darray_size(r->selectors);
  for (i = 0; i < n; i++) {
    my_mem_free(allocator, my_darray_get(r->selectors, i));
  }
  n = my_darray_size(r->decls);
  for (i = 0; i < n; i++) {
    my_css_decl_t* d = (my_css_decl_t*)my_darray_get(r->decls, i);
    my_value_reset(&d->value);
    my_mem_free(allocator, d);
  }
  my_darray_destroy(r->selectors);
  my_darray_destroy(r->decls);
  my_mem_free(allocator, r);
}

/** @brief @rule: skip to the end of its block (or ';'). */
static void css_skip_atrule(css_p_t* p, bool warn) {
  int depth = 0;
  char quote = '\0';
  if (warn) {
    MY_LOGW("my_css: skipping @-rule (unsupported)");
  }
  while (c_peek(p) >= 0) {
    int c = c_peek(p);
    if (quote != '\0') {
      c_next(p);
      if (c == '\\' && c_peek(p) >= 0) {
        c_next(p);
      } else if (c == quote) {
        quote = '\0';
      }
      continue;
    }
    if (c == '/' && p->pos + 1 < p->len && p->s[p->pos + 1] == '*') {
      c_next(p);
      c_next(p);
      while (c_peek(p) >= 0 &&
             !(c_peek(p) == '*' && p->pos + 1 < p->len &&
               p->s[p->pos + 1] == '/')) {
        c_next(p);
      }
      if (c_peek(p) < 0) {
        css_fail(p, "unterminated @-rule comment");
        return;
      }
      c_next(p);
      c_next(p);
      continue;
    }
    c = c_next(p);
    if (c == '\'' || c == '"') {
      quote = (char)c;
      continue;
    }
    if (c == '{') {
      depth++;
    } else if (c == '}') {
      depth--;
      if (depth == 0) {
        return;
      }
    } else if (c == ';' && depth == 0) {
      return;
    }
  }
  if (quote != '\0') {
    css_fail(p, "unterminated @-rule string");
  } else if (depth > 0) {
    css_fail(p, "unterminated @-rule");
  }
}

static bool css_parse_rules(css_p_t* p, my_css_sheet_t* sheet,
                            bool nested, size_t media_depth,
                            uint32_t layer_id);
static bool css_skip_or_reject_atrule_with_capability(
    css_p_t* p, uint32_t capability);
static bool css_media_capabilities_valid(
    const my_css_media_context_ex_t* media);
static bool css_media_condition(css_p_t* p, const char* query, size_t length,
                                bool* matches, bool* conditional);
static bool css_supports_condition(const char* query, size_t length,
                                   const my_allocator_t* allocator,
                                   bool* matches);
static bool css_layer_name_valid(const char* name, size_t length);
static uint32_t css_layer_find_or_add(css_p_t* p, const char* name,
                                      size_t length);
static uint32_t css_layer_add_anonymous(css_p_t* p);
static bool css_container_query_matches(css_p_t* p, const char* query,
                                        size_t query_length, bool* matches);
static bool css_container_query_opens(css_p_t* p);

/* R654: !important lifts a declaration into a flat top cascade tier — the
 * boost must clear the deepest layered negative (-64*100000) plus the full
 * normal range (~90k); among important declarations the usual specificity
 * applies. */
#define MY_CSS_IMPORTANT_SPECIFICITY 10000000

static bool css_read_import_path(css_p_t* p, char* path, size_t cap,
                                 size_t* path_len) {
  size_t length = 0u;
  int quote;

  c_ws(p);
  quote = c_peek(p);
  if (quote != '\'' && quote != '"') return false;
  c_next(p);
  while (c_peek(p) >= 0 && c_peek(p) != quote) {
    int c = c_next(p);
    if (c == '\\') {
      c = c_peek(p);
      if (c < 0) return false;
      c = c_next(p);
    }
    if (c < 0 || c == '\n' || c == '\r' || c == '\0') return false;
    if (length + 1u >= cap) {
      css_fail(p, "CSS import path too long");
      return false;
    }
    path[length++] = (char)c;
  }
  if (c_peek(p) != quote) return false;
  c_next(p);
  path[length] = '\0';
  *path_len = length;
  return length > 0u;
}

static bool css_import_path_safe(const char* path, size_t length) {
  size_t start = 0u;
  size_t i;
  if (path == NULL || length == 0u || path[0] == '/' || path[0] == '\\') {
    return false;
  }
  for (i = 0u; i <= length; ++i) {
    if (i == length || path[i] == '/') {
      size_t segment_length = i - start;
      if (segment_length == 0u ||
          (segment_length == 1u && path[start] == '.') ||
          (segment_length == 2u && path[start] == '.' &&
           path[start + 1u] == '.')) {
        return false;
      }
      start = i + 1u;
      continue;
    }
    if (path[i] == '\\' || path[i] == ':' ||
        (unsigned char)path[i] < 0x20u) {
      return false;
    }
  }
  return true;
}

/* R651: a bad media qualifier on @import — strict rejects with the IMPORTS
 * capability; compatibility mode skips just the import (the statement has
 * already been consumed, so no at-rule scan). */
static bool css_import_qualifier_fail(css_p_t* p) {
  if ((p->flags & MY_CSS_PARSE_STRICT_AT_RULES) != 0u) {
    return css_skip_or_reject_atrule_with_capability(
        p, (uint32_t)MY_CSS_FEATURE_IMPORTS);
  }
  MY_LOGW("my_css: skipping @import (invalid media qualifier)");
  return true;
}

/* R652/R653: qualifier text helpers — whitespace test and a balanced paren
 * group scan (quote/escape aware). Returns the index of the matching ')' of
 * the group opening at text[start]. */
static bool css_qualifier_is_ws(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool css_qualifier_group_end(const char* text, size_t length,
                                    size_t start, size_t* end) {
  size_t depth = 0u;
  char quote = '\0';
  size_t i;
  for (i = start; i < length; ++i) {
    char ch = text[i];
    if (quote != '\0') {
      if (ch == '\\' && i + 1u < length) {
        ++i;
        continue;
      }
      if (ch == quote) quote = '\0';
      continue;
    }
    if (ch == '\'' || ch == '"') {
      quote = ch;
    } else if (ch == '(') {
      depth++;
    } else if (ch == ')') {
      depth--;
      if (depth == 0u) {
        *end = i;
        return true;
      }
    }
  }
  return false;
}

static bool css_parse_import_atrule(css_p_t* p, my_css_sheet_t* sheet,
                                    size_t media_depth, uint32_t layer_id) {
  char path[MY_CSS_MAX_IMPORT_PATH_BYTES + 1u];
  my_css_import_source_t source;
  const char* old_s;
  size_t old_len, old_pos, path_len;
  int32_t old_line, old_col;
  size_t i;
  bool parsed;
  uint32_t import_layer = layer_id;

  if (!css_read_import_path(p, path, sizeof(path), &path_len)) {
    return css_skip_or_reject_atrule_with_capability(
        p, (uint32_t)MY_CSS_FEATURE_IMPORTS);
  }
  /* R651: optional media qualifier between the path and ';' — evaluated
   * with the full media-condition machinery (R650); a non-matching import
   * is skipped without resolving. */
  c_ws(p);
  if (c_peek(p) == ';') {
    c_next(p);
  } else {
    char query[MY_CSS_MAX_MEDIA_QUERY_BYTES + 1u];
    size_t query_length = 0u;
    size_t paren_depth = 0u;
    char quote = '\0';
    bool query_matches = false;
    bool conditional = false;
    for (;;) {
      int c = c_peek(p);
      if (c < 0) return css_import_qualifier_fail(p);
      if (quote != '\0') {
        if (query_length >= MY_CSS_MAX_MEDIA_QUERY_BYTES) {
          css_fail(p, "media query too long");
          return false;
        }
        query[query_length++] = (char)c_next(p);
        if (c == '\\' && c_peek(p) >= 0) {
          if (query_length >= MY_CSS_MAX_MEDIA_QUERY_BYTES) {
            css_fail(p, "media query too long");
            return false;
          }
          query[query_length++] = (char)c_next(p);
        } else if (c == quote) {
          quote = '\0';
        }
        continue;
      }
      if (c == '\'' || c == '"') {
        quote = (char)c;
      } else if (c == '(') {
        paren_depth++;
      } else if (c == ')' && paren_depth > 0u) {
        paren_depth--;
      } else if (c == ';' && paren_depth == 0u) {
        break;
      }
      if (query_length >= MY_CSS_MAX_MEDIA_QUERY_BYTES) {
        css_fail(p, "media query too long");
        return false;
      }
      query[query_length++] = (char)c_next(p);
    }
    /* the keyword-boundary checks below read one byte past the qualifier —
     * terminate so that byte is never uninitialized stack garbage. */
    query[query_length] = '\0';
    c_next(p); /* ';' */
    {
      /* R652/R653: the qualifier is a three-stage pipeline — an optional
       * leading `layer(name)` (R653), then an optional `supports(...)`
       * (R652), then the media query (R651). */
      const char* media_query = query;
      size_t media_length = query_length;
      size_t qpos = 0u;
      while (qpos < query_length && css_qualifier_is_ws(query[qpos])) qpos++;
      /* R653/R655: `layer(name)` — the imported rules carry the named
       * layer's order; bare `layer` (anonymous, R655) registers a fresh
       * order per occurrence. */
      if (query_length - qpos >= 5u &&
          memcmp(query + qpos, "layer", 5u) == 0 &&
          !c_ident_char((unsigned char)query[qpos + 5u])) {
        size_t gpos = qpos + 5u;
        size_t end = 0u;
        size_t name_start;
        size_t name_length;
        char full_name[MY_CSS_MAX_LAYER_NAME_BYTES + 1u];
        while (gpos < query_length && css_qualifier_is_ws(query[gpos])) {
          gpos++;
        }
        if (gpos >= query_length || query[gpos] != '(') {
          /* R655: bare `layer` — anonymous import layer, a fresh order per
           * occurrence. */
          import_layer = css_layer_add_anonymous(p);
          if (import_layer == MY_CSS_UNLAYERED_ORDER) {
            return css_import_qualifier_fail(p);
          }
          qpos = gpos;
        } else {
          if (!css_qualifier_group_end(query, query_length, gpos, &end)) {
            return css_import_qualifier_fail(p);
          }
        name_start = gpos + 1u;
        name_length = end - name_start;
        while (name_length > 0u &&
               css_qualifier_is_ws(query[name_start])) {
          name_start++;
          name_length--;
        }
        while (name_length > 0u &&
               css_qualifier_is_ws(query[name_start + name_length - 1u])) {
          name_length--;
        }
        if (!css_layer_name_valid(query + name_start, name_length)) {
          return css_import_qualifier_fail(p);
        }
        if (layer_id != MY_CSS_UNLAYERED_ORDER) {
          /* inside an @layer block the import layer nests (parent.name),
           * mirroring the @layer at-rule. */
          const char* parent = p->layer_names[layer_id];
          size_t parent_len = strlen(parent);
          if (parent_len + 1u + name_length > MY_CSS_MAX_LAYER_NAME_BYTES) {
            css_fail(p, "nested CSS layer name too long");
            return false;
          }
          memcpy(full_name, parent, parent_len);
          full_name[parent_len] = '.';
          memcpy(full_name + parent_len + 1u, query + name_start,
                 name_length);
          name_length += parent_len + 1u;
        } else {
          memcpy(full_name, query + name_start, name_length);
        }
        import_layer = css_layer_find_or_add(p, full_name, name_length);
        if (import_layer == MY_CSS_UNLAYERED_ORDER) {
          return css_import_qualifier_fail(p);
        }
        qpos = end + 1u;
        }
      }
      while (qpos < query_length && css_qualifier_is_ws(query[qpos])) qpos++;
      /* R652: `supports(...)` — exactly one balanced group after the
       * keyword; whatever follows is the media query. */
      if (query_length - qpos >= 9u &&
          memcmp(query + qpos, "supports", 8u) == 0 &&
          !c_ident_char((unsigned char)query[qpos + 8u])) {
        size_t gpos = qpos + 8u;
        size_t end = 0u;
        bool supports_matches = false;
        while (gpos < query_length && css_qualifier_is_ws(query[gpos])) {
          gpos++;
        }
        if (gpos < query_length && query[gpos] == '(') {
          if (!css_qualifier_group_end(query, query_length, gpos, &end)) {
            return css_import_qualifier_fail(p);
          }
          if (!css_supports_condition(query + gpos, end - gpos + 1u,
                                      p->allocator, &supports_matches)) {
            return css_import_qualifier_fail(p);
          }
          if (!supports_matches) {
            return true;
          }
          qpos = end + 1u;
        }
      }
      media_query = query + qpos;
      media_length = query_length - qpos;
      while (media_length > 0u && css_qualifier_is_ws(*media_query)) {
        media_query++;
        media_length--;
      }
      if (quote != '\0' || paren_depth != 0u) {
        return css_import_qualifier_fail(p);
      }
      if (media_length > 0u) {
        if (!css_media_condition(p, media_query, media_length,
                                 &query_matches, &conditional)) {
          return css_import_qualifier_fail(p);
        }
        if (conditional && p->media == NULL) {
          return css_import_qualifier_fail(p);
        }
        if (!query_matches) {
          return true;
        }
      }
    }
  }
  if (!css_import_path_safe(path, path_len)) {
    css_fail(p, "invalid CSS import path");
    return false;
  }
  if (p->resolve_import == NULL) {
    if ((p->flags & MY_CSS_PARSE_STRICT_AT_RULES) != 0u) {
      p->failed = true;
      if (p->err != NULL && p->err->msg[0] == '\0') {
        p->err->line = p->line;
        p->err->col = p->col;
        p->err->code = MY_CSS_ERROR_UNSUPPORTED_FEATURE;
        p->err->capability = (uint32_t)MY_CSS_FEATURE_IMPORTS;
        snprintf(p->err->msg, sizeof(p->err->msg), "%s",
                 "unsupported @-rule");
      }
      return false;
    }
    MY_LOGW("my_css: skipping @import without resolver");
    return true;
  }
  if (p->import_depth >= MY_CSS_MAX_IMPORT_DEPTH) {
    css_fail(p, "CSS import depth exceeded");
    return false;
  }
  if (p->import_count >= MY_CSS_MAX_IMPORTS) {
    css_fail(p, "CSS import limit exceeded");
    return false;
  }
  for (i = 0u; i < p->import_depth; ++i) {
    if (strcmp(p->import_stack[i], path) == 0) {
      css_fail(p, "CSS import cycle detected");
      return false;
    }
  }
  memset(&source, 0, sizeof(source));
  if (!p->resolve_import(p->import_context, path, path_len, &source)) {
    css_fail(p, "CSS import resolution failed");
    return false;
  }
  if ((source.css == NULL && source.len != 0u) ||
      source.len > MY_CSS_MAX_BYTES ||
      source.len > MY_CSS_MAX_BYTES - p->import_total_bytes) {
    if (source.release != NULL) {
      source.release(source.release_context, source.css, source.len);
    }
    css_fail(p, "CSS input exceeds resource budget");
    return false;
  }
  p->import_total_bytes += source.len;
  p->import_count++;
  snprintf(p->import_stack[p->import_depth],
           sizeof(p->import_stack[p->import_depth]), "%s", path);
  old_s = p->s;
  old_len = p->len;
  old_pos = p->pos;
  old_line = p->line;
  old_col = p->col;
  p->s = source.css != NULL ? source.css : "";
  p->len = source.len;
  p->pos = 0u;
  p->line = 1;
  p->col = 1;
  p->import_depth++;
  parsed = css_parse_rules(p, sheet, false, media_depth, import_layer);
  p->import_depth--;
  p->s = old_s;
  p->len = old_len;
  p->pos = old_pos;
  p->line = old_line;
  p->col = old_col;
  if (source.release != NULL) {
    source.release(source.release_context, source.css, source.len);
  }
  return parsed;
}

/** @brief Fill the legacy single-ancestor view, then push a heap copy of
 * SEL onto the rule's selector group. */
static bool css_rule_push_selector(css_p_t* p, my_css_rule_t* r,
                                   my_css_selector_t* sel) {
  my_css_selector_t* slot;
  if (sel->ancestor_count == 1u && sel->ancestors[0].id[0] == '\0') {
    size_t type_len = strlen(sel->ancestors[0].widget_type);
    size_t class_len = strlen(sel->ancestors[0].style_class);
    if (type_len + (class_len > 0u ? 1u + class_len : 0u) <
        sizeof(sel->ancestor_type)) {
      memcpy(sel->ancestor_type, sel->ancestors[0].widget_type, type_len);
      if (class_len > 0u) {
        sel->ancestor_type[type_len] = '.';
        memcpy(sel->ancestor_type + type_len + 1u,
               sel->ancestors[0].style_class, class_len);
      }
      sel->ancestor_type[type_len + (class_len > 0u ? 1u + class_len : 0u)] =
          '\0';
      sel->ancestor_direct = sel->ancestor_direct_path[0];
    }
  }
  slot = (my_css_selector_t*)my_mem_calloc(p->allocator, 1,
                                           sizeof(my_css_selector_t));
  if (slot == NULL) {
    css_fail(p, "oom");
    return false;
  }
  *slot = *sel;
  if (my_darray_push(r->selectors, slot) != MY_RET_OK) {
    my_mem_free(p->allocator, slot);
    css_fail(p, "oom");
    return false;
  }
  return true;
}

static bool css_parse_decl_block(css_p_t* p, my_css_rule_t* r,
                                 my_css_sheet_t* sheet, u32 depth,
                                 size_t at_depth);

/* R638: nested conditional groups evaluate their prelude with the same
 * machinery as the rules-level at-rules (defined further down). */
static bool css_skip_or_reject_atrule(css_p_t* p);
static bool css_skip_or_reject_atrule_with_capability(css_p_t* p,
                                                      uint32_t capability);
static bool css_read_atrule_prelude(css_p_t* p, char* out, size_t cap,
                                    size_t* length);
static bool css_supports_condition(const char* query, size_t length,
                                   const my_allocator_t* allocator,
                                   bool* matches);
static bool css_media_condition(css_p_t* p, const char* query, size_t length,
                                bool* matches, bool* conditional);

/* R629/R636/R641: the subset nests three levels (a nested rule's own block
 * takes further `&` rules down to depth 3; depth 4+ is rejected). */
#define MY_CSS_MAX_NEST_DEPTH 3u

/* R634: a nested rule's selector prelude is a comma group; each arm is
 * desugared against every parent selector (arms x variants cross product). */
#define MY_CSS_MAX_NEST_ARMS 8u

/* R629: parse one nested `&` rule at a declaration-block statement
 * boundary (the parser sits on the statement's first compound). The
 * selector path must hold exactly one parent marker; `&` alone/
 * `&:pseudo`/`&.class` merge onto the parent subject, while `& <path>`/
 * `& > <path>` place the parent at the outermost ancestor slot. R637: the
 * marker may sit at any compound position — at the subject slot the arm
 * compounds ahead of it become the parent's innermost ancestors; mid-chain
 * the whole parent selector lands in the marker's slot (its ancestors
 * travel with it). Parent selectors are already fully resolved (scope
 * spliced), so the desugar is a plain substitution — one variant per
 * parent selector, inheriting layer order and scope limits (root indices
 * shift past the substituted slots). R634: the prelude is a comma group —
 * each arm folds and substitutes independently into the same rule
 * (arm-major order). R636: the nested rule's own block takes one further
 * level of `&` rules — the parent's selectors are already fully desugared,
 * so the same substitution recurses unchanged. */
static bool css_nest_rule(css_p_t* p, my_css_rule_t* parent,
                          my_css_sheet_t* sheet, u32 depth, size_t at_depth) {
  my_css_selector_t arms[MY_CSS_MAX_NEST_ARMS][MY_CSS_MAX_ANCESTORS + 1u];
  bool arm_direct[MY_CSS_MAX_NEST_ARMS][MY_CSS_MAX_ANCESTORS + 1u];
  size_t arm_counts[MY_CSS_MAX_NEST_ARMS];
  size_t arm_marker[MY_CSS_MAX_NEST_ARMS];
  size_t arm_count = 0u;
  my_css_rule_t* nr;
  size_t ai, i, pi;
  if (depth >= MY_CSS_MAX_NEST_DEPTH) {
    css_fail(p, "CSS & nesting depth exceeded");
    return false;
  }
  /* parse the arm group: compound runs separated by top-level commas */
  for (;;) {
    my_css_selector_t(*compounds)[MY_CSS_MAX_ANCESTORS + 1u];
    bool* direct_between;
    size_t count = 0u;
    size_t marker_index = 0u;
    bool seen_marker = false;
    bool pending_direct = false;
    if (arm_count >= MY_CSS_MAX_NEST_ARMS) {
      css_fail(p, "invalid & nested selector");
      css_mark_capability(p, (uint32_t)MY_CSS_FEATURE_NESTING);
      return false;
    }
    compounds = &arms[arm_count];
    direct_between = arm_direct[arm_count];
    for (;;) {
      my_css_selector_t comp;
      bool separated;
      c_ws(p);
      memset(&comp, 0, sizeof(comp));
      comp.state = -1;
      if (!c_selector(p, &comp)) {
        css_mark_capability(p, (uint32_t)MY_CSS_FEATURE_NESTING);
        return false;
      }
      /* no :scope markers; no type/id-qualified marker (class/pseudo quals
       * merge; type can't follow '&' anyway). R637: the marker may sit at
       * any compound position; exactly one per arm. */
      if (comp.scope_ref ||
          (comp.nest_ref &&
           (comp.widget_type[0] != '\0' || comp.id[0] != '\0'))) {
        css_fail(p, "invalid & nested selector");
        return false;
      }
      if (comp.nest_ref) {
        if (seen_marker) {
          css_fail(p, "invalid & nested selector");
          return false;
        }
        seen_marker = true;
        marker_index = count;
      }
      if (count >= MY_CSS_MAX_ANCESTORS + 1u) {
        css_fail(p, "selector ancestor depth exceeded");
        css_mark_capability(p, (uint32_t)MY_CSS_FEATURE_NESTING);
        return false;
      }
      if (count > 0u) {
        direct_between[count] = pending_direct;
      }
      (*compounds)[count++] = comp;
      separated = c_ws(p);
      if (c_peek(p) == '>') {
        c_next(p);
        c_ws(p);
        pending_direct = true;
        continue;
      }
      if (c_peek(p) == '{' || c_peek(p) == ',') {
        break;
      }
      if (!separated) {
        css_fail(p, "invalid & nested selector");
        return false;
      }
      pending_direct = false; /* whitespace = descendant combinator */
    }
    if (!seen_marker) {
      css_fail(p, "invalid & nested selector");
      return false;
    }
    arm_marker[arm_count] = marker_index;
    arm_counts[arm_count] = count;
    arm_count++;
    if (c_peek(p) == ',') {
      c_next(p); /* next arm */
      continue;
    }
    break; /* '{' */
  }

  nr = css_rule_new(p->allocator, parent->layer_order);
  if (nr == NULL) {
    css_fail(p, "oom");
    return false;
  }
  for (ai = 0u; ai < arm_count; ++ai) {
    const my_css_selector_t* compounds = arms[ai];
    const bool* direct_between = arm_direct[ai];
    size_t count = arm_counts[ai];
    size_t marker = arm_marker[ai];
    my_css_selector_t nsel;
    /* subject = last compound (the marker itself when it sits there).
     * Ancestor compounds copy field-wise (no type requirement — the scope
     * splice convention); a pseudo state on an ancestor can't be expressed
     * → reject. R637: the marker may sit at any position — the whole parent
     * selector lands in its slot (parent ancestors travel with it, outward
     * of the parent subject but inward of the arm's outward compounds). */
    nsel = compounds[count - 1u];
    for (pi = 0u; pi < my_darray_size(parent->selectors); ++pi) {
      const my_css_selector_t* psel =
          (const my_css_selector_t*)my_darray_get(parent->selectors, pi);
      my_css_selector_t out;
      u32 pa;
      u32 j;
      if (psel == NULL) {
        continue;
      }
      pa = psel->ancestor_count;
      if (marker + 1u == count) {
        /* subject-slot marker (`.a &`, `.a &:hover`): merge the marker's
         * pseudo state and/or extra classes onto the parent subject; the
         * arm compounds ahead of the marker land OUTWARD of the parent's
         * own ancestors (`.x &` on `panel item` → `.x panel item`). A
         * state-qualified parent stays legal (it remains the subject). */
        size_t lead = count - 1u;
        if (lead + pa > MY_CSS_MAX_ANCESTORS) {
          css_fail(p, "selector ancestor depth exceeded");
          css_mark_capability(p, (uint32_t)MY_CSS_FEATURE_NESTING);
          css_rule_destroy(p->allocator, nr);
          return false;
        }
        for (i = 0u; i < lead; ++i) {
          if (compounds[lead - 1u - i].state != -1) {
            css_fail(p, "invalid & nested selector");
            css_rule_destroy(p->allocator, nr);
            return false;
          }
        }
        out = *psel;
        if (nsel.state >= 0) {
          out.state = nsel.state;
        }
        if (nsel.style_class[0] != '\0') {
          size_t have = strlen(out.style_class);
          size_t need = strlen(nsel.style_class);
          size_t sep = have > 0u ? 1u : 0u;
          if (have + sep + need >= sizeof(out.style_class)) {
            css_fail(p, "selector classes too long");
            css_rule_destroy(p->allocator, nr);
            return false;
          }
          if (sep != 0u) {
            out.style_class[have] = ' ';
          }
          memcpy(out.style_class + have + sep, nsel.style_class, need + 1u);
        }
        for (i = 0u; i < lead; ++i) {
          size_t source = lead - 1u - i;
          u32 slot = pa + (u32)i;
          memcpy(out.ancestors[slot].widget_type,
                 compounds[source].widget_type,
                 sizeof(out.ancestors[slot].widget_type));
          memcpy(out.ancestors[slot].id, compounds[source].id,
                 sizeof(out.ancestors[slot].id));
          memcpy(out.ancestors[slot].style_class,
                 compounds[source].style_class,
                 sizeof(out.ancestors[slot].style_class));
          /* the first (innermost) arm compound takes the edge parsed
           * against the marker; the rest keep their parsed edges. */
          out.ancestor_direct_path[slot] =
              i == 0u ? direct_between[lead] : direct_between[source + 1u];
        }
        out.ancestor_count = (u32)(lead + pa);
        /* the parent's ancestors never moved — scope limits carry over
         * unchanged. */
      } else {
        /* ancestor-slot marker: [inner arm compounds..., parent subject at
         * the marker slot, parent ancestors outward, outward arm
         * compounds...]. A state-qualified parent can't be expressed once
         * its subject becomes an ancestor; a state-qualified marker in an
         * ancestor slot can't be expressed either. */
        u32 m;
        u32 total;
        if (psel->state != -1 || compounds[marker].state != -1) {
          css_fail(p, "invalid & nested selector");
          css_rule_destroy(p->allocator, nr);
          return false;
        }
        m = (u32)(count - 2u - marker); /* marker slot (innermost-first) */
        total = m + 1u + pa + (u32)marker;
        if (total > MY_CSS_MAX_ANCESTORS) {
          css_fail(p, "selector ancestor depth exceeded");
          css_mark_capability(p, (uint32_t)MY_CSS_FEATURE_NESTING);
          css_rule_destroy(p->allocator, nr);
          return false;
        }
        memset(&out, 0, sizeof(out));
        out.state = nsel.state;
        snprintf(out.widget_type, sizeof(out.widget_type), "%s",
                 nsel.widget_type);
        snprintf(out.id, sizeof(out.id), "%s", nsel.id);
        snprintf(out.style_class, sizeof(out.style_class), "%s",
                 nsel.style_class);
        for (i = 0u; i < m; ++i) {
          size_t source = count - 2u - i;
          if (compounds[source].state != -1) {
            css_fail(p, "invalid & nested selector");
            css_rule_destroy(p->allocator, nr);
            return false;
          }
          memcpy(out.ancestors[i].widget_type, compounds[source].widget_type,
                 sizeof(out.ancestors[i].widget_type));
          memcpy(out.ancestors[i].id, compounds[source].id,
                 sizeof(out.ancestors[i].id));
          memcpy(out.ancestors[i].style_class, compounds[source].style_class,
                 sizeof(out.ancestors[i].style_class));
          out.ancestor_direct_path[i] = direct_between[source + 1u];
        }
        /* parent subject as the ancestor at the marker slot (the marker's
         * own class quals merge in), with the parsed edge flag kept. */
        snprintf(out.ancestors[m].widget_type,
                 sizeof(out.ancestors[m].widget_type), "%s",
                 psel->widget_type);
        snprintf(out.ancestors[m].id, sizeof(out.ancestors[m].id), "%s",
                 psel->id);
        if (compounds[marker].style_class[0] != '\0') {
          if (psel->style_class[0] != '\0') {
            int n = snprintf(out.ancestors[m].style_class,
                             sizeof(out.ancestors[m].style_class), "%s %s",
                             psel->style_class, compounds[marker].style_class);
            if (n < 0 || (size_t)n >= sizeof(out.ancestors[m].style_class)) {
              css_fail(p, "selector classes too long");
              css_rule_destroy(p->allocator, nr);
              return false;
            }
          } else {
            snprintf(out.ancestors[m].style_class,
                     sizeof(out.ancestors[m].style_class), "%s",
                     compounds[marker].style_class);
          }
        } else {
          snprintf(out.ancestors[m].style_class,
                   sizeof(out.ancestors[m].style_class), "%s",
                   psel->style_class);
        }
        out.ancestor_direct_path[m] = direct_between[marker + 1u];
        for (j = 0u; j < pa; ++j) {
          out.ancestors[m + 1u + j] = psel->ancestors[j];
          out.ancestor_direct_path[m + 1u + j] =
              psel->ancestor_direct_path[j];
        }
        /* arm compounds outward of the marker land beyond the parent's
         * chain; the first takes the edge parsed against the marker. */
        for (i = 0u; i < marker; ++i) {
          size_t source = marker - 1u - i;
          u32 slot = m + 1u + pa + (u32)i;
          if (compounds[source].state != -1) {
            css_fail(p, "invalid & nested selector");
            css_rule_destroy(p->allocator, nr);
            return false;
          }
          memcpy(out.ancestors[slot].widget_type,
                 compounds[source].widget_type,
                 sizeof(out.ancestors[slot].widget_type));
          memcpy(out.ancestors[slot].id, compounds[source].id,
                 sizeof(out.ancestors[slot].id));
          memcpy(out.ancestors[slot].style_class,
                 compounds[source].style_class,
                 sizeof(out.ancestors[slot].style_class));
          out.ancestor_direct_path[slot] =
              i == 0u ? direct_between[marker] : direct_between[source + 1u];
        }
        out.ancestor_count = total;
        /* the parent's scope limits carry over; root indices shift past the
         * substituted slots. */
        out.scope_limit_count = psel->scope_limit_count;
        for (j = 0u; j < psel->scope_limit_count; ++j) {
          out.scope_limits[j] = psel->scope_limits[j];
          out.scope_limit_root_index[j] =
              psel->scope_limit_root_index[j] == MY_CSS_SCOPE_ROOT_IMPLICIT
                  ? psel->scope_limit_root_index[j]
                  : psel->scope_limit_root_index[j] + m + 1u;
        }
      }
      if (!css_rule_push_selector(p, nr, &out)) {
        css_rule_destroy(p->allocator, nr);
        return false;
      }
    }
  }
  c_next(p); /* '{' */
  /* R629/R636: pend instead of pushing directly — css_parse_rules flushes
   * after the parent rule lands, preserving source order. The rule pends
   * BEFORE its block is parsed so that rules nested inside it (R636 second
   * level) land after it in flush order; once pended, the parse teardown
   * owns it on any later failure. */
  if (p->nest_pending == NULL) {
    p->nest_pending = my_darray_create(p->allocator, 0u);
    if (p->nest_pending == NULL) {
      css_rule_destroy(p->allocator, nr);
      css_fail(p, "oom");
      return false;
    }
  }
  if (my_darray_push(p->nest_pending, nr) != MY_RET_OK) {
    css_rule_destroy(p->allocator, nr);
    css_fail(p, "oom");
    return false;
  }
  if (!css_parse_decl_block(p, nr, sheet, depth + 1u, at_depth)) {
    return false;
  }
  return true;
}

/* R637: a block statement that does not start with '&' may still be a
 * nested rule (`.a & {}` — the marker sits mid-chain). Scan the statement:
 * a top-level `&` before the next `{`/`;`/`}` means nested rule. Quoted
 * spans are skipped so string values containing '&' stay declarations
 * (backslash escapes inside quotes are not interpreted — no subset value
 * needs them). */
static bool css_stmt_is_nested_rule(const css_p_t* p) {
  size_t pos = p->pos;
  int quote = 0;
  while (pos < p->len) {
    char c = p->s[pos];
    if (quote != 0) {
      if (c == quote) {
        quote = 0;
      }
    } else if (c == '"' || c == '\'') {
      quote = c;
    } else if (c == '&') {
      return true;
    } else if (c == '{' || c == ';' || c == '}') {
      return false;
    }
    pos++;
  }
  return false;
}

/* R638: a conditional group (@media/@supports) nested in a declaration
 * block. The prelude evaluates at parse time with the same machinery as
 * the rules-level at-rules — a matching group parses its statements
 * directly against the enclosing rule (declarations append in source
 * order, which for an identical selector IS the spec's split-rule
 * cascade; `&` statements desugar against the same parent; deeper
 * conditionals recurse), a non-matching group is skipped whole. R663:
 * kind 2 = @container (phase-1 unnamed size queries). */
#define CSS_NEST_COND_MEDIA 0
#define CSS_NEST_COND_SUPPORTS 1
#define CSS_NEST_COND_CONTAINER 2
/* forward: defined with the container at-rule machinery below. */
static bool css_container_features_valid(const char* query, size_t length);
static bool css_container_prelude_valid(const char* query, size_t length);
static void css_rule_stamp_container_condition(my_css_rule_t* r,
                                               const char* query,
                                               const char* name);
static bool css_parse_nested_conditional(css_p_t* p, my_css_rule_t* r,
                                         my_css_sheet_t* sheet, u32 depth,
                                         size_t at_depth, int kind) {
  bool matches = false;
  if (at_depth >= MY_CSS_MAX_AT_RULE_NESTING) {
    css_fail(p, kind == CSS_NEST_COND_MEDIA
                    ? "@media nesting depth exceeded"
                    : kind == CSS_NEST_COND_SUPPORTS
                          ? "@supports nesting depth exceeded"
                          : "@container nesting depth exceeded");
    return false;
  }
  c_ws(p);
  if (kind == CSS_NEST_COND_MEDIA) {
    char query[MY_CSS_MAX_MEDIA_QUERY_BYTES + 1u];
    size_t query_length = 0u;
    bool conditional = false;
    while (c_peek(p) >= 0 && c_peek(p) != '{') {
      if (query_length >= MY_CSS_MAX_MEDIA_QUERY_BYTES) {
        css_fail(p, "media query too long");
        return false;
      }
      query[query_length++] = (char)c_next(p);
    }
    query[query_length] = '\0';
    if (c_peek(p) != '{' ||
        !css_media_condition(p, query, query_length, &matches,
                             &conditional)) {
      return css_skip_or_reject_atrule(p);
    }
    if (conditional && p->media == NULL) {
      return css_skip_or_reject_atrule(p);
    }
  } else if (kind == CSS_NEST_COND_SUPPORTS) {
    char query[MY_CSS_MAX_SUPPORTS_QUERY_BYTES + 1u];
    size_t query_length = 0u;
    if (!css_read_atrule_prelude(p, query, sizeof(query), &query_length) ||
        !css_supports_condition(query, query_length, p->allocator,
                                &matches)) {
      return css_skip_or_reject_atrule_with_capability(
          p, (uint32_t)MY_CSS_FEATURE_SUPPORTS);
    }
  } else {
    /* R663: nested @container — CONTAINER capability. R679: without an
     * injected context the block defers to match time — it lands in a
     * sibling rule sharing the parent's selectors, stamped with the
     * condition (an enclosing rule-level @container's span stamp joins
     * as the second conjunct afterwards). */
    char query[MY_CSS_MAX_MEDIA_QUERY_BYTES + 1u];
    char name[MY_STYLE_KEY_LEN];
    size_t query_length = 0u;
    name[0] = '\0';
    c_ws(p);
    /* R679: an optional container name precedes the query (mirror of
     * the rule-level capture; `not`/`style(` stay query syntax). */
    if (c_peek(p) != '(') {
      size_t saved = p->pos;
      char word[MY_STYLE_KEY_LEN];
      if (c_ident(p, word, sizeof(word)) && !my_str_eq(word, "not") &&
          !(my_str_eq(word, "style") && c_peek(p) == '(') &&
          !c_ident_char((unsigned char)c_peek(p))) {
        snprintf(name, sizeof(name), "%s", word);
        c_ws(p);
      } else {
        p->pos = saved;
      }
    }
    if (!css_container_query_opens(p)) {
      return css_skip_or_reject_atrule_with_capability(
          p, (uint32_t)MY_CSS_FEATURE_CONTAINER);
    }
    while (c_peek(p) >= 0 && c_peek(p) != '{') {
      if (query_length >= MY_CSS_MAX_MEDIA_QUERY_BYTES) {
        css_fail(p, "media query too long");
        return false;
      }
      query[query_length++] = (char)c_next(p);
    }
    query[query_length] = '\0';
    while (query_length > 0u &&
           (query[query_length - 1u] == ' ' || query[query_length - 1u] == '\t' ||
            query[query_length - 1u] == '\r' || query[query_length - 1u] == '\n')) {
      query[--query_length] = '\0';
    }
    if (c_peek(p) != '{') {
      return css_skip_or_reject_atrule_with_capability(
          p, (uint32_t)MY_CSS_FEATURE_CONTAINER);
    }
    if (p->container == NULL) {
      /* R679 match-time deferral: the feature shape validates now; a
       * sibling rule carries the block, stamped with the condition. */
      my_css_rule_t* nr;
      size_t pend_before, si, sn, pi;
      if (!css_container_prelude_valid(query, query_length)) {
        return css_skip_or_reject_atrule_with_capability(
            p, (uint32_t)MY_CSS_FEATURE_CONTAINER);
      }
      pend_before =
          p->nest_pending != NULL ? my_darray_size(p->nest_pending) : 0u;
      nr = css_rule_new(p->allocator, r->layer_order);
      if (nr == NULL) {
        css_fail(p, "oom");
        return false;
      }
      sn = my_darray_size(r->selectors);
      for (si = 0u; si < sn; si++) {
        my_css_selector_t tmp =
            *(const my_css_selector_t*)my_darray_get(r->selectors, si);
        if (!css_rule_push_selector(p, nr, &tmp)) {
          css_rule_destroy(p->allocator, nr);
          return false;
        }
      }
      /* pend before the block parses (source order; the teardown owns
       * it on any later failure — the css_nest_rule discipline). */
      if (p->nest_pending == NULL) {
        p->nest_pending = my_darray_create(p->allocator, 0u);
        if (p->nest_pending == NULL) {
          css_rule_destroy(p->allocator, nr);
          css_fail(p, "oom");
          return false;
        }
      }
      if (my_darray_push(p->nest_pending, nr) != MY_RET_OK) {
        css_rule_destroy(p->allocator, nr);
        css_fail(p, "oom");
        return false;
      }
      c_next(p); /* '{' */
      if (!css_parse_decl_block(p, nr, sheet, depth, at_depth + 1u)) {
        return false;
      }
      /* stamp the sibling and everything pended during its block (&
       * desugars, deeper deferred @containers) — first-empty-slot, so
       * a deeper (inner) condition stamped by its own recursion keeps
       * pair1 and this one joins as pair2. */
      for (pi = pend_before; pi < my_darray_size(p->nest_pending); pi++) {
        css_rule_stamp_container_condition(
            (my_css_rule_t*)my_darray_get(p->nest_pending, pi), query, name);
      }
      return true;
    }
    /* R663 parse-time evaluation (host-injected context). Names need
     * the match layer — a named query still rejects in this mode
     * (rule-level contract). */
    if (name[0] != '\0' ||
        !css_container_query_matches(p, query, query_length, &matches)) {
      return css_skip_or_reject_atrule_with_capability(
          p, (uint32_t)MY_CSS_FEATURE_CONTAINER);
    }
  }
  if (!matches) {
    css_skip_atrule(p, false);
    return !c_failed(p);
  }
  c_next(p); /* '{' */
  return css_parse_decl_block(p, r, sheet, depth, at_depth + 1u);
}

/* R629: declaration block body (after '{', through the closing '}').
 * Statements whose prelude holds a top-level '&' are nested rules (R637:
 * the marker may sit mid-chain, not just at the statement start). R638:
 * `@media`/`@supports` statements are nested conditional groups. */
static bool css_parse_decl_block(css_p_t* p, my_css_rule_t* r,
                                 my_css_sheet_t* sheet, u32 depth,
                                 size_t at_depth) {
  for (;;) {
    char key[MY_STYLE_KEY_LEN];
    char mapped[MY_STYLE_KEY_LEN];
    my_css_decl_t* d;
    c_ws(p);
    if (c_failed(p)) {
      return false;
    }
    if (c_peek(p) == '&' || css_stmt_is_nested_rule(p)) {
      if (!css_nest_rule(p, r, sheet, depth, at_depth)) {
        return false;
      }
      continue;
    }
    if (c_peek(p) == '@') {
      char at_name[MY_STYLE_KEY_LEN];
      c_next(p);
      if (c_ident(p, at_name, sizeof(at_name))) {
        if (my_str_eq(at_name, "media") || my_str_eq(at_name, "supports") ||
            my_str_eq(at_name, "container")) {
          int kind = my_str_eq(at_name, "media")
                         ? CSS_NEST_COND_MEDIA
                         : my_str_eq(at_name, "supports")
                               ? CSS_NEST_COND_SUPPORTS
                               : CSS_NEST_COND_CONTAINER;
          if (!css_parse_nested_conditional(p, r, sheet, depth, at_depth,
                                            kind)) {
            return false;
          }
          continue;
        }
        /* R645: CSS Nesting admits only conditional group rules into a
         * declaration block; other nested @-rules reject truthfully. */
        css_fail(p, "unsupported nested @-rule");
        return false;
      }
      css_fail(p, "expected declaration key");
      return false;
    }
    if (c_peek(p) == '}') {
      c_next(p);
      return true;
    }
    if (!c_ident(p, key, sizeof(key))) {
      css_fail(p, "expected declaration key");
      return false;
    }
    c_ws(p);
    if (c_peek(p) != ':') {
      /* lenient: skip to ';' or '}' with a warning */
      MY_LOGW("my_css: skipping malformed declaration (key '%s')", key);
      while (c_peek(p) >= 0 && c_peek(p) != ';' && c_peek(p) != '}') {
        c_next(p);
      }
      if (c_peek(p) == ';') {
        c_next(p);
        continue;
      }
      if (c_peek(p) == '}') {
        c_next(p);
        return true;
      }
      css_fail(p, "unterminated declaration");
      return false;
    }
    c_next(p);
    c_ws(p);
    d = (my_css_decl_t*)my_mem_calloc(p->allocator, 1, sizeof(my_css_decl_t));
    if (d == NULL) {
      css_fail(p, "oom");
      return false;
    }
    my_value_init(&d->value, p->allocator);
    {
      bool value_ok;
      if (key[0] == '-' && key[1] == '-') {
        /* R665: custom property — raw token-stream value (the capture
         * strips a trailing top-level `!important` itself, so the shared
         * '!' tail below never triggers for these). */
        value_ok = css_custom_value(p, &d->value, &d->important);
      } else if (css_value_mentions_var(p)) {
        /* R666: var() declarations are raw text until lookup-time
         * substitution. */
        value_ok = css_custom_value(p, &d->value, &d->important);
      } else if ((my_str_eq(key, "border-width") ||
                  my_str_eq(key, "font-size") ||
                  my_str_eq(key, "border-radius")) &&
                 css_value_mentions_percent(p)) {
        /* R688: percentage lengths capture raw (the generic probe
         * rejects the '%' suffix); the N% shape validates. */
        value_ok = css_custom_value(p, &d->value, &d->important);
        if (value_ok &&
            !css_percent_length_value_ok(my_value_get_str(&d->value))) {
          my_value_reset(&d->value);
          value_ok = false;
        }
      } else if (my_str_eq(key, "container-type") ||
                 my_str_eq(key, "container-name")) {
        /* R669: container properties capture raw and validate the
         * keyword/ident-list shape (phase-2 slice 1). */
        value_ok = css_custom_value(p, &d->value, &d->important);
        if (value_ok &&
            !css_container_property_value_ok(key,
                                             my_value_get_str(&d->value))) {
          my_value_reset(&d->value);
          value_ok = false;
        }
      } else if (my_str_eq(key, "animation-timing-function")) {
        value_ok = css_custom_value(p, &d->value, &d->important);
        if (value_ok &&
            !css_easing_text_ok(my_value_get_str(&d->value))) {
          my_value_reset(&d->value);
          value_ok = false;
        }
      } else if (my_str_eq(key, "animation")) {
        value_ok = css_custom_value(p, &d->value, &d->important);
        if (value_ok &&
            !css_animation_value_ok(my_value_get_str(&d->value))) {
          my_value_reset(&d->value);
          value_ok = false;
        }
      } else if (my_str_eq(key, "font-family")) {
        /* capture the raw comma list; my_css_font_family_list_parse
         * validates its shape (the generic probe takes only the first
         * token and rejects the comma). */
        my_css_font_family_list_t probe;
        value_ok = css_custom_value(p, &d->value, &d->important);
        if (value_ok &&
            !my_css_font_family_list_parse(my_value_get_str(&d->value),
                                           &probe)) {
          my_value_reset(&d->value);
          value_ok = false;
        }
      } else if (my_str_eq(key, "transition")) {
        /* R686: the transition captures raw and validates its bounded
         * `--name <duration> [linear]` shape (lifecycle is phase 3). */
        value_ok = css_custom_value(p, &d->value, &d->important);
        if (value_ok &&
            !css_transition_value_ok(my_value_get_str(&d->value))) {
          my_value_reset(&d->value);
          value_ok = false;
        }
      } else {
        value_ok = css_value(p, &d->value);
      }
      if (!value_ok) {
        /* lenient: skip to ';' or '}' with a warning */
        MY_LOGW("my_css: skipping bad value for '%s'", key);
        my_mem_free(p->allocator, d);
        while (c_peek(p) >= 0 && c_peek(p) != ';' && c_peek(p) != '}') {
          c_next(p);
        }
        if (c_peek(p) == ';') {
          c_next(p);
          continue;
        }
        if (c_peek(p) == '}') {
          c_next(p);
          return true;
        }
        css_fail(p, "unterminated declaration");
        return false;
      }
    }
    c_ws(p);
    /* R654: optional `!important` after the value — lowercase keyword with
     * optional whitespace after '!'. */
    if (c_peek(p) == '!') {
      char important_word[16];
      c_next(p);
      c_ws(p);
      if (!c_ident(p, important_word, sizeof(important_word)) ||
          !my_str_eq(important_word, "important")) {
        my_value_reset(&d->value);
        my_mem_free(p->allocator, d);
        css_fail(p, "expected 'important' after '!'");
        return false;
      }
      d->important = true;
    }
    css_key_map(key, mapped, sizeof(mapped));
    snprintf(d->key, sizeof(d->key), "%s", mapped);
    if (my_darray_push(r->decls, d) != MY_RET_OK) {
      my_value_reset(&d->value);
      my_mem_free(p->allocator, d);
      css_fail(p, "oom");
      return false;
    }
    c_ws(p);
    if (c_peek(p) == ';') {
      c_next(p);
      continue;
    }
    if (c_peek(p) == '}') {
      c_next(p);
      return true;
    }
    css_fail(p, "expected ';' or '}'");
    return false;
  }
}

/** @brief One rule: selectors { declarations }. */
static my_css_rule_t* css_rule(css_p_t* p, my_css_sheet_t* sheet,
                               size_t at_depth, uint32_t layer_id) {
  my_css_rule_t* r = css_rule_new(p->allocator, layer_id);
  my_css_selector_t compounds[MY_CSS_MAX_ANCESTORS + 1u];
  bool direct_between[MY_CSS_MAX_ANCESTORS + 1u];
  size_t compound_count = 0;
  bool pending_direct = false;
  if (r == NULL) {
    css_fail(p, "oom");
    return NULL;
  }
  /* selector group */
  for (;;) {
    my_css_selector_t sel;
    bool separated;
    size_t i;
    c_ws(p);
    if (c_failed(p)) {
      goto fail;
    }
    if (!c_selector(p, &sel)) {
      goto fail;
    }
    if (compound_count >= sizeof(compounds) / sizeof(compounds[0])) {
      css_fail(p, "selector ancestor depth exceeded");
      goto fail;
    }
    if (compound_count > 0u) {
      direct_between[compound_count] = pending_direct;
    }
    compounds[compound_count++] = sel;
    separated = c_ws(p);
    if (c_peek(p) == '>') {
      c_next(p);
      c_ws(p);
      if (c_peek(p) < 0 || c_peek(p) == '>' || c_peek(p) == ',' ||
          c_peek(p) == '{') {
        css_fail(p, "expected selector after '>'");
        goto fail;
      }
      pending_direct = true;
      continue;
    }
    if (separated && c_peek(p) != ',' && c_peek(p) != '{') {
      pending_direct = false;
      continue;
    }
    if (c_peek(p) != ',' && c_peek(p) != '{') {
      css_fail(p, "unexpected selector token");
      goto fail;
    }
    sel = compounds[compound_count - 1u];
    sel.ancestor_count = (u32)(compound_count - 1u);
    sel.ancestor_scope_ref_mask = 0u;
    sel.ancestor_nest_ref_mask = 0u;
    for (i = 0; i < compound_count - 1u; i++) {
      size_t source = compound_count - 2u - i;
      if (compounds[source].scope_ref) {
        /* R627: `:scope` ancestor marker — zeroed slot + mask bit; the
         * scope splice substitutes it with the innermost root. R639/R640:
         * a state or class qualifier can't be expressed on an ancestor →
         * reject. */
        if (compounds[source].state != -1 ||
            compounds[source].style_class[0] != '\0') {
          css_fail(p, ":scope must be unqualified and outermost");
          goto fail;
        }
        memset(&sel.ancestors[i], 0, sizeof(sel.ancestors[i]));
        sel.ancestor_scope_ref_mask |= (u32)1u << i;
        sel.ancestor_direct_path[i] = direct_between[source + 1u];
        continue;
      }
      if (compounds[source].nest_ref) {
        memset(&sel.ancestors[i], 0, sizeof(sel.ancestors[i]));
        sel.ancestor_nest_ref_mask |= (u32)1u << i;
        sel.ancestor_direct_path[i] = direct_between[source + 1u];
        continue;
      }
      if (!c_ancestor_copy(p, &sel.ancestors[i], &compounds[source])) {
        goto fail;
      }
      sel.ancestor_direct_path[i] = direct_between[source + 1u];
    }
    /* R627: `:scope` markers are valid only inside @scope, unqualified, and
     * only as the subject itself (:scope) or the outermost ancestor
     * (:scope > x / :scope x). */
    if (sel.scope_ref || sel.ancestor_scope_ref_mask != 0u) {
      u32 mask = sel.ancestor_scope_ref_mask;
      if (p->scope_count == 0u) {
        css_fail(p, ":scope outside @scope");
        goto fail;
      }
      if (sel.scope_ref && (sel.ancestor_count != 0u ||
                            sel.widget_type[0] != '\0' || sel.id[0] != '\0')) {
        /* R639/R640: state and class qualifiers are the allowed
         * qualifications — they merge into the substituted root subject. */
        css_fail(p, ":scope must be unqualified and outermost");
        goto fail;
      }
      if (mask != 0u &&
          ((mask & (mask - 1u)) != 0u ||
           mask != ((u32)1u << (sel.ancestor_count - 1u)))) {
        css_fail(p, ":scope must be unqualified and outermost");
        goto fail;
      }
    }
    /* R629: `&` markers only arise inside a rule's declaration block (the
     * nested-rule desugar resolves them there) — reaching a top-level rule
     * selector with one is misuse. */
    if (sel.nest_ref || sel.ancestor_nest_ref_mask != 0u) {
      css_fail(p, "& outside a rule");
      goto fail;
    }
    if (p->scope_count > 0u) {
      /* R622: enumerate the root-list cross-product (the innermost scope
       * varies fastest). Each variant appends every active scope's chosen
       * root path — the root subject with a descendant edge, then its own
       * path outward (R620) — plus that scope's limits bounded at the root
       * subject slot of THIS variant. */
      size_t variant_count = 1u;
      size_t scope_index;
      size_t vi;
      size_t limit_index;
      for (scope_index = 0u; scope_index < p->scope_count; ++scope_index) {
        const css_scope_frame_t* fr = &p->scope_frames[scope_index];
        if (fr->root_count != 0u) {
          variant_count *= fr->root_count;
        }
      }
      if (variant_count > MY_CSS_MAX_SCOPE_VARIANTS) {
        css_fail(p, "scope selector list expansion exceeded");
        goto fail;
      }
      /* R627: a `:scope` marker substitutes at the innermost ROOTED frame
       * (CSS: the innermost scope root). */
      bool need_scope_sub =
          (sel.scope_ref || sel.ancestor_scope_ref_mask != 0u);
      size_t sub_frame = (size_t)-1;
      if (need_scope_sub) {
        size_t si;
        for (si = 0u; si < p->scope_count; ++si) {
          if (p->scope_frames[p->scope_count - si - 1u].root_count != 0u) {
            sub_frame = si;
            break;
          }
        }
        if (sub_frame == (size_t)-1) {
          css_fail(p, ":scope requires an explicit scope root");
          goto fail;
        }
      }
      for (vi = 0u; vi < variant_count; ++vi) {
        my_css_selector_t variant = sel;
        size_t remainder = vi;
        u32 slot_pos = sel.ancestor_count;
        variant.scope_limit_count = 0u;
        for (scope_index = 0u; scope_index < p->scope_count; ++scope_index) {
          const css_scope_frame_t* fr =
              &p->scope_frames[p->scope_count - scope_index - 1u];
          size_t root_index = MY_CSS_SCOPE_ROOT_IMPLICIT;
          if (fr->root_count != 0u) {
            const css_scope_root_t* root =
                &fr->roots[remainder % fr->root_count];
            size_t ai;
            remainder /= fr->root_count;
            if (scope_index == sub_frame && variant.scope_ref) {
              /* R627 subject form (`:scope { ... }`): the rule subject
               * BECOMES the root subject; only the root's own path appends
               * (no extra slot). Limits keep the implicit boundary — the
               * queried widget IS the root, and the limit check tests it
               * directly. */
              memcpy(variant.widget_type, root->subject.widget_type,
                     sizeof(variant.widget_type));
              memcpy(variant.id, root->subject.id, sizeof(variant.id));
              memcpy(variant.style_class, root->subject.style_class,
                     sizeof(variant.style_class));
              /* R640: the `:scope` qualifier classes append to the root's
               * own classes (AND semantics). */
              if (sel.style_class[0] != '\0') {
                size_t have = strlen(variant.style_class);
                size_t need = strlen(sel.style_class);
                size_t sep = have > 0u ? 1u : 0u;
                if (have + sep + need >= sizeof(variant.style_class)) {
                  css_fail(p, "selector classes too long");
                  goto fail;
                }
                if (sep != 0u) {
                  variant.style_class[have] = ' ';
                }
                memcpy(variant.style_class + have + sep, sel.style_class,
                       need + 1u);
              }
              variant.scope_ref = false;
              root_index = MY_CSS_SCOPE_ROOT_IMPLICIT;
              if ((size_t)slot_pos + root->ancestor_count >
                  MY_CSS_MAX_ANCESTORS) {
                css_fail(p, "scope ancestor depth exceeded");
                goto fail;
              }
              for (ai = 0u; ai < root->ancestor_count; ++ai) {
                variant.ancestors[slot_pos] = root->ancestors[ai];
                variant.ancestor_direct_path[slot_pos] =
                    root->ancestor_direct_path[ai];
                slot_pos++;
              }
            } else if (scope_index == sub_frame) {
              /* R627 outermost-ancestor form (`:scope > x` / `:scope x`):
               * substitute the marker slot in place — the PARSED edge flag
               * onto the inner content stays — then the root's own path
               * follows outward. */
              u32 mark_k = 0u;
              while ((variant.ancestor_scope_ref_mask & ((u32)1u << mark_k)) ==
                     0u) {
                mark_k++;
              }
              variant.ancestors[mark_k] = root->subject;
              variant.ancestor_scope_ref_mask = 0u;
              root_index = mark_k;
              slot_pos = (u32)(mark_k + 1u);
              if ((size_t)slot_pos + root->ancestor_count >
                  MY_CSS_MAX_ANCESTORS) {
                css_fail(p, "scope ancestor depth exceeded");
                goto fail;
              }
              for (ai = 0u; ai < root->ancestor_count; ++ai) {
                variant.ancestors[slot_pos] = root->ancestors[ai];
                variant.ancestor_direct_path[slot_pos] =
                    root->ancestor_direct_path[ai];
                slot_pos++;
              }
            } else {
              if ((size_t)slot_pos + 1u + root->ancestor_count >
                  MY_CSS_MAX_ANCESTORS) {
                css_fail(p, "scope ancestor depth exceeded");
                goto fail;
              }
              root_index = slot_pos;
              variant.ancestors[slot_pos] = root->subject;
              variant.ancestor_direct_path[slot_pos] = false;
              slot_pos++;
              for (ai = 0u; ai < root->ancestor_count; ++ai) {
                variant.ancestors[slot_pos] = root->ancestors[ai];
                variant.ancestor_direct_path[slot_pos] =
                    root->ancestor_direct_path[ai];
                slot_pos++;
              }
            }
          }
          for (limit_index = 0u; limit_index < fr->scope_limit_count;
               ++limit_index) {
            if (variant.scope_limit_count >= MY_CSS_MAX_SCOPE_NESTING) {
              css_fail(p, "scope limit depth exceeded");
              goto fail;
            }
            variant.scope_limits[variant.scope_limit_count] =
                fr->scope_limits[limit_index];
            variant.scope_limit_root_index[variant.scope_limit_count] =
                (u32)root_index;
            variant.scope_limit_count++;
          }
        }
        variant.ancestor_count = slot_pos;
        if (!css_rule_push_selector(p, r, &variant)) {
          goto fail;
        }
      }
    } else {
      if (!css_rule_push_selector(p, r, &sel)) {
        goto fail;
      }
    }
    if (c_peek(p) == ',') {
      c_next(p);
      compound_count = 0;
      pending_direct = false;
      continue;
    }
    break;
  }
  c_ws(p);
  if (c_peek(p) != '{') {
    css_fail(p, "expected '{'");
    goto fail;
  }
  c_next(p);
  /* declarations (+ R629 nested `&` rules) */
  if (!css_parse_decl_block(p, r, sheet, 0u, at_depth)) {
    css_rule_destroy(p->allocator, r);
    return NULL;
  }
  return r;
fail:
  css_rule_destroy(p->allocator, r);
  return NULL;
}

/* ---------------- @keyframes ---------------- */

typedef struct css_keyframe_stop_t {
  double offset;
  my_css_rule_t* body; /* declarations only, no selectors */
} css_keyframe_stop_t;

struct my_css_keyframes_t {
  char name[MY_CSS_NAME_LEN];
  size_t stop_count;
  css_keyframe_stop_t stops[MY_CSS_MAX_KEYFRAME_STOPS];
};

static void css_keyframes_destroy(const my_allocator_t* allocator,
                                  my_css_keyframes_t* keyframes) {
  size_t i;
  if (keyframes == NULL) return;
  for (i = 0u; i < keyframes->stop_count; i++) {
    /* a comma list shares one body between its stops */
    size_t j;
    bool shared = false;
    for (j = 0u; j < i; j++) {
      if (keyframes->stops[j].body == keyframes->stops[i].body) {
        shared = true;
        break;
      }
    }
    if (!shared) css_rule_destroy(allocator, keyframes->stops[i].body);
  }
  my_mem_free(allocator, keyframes);
}

/* One keyframe selector: `from`, `to` or a percentage in [0, 100]. */
static bool css_keyframe_offset(css_p_t* p, double* offset) {
  char word[8];
  c_ws(p);
  if (c_peek(p) >= '0' && c_peek(p) <= '9') {
    char digits[32];
    size_t n = 0u;
    char* end = NULL;
    double value;
    while ((c_peek(p) >= '0' && c_peek(p) <= '9') || c_peek(p) == '.') {
      if (n + 1u >= sizeof(digits)) return false;
      digits[n++] = (char)c_next(p);
    }
    digits[n] = '\0';
    if (c_peek(p) != '%') return false;
    c_next(p);
    value = my_strtod_c(digits, &end);
    if (end == NULL || *end != '\0' || !(value >= 0.0) || value > 100.0) {
      return false;
    }
    *offset = value / 100.0;
    return true;
  }
  if (!c_ident(p, word, sizeof(word))) return false;
  if (my_str_eq(word, "from")) {
    *offset = 0.0;
    return true;
  }
  if (my_str_eq(word, "to")) {
    *offset = 1.0;
    return true;
  }
  return false;
}

static bool css_keyframes_insert_stop(my_css_keyframes_t* keyframes,
                                      double offset, my_css_rule_t* body) {
  size_t at = keyframes->stop_count;
  if (keyframes->stop_count >= MY_CSS_MAX_KEYFRAME_STOPS) return false;
  while (at > 0u && keyframes->stops[at - 1u].offset > offset) {
    keyframes->stops[at] = keyframes->stops[at - 1u];
    at--;
  }
  keyframes->stops[at].offset = offset;
  keyframes->stops[at].body = body;
  keyframes->stop_count++;
  return true;
}

static bool css_keyframes_publish(css_p_t* p, my_css_sheet_t* sheet,
                                  my_css_keyframes_t* keyframes) {
  size_t i, n = my_darray_size(sheet->keyframes);
  for (i = 0u; i < n; i++) {
    my_css_keyframes_t* old =
        (my_css_keyframes_t*)my_darray_get(sheet->keyframes, i);
    if (my_str_eq(old->name, keyframes->name)) {
      /* swap contents so the slot keeps its first-definition position;
       * the caller's object then owns the old stops and frees them. */
      my_css_keyframes_t tmp = *old;
      *old = *keyframes;
      *keyframes = tmp;
      css_keyframes_destroy(sheet->allocator, keyframes);
      return true;
    }
  }
  if (n >= MY_CSS_MAX_KEYFRAMES) {
    css_fail(p, "@keyframes count exceeded");
    return false;
  }
  if (my_darray_push(sheet->keyframes, keyframes) != MY_RET_OK) {
    css_fail(p, "oom");
    return false;
  }
  return true;
}

static bool css_parse_keyframes_atrule(css_p_t* p, my_css_sheet_t* sheet) {
  my_css_keyframes_t* keyframes;
  c_ws(p);
  keyframes = (my_css_keyframes_t*)my_mem_calloc(p->allocator, 1,
                                                 sizeof(*keyframes));
  if (keyframes == NULL) {
    css_fail(p, "oom");
    return false;
  }
  if (!c_ident(p, keyframes->name, sizeof(keyframes->name))) {
    css_fail(p, "expected @keyframes name");
    goto fail;
  }
  c_ws(p);
  if (c_peek(p) != '{') {
    css_fail(p, "expected '{' after @keyframes name");
    goto fail;
  }
  c_next(p);
  for (;;) {
    double offsets[MY_CSS_MAX_KEYFRAME_STOPS];
    size_t offset_count = 0u;
    size_t i;
    size_t pending_before;
    my_css_rule_t* body;
    c_ws(p);
    if (c_failed(p)) goto fail;
    if (c_peek(p) == '}') {
      c_next(p);
      break;
    }
    if (c_peek(p) < 0) {
      css_fail(p, "unterminated @keyframes block");
      goto fail;
    }
    for (;;) {
      if (offset_count >= MY_CSS_MAX_KEYFRAME_STOPS) {
        css_fail(p, "@keyframes stop count exceeded");
        goto fail;
      }
      if (!css_keyframe_offset(p, &offsets[offset_count])) {
        css_fail(p, "invalid keyframe selector");
        goto fail;
      }
      offset_count++;
      c_ws(p);
      if (c_peek(p) != ',') break;
      c_next(p);
    }
    if (c_peek(p) != '{') {
      css_fail(p, "expected '{' after keyframe selector");
      goto fail;
    }
    c_next(p);
    body = css_rule_new(p->allocator, MY_CSS_UNLAYERED_ORDER);
    if (body == NULL) {
      css_fail(p, "oom");
      goto fail;
    }
    pending_before =
        p->nest_pending != NULL ? my_darray_size(p->nest_pending) : 0u;
    if (!css_parse_decl_block(p, body, sheet, 0u, 0u)) {
      css_rule_destroy(p->allocator, body);
      goto fail;
    }
    if (p->nest_pending != NULL &&
        my_darray_size(p->nest_pending) != pending_before) {
      css_rule_destroy(p->allocator, body);
      css_fail(p, "unsupported nested rule in keyframe");
      goto fail;
    }
    if (keyframes->stop_count + offset_count > MY_CSS_MAX_KEYFRAME_STOPS) {
      css_rule_destroy(p->allocator, body);
      css_fail(p, "@keyframes stop count exceeded");
      goto fail;
    }
    for (i = 0u; i < offset_count; i++) {
      (void)css_keyframes_insert_stop(keyframes, offsets[i], body);
    }
  }
  if (!css_keyframes_publish(p, sheet, keyframes)) goto fail;
  return true;
fail:
  css_keyframes_destroy(p->allocator, keyframes);
  return false;
}

size_t my_css_keyframes_count(const my_css_sheet_t* sheet) {
  return sheet != NULL && sheet->keyframes != NULL
             ? my_darray_size(sheet->keyframes)
             : 0u;
}

const my_css_keyframes_t* my_css_keyframes_at(const my_css_sheet_t* sheet,
                                              size_t index) {
  if (index >= my_css_keyframes_count(sheet)) return NULL;
  return (const my_css_keyframes_t*)my_darray_get(sheet->keyframes, index);
}

const my_css_keyframes_t* my_css_keyframes_find(const my_css_sheet_t* sheet,
                                                const char* name) {
  size_t i, n = my_css_keyframes_count(sheet);
  if (name == NULL) return NULL;
  for (i = 0u; i < n; i++) {
    const my_css_keyframes_t* keyframes = my_css_keyframes_at(sheet, i);
    if (my_str_eq(keyframes->name, name)) return keyframes;
  }
  return NULL;
}

const char* my_css_keyframes_name(const my_css_keyframes_t* keyframes) {
  return keyframes != NULL ? keyframes->name : NULL;
}

size_t my_css_keyframes_stop_count(const my_css_keyframes_t* keyframes) {
  return keyframes != NULL ? keyframes->stop_count : 0u;
}

double my_css_keyframes_stop_offset(const my_css_keyframes_t* keyframes,
                                    size_t stop) {
  if (keyframes == NULL || stop >= keyframes->stop_count) return -1.0;
  return keyframes->stops[stop].offset;
}

static bool css_value_to_text(const my_value_t* v, char* buf, size_t cap);

/* The last declaration of `key` in a stop as interpolation text: raw text
 * for custom properties, typed values (built-in keys) rendered back. */
static bool css_keyframes_stop_text(const my_css_keyframes_t* keyframes,
                                    size_t stop, const char* key, char* out,
                                    size_t cap) {
  size_t i, n;
  const my_value_t* found = NULL;
  n = my_darray_size(keyframes->stops[stop].body->decls);
  for (i = 0u; i < n; i++) {
    const my_css_decl_t* decl = (const my_css_decl_t*)my_darray_get(
        keyframes->stops[stop].body->decls, i);
    if (my_str_eq(decl->key, key)) found = &decl->value;
  }
  return found != NULL && css_value_to_text(found, out, cap);
}

const char* my_css_keyframes_stop_value(const my_css_keyframes_t* keyframes,
                                        size_t stop, const char* key) {
  size_t i, n;
  const char* found = NULL;
  if (keyframes == NULL || key == NULL || stop >= keyframes->stop_count) {
    return NULL;
  }
  n = my_darray_size(keyframes->stops[stop].body->decls);
  for (i = 0u; i < n; i++) {
    const my_css_decl_t* decl = (const my_css_decl_t*)my_darray_get(
        keyframes->stops[stop].body->decls, i);
    if (my_str_eq(decl->key, key) && decl->value.type == MY_VALUE_STR) {
      found = my_value_get_str(&decl->value);
    }
  }
  return found;
}

/* Samples `key` at keyframe progress t. The segment between the two
 * stops around t is eased by the starting stop's
 * animation-timing-function, or by `fallback` (linear when NULL). */
static bool css_keyframes_sample_eased(const my_css_keyframes_t* keyframes,
                                       const char* key, const char* syntax,
                                       double t,
                                       const css_transition_spec_t* fallback,
                                       char* out, size_t cap) {
  size_t i;
  size_t before = SIZE_MAX;
  size_t after = SIZE_MAX;
  char from[MY_THEME_MAX_PROPERTY_VALUE_BYTES + 1u];
  char to[MY_THEME_MAX_PROPERTY_VALUE_BYTES + 1u];
  const char* easing_text;
  double span;
  double local;
  css_transition_spec_t easing;
  if (keyframes == NULL || key == NULL || syntax == NULL || out == NULL ||
      cap == 0u) {
    return false;
  }
  for (i = 0u; i < keyframes->stop_count; i++) {
    if (!css_keyframes_stop_text(keyframes, i, key, from, sizeof(from))) {
      continue;
    }
    if (keyframes->stops[i].offset <= t) {
      before = i;
    } else if (after == SIZE_MAX) {
      after = i;
    }
  }
  if (before == SIZE_MAX && after == SIZE_MAX) return false;
  if (before == SIZE_MAX) before = after;
  if (after == SIZE_MAX) after = before;
  if (!css_keyframes_stop_text(keyframes, before, key, from, sizeof(from)) ||
      !css_keyframes_stop_text(keyframes, after, key, to, sizeof(to))) {
    return false;
  }
  span = keyframes->stops[after].offset - keyframes->stops[before].offset;
  local = span > 0.0 ? (t - keyframes->stops[before].offset) / span : 0.0;
  easing_text = my_css_keyframes_stop_value(keyframes, before,
                                            "animation-timing-function");
  if (easing_text != NULL && css_easing_text_parse(easing_text, &easing)) {
    local = css_transition_ease(&easing, local);
  } else if (fallback != NULL) {
    local = css_transition_ease(fallback, local);
  }
  return my_css_property_interpolate(syntax, from, to, local, out, cap);
}

bool my_css_keyframes_sample(const my_css_keyframes_t* keyframes,
                             const char* key, const char* syntax, double t,
                             char* out, size_t cap) {
  return css_keyframes_sample_eased(keyframes, key, syntax, t, NULL, out,
                                    cap);
}

/* ---------------- sheet ---------------- */

static bool css_parse_rules(css_p_t* p, my_css_sheet_t* sheet,
                            bool nested, size_t media_depth,
                            uint32_t layer_id);

static bool css_skip_or_reject_atrule_with_capability(
    css_p_t* p, uint32_t capability) {
  if ((p->flags & MY_CSS_PARSE_STRICT_AT_RULES) != 0u) {
    p->failed = true;
    if (p->err != NULL && p->err->msg[0] == '\0') {
      p->err->line = p->line;
      p->err->col = p->col;
      p->err->code = MY_CSS_ERROR_UNSUPPORTED_FEATURE;
      p->err->capability = capability;
      snprintf(p->err->msg, sizeof(p->err->msg), "%s", "unsupported @-rule");
    }
    return false;
  }
  css_skip_atrule(p, true);
  return !c_failed(p);
}

static bool css_skip_or_reject_atrule(css_p_t* p) {
  return css_skip_or_reject_atrule_with_capability(
      p, (uint32_t)MY_CSS_FEATURE_AT_RULES);
}

static bool css_supports_property_value_ex(const char* query, size_t length,
                                           const my_allocator_t* allocator,
                                           bool* supported) {
  css_p_t value_parser;
  my_value_t value;
  char key[MY_STYLE_KEY_LEN];
  char mapped[MY_STYLE_KEY_LEN];
  bool supported_key = false;
  bool supported_type = false;

  memset(&value_parser, 0, sizeof(value_parser));
  value_parser.allocator = allocator;
  value_parser.s = query;
  value_parser.len = length;
  value_parser.line = 1;
  value_parser.col = 1;
  c_ws(&value_parser);
  if (!c_ident(&value_parser, key, sizeof(key))) return false;
  c_ws(&value_parser);
  if (c_peek(&value_parser) != ':') return false;
  c_next(&value_parser);
  c_ws(&value_parser);

  my_value_init(&value, allocator);
  if (!css_value(&value_parser, &value)) {
    my_value_reset(&value);
    return false;
  }
  c_ws(&value_parser);
  if (c_peek(&value_parser) >= 0) {
    my_value_reset(&value);
    return false;
  }

  css_key_map(key, mapped, sizeof(mapped));
  supported_key = my_str_eq(mapped, MY_STYLE_BG_COLOR) ||
                  my_str_eq(mapped, MY_STYLE_FG_COLOR) ||
                  my_str_eq(mapped, MY_STYLE_BORDER_COLOR) ||
                  my_str_eq(mapped, MY_STYLE_BORDER_WIDTH) ||
                  my_str_eq(mapped, MY_STYLE_ROUND_RADIUS) ||
                  my_str_eq(mapped, MY_STYLE_FONT_SIZE);
  if (supported_key) {
    if (my_str_eq(mapped, MY_STYLE_BG_COLOR) ||
        my_str_eq(mapped, MY_STYLE_FG_COLOR) ||
        my_str_eq(mapped, MY_STYLE_BORDER_COLOR)) {
      supported_type = my_value_type(&value) == MY_VALUE_UINT32;
    } else {
      supported_type = my_value_type(&value) == MY_VALUE_INT32 ||
                       my_value_type(&value) == MY_VALUE_DOUBLE;
    }
  }
  my_value_reset(&value);
  if (supported != NULL) {
    *supported = supported_key && supported_type;
  }
  return supported_key && supported_type;
}

typedef struct css_supports_expr_t {
  const char* text;
  size_t length;
  size_t position;
  size_t depth;
  const my_allocator_t* allocator;
} css_supports_expr_t;

static void css_supports_expr_ws(css_supports_expr_t* expr) {
  while (expr->position < expr->length &&
         (expr->text[expr->position] == ' ' ||
          expr->text[expr->position] == '\t' ||
          expr->text[expr->position] == '\r' ||
          expr->text[expr->position] == '\n')) {
    expr->position++;
  }
}

static bool css_supports_expr_word(css_supports_expr_t* expr,
                                    const char* word) {
  size_t length = strlen(word);
  size_t end;
  css_supports_expr_ws(expr);
  if (length > expr->length - expr->position ||
      memcmp(expr->text + expr->position, word, length) != 0) {
    return false;
  }
  end = expr->position + length;
  if (end < expr->length && c_ident_char((unsigned char)expr->text[end])) {
    return false;
  }
  expr->position = end;
  return true;
}

static bool css_supports_expr_parse(css_supports_expr_t* expr,
                                    bool* matches);

/* R649: @supports selector() — grammar-level probe: the argument must parse
 * as a non-empty chain of compound selectors (descendant and '>'
 * combinators) with full consumption. Context placement (`&` inside a rule,
 * `:scope` inside @scope) is not grammar, so those compounds parse as
 * supported. The probe runs with err=NULL — c_selector only raises the
 * local failed flag. */
static bool css_supports_selector_probe(const char* text, size_t length,
                                        const my_allocator_t* allocator,
                                        bool* matches) {
  css_p_t probe;
  size_t compounds = 0u;
  bool need_compound = true;
  memset(&probe, 0, sizeof(probe));
  probe.allocator = allocator;
  probe.s = text;
  probe.len = length;
  *matches = false;
  for (;;) {
    my_css_selector_t comp;
    bool separated;
    c_ws(&probe);
    if (c_peek(&probe) < 0) break;
    memset(&comp, 0, sizeof(comp));
    comp.state = -1;
    if (!c_selector(&probe, &comp)) return true;
    compounds++;
    need_compound = false;
    separated = c_ws(&probe);
    if (c_peek(&probe) == '>') {
      c_next(&probe);
      need_compound = true;
      continue;
    }
    if (!separated && c_peek(&probe) >= 0) return true;
  }
  *matches = compounds > 0u && !need_compound && !c_failed(&probe);
  return true;
}

static bool css_supports_expr_atom(const char* text, size_t length,
                                   size_t depth,
                                   const my_allocator_t* allocator,
                                   bool* matches) {
  bool supported = false;
  css_supports_expr_t nested;
  if (css_supports_property_value_ex(text, length, allocator, &supported)) {
    *matches = supported;
    return true;
  }
  if (depth >= MY_CSS_MAX_SUPPORTS_NESTING) return false;
  nested = (css_supports_expr_t){text, length, 0u, depth + 1u, allocator};
  if (!css_supports_expr_parse(&nested, matches)) return false;
  css_supports_expr_ws(&nested);
  return nested.position == nested.length;
}

static bool css_supports_expr_primary(css_supports_expr_t* expr,
                                      bool* matches) {
  size_t start;
  size_t end;
  size_t nested = 0u;
  char quote = '\0';
  bool selector_fn = false;
  css_supports_expr_ws(expr);
  if (expr->position >= expr->length) return false;
  if (expr->text[expr->position] != '(') {
    /* R649: bare supports-selector-fn — `selector(...)` without a paren
     * wrapper is itself a supports-feature. */
    if (expr->length - expr->position >= 9u &&
        memcmp(expr->text + expr->position, "selector(", 9u) == 0) {
      selector_fn = true;
      expr->position += 9u;
    } else {
      return false;
    }
  } else {
    expr->position++;
  }
  start = expr->position;
  while (expr->position < expr->length) {
    char c = expr->text[expr->position];
    if (quote != '\0') {
      if (c == '\\' && expr->position + 1u < expr->length) {
        expr->position += 2u;
        continue;
      }
      if (c == quote) quote = '\0';
      expr->position++;
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
      expr->position++;
      continue;
    }
    if (c == '(') {
      nested++;
    } else if (c == ')') {
      if (nested == 0u) break;
      nested--;
    }
    expr->position++;
  }
  if (quote != '\0' || expr->position >= expr->length ||
      expr->text[expr->position] != ')' || nested != 0u) {
    return false;
  }
  end = expr->position++;
  if (selector_fn) {
    return css_supports_selector_probe(expr->text + start, end - start,
                                       expr->allocator, matches);
  }
  return css_supports_expr_atom(expr->text + start, end - start, expr->depth,
                                expr->allocator, matches);
}

static bool css_supports_expr_unary(css_supports_expr_t* expr,
                                     bool* matches) {
  size_t save = expr->position;
  if (css_supports_expr_word(expr, "not")) {
    if (!css_supports_expr_unary(expr, matches)) return false;
    *matches = !*matches;
    return true;
  }
  expr->position = save;
  return css_supports_expr_primary(expr, matches);
}

static bool css_supports_expr_and(css_supports_expr_t* expr, bool* matches) {
  bool right;
  if (!css_supports_expr_unary(expr, matches)) return false;
  for (;;) {
    size_t save = expr->position;
    if (!css_supports_expr_word(expr, "and")) {
      expr->position = save;
      return true;
    }
    if (!css_supports_expr_unary(expr, &right)) return false;
    *matches = *matches && right;
  }
}

static bool css_supports_expr_parse(css_supports_expr_t* expr,
                                    bool* matches) {
  bool right;
  if (!css_supports_expr_and(expr, matches)) return false;
  for (;;) {
    size_t save = expr->position;
    if (!css_supports_expr_word(expr, "or")) {
      expr->position = save;
      return true;
    }
    if (!css_supports_expr_and(expr, &right)) return false;
    *matches = *matches || right;
  }
}

static bool css_supports_condition(const char* query, size_t length,
                                   const my_allocator_t* allocator,
                                   bool* matches) {
  css_supports_expr_t parser;

  if (query == NULL || matches == NULL || length == 0u ||
      length > MY_CSS_MAX_SUPPORTS_QUERY_BYTES) {
    return false;
  }
  parser = (css_supports_expr_t){query, length, 0u, 0u, allocator};
  if (!css_supports_expr_parse(&parser, matches)) return false;
  css_supports_expr_ws(&parser);
  return parser.position == parser.length;
}

static bool css_read_atrule_prelude(css_p_t* p, char* out, size_t cap,
                                    size_t* length) {
  size_t used = 0u;
  char quote = '\0';
  while (c_peek(p) >= 0) {
    int c = c_peek(p);
    if (quote != '\0') {
      if (used + 1u >= cap) return false;
      out[used++] = (char)c_next(p);
      if (c == '\\' && c_peek(p) >= 0) {
        if (used + 1u >= cap) return false;
        out[used++] = (char)c_next(p);
      } else if (c == quote) {
        quote = '\0';
      }
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = (char)c;
      if (used + 1u >= cap) return false;
      out[used++] = (char)c_next(p);
      continue;
    }
    if (c == '/' && p->pos + 1u < p->len && p->s[p->pos + 1u] == '*') {
      if (used + 2u >= cap) return false;
      out[used++] = (char)c_next(p);
      out[used++] = (char)c_next(p);
      while (c_peek(p) >= 0 &&
             !(c_peek(p) == '*' && p->pos + 1u < p->len &&
               p->s[p->pos + 1u] == '/')) {
        if (used + 1u >= cap) return false;
        out[used++] = (char)c_next(p);
      }
      if (c_peek(p) < 0) return false;
      if (used + 2u >= cap) return false;
      out[used++] = (char)c_next(p);
      out[used++] = (char)c_next(p);
      continue;
    }
    if (c == '{') break;
    if (used + 1u >= cap) return false;
    out[used++] = (char)c_next(p);
  }
  if (quote != '\0' || c_peek(p) != '{') return false;
  out[used] = '\0';
  *length = used;
  return true;
}

static bool css_parse_supports_atrule(css_p_t* p, my_css_sheet_t* sheet,
                                      size_t at_rule_depth,
                                      uint32_t layer_id) {
  char query[MY_CSS_MAX_SUPPORTS_QUERY_BYTES + 1u];
  size_t query_length = 0u;
  bool matches = false;

  c_ws(p);
  if (!css_read_atrule_prelude(p, query, sizeof(query), &query_length) ||
      !css_supports_condition(query, query_length, p->allocator, &matches)) {
    return css_skip_or_reject_atrule_with_capability(
        p, (uint32_t)MY_CSS_FEATURE_SUPPORTS);
  }
  if (at_rule_depth >= MY_CSS_MAX_AT_RULE_NESTING) {
    css_fail(p, "@supports nesting depth exceeded");
    return false;
  }
  if (!matches) {
    css_skip_atrule(p, false);
    return !c_failed(p);
  }
  c_next(p);
  return css_parse_rules(p, sheet, true, at_rule_depth + 1u, layer_id);
}

typedef struct css_media_cursor_t {
  const char* text;
  size_t length;
  size_t position;
} css_media_cursor_t;

static void css_media_ws(css_media_cursor_t* cursor) {
  while (cursor->position < cursor->length &&
         (cursor->text[cursor->position] == ' ' ||
          cursor->text[cursor->position] == '\t' ||
          cursor->text[cursor->position] == '\r' ||
          cursor->text[cursor->position] == '\n')) {
    cursor->position++;
  }
}

static bool css_media_word(css_media_cursor_t* cursor, const char* word) {
  size_t word_length = strlen(word);
  size_t end;
  css_media_ws(cursor);
  if (word_length > cursor->length - cursor->position) return false;
  end = cursor->position + word_length;
  if (memcmp(cursor->text + cursor->position, word, word_length) != 0) {
    return false;
  }
  if (end < cursor->length && c_ident_char((unsigned char)cursor->text[end])) {
    return false;
  }
  cursor->position = end;
  return true;
}

static bool css_media_number_px(css_media_cursor_t* cursor, uint32_t* value) {
  uint64_t parsed = 0u;
  size_t digits = 0u;
  css_media_ws(cursor);
  while (cursor->position < cursor->length &&
         cursor->text[cursor->position] >= '0' &&
         cursor->text[cursor->position] <= '9') {
    parsed = parsed * 10u +
             (uint64_t)(cursor->text[cursor->position] - '0');
    if (parsed > UINT32_MAX) return false;
    cursor->position++;
    digits++;
  }
  if (digits == 0u || !css_media_word(cursor, "px")) return false;
  *value = (uint32_t)parsed;
  return true;
}

/* R646: parse a media ratio value — `a/b` with positive integers, or a bare
 * integer meaning a/1. Components are capped at six digits so the u64
 * cross-multiplication in the evaluator stays trivially in range. */
static bool css_media_ratio(const char* text, size_t length, uint32_t* a,
                            uint32_t* b) {
  uint32_t parts[2] = {0u, 0u};
  size_t part = 0u;
  size_t digits = 0u;
  size_t i;
  for (i = 0u; i < length; ++i) {
    char ch = text[i];
    if (ch >= '0' && ch <= '9') {
      if (digits >= 6u) return false;
      parts[part] = parts[part] * 10u + (uint32_t)(ch - '0');
      digits++;
    } else if (ch == '/' && part == 0u && digits > 0u) {
      part = 1u;
      digits = 0u;
    } else {
      return false;
    }
  }
  if (digits == 0u || parts[0] == 0u) return false;
  if (part == 0u) parts[1] = 1u;
  if (parts[1] == 0u) return false;
  *a = parts[0];
  *b = parts[1];
  return true;
}

/* R647: consume a ratio token (digits with an optional `/digits` tail) from
 * the media cursor and validate it with css_media_ratio. */
static bool css_media_ratio_token(css_media_cursor_t* cursor, uint32_t* a,
                                  uint32_t* b) {
  size_t start;
  css_media_ws(cursor);
  start = cursor->position;
  while (cursor->position < cursor->length) {
    char ch = cursor->text[cursor->position];
    if ((ch >= '0' && ch <= '9') || ch == '/') {
      cursor->position++;
    } else {
      break;
    }
  }
  if (cursor->position == start) return false;
  return css_media_ratio(cursor->text + start, cursor->position - start, a,
                         b);
}

typedef enum css_media_relation_t {
  CSS_MEDIA_REL_LT,
  CSS_MEDIA_REL_LE,
  CSS_MEDIA_REL_EQ,
  CSS_MEDIA_REL_GE,
  CSS_MEDIA_REL_GT
} css_media_relation_t;

static bool css_media_relation(css_media_cursor_t* cursor,
                               css_media_relation_t* relation) {
  css_media_ws(cursor);
  if (cursor->position >= cursor->length) return false;
  if (cursor->text[cursor->position] == '<') {
    cursor->position++;
    if (cursor->position < cursor->length &&
        cursor->text[cursor->position] == '=') {
      cursor->position++;
      *relation = CSS_MEDIA_REL_LE;
    } else {
      *relation = CSS_MEDIA_REL_LT;
    }
    return true;
  }
  if (cursor->text[cursor->position] == '>') {
    cursor->position++;
    if (cursor->position < cursor->length &&
        cursor->text[cursor->position] == '=') {
      cursor->position++;
      *relation = CSS_MEDIA_REL_GE;
    } else {
      *relation = CSS_MEDIA_REL_GT;
    }
    return true;
  }
  if (cursor->text[cursor->position] == '=') {
    cursor->position++;
    *relation = CSS_MEDIA_REL_EQ;
    return true;
  }
  return false;
}

static bool css_media_compare(uint32_t actual, css_media_relation_t relation,
                              uint32_t expected) {
  switch (relation) {
    case CSS_MEDIA_REL_LT: return actual < expected;
    case CSS_MEDIA_REL_LE: return actual <= expected;
    case CSS_MEDIA_REL_EQ: return actual == expected;
    case CSS_MEDIA_REL_GE: return actual >= expected;
    case CSS_MEDIA_REL_GT: return actual > expected;
  }
  return false;
}

/* R647: u64 variant for the ratio cross-multiplication products. */
static bool css_media_compare_u64(uint64_t actual,
                                  css_media_relation_t relation,
                                  uint64_t expected) {
  switch (relation) {
    case CSS_MEDIA_REL_LT: return actual < expected;
    case CSS_MEDIA_REL_LE: return actual <= expected;
    case CSS_MEDIA_REL_EQ: return actual == expected;
    case CSS_MEDIA_REL_GE: return actual >= expected;
    case CSS_MEDIA_REL_GT: return actual > expected;
  }
  return false;
}

static bool css_media_capabilities_valid(
    const my_css_media_context_ex_t* media) {
  return media == NULL ||
         ((media->base.capabilities & ~MY_CSS_MEDIA_CAP_ALL) == 0u &&
          (media->known & ~MY_CSS_MEDIA_KNOWN_ALL) == 0u);
}

static bool css_media_fact_known(const my_css_media_context_ex_t* media,
                                uint32_t fact) {
  /* A zero known mask preserves the pre-known-mask API semantics. */
  return media != NULL &&
         (media->known == 0u || (media->known & fact) != 0u);
}

static bool css_media_context_known(const my_css_media_context_ex_t* media) {
  return media != NULL;
}

/* Returns 1 for a parsed range, 0 for legacy `name: value`, -1 for a
 * malformed range. Range predicates are flattened during parsing. */
static int css_media_range(css_media_cursor_t* cursor,
                           const my_css_media_context_ex_t* media,
                           bool* matches, bool* known) {
  size_t saved = cursor->position;
  char name[32];
  size_t name_length = 0u;
  uint32_t first_number = 0u;
  uint32_t second_number = 0u;
  uint32_t first_a = 0u;
  uint32_t first_b = 1u;
  uint32_t second_a = 0u;
  uint32_t second_b = 1u;
  css_media_relation_t first_relation;
  css_media_relation_t second_relation;
  bool first_is_number = false;
  bool ratio_domain = false;
  bool result = true;
  css_media_cursor_t probe;

  css_media_ws(cursor);
  *known = css_media_context_known(media);
  if (cursor->position >= cursor->length) return -1;
  if (cursor->text[cursor->position] >= '0' &&
      cursor->text[cursor->position] <= '9') {
    /* R647: a value-first range is px-domain (width/height) when the value
     * carries the px unit, ratio-domain (aspect-ratio) otherwise — a failed
     * px probe must not consume the digits. */
    probe = *cursor;
    if (css_media_number_px(&probe, &first_number)) {
      *cursor = probe;
    } else if (css_media_ratio_token(cursor, &first_a, &first_b)) {
      ratio_domain = true;
    } else {
      return -1;
    }
    first_is_number = true;
  } else {
    while (cursor->position < cursor->length &&
           c_ident_char((unsigned char)cursor->text[cursor->position])) {
      if (name_length + 1u >= sizeof(name)) return -1;
      name[name_length++] = cursor->text[cursor->position++];
    }
    name[name_length] = '\0';
    if (name_length == 0u) return -1;
    probe = *cursor;
    css_media_ws(&probe);
    if (probe.position < probe.length && probe.text[probe.position] == ':') {
      cursor->position = saved;
      return 0;
    }
  }
  if (!css_media_relation(cursor, &first_relation)) return -1;

  if (!first_is_number) {
    if (my_str_eq(name, "aspect-ratio")) {
      /* R647: name-first ratio — `(aspect-ratio >= 16/9)`. */
      ratio_domain = true;
      if (!css_media_ratio_token(cursor, &first_a, &first_b)) return -1;
      if (media != NULL) {
        result = css_media_compare_u64(
            (uint64_t)media->base.viewport_width_px * (uint64_t)first_b,
            first_relation,
            (uint64_t)first_a * (uint64_t)media->base.viewport_height_px);
      }
    } else {
      if (!my_str_eq(name, "width") && !my_str_eq(name, "height")) return -1;
      if (!css_media_number_px(cursor, &first_number)) return -1;
      if (media != NULL) {
        uint32_t actual = my_str_eq(name, "width")
                              ? media->base.viewport_width_px
                              : media->base.viewport_height_px;
        result = css_media_compare(actual, first_relation, first_number);
      }
    }
  } else {
    css_media_ws(cursor);
    name_length = 0u;
    while (cursor->position < cursor->length &&
           c_ident_char((unsigned char)cursor->text[cursor->position])) {
      if (name_length + 1u >= sizeof(name)) return -1;
      name[name_length++] = cursor->text[cursor->position++];
    }
    name[name_length] = '\0';
    if (ratio_domain) {
      /* R647: value-first ratio requires the aspect-ratio feature (a
       * non-empty unknown name is only tolerated without a media context,
       * mirroring the px-domain leniency). */
      if (!my_str_eq(name, "aspect-ratio") && media != NULL) return -1;
      if (name_length == 0u) return -1;
      if (media != NULL) {
        result = css_media_compare_u64(
            (uint64_t)first_a * (uint64_t)media->base.viewport_height_px,
            first_relation,
            (uint64_t)media->base.viewport_width_px * (uint64_t)first_b);
      }
    } else {
      /* R647: a recognized ratio-domain feature with a px value is a domain
       * error, not an unknown-name leniency case. */
      if (my_str_eq(name, "aspect-ratio") && media != NULL) return -1;
      if ((!my_str_eq(name, "width") && !my_str_eq(name, "height")) ||
          media == NULL) {
        if (name_length == 0u) return -1;
      }
      if (media != NULL) {
        uint32_t actual = my_str_eq(name, "width")
                              ? media->base.viewport_width_px
                              : media->base.viewport_height_px;
        result = css_media_compare(first_number, first_relation, actual);
      }
    }
  }

  css_media_ws(cursor);
  if (cursor->position < cursor->length && cursor->text[cursor->position] != ')') {
    if (!first_is_number || !css_media_relation(cursor, &second_relation)) {
      return -1;
    }
    if (ratio_domain) {
      if (!css_media_ratio_token(cursor, &second_a, &second_b)) return -1;
      if (media != NULL) {
        result = result && css_media_compare_u64(
            (uint64_t)media->base.viewport_width_px * (uint64_t)second_b,
            second_relation,
            (uint64_t)second_a * (uint64_t)media->base.viewport_height_px);
      }
    } else {
      if (!css_media_number_px(cursor, &second_number)) return -1;
      if (media != NULL) {
        uint32_t actual = my_str_eq(name, "width")
                              ? media->base.viewport_width_px
                              : media->base.viewport_height_px;
        result = result &&
                 css_media_compare(actual, second_relation, second_number);
      }
    }
  }
  css_media_ws(cursor);
  if (cursor->position >= cursor->length ||
      cursor->text[cursor->position++] != ')') return -1;
  *matches = result;
  return 1;
}

static bool css_media_feature(css_media_cursor_t* cursor,
                              const my_css_media_context_ex_t* media,
                              bool* matches, bool* known) {
  char name[32];
  char value[32];
  size_t name_length = 0u;
  size_t value_length = 0u;
  uint32_t number = 0u;
  int range_result;

  *known = true;

  css_media_ws(cursor);
  if (cursor->position >= cursor->length ||
      cursor->text[cursor->position++] != '(') {
    return false;
  }
  range_result = css_media_range(cursor, media, matches, known);
  if (range_result != 0) return range_result > 0;

  css_media_ws(cursor);
  while (cursor->position < cursor->length &&
         c_ident_char((unsigned char)cursor->text[cursor->position])) {
    if (name_length + 1u >= sizeof(name)) return false;
    name[name_length++] = cursor->text[cursor->position++];
  }
  name[name_length] = '\0';
  css_media_ws(cursor);
  if (cursor->position >= cursor->length ||
      cursor->text[cursor->position++] != ':') {
    return false;
  }
  css_media_ws(cursor);
  while (cursor->position < cursor->length &&
         cursor->text[cursor->position] != ')' &&
         cursor->text[cursor->position] != ' ' &&
         cursor->text[cursor->position] != '\t' &&
         cursor->text[cursor->position] != '\r' &&
         cursor->text[cursor->position] != '\n') {
    if (value_length + 1u >= sizeof(value)) return false;
    value[value_length++] = cursor->text[cursor->position++];
  }
  value[value_length] = '\0';
  css_media_ws(cursor);
  if (cursor->position >= cursor->length ||
      cursor->text[cursor->position++] != ')') {
    return false;
  }
  if (my_str_eq(name, "hover")) {
    if (!my_str_eq(value, "none") && !my_str_eq(value, "hover")) {
      return false;
    }
    *known = css_media_fact_known(media, MY_CSS_MEDIA_KNOWN_HOVER);
    *matches = *known &&
              (my_str_eq(value, "hover")
                   ? (media->base.capabilities & MY_CSS_MEDIA_CAP_HOVER) != 0u
                   : (media->base.capabilities & MY_CSS_MEDIA_CAP_HOVER) == 0u);
    return true;
  }
  if (my_str_eq(name, "pointer") || my_str_eq(name, "any-pointer")) {
    uint32_t coarse = my_str_eq(name, "pointer")
                          ? MY_CSS_MEDIA_CAP_POINTER_COARSE
                          : MY_CSS_MEDIA_CAP_ANY_POINTER_COARSE;
    uint32_t fine = my_str_eq(name, "pointer")
                        ? MY_CSS_MEDIA_CAP_POINTER_FINE
                        : MY_CSS_MEDIA_CAP_ANY_POINTER_FINE;
    if (!my_str_eq(value, "none") && !my_str_eq(value, "coarse") &&
        !my_str_eq(value, "fine")) {
      return false;
    }
    if (media == NULL ||
        !css_media_fact_known(media, my_str_eq(name, "pointer")
                                       ? MY_CSS_MEDIA_KNOWN_POINTER
                                       : MY_CSS_MEDIA_KNOWN_ANY_POINTER)) {
      *matches = false;
      *known = false;
    } else if (my_str_eq(value, "none")) {
      *matches = (media->base.capabilities & (coarse | fine)) == 0u;
    } else {
      *matches = (media->base.capabilities &
                  (my_str_eq(value, "coarse") ? coarse : fine)) != 0u;
    }
    return true;
  }
  if (my_str_eq(name, "color-gamut")) {
    uint32_t required;
    uint32_t available;
    if (my_str_eq(value, "srgb")) {
      required = MY_CSS_MEDIA_CAP_COLOR_SRGB;
    } else if (my_str_eq(value, "p3")) {
      required = MY_CSS_MEDIA_CAP_COLOR_P3;
    } else if (my_str_eq(value, "rec2020")) {
      required = MY_CSS_MEDIA_CAP_COLOR_REC2020;
    } else {
      return false;
    }
    available = media != NULL ? media->base.capabilities : 0u;
    if (!css_media_fact_known(media, MY_CSS_MEDIA_KNOWN_COLOR_GAMUT)) {
      *matches = false;
      *known = false;
      return true;
    }
    if (required == MY_CSS_MEDIA_CAP_COLOR_SRGB) {
      *matches = (available & (MY_CSS_MEDIA_CAP_COLOR_SRGB |
                               MY_CSS_MEDIA_CAP_COLOR_P3 |
                               MY_CSS_MEDIA_CAP_COLOR_REC2020)) != 0u;
    } else if (required == MY_CSS_MEDIA_CAP_COLOR_P3) {
      *matches = (available & (MY_CSS_MEDIA_CAP_COLOR_P3 |
                               MY_CSS_MEDIA_CAP_COLOR_REC2020)) != 0u;
    } else {
      *matches = (available & required) != 0u;
    }
    return true;
  }
  if (my_str_eq(name, "dynamic-range")) {
    if (!my_str_eq(value, "standard") && !my_str_eq(value, "high")) {
      return false;
    }
    *known = css_media_fact_known(media, MY_CSS_MEDIA_KNOWN_HDR);
    *matches = *known &&
               (my_str_eq(value, "standard") ||
                (media->base.capabilities & MY_CSS_MEDIA_CAP_HDR) != 0u);
    return true;
  }
  if (media == NULL) {
    *matches = false;
    *known = false;
    return true;
  }
  if (my_str_eq(name, "min-width") || my_str_eq(name, "max-width") ||
      my_str_eq(name, "width") || my_str_eq(name, "min-height") ||
      my_str_eq(name, "max-height") || my_str_eq(name, "height")) {
    css_media_cursor_t value_cursor = {value, value_length, 0u};
    if (!css_media_number_px(&value_cursor, &number) ||
        value_cursor.position != value_length) {
      return false;
    }
    if (my_str_eq(name, "min-width")) {
      *matches = media->base.viewport_width_px >= number;
    } else if (my_str_eq(name, "max-width")) {
      *matches = media->base.viewport_width_px <= number;
    } else if (my_str_eq(name, "width")) {
      *matches = media->base.viewport_width_px == number;
    } else if (my_str_eq(name, "min-height")) {
      *matches = media->base.viewport_height_px >= number;
    } else if (my_str_eq(name, "max-height")) {
      *matches = media->base.viewport_height_px <= number;
    } else {
      *matches = media->base.viewport_height_px == number;
    }
    return true;
  }
  /* R646: aspect-ratio compares the viewport ratio against a/b by exact
   * u64 cross-multiplication (no float). */
  if (my_str_eq(name, "aspect-ratio") ||
      my_str_eq(name, "min-aspect-ratio") ||
      my_str_eq(name, "max-aspect-ratio")) {
    uint32_t a = 0u;
    uint32_t b = 0u;
    uint64_t lhs;
    uint64_t rhs;
    if (!css_media_ratio(value, value_length, &a, &b)) return false;
    lhs = (uint64_t)media->base.viewport_width_px * (uint64_t)b;
    rhs = (uint64_t)a * (uint64_t)media->base.viewport_height_px;
    if (my_str_eq(name, "aspect-ratio")) {
      *matches = lhs == rhs;
    } else if (my_str_eq(name, "min-aspect-ratio")) {
      *matches = lhs >= rhs;
    } else {
      *matches = lhs <= rhs;
    }
    return true;
  }
  if (my_str_eq(name, "orientation")) {
    if (!my_str_eq(value, "landscape") && !my_str_eq(value, "portrait")) {
      return false;
    }
    if (media == NULL) {
      *matches = false;
      *known = false;
      return true;
    }
    *matches = my_str_eq(value, "landscape")
                  ? media->base.viewport_width_px >= media->base.viewport_height_px
                  : media->base.viewport_width_px < media->base.viewport_height_px;
    return true;
  }
  if (my_str_eq(name, "prefers-color-scheme")) {
    if (!my_str_eq(value, "dark") && !my_str_eq(value, "light")) {
      return false;
    }
    *known = css_media_fact_known(media, MY_CSS_MEDIA_KNOWN_COLOR_SCHEME);
    *matches = *known &&
               (my_str_eq(value, "dark") == media->base.prefers_dark);
    return true;
  }
  if (my_str_eq(name, "prefers-reduced-motion")) {
    if (!my_str_eq(value, "reduce") &&
        !my_str_eq(value, "no-preference")) {
      return false;
    }
    *known = css_media_fact_known(media, MY_CSS_MEDIA_KNOWN_REDUCED_MOTION);
    *matches = *known &&
        (my_str_eq(value, "reduce") == media->base.prefers_reduced_motion);
    return true;
  }
  return false;
}

/* R650: MQ4 boolean logic — media-in-parens may hold a nested condition;
 * one chain level is uniformly and or uniformly or; an item may carry a
 * leading `not`. */
#define MY_CSS_MAX_MEDIA_COND_DEPTH 4u

static bool css_media_cond(css_media_cursor_t* cursor,
                           const my_css_media_context_ex_t* media,
                           size_t depth, bool* matches, bool* known);

static bool css_media_item(css_media_cursor_t* cursor,
                           const my_css_media_context_ex_t* media,
                           size_t depth, bool allow_not, bool* matches,
                           bool* known) {
  bool negated = false;
  *known = true;
  css_media_ws(cursor);
  if (allow_not && css_media_word(cursor, "not")) negated = true;
  css_media_ws(cursor);
  if (cursor->position >= cursor->length ||
      cursor->text[cursor->position] != '(') {
    return false;
  }
  {
    css_media_cursor_t probe = *cursor;
    probe.position++;
    css_media_ws(&probe);
    if (probe.position < probe.length &&
        (probe.text[probe.position] == '(' ||
         css_media_word(&probe, "not"))) {
      /* nested condition in parens */
      if (depth >= MY_CSS_MAX_MEDIA_COND_DEPTH) return false;
      cursor->position++;
      if (!css_media_cond(cursor, media, depth + 1u, matches, known)) {
        return false;
      }
      css_media_ws(cursor);
      if (cursor->position >= cursor->length ||
          cursor->text[cursor->position] != ')') {
        return false;
      }
      cursor->position++;
      *known = true;
      if (negated) *matches = !*matches;
      return true;
    }
  }
  if (!css_media_feature(cursor, media, matches, known)) return false;
  if (negated) {
    if (*known) *matches = !*matches;
    else *matches = false;
  }
  return true;
}

static bool css_media_cond(css_media_cursor_t* cursor,
                           const my_css_media_context_ex_t* media,
                           size_t depth, bool* matches, bool* known) {
  bool item_matches = false;
  bool item_known = true;
  bool result;
  bool seen_separator = false;
  bool or_chain = false;
  (void)known;
  if (!css_media_item(cursor, media, depth, true, &item_matches,
                      &item_known)) {
    return false;
  }
  result = item_matches;
  for (;;) {
    css_media_cursor_t probe;
    bool next_matches = false;
    bool next_known = true;
    bool is_or;
    css_media_ws(cursor);
    if (cursor->position >= cursor->length) break;
    if (cursor->text[cursor->position] == ')' ||
        cursor->text[cursor->position] == ',') break;
    probe = *cursor;
    if (css_media_word(&probe, "and")) {
      is_or = false;
    } else {
      probe = *cursor;
      if (!css_media_word(&probe, "or")) return false;
      is_or = true;
    }
    if (!seen_separator) {
      seen_separator = true;
      or_chain = is_or;
    } else if (or_chain != is_or) {
      return false;
    }
    *cursor = probe;
    if (!css_media_item(cursor, media, depth, true, &next_matches,
                        &next_known)) {
      return false;
    }
    result = or_chain ? (result || next_matches) : (result && next_matches);
  }
  *matches = result;
  return true;
}

static bool css_media_query(css_media_cursor_t* cursor,
                            const my_css_media_context_ex_t* media,
                            bool* matches, bool* conditional) {
  bool query_matches = true;
  bool has_type = false;
  bool negated = false;
  bool only = false;
  css_media_ws(cursor);
  if (css_media_word(cursor, "not")) {
    negated = true;
    css_media_ws(cursor);
  }
  /* R648: legacy `only` modifier — a no-op synonym for the bare media type.
   * It cannot combine with `not` and requires a following type. */
  if (!negated && css_media_word(cursor, "only")) {
    only = true;
    css_media_ws(cursor);
  }
  if (cursor->position < cursor->length &&
      cursor->text[cursor->position] != '(') {
    if (css_media_word(cursor, "all")) {
      has_type = true;
    } else if (css_media_word(cursor, "screen")) {
      has_type = true;
      query_matches = media == NULL || media->base.screen;
    } else {
      return false;
    }
    if (negated) return false;
  }
  if (only && !has_type) return false;
  css_media_ws(cursor);
  if (has_type) {
    if (cursor->position < cursor->length &&
        cursor->text[cursor->position] != ',') {
      bool cond_matches = false;
      bool cond_known = true;
      /* a type query chains with `and` only. */
      if (!css_media_word(cursor, "and")) return false;
      if (!css_media_cond(cursor, media, 0u, &cond_matches, &cond_known)) {
        return false;
      }
      *conditional = true;
      query_matches = query_matches && cond_matches;
    }
  } else if (negated) {
    /* query-level not: one item, no continuation (existing contract). */
    css_media_cursor_t probe = *cursor;
    bool item_known = true;
    if (css_media_word(&probe, "not")) return false;
    if (!css_media_item(cursor, media, 0u, false, &query_matches,
                        &item_known)) {
      return false;
    }
    if (item_known) query_matches = !query_matches;
    else query_matches = false;
    *conditional = true;
    css_media_ws(cursor);
    if (cursor->position < cursor->length &&
        cursor->text[cursor->position] != ',') {
      return false;
    }
  } else if (cursor->position < cursor->length &&
             cursor->text[cursor->position] != ',') {
    bool cond_known = true;
    if (!css_media_cond(cursor, media, 0u, &query_matches, &cond_known)) {
      return false;
    }
    *conditional = true;
  }
  if (!has_type && !*conditional) return false;
  *matches = query_matches;
  return true;
}

static bool css_media_condition(css_p_t* p, const char* query, size_t length,
                                bool* matches, bool* conditional) {
  css_media_cursor_t cursor = {query, length, 0u};
  *matches = false;
  *conditional = false;
  for (;;) {
    bool query_matches;
    if (!css_media_query(&cursor, p->media, &query_matches, conditional)) {
      return false;
    }
    *matches = *matches || query_matches;
    css_media_ws(&cursor);
    if (cursor.position == cursor.length) return true;
    if (cursor.text[cursor.position++] != ',') return false;
  }
}

/* R673: style() container queries (bounded slice) — the query is exactly
 * one `style(--prop: value)` condition: no bare form, no and/or/not
 * mixing, custom properties only, and `var(` in the queried value
 * rejects (the query side is never substituted). container-type does
 * not gate style queries; evaluation compares the custom property value
 * on the nearest qualifying ancestor as whitespace-normalized raw text. */
static bool css_container_query_is_style(const char* query, size_t length) {
  size_t i = 0u;
  while (i < length &&
         (query[i] == ' ' || query[i] == '\t' || query[i] == '\r' ||
          query[i] == '\n')) {
    i++;
  }
  return length - i >= 6u && memcmp(query + i, "style(", 6u) == 0;
}

/* R683: does a size leg depend on the block axis? height-family
 * features, aspect-ratio and orientation need dimensions an
 * inline-size container does not establish (word-boundary scan). */
static bool css_container_query_has_block_axis(const char* cond,
                                               size_t length) {
  size_t i = 0u;
  while (i < length) {
    char word[24];
    size_t wl = 0u;
    while (i < length && !c_ident_char((unsigned char)cond[i])) {
      i++;
    }
    if (i >= length) {
      break;
    }
    while (i < length && c_ident_char((unsigned char)cond[i])) {
      if (wl + 1u < sizeof(word)) {
        word[wl++] = cond[i];
      }
      i++;
    }
    word[wl] = '\0';
    if (my_str_eq(word, "height") || my_str_eq(word, "min-height") ||
        my_str_eq(word, "max-height") || my_str_eq(word, "aspect-ratio") ||
        my_str_eq(word, "orientation")) {
      return true;
    }
  }
  return false;
}

/* R681/R684: split a same-connective condition list at top-level word
 * boundaries (paren- and quote-aware). Each slice is trimmed. Returns
 * the condition count: 1 when no top-level `connective` separates
 * conditions, 0 when a different mid-list connective (and/or/not), an
 * empty slice, unbalanced parentheses or the cap puts the composition
 * out of scope. A leading `not` stays part of its slice (the media
 * machinery negates it). */
#define MY_CSS_MAX_CONTAINER_CONDS 4u

static bool css_container_ws(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static size_t css_container_split_connective(const char* query,
                                             size_t length,
                                             const char* conds[],
                                             size_t cond_lens[],
                                             size_t max_conds,
                                             bool connective_or) {
  size_t count = 0u;
  size_t start = 0u;
  size_t i = 0u;
  char quote = '\0';
  size_t depth = 0u;
  while (i < length) {
    char c = query[i];
    if (quote != '\0') {
      if (c == '\\' && i + 1u < length) {
        i++;
      } else if (c == quote) {
        quote = '\0';
      }
      i++;
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
      i++;
      continue;
    }
    if (c == '(') {
      depth++;
      i++;
      continue;
    }
    if (c == ')') {
      if (depth == 0u) {
        return 0u;
      }
      depth--;
      i++;
      continue;
    }
    if (depth == 0u && css_container_ws(c) && i + 3u < length &&
        (memcmp(query + i + 1u, "and", 3u) == 0 ||
         memcmp(query + i + 1u, "not", 3u) == 0 ||
         memcmp(query + i + 1u, "or", 2u) == 0)) {
      /* a top-level connective word: which one? (a word like `org`
       * fails the whitespace-after check below and passes through) */
      const char* word = query + i + 1u;
      bool is_and = memcmp(word, "and", 3u) == 0;
      bool is_not = !is_and && memcmp(word, "not", 3u) == 0;
      bool is_or = !is_and && !is_not && memcmp(word, "or", 2u) == 0;
      size_t word_len = is_or ? 2u : 3u;
      size_t after = i + 1u + word_len;
      if (after >= length || css_container_ws(query[after])) {
        size_t end;
        if (is_not || (connective_or != is_or)) {
          return 0u; /* a different mid-list connective: out of scope */
        }
        end = i;
        if (count >= max_conds) {
          return 0u;
        }
        while (end > start && css_container_ws(query[end - 1u])) {
          end--;
        }
        if (end == start) {
          return 0u;
        }
        conds[count] = query + start;
        cond_lens[count] = end - start;
        count++;
        i = after;
        while (i < length && css_container_ws(query[i])) {
          i++;
        }
        start = i;
        continue;
      }
    }
    i++;
  }
  if (quote != '\0' || depth != 0u) {
    return 0u;
  }
  if (count >= max_conds) {
    return 0u;
  }
  while (length > start && css_container_ws(query[length - 1u])) {
    length--;
  }
  if (length == start) {
    return 0u; /* empty trailing slice (dangling `and`) */
  }
  conds[count] = query + start;
  cond_lens[count] = length - start;
  return count + 1u;
}

static bool css_container_style_query_parse(const char* query, size_t length,
                                            char* prop, size_t prop_cap,
                                            const char** value,
                                            size_t* value_length) {
  size_t i = 0u, start, end, pl = 0u, depth = 1u;
  char quote = '\0';
  while (i < length &&
         (query[i] == ' ' || query[i] == '\t' || query[i] == '\r' ||
          query[i] == '\n')) {
    i++;
  }
  if (length - i < 6u || memcmp(query + i, "style(", 6u) != 0) {
    return false;
  }
  i += 6u;
  while (i < length &&
         (query[i] == ' ' || query[i] == '\t' || query[i] == '\r' ||
          query[i] == '\n')) {
    i++;
  }
  if (i + 2u >= length || query[i] != '-' || query[i + 1u] != '-' ||
      !c_ident_char((unsigned char)query[i + 2u])) {
    return false;
  }
  prop[pl++] = query[i++];
  prop[pl++] = query[i++];
  while (i < length && c_ident_char((unsigned char)query[i])) {
    if (pl + 1u >= prop_cap) {
      return false;
    }
    prop[pl++] = query[i++];
  }
  prop[pl] = '\0';
  while (i < length &&
         (query[i] == ' ' || query[i] == '\t' || query[i] == '\r' ||
          query[i] == '\n')) {
    i++;
  }
  /* R682: the bare form `style(--prop)` — the existence check. The
   * value out-params come back NULL/0. */
  if (i < length && query[i] == ')' && depth == 1u) {
    i++;
    while (i < length &&
           (query[i] == ' ' || query[i] == '\t' || query[i] == '\r' ||
            query[i] == '\n')) {
      i++;
    }
    if (i != length) {
      return false; /* trailing tokens after the bare form */
    }
    *value = NULL;
    *value_length = 0u;
    return true;
  }
  if (i >= length || query[i] != ':') {
    return false;
  }
  i++;
  while (i < length &&
         (query[i] == ' ' || query[i] == '\t' || query[i] == '\r' ||
          query[i] == '\n')) {
    i++;
  }
  start = i;
  while (i < length && depth > 0u) {
    char ch = query[i];
    if (quote != '\0') {
      if (ch == '\\' && i + 1u < length) {
        i++;
      } else if (ch == quote) {
        quote = '\0';
      }
    } else if (ch == '\'' || ch == '"') {
      quote = ch;
    } else if (ch == '(') {
      depth++;
    } else if (ch == ')') {
      depth--;
      if (depth == 0u) {
        break;
      }
    } else if (ch == 'v' && i + 4u <= length &&
               memcmp(query + i, "var(", 4u) == 0) {
      return false;
    }
    i++;
  }
  if (depth != 0u) {
    return false; /* unbalanced */
  }
  end = i;
  i++;
  while (i < length &&
         (query[i] == ' ' || query[i] == '\t' || query[i] == '\r' ||
          query[i] == '\n')) {
    i++;
  }
  if (i != length) {
    return false; /* trailing tokens: and/or/not mixing is out of scope */
  }
  while (end > start &&
         (query[end - 1u] == ' ' || query[end - 1u] == '\t' ||
          query[end - 1u] == '\r' || query[end - 1u] == '\n')) {
    end--;
  }
  if (end == start) {
    return false; /* the bare form style(--prop) is out of scope */
  }
  *value = query + start;
  *value_length = end - start;
  return true;
}

/* whitespace-normalized raw-text equality: both sides are trimmed and
 * internal whitespace runs collapse to a single space; otherwise the
 * comparison is byte exact. */
static int css_container_style_norm_next(const char* s, size_t length,
                                         size_t* pos) {
  size_t i = *pos;
  int c;
  if (i >= length) {
    return -1;
  }
  if (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n') {
    while (i < length &&
           (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) {
      i++;
    }
    c = ' ';
  } else {
    c = (unsigned char)s[i++];
  }
  *pos = i;
  return c;
}

static bool css_container_style_value_eq(const char* a, size_t a_length,
                                         const char* b, size_t b_length) {
  size_t i = 0u, j = 0u;
  while (a_length > 0u &&
          (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n')) {
    a++;
    a_length--;
  }
  while (a_length > 0u &&
         (a[a_length - 1u] == ' ' || a[a_length - 1u] == '\t' ||
          a[a_length - 1u] == '\r' || a[a_length - 1u] == '\n')) {
    a_length--;
  }
  while (b_length > 0u &&
         (*b == ' ' || *b == '\t' || *b == '\r' || *b == '\n')) {
    b++;
    b_length--;
  }
  while (b_length > 0u &&
         (b[b_length - 1u] == ' ' || b[b_length - 1u] == '\t' ||
          b[b_length - 1u] == '\r' || b[b_length - 1u] == '\n')) {
    b_length--;
  }
  for (;;) {
    int ca = css_container_style_norm_next(a, a_length, &i);
    int cb = css_container_style_norm_next(b, b_length, &j);
    if (ca != cb) {
      return false;
    }
    if (ca < 0) {
      return true;
    }
  }
}

/* R677: computed-value equality for a style() query against a
 * REGISTERED property. Both sides must parse as one full value of the
 * registered primitive's type and then compare typed: <color> bits,
 * numeric INT32/DOUBLE cross-type equality, <string> bytes with the
 * quoted form required on both sides. A side that fails to parse, or a
 * type mismatch against the primitive, never equals. Syntaxes without
 * a probeable computed form (<percentage>, `*`, unknown strings) keep
 * the whitespace-normalized raw-text comparison. */
static size_t css_container_style_first_nonspace(const char* s,
                                                 size_t length) {
  size_t i = 0u;
  while (i < length && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' ||
                        s[i] == '\n')) {
    i++;
  }
  return i;
}

static bool css_container_style_typed_eq(const char* syntax, const char* a,
                                         size_t a_length, const char* b,
                                         size_t b_length) {
  css_p_t pa, pb;
  my_value_t va, vb;
  bool ok = false;
  if (syntax == NULL ||
      (!my_str_eq(syntax, "<color>") && !my_str_eq(syntax, "<length>") &&
       !my_str_eq(syntax, "<number>") && !my_str_eq(syntax, "<integer>") &&
       !my_str_eq(syntax, "<string>"))) {
    return css_container_style_value_eq(a, a_length, b, b_length);
  }
  my_value_init(&va, NULL);
  my_value_init(&vb, NULL);
  memset(&pa, 0, sizeof(pa));
  pa.s = a;
  pa.len = a_length;
  pa.line = 1;
  pa.col = 1;
  memset(&pb, 0, sizeof(pb));
  pb.s = b;
  pb.len = b_length;
  pb.line = 1;
  pb.col = 1;
  c_ws(&pa);
  c_ws(&pb);
  if (css_value(&pa, &va) && css_value(&pb, &vb)) {
    c_ws(&pa);
    c_ws(&pb);
    if (c_peek(&pa) < 0 && c_peek(&pb) < 0) {
      if (my_str_eq(syntax, "<color>")) {
        ok = my_value_type(&va) == MY_VALUE_UINT32 &&
             my_value_type(&vb) == MY_VALUE_UINT32 &&
             my_value_get_uint32(&va) == my_value_get_uint32(&vb);
      } else if (my_str_eq(syntax, "<integer>")) {
        ok = my_value_type(&va) == MY_VALUE_INT32 &&
             my_value_type(&vb) == MY_VALUE_INT32 &&
             my_value_get_int32(&va) == my_value_get_int32(&vb);
      } else if (my_str_eq(syntax, "<string>")) {
        size_t fa = css_container_style_first_nonspace(a, a_length);
        size_t fb = css_container_style_first_nonspace(b, b_length);
        const char* sa;
        const char* sb;
        ok = my_value_type(&va) == MY_VALUE_STR &&
             my_value_type(&vb) == MY_VALUE_STR &&
             (sa = my_value_get_str(&va)) != NULL &&
             (sb = my_value_get_str(&vb)) != NULL && my_str_eq(sa, sb) &&
             fa < a_length && fb < b_length &&
             (a[fa] == '\'' || a[fa] == '"') &&
             (b[fb] == '\'' || b[fb] == '"');
      } else { /* <length>/<number>: numeric cross-type equality */
        double da = 0.0, db = 0.0;
        bool na = false, nb = false;
        if (my_value_type(&va) == MY_VALUE_INT32) {
          da = (double)my_value_get_int32(&va);
          na = true;
        } else if (my_value_type(&va) == MY_VALUE_DOUBLE) {
          da = my_value_get_double(&va);
          na = true;
        }
        if (my_value_type(&vb) == MY_VALUE_INT32) {
          db = (double)my_value_get_int32(&vb);
          nb = true;
        } else if (my_value_type(&vb) == MY_VALUE_DOUBLE) {
          db = my_value_get_double(&vb);
          nb = true;
        }
        ok = na && nb && da == db;
      }
    }
  }
  my_value_reset(&va);
  my_value_reset(&vb);
  return ok;
}

/* R663: container query phase-1 validation — every feature name in the
 * query must be a size feature (the media machinery evaluates them against
 * a synthetic viewport built from the container context); media types are
 * rejected up front. */
static bool css_container_feature_name_ok(const char* name) {
  return my_str_eq(name, "width") || my_str_eq(name, "height") ||
         my_str_eq(name, "min-width") || my_str_eq(name, "max-width") ||
         my_str_eq(name, "min-height") || my_str_eq(name, "max-height") ||
         my_str_eq(name, "aspect-ratio") || my_str_eq(name, "orientation");
}

static bool css_container_features_valid(const char* query, size_t length) {
  size_t i = 0u;
  char quote = '\0';
  /* a leading media type (all/screen/only) belongs to @media. */
  while (i < length &&
         (query[i] == ' ' || query[i] == '\t' || query[i] == '\r' ||
          query[i] == '\n')) {
    i++;
  }
  if (i < length && c_ident_char((unsigned char)query[i])) {
    char word[8];
    size_t wl = 0u;
    while (i < length && c_ident_char((unsigned char)query[i]) &&
           wl + 1u < sizeof(word)) {
      word[wl++] = query[i++];
    }
    word[wl] = '\0';
    if (my_str_eq(word, "all") || my_str_eq(word, "screen") ||
        my_str_eq(word, "only")) {
      return false;
    }
  }
  for (i = 0u; i < length; ++i) {
    if (quote != '\0') {
      if (query[i] == '\\' && i + 1u < length) {
        ++i;
      } else if (query[i] == quote) {
        quote = '\0';
      }
      continue;
    }
    if (query[i] == '\'' || query[i] == '"') {
      quote = query[i];
      continue;
    }
    if (query[i] == '(') {
      size_t j = i + 1u;
      char name[24];
      size_t nl = 0u;
      while (j < length &&
             (query[j] == ' ' || query[j] == '\t' || query[j] == '\r' ||
              query[j] == '\n')) {
        j++;
      }
      while (j < length && c_ident_char((unsigned char)query[j])) {
        if (nl + 1u >= sizeof(name)) return false;
        name[nl++] = query[j++];
      }
      name[nl] = '\0';
      if (nl == 0u || my_str_eq(name, "not") || my_str_eq(name, "and") ||
          my_str_eq(name, "or")) {
        continue;
      }
      if (!css_container_feature_name_ok(name)) return false;
    }
  }
  return true;
}

/* R684: how many distinct connective kinds (and/or/not) appear at the
 * top level? Two or more means unparenthesized mixing (or an infix
 * `not`) — the prelude is then invalid; a single kind (or none) falls
 * back to the legacy whole-string paths. */
static size_t css_container_connective_kinds(const char* query,
                                             size_t length) {
  bool saw_and = false;
  bool saw_or = false;
  bool saw_not = false;
  size_t i = 0u;
  char quote = '\0';
  size_t depth = 0u;
  /* a connective sits at a word start: the string head or right after
   * whitespace. */
  bool word_start = true;
  while (i < length) {
    char c = query[i];
    if (quote != '\0') {
      if (c == '\\' && i + 1u < length) {
        i++;
      } else if (c == quote) {
        quote = '\0';
      }
      word_start = false;
      i++;
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
      word_start = false;
      i++;
      continue;
    }
    if (c == '(') {
      depth++;
      word_start = false;
      i++;
      continue;
    }
    if (c == ')') {
      if (depth > 0u) {
        depth--;
      }
      word_start = false;
      i++;
      continue;
    }
    if (css_container_ws(c)) {
      word_start = true;
      i++;
      continue;
    }
    if (word_start && depth == 0u && c == 'a' && i + 3u <= length &&
        memcmp(query + i, "and", 3u) == 0 &&
        (i + 3u >= length || css_container_ws(query[i + 3u]))) {
      saw_and = true;
    } else if (word_start && depth == 0u && c == 'o' &&
               i + 2u <= length && memcmp(query + i, "or", 2u) == 0 &&
               (i + 2u >= length || css_container_ws(query[i + 2u]))) {
      saw_or = true;
    } else if (word_start && depth == 0u && c == 'n' &&
               i + 3u <= length && memcmp(query + i, "not", 3u) == 0 &&
               (i + 3u >= length || css_container_ws(query[i + 3u]))) {
      saw_not = true;
    }
    word_start = false;
    i++;
  }
  return (size_t)saw_and + (size_t)saw_or + (size_t)saw_not;
}

/* R681/R684: one condition's own validation — a style() form (with or
 * without a value) or a size feature list. */
static bool css_container_cond_valid(const char* cond, size_t length) {
  if (css_container_query_is_style(cond, length)) {
    char prop[MY_STYLE_KEY_LEN];
    const char* value;
    size_t value_length;
    return css_container_style_query_parse(cond, length, prop,
                                           sizeof(prop), &value,
                                           &value_length);
  }
  return css_container_features_valid(cond, length);
}

/* R684: does a disjunct open with a `not` connective? (out of scope
 * inside an or-list; fine as a single condition's head). */
static bool css_container_cond_leads_not(const char* cond, size_t length) {
  size_t i = 0u;
  while (i < length && css_container_ws(cond[i])) {
    i++;
  }
  return length - i >= 3u && memcmp(cond + i, "not", 3u) == 0 &&
         (i + 3u >= length || css_container_ws(cond[i + 3u]));
}

/* R681/R684: validate a whole @container prelude — a same-connective
 * condition list (and or or) validates per condition (each slice is a
 * style() form or a size feature list). An or-list's disjuncts must be
 * single conditions: no unparenthesized and/or mixing, no `not`
 * opener. An unsplittable whole string (a leading `not` composition)
 * validates through the legacy path. */
static bool css_container_prelude_valid(const char* query, size_t length) {
  const char* conds[MY_CSS_MAX_CONTAINER_CONDS];
  size_t cond_lens[MY_CSS_MAX_CONTAINER_CONDS];
  size_t n = css_container_split_connective(query, length, conds,
                                            cond_lens,
                                            MY_CSS_MAX_CONTAINER_CONDS,
                                            true);
  size_t ci;
  if (n > 1u) {
    /* R684: an or-list — every disjunct is a single condition. */
    for (ci = 0u; ci < n; ci++) {
      const char* one[MY_CSS_MAX_CONTAINER_CONDS];
      size_t one_lens[MY_CSS_MAX_CONTAINER_CONDS];
      if (css_container_cond_leads_not(conds[ci], cond_lens[ci])) {
        return false;
      }
      if (css_container_split_connective(conds[ci], cond_lens[ci], one,
                                         one_lens,
                                         MY_CSS_MAX_CONTAINER_CONDS,
                                         false) > 1u) {
        return false; /* unparenthesized and/or mixing */
      }
      if (!css_container_cond_valid(conds[ci], cond_lens[ci])) {
        return false;
      }
    }
    return true;
  }
  n = css_container_split_connective(query, length, conds, cond_lens,
                                     MY_CSS_MAX_CONTAINER_CONDS, false);
  if (n == 0u) {
    if (css_container_connective_kinds(query, length) >= 2u) {
      return false; /* unparenthesized connective mixing */
    }
    return css_container_cond_valid(query, length);
  }
  for (ci = 0u; ci < n; ci++) {
    if (!css_container_cond_valid(conds[ci], cond_lens[ci])) {
      return false;
    }
  }
  return true;
}

/* R663: does the container query open here? Phase 1 is unnamed only, but
 * `not` is query syntax (negation), not a container name — any other
 * leading ident is a name and rejected truthfully. */
static bool css_container_query_opens(css_p_t* p) {
  size_t saved = p->pos;
  char word[8];
  c_ws(p);
  if (c_peek(p) == '(') return true;
  /* R673: `style(` also opens a query (a different condition kind). */
  if (c_ident(p, word, sizeof(word)) &&
      (my_str_eq(word, "not") ||
       (my_str_eq(word, "style") && c_peek(p) == '(')) &&
      !c_ident_char((unsigned char)c_peek(p))) {
    p->pos = saved;
    return true;
  }
  p->pos = saved;
  return false;
}

/* R670: evaluate a size query against an explicit container size via the
 * media machinery with a synthetic viewport. Returns false only for a
 * malformed query; *matches carries the verdict. */
static bool css_container_eval_size_query(const char* query,
                                          size_t query_length, uint32_t width,
                                          uint32_t height, bool* matches) {
  css_p_t probe;
  my_css_media_context_ex_t synthetic;
  bool conditional = false;
  memset(&probe, 0, sizeof(probe));
  memset(&synthetic, 0, sizeof(synthetic));
  synthetic.base.viewport_width_px = width;
  synthetic.base.viewport_height_px = height;
  synthetic.base.screen = true;
  probe.s = query;
  probe.len = query_length;
  probe.line = 1;
  probe.col = 1;
  probe.media = &synthetic;
  return css_media_condition(&probe, query, query_length, matches,
                             &conditional);
}

/* R663: evaluate an @container query against the injected container size —
 * the media machinery with a synthetic viewport (phase 1 is unnamed size
 * queries only; per-element container resolution is R670). */
static bool css_container_query_matches(css_p_t* p, const char* query,
                                        size_t query_length, bool* matches) {
  /* R673: style() queries need the match-time element tree — like named
   * queries they reject in the host-injected parse-time mode. */
  if (p->container == NULL ||
      css_container_query_is_style(query, query_length) ||
      !css_container_features_valid(query, query_length)) {
    return false;
  }
  return css_container_eval_size_query(query, query_length,
                                       p->container->width_px,
                                       p->container->height_px, matches);
}

/* R671: @property — register a custom property (top level only; the
 * descriptors validate at block end: missing syntax/inherits drops the
 * rule leniently, unknown descriptors are skipped). */
static bool css_parse_property_atrule(css_p_t* p, my_css_sheet_t* sheet,
                                      bool nested) {
  char name[MY_STYLE_KEY_LEN];
  char syntax[64];
  char initial[MY_THEME_MAX_PROPERTY_VALUE_BYTES + 1u];
  bool has_syntax = false;
  bool has_inherits = false;
  bool inherits = false;
  bool has_initial = false;
  size_t i, n;

  /* R693: nested @property registers too — @media blocks gate at
   * parse time (a non-matching block skips whole, so the registration
   * follows the media), and other nested blocks register
   * unconditionally (the registry is not cascade-gated). */
  (void)nested;
  c_ws(p);
  if (!c_ident(p, name, sizeof(name)) || name[0] != '-' || name[1] != '-') {
    return css_skip_or_reject_atrule(p);
  }
  c_ws(p);
  if (c_peek(p) != '{') {
    return css_skip_or_reject_atrule(p);
  }
  c_next(p);
  syntax[0] = '\0';
  initial[0] = '\0';
  for (;;) {
    char key[MY_STYLE_KEY_LEN];
    c_ws(p);
    if (c_peek(p) == '}') {
      c_next(p);
      break;
    }
    if (c_peek(p) < 0) {
      css_fail(p, "unterminated @property block");
      return false;
    }
    if (!c_ident(p, key, sizeof(key))) {
      /* lenient: skip to ';' or '}' */
      while (c_peek(p) >= 0 && c_peek(p) != ';' && c_peek(p) != '}') {
        c_next(p);
      }
      if (c_peek(p) == ';') {
        c_next(p);
      }
      continue;
    }
    c_ws(p);
    if (c_peek(p) != ':') {
      while (c_peek(p) >= 0 && c_peek(p) != ';' && c_peek(p) != '}') {
        c_next(p);
      }
      if (c_peek(p) == ';') {
        c_next(p);
      }
      continue;
    }
    c_next(p);
    c_ws(p);
    if (my_str_eq(key, "syntax")) {
      my_value_t v;
      my_value_init(&v, p->allocator);
      if (css_value(p, &v) && my_value_type(&v) == MY_VALUE_STR &&
          strlen(my_value_get_str(&v)) < sizeof(syntax)) {
        snprintf(syntax, sizeof(syntax), "%s", my_value_get_str(&v));
        has_syntax = true;
      }
      my_value_reset(&v);
    } else if (my_str_eq(key, "inherits")) {
      char word[8];
      if (c_ident(p, word, sizeof(word)) &&
          (my_str_eq(word, "true") || my_str_eq(word, "false"))) {
        inherits = my_str_eq(word, "true");
        has_inherits = true;
      }
    } else if (my_str_eq(key, "initial-value")) {
      my_value_t v;
      bool important = false;
      my_value_init(&v, p->allocator);
      if (css_custom_value(p, &v, &important) && !important &&
          strlen(my_value_get_str(&v)) <=
              MY_THEME_MAX_PROPERTY_VALUE_BYTES) {
        snprintf(initial, sizeof(initial), "%s", my_value_get_str(&v));
        has_initial = true;
      } else {
        has_initial = false; /* !important / oversized: descriptor invalid */
      }
      my_value_reset(&v);
    } else {
      /* unknown descriptor: skip its value raw */
      my_value_t v;
      bool important = false;
      my_value_init(&v, p->allocator);
      css_custom_value(p, &v, &important);
      my_value_reset(&v);
    }
    c_ws(p);
    if (c_peek(p) == ';') {
      c_next(p);
      continue;
    }
    if (c_peek(p) == '}') {
      continue; /* the loop head consumes it */
    }
    if (c_peek(p) < 0) {
      css_fail(p, "unterminated @property block");
      return false;
    }
  }
  if (!has_syntax || !has_inherits) {
    MY_LOGW("my_css: dropping @property %s (syntax/inherits required)",
            name);
    return true;
  }
  /* R672: an invalid initial invalidates the rule — initials that
   * mention var() defer the check to computed-value time. */
  if (has_initial && strstr(initial, "var(") == NULL &&
      !css_property_syntax_check(syntax, initial)) {
    MY_LOGW("my_css: dropping @property %s (initial fails syntax)", name);
    return true;
  }
  /* last registration wins. */
  n = my_darray_size(sheet->property_defs);
  for (i = 0u; i < n; i++) {
    my_theme_property_def_t* existing =
        (my_theme_property_def_t*)my_darray_get(sheet->property_defs, i);
    if (my_str_eq(existing->name, name)) {
      snprintf(existing->syntax, sizeof(existing->syntax), "%s", syntax);
      existing->inherits = inherits;
      existing->has_initial = has_initial;
      snprintf(existing->initial, sizeof(existing->initial), "%s", initial);
      return true;
    }
  }
  {
    my_theme_property_def_t* def = (my_theme_property_def_t*)my_mem_calloc(
        p->allocator, 1, sizeof(*def));
    if (def == NULL) {
      css_fail(p, "oom");
      return false;
    }
    snprintf(def->name, sizeof(def->name), "%s", name);
    snprintf(def->syntax, sizeof(def->syntax), "%s", syntax);
    def->inherits = inherits;
    def->has_initial = has_initial;
    snprintf(def->initial, sizeof(def->initial), "%s", initial);
    if (my_darray_push(sheet->property_defs, def) != MY_RET_OK) {
      my_mem_free(p->allocator, def);
      css_fail(p, "oom");
      return false;
    }
  }
  return true;
}

/* R670/R675: stamp a rule with a container condition — the first stamp
 * takes pair1, the second joins as pair2 (a conjunction); a third is
 * dropped (depth >= 3 keeps the innermost two, documented). The
 * innermost condition always lands first (inner blocks close first). */
static void css_rule_stamp_container_condition(my_css_rule_t* r,
                                               const char* query,
                                               const char* name) {
  if (r->container_query[0] == '\0') {
    snprintf(r->container_query, sizeof(r->container_query), "%s", query);
    snprintf(r->container_name, sizeof(r->container_name), "%s", name);
  } else if (r->container_query2[0] == '\0') {
    snprintf(r->container_query2, sizeof(r->container_query2), "%s", query);
    snprintf(r->container_name2, sizeof(r->container_name2), "%s", name);
  }
}

static bool css_parse_container_atrule(css_p_t* p, my_css_sheet_t* sheet,
                                       size_t at_rule_depth,
                                       uint32_t layer_id) {
  char query[MY_CSS_MAX_MEDIA_QUERY_BYTES + 1u];
  size_t query_length = 0u;
  char name[MY_STYLE_KEY_LEN];
  bool matches = false;

  name[0] = '\0';
  c_ws(p);
  /* R670: an optional container name precedes the query (`not` stays
   * query syntax, never a name). R673: `style(` too — the style()
   * function is a condition kind, not a name. */
  if (c_peek(p) != '(') {
    size_t saved = p->pos;
    char word[MY_STYLE_KEY_LEN];
    if (c_ident(p, word, sizeof(word)) && !my_str_eq(word, "not") &&
        !(my_str_eq(word, "style") && c_peek(p) == '(') &&
        !c_ident_char((unsigned char)c_peek(p))) {
      snprintf(name, sizeof(name), "%s", word);
      c_ws(p);
    } else {
      p->pos = saved;
    }
  }
  if (!css_container_query_opens(p)) {
    return css_skip_or_reject_atrule_with_capability(
        p, (uint32_t)MY_CSS_FEATURE_CONTAINER);
  }
  while (c_peek(p) >= 0 && c_peek(p) != '{') {
    if (query_length >= MY_CSS_MAX_MEDIA_QUERY_BYTES) {
      css_fail(p, "media query too long");
      return false;
    }
    query[query_length++] = (char)c_next(p);
  }
  query[query_length] = '\0';
  while (query_length > 0u &&
         (query[query_length - 1u] == ' ' || query[query_length - 1u] == '\t' ||
          query[query_length - 1u] == '\r' || query[query_length - 1u] == '\n')) {
    query[--query_length] = '\0';
  }
  if (c_peek(p) != '{') {
    return css_skip_or_reject_atrule_with_capability(
        p, (uint32_t)MY_CSS_FEATURE_CONTAINER);
  }
  if (p->container != NULL) {
    /* R663 parse-time evaluation (host-injected context). Names need
     * the match layer — a named query still rejects in this mode. */
    if (name[0] != '\0' ||
        !css_container_query_matches(p, query, query_length, &matches)) {
      return css_skip_or_reject_atrule_with_capability(
          p, (uint32_t)MY_CSS_FEATURE_CONTAINER);
    }
  } else {
    /* R670 match-time deferral: the feature shape validates now; the
     * query itself evaluates per element at theme lookup time. R681:
     * an and-only condition list (style() mixed with size features)
     * validates per condition. */
    if (!css_container_prelude_valid(query, query_length)) {
      return css_skip_or_reject_atrule_with_capability(
          p, (uint32_t)MY_CSS_FEATURE_CONTAINER);
    }
    matches = true;
  }
  if (at_rule_depth >= MY_CSS_MAX_AT_RULE_NESTING) {
    css_fail(p, "@container nesting depth exceeded");
    return false;
  }
  if (!matches) {
    css_skip_atrule(p, false);
    return !c_failed(p);
  }
  c_next(p);
  if (p->container != NULL) {
    return css_parse_rules(p, sheet, true, at_rule_depth + 1u, layer_id);
  }
  /* deferral: parse the block, then stamp the rules it created with the
   * condition (an inner @container stamps first and wins). */
  {
    size_t before = my_darray_size(sheet->rules);
    size_t i, after;
    if (!css_parse_rules(p, sheet, true, at_rule_depth + 1u, layer_id)) {
      return false;
    }
    after = my_darray_size(sheet->rules);
    for (i = before; i < after; i++) {
      my_css_rule_t* r = (my_css_rule_t*)my_darray_get(sheet->rules, i);
      css_rule_stamp_container_condition(r, query, name);
    }
    return true;
  }
}

/* Media predicates are evaluated once while parsing; theme lookup stays hot. */
static bool css_parse_media_atrule(css_p_t* p, my_css_sheet_t* sheet,
                                   size_t media_depth,
                                   uint32_t layer_id) {
  char query[MY_CSS_MAX_MEDIA_QUERY_BYTES + 1u];
  size_t query_length = 0u;
  bool matches = false;
  bool conditional = false;

  c_ws(p);
  while (c_peek(p) >= 0 && c_peek(p) != '{') {
    if (query_length >= MY_CSS_MAX_MEDIA_QUERY_BYTES) {
      css_fail(p, "media query too long");
      return false;
    }
    query[query_length++] = (char)c_next(p);
  }
  query[query_length] = '\0';
  if (c_peek(p) != '{' ||
      !css_media_condition(p, query, query_length, &matches, &conditional)) {
    return css_skip_or_reject_atrule(p);
  }
  if (conditional && p->media == NULL) {
    return css_skip_or_reject_atrule(p);
  }
  if (media_depth >= MY_CSS_MAX_AT_RULE_NESTING) {
    css_fail(p, "@media nesting depth exceeded");
    return false;
  }
  c_ws(p);
  if (c_peek(p) != '{') {
    return css_skip_or_reject_atrule(p);
  }
  if (!matches) {
    css_skip_atrule(p, false);
    return !c_failed(p);
  }
  c_next(p);
  return css_parse_rules(p, sheet, true, media_depth + 1u, layer_id);
}

static bool css_layer_name_valid(const char* name, size_t length) {
  size_t i;
  if (name == NULL || length == 0u || length > MY_CSS_MAX_LAYER_NAME_BYTES) {
    return false;
  }
  for (i = 0u; i < length; ++i) {
    unsigned char c = (unsigned char)name[i];
    if (!c_ident_char(c) && c != '.') return false;
  }
  return name[0] != '.' && name[length - 1u] != '.' &&
         strstr(name, "..") == NULL;
}

static uint32_t css_layer_find_or_add(css_p_t* p, const char* name,
                                      size_t length) {
  size_t i;
  if (!css_layer_name_valid(name, length)) return MY_CSS_UNLAYERED_ORDER;
  for (i = 0u; i < p->layer_count; ++i) {
    if (strlen(p->layer_names[i]) == length &&
        memcmp(p->layer_names[i], name, length) == 0) {
      return (uint32_t)i;
    }
  }
  if (p->layer_count >= MY_CSS_MAX_LAYERS) {
    css_fail(p, "CSS layer limit exceeded");
    return MY_CSS_UNLAYERED_ORDER;
  }
  memcpy(p->layer_names[p->layer_count], name, length);
  p->layer_names[p->layer_count][length] = '\0';
  p->layer_ranks[p->layer_count] = (uint32_t)p->layer_count;
  return (uint32_t)p->layer_count++;
}

/* R655: an anonymous layer registers a fresh order slot with an empty name
 * (css_layer_name_valid rejects empty names, so the slot can never be found
 * again by a named lookup — each occurrence is its own layer). */
static uint32_t css_layer_add_anonymous(css_p_t* p) {
  if (p->layer_count >= MY_CSS_MAX_LAYERS) {
    css_fail(p, "CSS layer limit exceeded");
    return MY_CSS_UNLAYERED_ORDER;
  }
  p->layer_names[p->layer_count][0] = '\0';
  p->layer_ranks[p->layer_count] = (uint32_t)p->layer_count;
  return (uint32_t)p->layer_count++;
}

static bool css_apply_layer_order(css_p_t* p, const uint32_t* ids,
                                  size_t count) {
  bool listed[MY_CSS_MAX_LAYERS] = {false};
  uint32_t old_ranks[MY_CSS_MAX_LAYERS];
  size_t i;
  size_t next_rank = 0u;
  if (p == NULL || ids == NULL || count == 0u || count > p->layer_count) {
    return false;
  }
  for (i = 0u; i < p->layer_count; ++i) old_ranks[i] = p->layer_ranks[i];
  for (i = 0u; i < count; ++i) {
    if (ids[i] >= p->layer_count || listed[ids[i]]) return false;
    listed[ids[i]] = true;
    p->layer_ranks[ids[i]] = (uint32_t)next_rank++;
  }
  for (i = 0u; i < p->layer_count; ++i) {
    size_t candidate;
    uint32_t best_rank = UINT32_MAX;
    for (candidate = 0u; candidate < p->layer_count; ++candidate) {
      if (!listed[candidate] && old_ranks[candidate] < best_rank) {
        best_rank = old_ranks[candidate];
      }
    }
    if (best_rank == UINT32_MAX) break;
    for (candidate = 0u; candidate < p->layer_count; ++candidate) {
      if (!listed[candidate] && old_ranks[candidate] == best_rank) {
        listed[candidate] = true;
        p->layer_ranks[candidate] = (uint32_t)next_rank++;
        break;
      }
    }
  }
  return true;
}

static void css_finalize_layer_order(const css_p_t* p, my_css_sheet_t* sheet) {
  size_t i;
  if (p == NULL || sheet == NULL) return;
  for (i = 0u; i < my_darray_size(sheet->rules); ++i) {
    my_css_rule_t* rule =
        (my_css_rule_t*)my_darray_get(sheet->rules, i);
    if (rule->layer_order != MY_CSS_UNLAYERED_ORDER &&
        rule->layer_order < p->layer_count) {
      rule->layer_order = p->layer_ranks[rule->layer_order];
    }
  }
}

static bool css_read_layer_component(css_p_t* p, char* out, size_t cap) {
  size_t length = 0u;
  c_ws(p);
  while (c_peek(p) >= 0 && c_peek(p) != ',' && c_peek(p) != ';' &&
         c_peek(p) != '{' && c_peek(p) != '}' && c_peek(p) != ' ' &&
         c_peek(p) != '\t' && c_peek(p) != '\r' && c_peek(p) != '\n') {
    if (length + 1u >= cap) {
      css_fail(p, "CSS layer name too long");
      return false;
    }
    out[length++] = (char)c_next(p);
  }
  out[length] = '\0';
  return css_layer_name_valid(out, length);
}

static bool css_parse_layer_atrule(css_p_t* p, my_css_sheet_t* sheet,
                                   size_t at_rule_depth,
                                   uint32_t parent_layer_id) {
  char name[MY_CSS_MAX_LAYER_NAME_BYTES + 1u];
  char full_name[MY_CSS_MAX_LAYER_NAME_BYTES + 1u];
  uint32_t ids[MY_CSS_MAX_LAYERS];
  size_t count = 0u;
  size_t length;
  uint32_t layer_order;
  c_ws(p);
  /* R655: anonymous block form `@layer { ... }` — a fresh layer per
   * occurrence (no name to concatenate under a parent layer). */
  if (c_peek(p) == '{') {
    layer_order = css_layer_add_anonymous(p);
    if (layer_order == MY_CSS_UNLAYERED_ORDER) return false;
    if (at_rule_depth >= MY_CSS_MAX_AT_RULE_NESTING) {
      css_fail(p, "@layer nesting depth exceeded");
      return false;
    }
    c_next(p);
    return css_parse_rules(p, sheet, true, at_rule_depth + 1u, layer_order);
  }
  if (!css_read_layer_component(p, name, sizeof(name))) {
    css_fail(p, "invalid @layer name");
    return false;
  }
  length = strlen(name);
  c_ws(p);
  if (c_peek(p) == ',' || c_peek(p) == ';') {
    for (;;) {
      if (count >= MY_CSS_MAX_LAYERS) {
        css_fail(p, "CSS layer limit exceeded");
        return false;
      }
      layer_order = css_layer_find_or_add(p, name, length);
      if (layer_order == MY_CSS_UNLAYERED_ORDER) return false;
      ids[count++] = layer_order;
      c_ws(p);
      if (c_peek(p) == ';') {
        c_next(p);
        return css_apply_layer_order(p, ids, count);
      }
      if (c_peek(p) != ',') {
        css_fail(p, "expected ',' or ';' after @layer name");
        return false;
      }
      c_next(p);
      if (!css_read_layer_component(p, name, sizeof(name))) {
        css_fail(p, "invalid @layer order statement");
        return false;
      }
      length = strlen(name);
    }
  }
  if (c_peek(p) != '{') {
    css_fail(p, "expected '{' or ';' after @layer name");
    return false;
  }
  if (parent_layer_id != MY_CSS_UNLAYERED_ORDER) {
    const char* parent = p->layer_names[parent_layer_id];
    size_t parent_len = strlen(parent);
    if (parent_len + 1u + length > MY_CSS_MAX_LAYER_NAME_BYTES) {
      css_fail(p, "nested CSS layer name too long");
      return false;
    }
    memcpy(full_name, parent, parent_len);
    full_name[parent_len] = '.';
    memcpy(full_name + parent_len + 1u, name, length + 1u);
    name[0] = '\0';
    memcpy(name, full_name, parent_len + 1u + length);
    length += parent_len + 1u;
  }
  layer_order = css_layer_find_or_add(p, name, length);
  if (layer_order == MY_CSS_UNLAYERED_ORDER) return false;
  if (at_rule_depth >= MY_CSS_MAX_AT_RULE_NESTING) {
    css_fail(p, "@layer nesting depth exceeded");
    return false;
  }
  c_next(p);
  return css_parse_rules(p, sheet, true, at_rule_depth + 1u, layer_order);
}

/* R621: parse one bounded complex selector — compounds joined by descendant
 * (whitespace) or child ('>') combinators — into OUT as the subject compound
 * plus nearest-first ancestors with per-edge child flags (the same fold as
 * css_rule's selector path; R620's scope-root loop generalized). Parsing
 * stops WITHOUT consuming the terminator: '{', ',' or ')' (the R626
 * parenthesized-prelude close), plus the 'to' keyword at compound-start
 * when stop_at_to is set (root preludes only — a limit compound named "to"
 * stays a plain type selector, as before R621). A dangling '>' at a
 * terminator and pseudo classes in any compound are
 * errors; the compound budget maps to "scope ancestor depth exceeded".
 * dangling '>' at a terminator and pseudo classes in any compound are
 * errors; the compound budget maps to "scope ancestor depth exceeded".
 * compound_count_out receives the raw compound count (0 = empty path — the
 * caller decides whether that is legal). */
static bool c_scope_selector_path(css_p_t* p, my_css_selector_t* out,
                                  bool stop_at_to, const char* invalid_msg,
                                  size_t* compound_count_out) {
  my_css_selector_t compounds[MY_CSS_MAX_ANCESTORS + 1u];
  bool direct_between[MY_CSS_MAX_ANCESTORS + 1u];
  size_t compound_count = 0u;
  bool pending_direct = false;
  size_t ci;
  memset(out, 0, sizeof(*out));
  out->state = -1;
  for (;;) {
    my_css_selector_t comp;
    bool separated;
    c_ws(p);
    if (c_peek(p) == '{' || c_peek(p) == ',' || c_peek(p) == ')' ||
        (stop_at_to && c_peek(p) == 't' && p->pos + 2u < p->len &&
         p->s[p->pos + 1u] == 'o' &&
         !c_ident_char((unsigned char)p->s[p->pos + 2u]))) {
      if (pending_direct) {
        css_fail(p, invalid_msg);
        css_mark_scope_error(p);
        return false;
      }
      break;
    }
    if (compound_count >= MY_CSS_MAX_ANCESTORS + 1u) {
      css_fail(p, "scope ancestor depth exceeded");
      css_mark_scope_error(p);
      return false;
    }
    memset(&comp, 0, sizeof(comp));
    comp.state = -1;
    if (!c_selector(p, &comp) || comp.state != -1 || comp.scope_ref ||
        comp.nest_ref) {
      css_fail(p, invalid_msg);
      css_mark_scope_error(p);
      return false;
    }
    if (compound_count > 0u) {
      direct_between[compound_count] = pending_direct;
    }
    compounds[compound_count++] = comp;
    separated = c_ws(p);
    if (c_peek(p) == '>') {
      c_next(p);
      c_ws(p);
      pending_direct = true;
      continue;
    }
    if (!separated && c_peek(p) != '{' && c_peek(p) != ',' &&
        c_peek(p) != ')') {
      css_fail(p, invalid_msg);
      css_mark_scope_error(p);
      return false;
    }
    pending_direct = false;
  }
  *compound_count_out = compound_count;
  if (compound_count == 0u) {
    return true;
  }
  *out = compounds[compound_count - 1u];
  out->ancestor_count = (u32)(compound_count - 1u);
  for (ci = 0u; ci + 1u < compound_count; ++ci) {
    size_t source = compound_count - 2u - ci;
    memcpy(out->ancestors[ci].widget_type, compounds[source].widget_type,
           sizeof(out->ancestors[ci].widget_type));
    memcpy(out->ancestors[ci].id, compounds[source].id,
           sizeof(out->ancestors[ci].id));
    memcpy(out->ancestors[ci].style_class, compounds[source].style_class,
           sizeof(out->ancestors[ci].style_class));
    out->ancestor_direct_path[ci] = direct_between[source + 1u];
  }
  return true;
}

static bool css_parse_scope_atrule(css_p_t* p, my_css_sheet_t* sheet,
                                   size_t at_rule_depth, uint32_t layer_id) {
  my_css_selector_t selector;
  my_css_selector_t limit;
  css_scope_root_t root_items[MY_CSS_MAX_SCOPE_NESTING];
  u32 root_item_count = 0u;
  bool parsed;
  bool has_root = false;
  bool has_limit = false;
  size_t limit_count = 0u;

  c_ws(p);
  memset(&selector, 0, sizeof(selector));
  selector.state = -1;
  if (c_peek(p) != '{') {
    /* R626: optional parenthesized preludes — the CSS-canonical
     * `@scope (root-list) [to (limit-list)]` form. Each side accepts its
     * own parens independently (bare forms keep working). */
    bool paren_root = false;
    bool starts_to;
    if (c_peek(p) == '(') {
      c_next(p);
      paren_root = true;
    }
    starts_to = !paren_root && c_peek(p) == 't' && p->pos + 2u < p->len &&
                p->s[p->pos + 1u] == 'o' &&
                !c_ident_char((unsigned char)p->s[p->pos + 2u]);
    if (starts_to) {
      char keyword[8];
      if (!c_ident(p, keyword, sizeof(keyword))) {
        css_fail(p, "invalid @scope syntax");
        return false;
      }
      has_limit = true;
    } else {
      /* R622: the root prelude is a bounded selector LIST of complex
       * selectors — items separated by ',', each via the shared path
       * parser ('to' terminates at compound-start). All items collect into
       * root_items; selector only carries the limits below. */
      for (;;) {
        my_css_selector_t item;
        css_scope_root_t* dst;
        size_t path_compounds = 0u;
        if (root_item_count >= MY_CSS_MAX_SCOPE_NESTING) {
          css_fail(p, "invalid @scope root selector");
          css_mark_scope_error(p);
          return false;
        }
        if (!c_scope_selector_path(p, &item, true,
                                   "invalid @scope root selector",
                                   &path_compounds)) {
          return false;
        }
        if (path_compounds == 0u) {
          css_fail(p, "invalid @scope root selector");
          return false;
        }
        dst = &root_items[root_item_count];
        memcpy(dst->subject.widget_type, item.widget_type,
               sizeof(dst->subject.widget_type));
        memcpy(dst->subject.id, item.id, sizeof(dst->subject.id));
        memcpy(dst->subject.style_class, item.style_class,
               sizeof(dst->subject.style_class));
        dst->ancestor_count = item.ancestor_count;
        memcpy(dst->ancestors, item.ancestors, sizeof(dst->ancestors));
        memcpy(dst->ancestor_direct_path, item.ancestor_direct_path,
               sizeof(dst->ancestor_direct_path));
        root_item_count++;
        has_root = true;
        c_ws(p);
        if (c_peek(p) != ',') break;
        c_next(p);
      }
      if (paren_root) {
        c_ws(p);
        if (c_peek(p) != ')') {
          css_fail(p, "invalid @scope root selector");
          css_mark_scope_error(p);
          return false;
        }
        c_next(p);
      }
      c_ws(p);
      starts_to = c_peek(p) == 't' && p->pos + 2u < p->len &&
                  p->s[p->pos + 1u] == 'o' &&
                  !c_ident_char((unsigned char)p->s[p->pos + 2u]);
      if (starts_to) {
        char keyword[8];
        if (!c_ident(p, keyword, sizeof(keyword))) {
          css_fail(p, "invalid @scope syntax");
          return false;
        }
        has_limit = true;
      }
    }
    if (has_limit) {
      bool paren_limits = false;
      c_ws(p);
      if (c_peek(p) == '(') { /* R626: optional ( limit-list ) wrapper */
        c_next(p);
        paren_limits = true;
      }
      for (;;) {
        /* R621: each limit item is a bounded complex selector too — the
         * same path parser (',' terminates an item; 'to' is NOT special
         * here, a limit compound named "to" stays a type selector). */
        size_t path_compounds = 0u;
        c_ws(p);
        if (limit_count >= MY_CSS_MAX_SCOPE_NESTING ||
            !c_scope_selector_path(p, &limit, false,
                                   "invalid @scope limit selector",
                                   &path_compounds) ||
            path_compounds == 0u) {
          css_fail(p, "invalid @scope limit selector");
          css_mark_scope_error(p);
          return false;
        }
        memcpy(selector.scope_limits[limit_count].widget_type,
               limit.widget_type,
               sizeof(selector.scope_limits[limit_count].widget_type));
        memcpy(selector.scope_limits[limit_count].id, limit.id,
               sizeof(selector.scope_limits[limit_count].id));
        memcpy(selector.scope_limits[limit_count].style_class,
               limit.style_class,
               sizeof(selector.scope_limits[limit_count].style_class));
        selector.scope_limits[limit_count].ancestor_count =
            limit.ancestor_count;
        memcpy(selector.scope_limits[limit_count].ancestors,
               limit.ancestors,
               sizeof(selector.scope_limits[limit_count].ancestors));
        memcpy(selector.scope_limits[limit_count].ancestor_direct_path,
               limit.ancestor_direct_path,
               sizeof(selector.scope_limits[limit_count]
                          .ancestor_direct_path));
        limit_count++;
        c_ws(p);
        if (c_peek(p) != ',') break;
        c_next(p);
      }
      if (paren_limits) {
        c_ws(p);
        if (c_peek(p) != ')') {
          css_fail(p, "invalid @scope limit selector");
          css_mark_scope_error(p);
          return false;
        }
        c_next(p);
      }
      selector.scope_limit_count = (u32)limit_count;
    }
  }
  c_ws(p);
  if (c_peek(p) != '{') {
    css_fail(p, "unsupported @scope syntax");
    css_mark_scope_error(p);
    return false;
  }
  if (p->scope_count >= MY_CSS_MAX_SCOPE_NESTING ||
      at_rule_depth >= MY_CSS_MAX_AT_RULE_NESTING) {
    css_fail(p, "CSS scope nesting depth exceeded");
    return false;
  }
  if (has_root || selector.scope_limit_count != 0u) {
    css_scope_frame_t* fr = &p->scope_frames[p->scope_count];
    u32 k;
    fr->root_count = has_root ? (u32)root_item_count : 0u;
    for (k = 0u; k < fr->root_count; ++k) {
      fr->roots[k] = root_items[k];
    }
    fr->scope_limit_count = selector.scope_limit_count;
    memcpy(fr->scope_limits, selector.scope_limits,
           sizeof(fr->scope_limits));
    p->scope_count++;
  }
  c_next(p);
  parsed = css_parse_rules(p, sheet, true, at_rule_depth + 1u, layer_id);
  if (has_root || selector.scope_limit_count != 0u) {
    p->scope_count--;
  }
  return parsed;
}

/* R656: @charset — a no-op statement valid only as the very first
 * top-level statement, with a (case-insensitive) utf-8 label: the engine
 * decodes UTF-8 only. Any other placement/label/form follows the usual
 * skip-or-reject convention. */
static bool css_parse_charset_atrule(css_p_t* p, bool nested,
                                     u32 statement_index) {
  static const char expected[] = "utf-8";
  char label[8];
  size_t length = 0u;
  int quote;
  size_t i;
  if (nested || statement_index != 0u) {
    return css_skip_or_reject_atrule(p);
  }
  c_ws(p);
  quote = c_peek(p);
  if (quote != '"' && quote != '\'') {
    return css_skip_or_reject_atrule(p);
  }
  c_next(p);
  while (c_peek(p) >= 0 && c_peek(p) != quote) {
    if (length + 1u >= sizeof(label)) {
      return css_skip_or_reject_atrule(p);
    }
    label[length++] = (char)c_next(p);
  }
  if (c_peek(p) != quote) {
    return css_skip_or_reject_atrule(p);
  }
  c_next(p);
  c_ws(p);
  if (c_peek(p) != ';') {
    return css_skip_or_reject_atrule(p);
  }
  c_next(p);
  if (length != 5u) {
    return css_skip_or_reject_atrule(p);
  }
  label[5] = '\0';
  for (i = 0u; i < 5u; ++i) {
    char c = label[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c != expected[i]) {
      return css_skip_or_reject_atrule(p);
    }
  }
  return true;
}

/* ---------------- @font-face ---------------- */

static void css_font_trim(const char** text, size_t* length) {
  while (*length > 0u && css_qualifier_is_ws((*text)[0])) {
    (*text)++;
    (*length)--;
  }
  while (*length > 0u && css_qualifier_is_ws((*text)[*length - 1u])) {
    (*length)--;
  }
}

/* Copies a family name: one quoted string, or unquoted identifiers joined
 * by single spaces. False when empty, oversized or malformed. */
static bool css_font_family(const char* text, size_t length, char* out,
                            size_t cap) {
  size_t n = 0u, i;
  css_font_trim(&text, &length);
  if (length == 0u) return false;
  if (text[0] == '"' || text[0] == '\'') {
    if (length < 3u || text[length - 1u] != text[0]) return false;
    for (i = 1u; i + 1u < length; i++) {
      if (text[i] == text[0] || text[i] == '\\' ||
          (unsigned char)text[i] < 0x20u || n + 1u >= cap) {
        return false;
      }
      out[n++] = text[i];
    }
  } else {
    bool space = false;
    for (i = 0u; i < length; i++) {
      char c = text[i];
      if (css_qualifier_is_ws(c)) {
        space = true;
        continue;
      }
      if (!c_ident_char((unsigned char)c)) return false;
      /* the joined space and this byte must both fit before the NUL */
      if (n + ((space && n > 0u) ? 2u : 1u) >= cap) return false;
      if (space && n > 0u) out[n++] = ' ';
      space = false;
      out[n++] = c;
    }
  }
  out[n] = '\0';
  return n > 0u;
}

/* Picks the first safe relative source from a comma list of
 * `url(...)` / quoted strings, each optionally followed by format(). */
static bool css_font_src(const char* text, size_t length, char* out,
                         size_t cap) {
  size_t i = 0u;
  while (i < length) {
    size_t item_end = i, depth = 0u;
    char quote = '\0';
    const char* item;
    size_t item_len;
    while (item_end < length) {
      char c = text[item_end];
      if (quote != '\0') {
        if (c == quote) quote = '\0';
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == '(') {
        depth++;
      } else if (c == ')' && depth > 0u) {
        depth--;
      } else if (c == ',' && depth == 0u) {
        break;
      }
      item_end++;
    }
    item = text + i;
    item_len = item_end - i;
    css_font_trim(&item, &item_len);
    {
      const char* path = NULL;
      size_t path_len = 0u;
      if (item_len > 5u && memcmp(item, "url(", 4u) == 0) {
        const char* close = memchr(item, ')', item_len);
        if (close != NULL) {
          path = item + 4u;
          path_len = (size_t)(close - path);
          css_font_trim(&path, &path_len);
          if (path_len >= 2u && (path[0] == '"' || path[0] == '\'') &&
              path[path_len - 1u] == path[0]) {
            path++;
            path_len -= 2u;
          }
        }
      } else if (item_len >= 2u && (item[0] == '"' || item[0] == '\'')) {
        const char* close = memchr(item + 1u, item[0], item_len - 1u);
        if (close != NULL) {
          path = item + 1u;
          path_len = (size_t)(close - path);
        }
      }
      if (path != NULL && path_len > 0u && path_len < cap &&
          memchr(path, '"', path_len) == NULL &&
          memchr(path, '\'', path_len) == NULL &&
          css_import_path_safe(path, path_len)) {
        memcpy(out, path, path_len);
        out[path_len] = '\0';
        return true;
      }
    }
    i = item_end + 1u;
  }
  return false;
}

static bool css_font_weight_number(const char* text, size_t length,
                                   uint32_t* weight) {
  uint32_t value = 0u;
  size_t i;
  if (length == 0u || length > 4u) return false;
  for (i = 0u; i < length; i++) {
    if (text[i] < '0' || text[i] > '9') return false;
    value = value * 10u + (uint32_t)(text[i] - '0');
  }
  if (value < 1u || value > 1000u) return false;
  *weight = value;
  return true;
}

static bool css_font_weight_token(const char* text, size_t length,
                                  uint32_t* weight) {
  if (length == 6u && memcmp(text, "normal", 6u) == 0) {
    *weight = 400u;
    return true;
  }
  if (length == 4u && memcmp(text, "bold", 4u) == 0) {
    *weight = 700u;
    return true;
  }
  return css_font_weight_number(text, length, weight);
}

/* `font-weight` is one keyword/number, or two numbers giving a variable
 * font's range (low first). */
static bool css_font_weight(const char* text, size_t length, uint32_t* low,
                            uint32_t* high) {
  size_t i;
  css_font_trim(&text, &length);
  for (i = 0u; i < length && !css_qualifier_is_ws(text[i]); i++) {
  }
  if (i == length) {
    if (!css_font_weight_token(text, length, low)) return false;
    *high = *low;
    return true;
  }
  {
    const char* second = text + i;
    size_t second_len = length - i;
    css_font_trim(&second, &second_len);
    /* the two-value range is numbers only, no `normal`/`bold` */
    if (!css_font_weight_number(text, i, low) ||
        !css_font_weight_number(second, second_len, high) || *low > *high) {
      return false;
    }
    return true;
  }
}

static bool css_font_style(const char* text, size_t length, bool* italic) {
  css_font_trim(&text, &length);
  if (length == 6u && memcmp(text, "normal", 6u) == 0) {
    *italic = false;
    return true;
  }
  if ((length == 6u && memcmp(text, "italic", 6u) == 0) ||
      (length == 7u && memcmp(text, "oblique", 7u) == 0)) {
    *italic = true;
    return true;
  }
  return false;
}

static int css_font_hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

/* Reads 1..6 hex digits at text[*at]; with `wild`, trailing '?' digits
 * widen the value into a [low, high] range. */
static bool css_font_range_number(const char* text, size_t length,
                                  size_t* at, bool wild, uint32_t* low,
                                  uint32_t* high) {
  uint32_t lo = 0u, hi = 0u;
  size_t digits = 0u;
  bool wildcards = false;
  while (*at < length && digits < 7u) {
    char c = text[*at];
    int v = css_font_hex(c);
    if (c == '?' && wild) {
      wildcards = true;
      lo = lo * 16u;
      hi = hi * 16u + 15u;
    } else if (v >= 0 && !wildcards) {
      lo = lo * 16u + (uint32_t)v;
      hi = hi * 16u + (uint32_t)v;
    } else {
      break;
    }
    digits++;
    (*at)++;
  }
  if (digits == 0u || digits > 6u) return false;
  *low = lo;
  *high = hi;
  return true;
}

static bool css_font_unicode_range(const char* text, size_t length,
                                   my_css_font_face_t* face) {
  size_t at = 0u;
  face->range_count = 0u;
  for (;;) {
    uint32_t first, last, ignored;
    while (at < length && css_qualifier_is_ws(text[at])) at++;
    if (at + 2u > length || (text[at] != 'U' && text[at] != 'u') ||
        text[at + 1u] != '+') {
      return false;
    }
    at += 2u;
    if (!css_font_range_number(text, length, &at, true, &first, &last)) {
      return false;
    }
    if (first == last && at < length && text[at] == '-') {
      at++;
      if (!css_font_range_number(text, length, &at, false, &last,
                                 &ignored)) {
        return false;
      }
    }
    if (first > 0x10FFFFu || first > last) return false;
    if (last > 0x10FFFFu) last = 0x10FFFFu;
    if (face->range_count >= MY_CSS_MAX_FONT_RANGES) return false;
    face->ranges[face->range_count][0] = first;
    face->ranges[face->range_count][1] = last;
    face->range_count++;
    while (at < length && css_qualifier_is_ws(text[at])) at++;
    if (at == length) return true;
    if (text[at] != ',') return false;
    at++;
  }
}

static bool css_parse_font_face_atrule(css_p_t* p, my_css_sheet_t* sheet) {
  my_css_font_face_t face;
  bool has_family = false;
  bool has_src = false;
  bool valid = true;

  memset(&face, 0, sizeof(face));
  face.weight = 400u;
  face.weight_max = 400u;
  c_ws(p);
  if (c_peek(p) != '{') {
    return css_skip_or_reject_atrule_with_capability(
        p, (uint32_t)MY_CSS_FEATURE_FONT_FACE);
  }
  c_next(p);
  for (;;) {
    char key[MY_STYLE_KEY_LEN];
    size_t start, length;
    c_ws(p);
    if (c_peek(p) == '}') {
      c_next(p);
      break;
    }
    if (c_peek(p) < 0) {
      css_fail(p, "unterminated @font-face block");
      return false;
    }
    if (!c_ident(p, key, sizeof(key))) {
      while (c_peek(p) >= 0 && c_peek(p) != ';' && c_peek(p) != '}') {
        c_next(p);
      }
      if (c_peek(p) == ';') c_next(p);
      continue;
    }
    c_ws(p);
    if (c_peek(p) != ':') {
      while (c_peek(p) >= 0 && c_peek(p) != ';' && c_peek(p) != '}') {
        c_next(p);
      }
      if (c_peek(p) == ';') c_next(p);
      continue;
    }
    c_next(p);
    c_ws(p);
    start = p->pos;
    {
      my_value_t raw;
      bool important = false;
      bool ok;
      my_value_init(&raw, p->allocator);
      ok = css_custom_value(p, &raw, &important);
      my_value_reset(&raw);
      if (!ok) {
        if (c_peek(p) < 0) {
          css_fail(p, "unterminated @font-face block");
          return false;
        }
        while (c_peek(p) >= 0 && c_peek(p) != ';' && c_peek(p) != '}') {
          c_next(p);
        }
        if (c_peek(p) == ';') c_next(p);
        continue;
      }
    }
    length = p->pos - start;
    if (my_str_eq(key, "font-family")) {
      has_family = css_font_family(p->s + start, length, face.family,
                                   sizeof(face.family));
    } else if (my_str_eq(key, "src")) {
      has_src = css_font_src(p->s + start, length, face.src,
                             sizeof(face.src));
    } else if (my_str_eq(key, "font-weight")) {
      if (!css_font_weight(p->s + start, length, &face.weight,
                           &face.weight_max)) {
        valid = false;
      }
    } else if (my_str_eq(key, "font-style")) {
      if (!css_font_style(p->s + start, length, &face.italic)) valid = false;
    } else if (my_str_eq(key, "unicode-range")) {
      if (!css_font_unicode_range(p->s + start, length, &face)) valid = false;
    }
    if (c_peek(p) == ';') c_next(p);
  }
  if (!has_family || !has_src || !valid) {
    MY_LOGW("my_css: dropping @font-face (family/src missing or invalid)");
    return true;
  }
  if (my_darray_size(sheet->font_faces) >= MY_CSS_MAX_FONT_FACES) {
    css_fail(p, "@font-face count exceeded");
    return false;
  }
  {
    my_css_font_face_t* copy = (my_css_font_face_t*)my_mem_calloc(
        p->allocator, 1, sizeof(*copy));
    if (copy == NULL) {
      css_fail(p, "oom");
      return false;
    }
    *copy = face;
    if (my_darray_push(sheet->font_faces, copy) != MY_RET_OK) {
      my_mem_free(p->allocator, copy);
      css_fail(p, "oom");
      return false;
    }
  }
  return true;
}

static bool css_parse_atrule(css_p_t* p, my_css_sheet_t* sheet,
                             size_t media_depth, uint32_t layer_id,
                             bool nested) {
  char name[MY_CSS_NAME_LEN];

  c_next(p); /* '@' */
  if (!c_ident(p, name, sizeof(name))) {
    css_fail(p, "expected @-rule name");
    return false;
  }
  if (my_str_eq(name, "charset")) {
    return css_parse_charset_atrule(p, nested, p->top_statements);
  }
  if (my_str_eq(name, "media")) {
    if (!nested) p->import_window_closed = true;
    return css_parse_media_atrule(p, sheet, media_depth, layer_id);
  }
  if (my_str_eq(name, "supports")) {
    if (!nested) p->import_window_closed = true;
    return css_parse_supports_atrule(p, sheet, media_depth, layer_id);
  }
  if (my_str_eq(name, "container")) {
    if (!nested) p->import_window_closed = true;
    return css_parse_container_atrule(p, sheet, media_depth, layer_id);
  }
  if (my_str_eq(name, "property")) {
    if (!nested) p->import_window_closed = true;
    return css_parse_property_atrule(p, sheet, nested);
  }
  if (my_str_eq(name, "layer")) {
    return css_parse_layer_atrule(p, sheet, media_depth, layer_id);
  }
  if (my_str_eq(name, "import")) {
    if (nested || p->import_window_closed) {
      return css_skip_or_reject_atrule_with_capability(
          p, (uint32_t)MY_CSS_FEATURE_IMPORTS);
    }
    return css_parse_import_atrule(p, sheet, media_depth, layer_id);
  }
  if (my_str_eq(name, "scope")) {
    if (!nested) p->import_window_closed = true;
    return css_parse_scope_atrule(p, sheet, media_depth, layer_id);
  }
  if (my_str_eq(name, "keyframes")) {
    if (!nested) p->import_window_closed = true;
    return css_parse_keyframes_atrule(p, sheet);
  }
  if (my_str_eq(name, "font-face")) {
    if (!nested) p->import_window_closed = true;
    return css_parse_font_face_atrule(p, sheet);
  }
  return css_skip_or_reject_atrule(p);
}

static bool css_parse_rules(css_p_t* p, my_css_sheet_t* sheet,
                            bool nested, size_t media_depth,
                            uint32_t layer_id) {
  for (;;) {
    my_css_rule_t* rule;

    c_ws(p);
    if (c_failed(p)) {
      return false;
    }
    if (c_peek(p) < 0) {
      if (nested) {
        css_fail(p, "unterminated @media");
        return false;
      }
      return true;
    }
    if (nested && c_peek(p) == '}') {
      c_next(p);
      return true;
    }
    if (c_peek(p) == '}') {
      css_fail(p, "unexpected '}'");
      return false;
    }
    if (c_peek(p) == '@') {
      if (!css_parse_atrule(p, sheet, media_depth, layer_id, nested)) {
        return false;
      }
      if (!nested) p->top_statements++;
      continue;
    }
    rule = css_rule(p, sheet, media_depth, layer_id);
    if (rule == NULL) {
      return false;
    }
    if (my_darray_push(sheet->rules, rule) != MY_RET_OK) {
      css_rule_destroy(p->allocator, rule);
      css_fail(p, "oom");
      return false;
    }
    if (!nested) {
      p->top_statements++;
      p->import_window_closed = true;
    }
    /* R629: flush the rule's nested `&` rules after it (source order). */
    if (p->nest_pending != NULL) {
      size_t ni, nn = my_darray_size(p->nest_pending);
      for (ni = 0u; ni < nn; ++ni) {
        my_css_rule_t* nr =
            (my_css_rule_t*)my_darray_get(p->nest_pending, ni);
        if (my_darray_push(sheet->rules, nr) != MY_RET_OK) {
          /* leave the unflushed tail for the teardown cleanup */
          while (ni < nn) {
            css_rule_destroy(p->allocator,
                             (my_css_rule_t*)my_darray_get(p->nest_pending,
                                                           ni));
            ni++;
          }
          my_darray_clear(p->nest_pending);
          css_fail(p, "oom");
          return false;
        }
      }
      my_darray_clear(p->nest_pending);
    }
  }
}

my_css_sheet_t* my_css_parse_with_options(
    const my_allocator_t* allocator, const char* css, size_t len,
    const my_css_parse_options_t* options, my_css_error_t* err) {
  css_p_t p;
  my_css_sheet_t* sheet;
  uint32_t flags = options != NULL ? options->flags : MY_CSS_PARSE_DEFAULT;
  if (err != NULL) {
    memset(err, 0, sizeof(*err));
  }
  if (css == NULL) {
    if (err != NULL) {
      err->code = MY_CSS_ERROR_INVALID_PARAMS;
      snprintf(err->msg, sizeof(err->msg), "%s", "invalid CSS input");
    }
    return NULL;
  }
  memset(&p, 0, sizeof(p));
  p.allocator = allocator;
  p.s = css;
  p.len = len;
  p.line = 1;
  p.col = 1;
  p.err = err;
  p.flags = flags;
  p.media = options != NULL ? options->media : NULL;
  p.container = options != NULL ? options->container : NULL;
  p.resolve_import = options != NULL ? options->resolve_import : NULL;
  p.import_context = options != NULL ? options->import_context : NULL;
  p.import_total_bytes = len;
  if ((flags & ~(uint32_t)MY_CSS_PARSE_STRICT_AT_RULES) != 0u) {
    css_fail(&p, "unknown CSS parse flags");
    return NULL;
  }
  if (len > MY_CSS_MAX_BYTES) {
    css_fail(&p, "CSS input exceeds resource budget");
    return NULL;
  }
  if (!css_media_capabilities_valid(p.media)) {
    css_fail(&p, "unsupported media capability");
    if (err != NULL) err->code = MY_CSS_ERROR_UNSUPPORTED_FEATURE;
    return NULL;
  }
  sheet = (my_css_sheet_t*)my_mem_calloc(allocator, 1,
                                         sizeof(my_css_sheet_t));
  if (sheet == NULL) {
    return NULL;
  }
  sheet->allocator = allocator;
  sheet->rules = my_darray_create(allocator, 0);
  sheet->property_defs = my_darray_create(allocator, 0);
  sheet->keyframes = my_darray_create(allocator, 0);
  sheet->font_faces = my_darray_create(allocator, 0);
  if (sheet->rules == NULL || sheet->property_defs == NULL ||
      sheet->keyframes == NULL || sheet->font_faces == NULL) {
    if (sheet->rules != NULL) {
      my_darray_destroy(sheet->rules);
    }
    if (sheet->property_defs != NULL) {
      my_darray_destroy(sheet->property_defs);
    }
    if (sheet->keyframes != NULL) {
      my_darray_destroy(sheet->keyframes);
    }
    if (sheet->font_faces != NULL) {
      my_darray_destroy(sheet->font_faces);
    }
    my_mem_free(allocator, sheet);
    return NULL;
  }
  if (css_parse_rules(&p, sheet, false, 0u, MY_CSS_UNLAYERED_ORDER)) {
    css_finalize_layer_order(&p, sheet);
    if (p.nest_pending != NULL) {
      my_darray_destroy(p.nest_pending);
    }
    return sheet;
  }
  /* R629: an error path may leave unflushed nested rules — destroy them. */
  if (p.nest_pending != NULL) {
    size_t ni, nn = my_darray_size(p.nest_pending);
    for (ni = 0u; ni < nn; ++ni) {
      css_rule_destroy(allocator,
                       (my_css_rule_t*)my_darray_get(p.nest_pending, ni));
    }
    my_darray_destroy(p.nest_pending);
  }
  my_css_sheet_destroy(sheet);
  return NULL;
}

my_css_sheet_t* my_css_parse_ex(const my_allocator_t* allocator,
                                const char* css, size_t len, uint32_t flags,
                                my_css_error_t* err) {
  my_css_parse_options_t options = {flags, NULL, NULL, NULL, NULL};
  return my_css_parse_with_options(allocator, css, len, &options, err);
}

my_css_sheet_t* my_css_parse(const my_allocator_t* allocator,
                             const char* css, size_t len,
                             my_css_error_t* err) {
  return my_css_parse_ex(allocator, css, len, MY_CSS_PARSE_DEFAULT, err);
}

my_css_sheet_t* my_css_parse_media_ex2(
    const my_allocator_t* allocator, const char* css, size_t len,
    uint32_t flags, const my_css_media_context_ex_t* media,
    my_css_error_t* err) {
  my_css_parse_options_t options = {flags, media, NULL, NULL, NULL};
  return my_css_parse_with_options(allocator, css, len, &options, err);
}

my_css_sheet_t* my_css_parse_media_ex(
    const my_allocator_t* allocator, const char* css, size_t len,
    uint32_t flags, const my_css_media_context_t* media,
    my_css_error_t* err) {
  my_css_media_context_ex_t extended;
  if (media == NULL) {
    return my_css_parse_media_ex2(allocator, css, len, flags, NULL, err);
  }
  extended.base = *media;
  extended.known = 0u;
  return my_css_parse_media_ex2(allocator, css, len, flags, &extended, err);
}

const my_css_capabilities_t* my_css_capabilities(void) {
  static const my_css_capabilities_t capabilities = {
      (uint32_t)(MY_CSS_FEATURE_RULES | MY_CSS_FEATURE_SELECTORS |
                 MY_CSS_FEATURE_TYPED_VALUES | MY_CSS_FEATURE_CASCADE |
                 MY_CSS_FEATURE_AT_RULES | MY_CSS_FEATURE_CONDITIONAL_MEDIA |
                 MY_CSS_FEATURE_SUPPORTS | MY_CSS_FEATURE_LAYERS |
                 MY_CSS_FEATURE_IMPORTS | MY_CSS_FEATURE_SCOPE |
                 MY_CSS_FEATURE_NESTING | MY_CSS_FEATURE_CONTAINER |
                 MY_CSS_FEATURE_KEYFRAMES | MY_CSS_FEATURE_FONT_FACE),
      (uint32_t)MY_CSS_PARSE_STRICT_AT_RULES, MY_CSS_MAX_BYTES,
      MY_CSS_MAX_ANCESTORS};
  return &capabilities;
}

void my_css_sheet_destroy(my_css_sheet_t* sheet) {
  size_t i, n;
  if (sheet == NULL) {
    return;
  }
  n = my_darray_size(sheet->rules);
  for (i = 0; i < n; i++) {
    css_rule_destroy(sheet->allocator,
                     (my_css_rule_t*)my_darray_get(sheet->rules, i));
  }
  my_darray_destroy(sheet->rules);
  n = my_darray_size(sheet->property_defs);
  for (i = 0; i < n; i++) {
    my_mem_free(sheet->allocator,
                (my_theme_property_def_t*)my_darray_get(sheet->property_defs,
                                                        i));
  }
  my_darray_destroy(sheet->property_defs);
  if (sheet->keyframes != NULL) {
    n = my_darray_size(sheet->keyframes);
    for (i = 0; i < n; i++) {
      css_keyframes_destroy(
          sheet->allocator,
          (my_css_keyframes_t*)my_darray_get(sheet->keyframes, i));
    }
    my_darray_destroy(sheet->keyframes);
  }
  if (sheet->font_faces != NULL) {
    n = my_darray_size(sheet->font_faces);
    for (i = 0; i < n; i++) {
      my_mem_free(sheet->allocator, my_darray_get(sheet->font_faces, i));
    }
    my_darray_destroy(sheet->font_faces);
  }
  my_mem_free(sheet->allocator, sheet);
}

size_t my_css_font_face_count(const my_css_sheet_t* sheet) {
  return sheet != NULL && sheet->font_faces != NULL
             ? my_darray_size(sheet->font_faces)
             : 0u;
}

const my_css_font_face_t* my_css_font_face_at(const my_css_sheet_t* sheet,
                                              size_t index) {
  if (index >= my_css_font_face_count(sheet)) return NULL;
  return (const my_css_font_face_t*)my_darray_get(sheet->font_faces, index);
}

bool my_css_font_family_list_parse(const char* value,
                                   my_css_font_family_list_t* out) {
  size_t length, at = 0u;
  if (out == NULL) return false;
  out->count = 0u;
  if (value == NULL) return false;
  length = strlen(value);
  for (;;) {
    size_t end = at;
    char quote = '\0';
    while (end < length) {
      char c = value[end];
      if (quote != '\0') {
        if (c == quote) quote = '\0';
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == ',') {
        break;
      }
      end++;
    }
    if (out->count >= MY_CSS_MAX_FONT_FAMILIES ||
        !css_font_family(value + at, end - at, out->names[out->count],
                         sizeof(out->names[out->count]))) {
      out->count = 0u;
      return false;
    }
    out->ptrs[out->count] = out->names[out->count];
    out->count++;
    if (end == length) return true;
    at = end + 1u;
  }
}

bool my_css_font_face_covers(const my_css_font_face_t* face,
                             uint32_t codepoint) {
  size_t i;
  if (face == NULL || codepoint > 0x10FFFFu) return false;
  if (face->range_count == 0u) return true;
  for (i = 0u; i < face->range_count; i++) {
    if (codepoint >= face->ranges[i][0] && codepoint <= face->ranges[i][1]) {
      return true;
    }
  }
  return false;
}

static bool css_font_family_eq(const char* a, const char* b) {
  for (; *a != '\0' && *b != '\0'; a++, b++) {
    char ca = *a, cb = *b;
    if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return *a == *b;
}

/* Lower rank is a better weight match for `desired` (CSS Fonts 4,
 * font-weight matching). Weights are 1..1000, so ranks stay below 4000. */
static uint32_t css_font_weight_rank(uint32_t desired, uint32_t weight,
                                     uint32_t weight_max) {
  if (desired >= weight && desired <= weight_max) return 0u;
  /* outside the range: measure from the nearer edge */
  if (desired > weight_max) weight = weight_max;
  if (desired >= 400u && desired <= 500u) {
    if (weight > desired && weight <= 500u) return weight - desired;
    if (weight < desired) return 1000u + (desired - weight);
    return 2000u + (weight - desired);
  }
  if (desired < 400u) {
    if (weight < desired) return desired - weight;
    return 1000u + (weight - desired);
  }
  if (weight > desired) return weight - desired;
  return 1000u + (desired - weight);
}

const my_css_font_face_t* my_css_font_face_match(const my_css_sheet_t* sheet,
                                                 const char* family,
                                                 uint32_t weight,
                                                 bool italic) {
  size_t i, n = my_css_font_face_count(sheet);
  bool style_present = false;
  const my_css_font_face_t* best = NULL;
  uint32_t best_rank = 0u;
  if (family == NULL) return NULL;
  for (i = 0u; i < n; i++) {
    const my_css_font_face_t* face = my_css_font_face_at(sheet, i);
    if (face->italic == italic && css_font_family_eq(face->family, family)) {
      style_present = true;
      break;
    }
  }
  for (i = 0u; i < n; i++) {
    const my_css_font_face_t* face = my_css_font_face_at(sheet, i);
    uint32_t rank;
    if (!css_font_family_eq(face->family, family)) continue;
    if (style_present && face->italic != italic) continue;
    rank = css_font_weight_rank(weight, face->weight, face->weight_max);
    if (best == NULL || rank <= best_rank) {
      best = face;
      best_rank = rank;
    }
  }
  return best;
}

size_t my_css_rule_count(const my_css_sheet_t* sheet) {
  return sheet != NULL ? my_darray_size(sheet->rules) : 0;
}

size_t my_css_property_def_count(const my_css_sheet_t* sheet) {
  return sheet != NULL ? my_darray_size(sheet->property_defs) : 0u;
}

/* R685: parse one full color value (UINT32) out of text. */
static bool css_interpolate_color(const char* text, uint32_t* out_value) {
  css_p_t probe;
  my_value_t v;
  bool ok;
  my_value_init(&v, NULL);
  memset(&probe, 0, sizeof(probe));
  probe.s = text;
  probe.len = strlen(text);
  probe.line = 1;
  probe.col = 1;
  c_ws(&probe);
  ok = css_value(&probe, &v);
  if (ok) {
    c_ws(&probe);
    ok = c_peek(&probe) < 0;
  }
  if (ok) {
    ok = my_value_type(&v) == MY_VALUE_UINT32;
    if (ok) {
      *out_value = my_value_get_uint32(&v);
    }
  }
  my_value_reset(&v);
  return ok;
}

/* R685: parse a numeric prefix plus its trailing unit spelling (the
 * remainder after the number, trimmed — "" / "px"). Returns false
 * when no number leads the text. */
static bool css_interpolate_number(const char* text, double* out_value,
                                   const char** out_suffix) {
  css_p_t probe;
  double number;
  bool integral;
  const char* s = text;
  size_t length = strlen(text);
  size_t end;
  memset(&probe, 0, sizeof(probe));
  probe.s = text;
  probe.len = length;
  probe.line = 1;
  probe.col = 1;
  c_ws(&probe);
  if (!css_number(&probe, &number, &integral)) {
    return false;
  }
  *out_value = number;
  end = (size_t)(probe.s + probe.pos - s);
  while (end < length &&
         (s[end] == ' ' || s[end] == '\t' || s[end] == '\r' ||
          s[end] == '\n')) {
    end++;
  }
  *out_suffix = s + end;
  return true;
}

/* R685: format an interpolation result — integral values print
 * without a decimal point. */
static void css_interpolate_format(char* out, size_t cap, double value,
                                   const char* suffix) {
  if (value == (double)(long long)value) {
    snprintf(out, cap, "%lld%s", (long long)value, suffix);
  } else {
    snprintf(out, cap, "%.12g%s", value, suffix);
    my_str_c_decimal(out);
  }
}

/* R690: iterate a list text — separator ' ' collapses whitespace
 * runs, other separators split on the single character. Each item is
 * trimmed; empty items never surface. */
static size_t css_list_iter(const char* text, char separator,
                            size_t index, const char** out_start,
                            size_t* out_len) {
  size_t len = strlen(text);
  size_t i = 0u;
  size_t count = 0u;
  while (i < len) {
    size_t start, end;
    if (separator == ' ') {
      while (i < len && css_container_ws(text[i])) {
        i++;
      }
      if (i >= len) {
        break;
      }
      start = i;
      while (i < len && !css_container_ws(text[i])) {
        i++;
      }
    } else {
      while (i < len && (text[i] == separator || css_container_ws(text[i]))) {
        i++;
      }
      if (i >= len) {
        break;
      }
      start = i;
      while (i < len && text[i] != separator && !css_container_ws(text[i])) {
        i++;
      }
    }
    end = i;
    while (end > start && css_container_ws(text[end - 1u])) {
      end--;
    }
    if (end == start) {
      continue;
    }
    if (out_start != NULL && count == index) {
      *out_start = text + start;
      *out_len = end - start;
      return count + 1u;
    }
    count++;
  }
  if (out_start != NULL) {
    return 0u; /* index out of range */
  }
  return count;
}

size_t my_css_list_count(const char* text, char separator) {
  if (text == NULL) {
    return 0u;
  }
  return css_list_iter(text, separator, 0u, NULL, NULL);
}

bool my_css_list_at(const char* text, char separator, size_t index,
                    char* out, size_t cap) {
  const char* start = NULL;
  size_t length = 0u;
  if (text == NULL || out == NULL || cap == 0u) {
    return false;
  }
  if (css_list_iter(text, separator, index, &start, &length) == 0u) {
    return false;
  }
  if (length >= cap) {
    return false;
  }
  memcpy(out, start, length);
  out[length] = '\0';
  return true;
}

/* R692: the shared interpolation core — `premultiplied` selects the
 * color domain (the CSS default blends premultiplied; the straight
 * variant keeps raw channels). */
static bool css_property_interpolate_impl(const char* syntax,
                                          const char* from,
                                          const char* to, double t,
                                          char* out, size_t cap,
                                          bool premultiplied);

bool my_css_property_interpolate_straight(const char* syntax,
                                          const char* from,
                                          const char* to, double t,
                                          char* out, size_t cap) {
  return css_property_interpolate_impl(syntax, from, to, t, out, cap,
                                        false);
}

bool my_css_property_interpolate(const char* syntax, const char* from,
                                 const char* to, double t, char* out,
                                 size_t cap) {
  return css_property_interpolate_impl(syntax, from, to, t, out, cap,
                                        true);
}

static bool css_property_interpolate_impl(const char* syntax,
                                          const char* from,
                                          const char* to, double t,
                                          char* out, size_t cap,
                                          bool premultiplied) {
  const char* from_text = from;
  const char* to_text = to;
  size_t from_len, to_len;
  if (syntax == NULL || from == NULL || to == NULL || out == NULL ||
      cap == 0u) {
    return false;
  }
  if (!(t >= 0.0)) {
    t = 0.0; /* NaN and negatives clamp to the start */
  }
  if (t > 1.0) {
    t = 1.0;
  }
  from_len = strlen(from);
  to_len = strlen(to);
  while (from_len > 0u && css_container_ws(*from_text)) {
    from_text++;
    from_len--;
  }
  while (to_len > 0u && css_container_ws(*to_text)) {
    to_text++;
    to_len--;
  }
  (void)from_len;
  (void)to_len;

  if (my_str_eq(syntax, "<color>")) {
    uint32_t a, b;
    uint32_t channels[4];
    int i;
    if (!css_interpolate_color(from_text, &a) ||
        !css_interpolate_color(to_text, &b)) {
      return false;
    }
    if (premultiplied) {
      /* R692: blend in the premultiplied domain (the CSS default) —
       * RGB channels weight by their alpha, and the result divides
       * back by the blended alpha. */
      double af = (double)((a >> 0u) & 0xFFu);
      double at = (double)((b >> 0u) & 0xFFu);
      double alpha = af + (at - af) * t;
      for (i = 0; i < 3; i++) {
        double cf = (double)((a >> (24u - 8u * (uint32_t)i)) & 0xFFu);
        double cb2 = (double)((b >> (24u - 8u * (uint32_t)i)) & 0xFFu);
        double pf = cf * af / 255.0;
        double pt = cb2 * at / 255.0;
        double blended = pf + (pt - pf) * t;
        double channel =
            alpha > 0.0 ? blended * 255.0 / alpha : 0.0;
        long long rounded = (long long)(channel + 0.5 + 1e-9);
        if (rounded < 0) {
          rounded = 0;
        }
        if (rounded > 255) {
          rounded = 255;
        }
        channels[i] = (uint32_t)rounded;
      }
      {
        long long rounded = (long long)(alpha + 0.5 + 1e-9);
        if (rounded < 0) {
          rounded = 0;
        }
        if (rounded > 255) {
          rounded = 255;
        }
        channels[3] = (uint32_t)rounded;
      }
      snprintf(out, cap, "#%02x%02x%02x%02x", channels[0], channels[1],
               channels[2], channels[3]);
      return true;
    }
    for (i = 0; i < 4; i++) {
      uint32_t ca = (a >> (24u - 8u * (uint32_t)i)) & 0xFFu;
      uint32_t cb = (b >> (24u - 8u * (uint32_t)i)) & 0xFFu;
      double channel = (double)ca + ((double)cb - (double)ca) * t;
      /* half-up with a nudge: the bezier curve's floating-point drift
       * must not flip an exact .5 boundary. */
      long long rounded = (long long)(channel + 0.5 + 1e-9);
      if (rounded < 0) {
        rounded = 0;
      }
      if (rounded > 255) {
        rounded = 255;
      }
      channels[i] = (uint32_t)rounded;
    }
    snprintf(out, cap, "#%02x%02x%02x%02x", channels[0], channels[1],
             channels[2], channels[3]);
    return true;
  }
  if (my_str_eq(syntax, "<number>") || my_str_eq(syntax, "<length>")) {
    double fa, fb;
    const char* fs;
    const char* bs;
    bool from_ok = css_interpolate_number(from_text, &fa, &fs);
    bool to_ok = css_interpolate_number(to_text, &fb, &bs);
    size_t fs_len, bs_len;
    if (!from_ok || !to_ok) {
      return false;
    }
    fs_len = strlen(fs);
    bs_len = strlen(bs);
    while (fs_len > 0u && css_container_ws(fs[fs_len - 1u])) {
      fs_len--;
    }
    while (bs_len > 0u && css_container_ws(bs[bs_len - 1u])) {
      bs_len--;
    }
    if ((my_str_eq(syntax, "<number>") && (fs_len != 0u || bs_len != 0u))) {
      return false; /* numbers carry no unit */
    }
    {
      char suffix[16];
      size_t copy = bs_len < sizeof(suffix) - 1u ? bs_len : sizeof(suffix) - 1u;
      memcpy(suffix, bs, copy);
      suffix[copy] = '\0';
      css_interpolate_format(out, cap, fa + (fb - fa) * t, suffix);
    }
    return true;
  }
  if (my_str_eq(syntax, "<percentage>")) {
    double fa, fb;
    const char* fs;
    const char* bs;
    if (!css_interpolate_number(from_text, &fa, &fs) ||
        !css_interpolate_number(to_text, &fb, &bs)) {
      return false;
    }
    if (fs[0] != '%' || fs[1] != '\0' || bs[0] != '%' || bs[1] != '\0') {
      return false; /* both sides must be plain percentages */
    }
    css_interpolate_format(out, cap, fa + (fb - fa) * t, "%");
    return true;
  }
  /* discrete primitives: integer/string, ident syntaxes (lone or
   * multi-choice), unknown strings — from until t >= 1, then to. */
  if (t >= 1.0) {
    snprintf(out, cap, "%s", to_text);
  } else {
    snprintf(out, cap, "%s", from_text);
  }
  return true;
}

const my_theme_property_def_t* my_css_property_def(
    const my_css_sheet_t* sheet, size_t index) {
  if (sheet == NULL || index >= my_darray_size(sheet->property_defs)) {
    return NULL;
  }
  return (const my_theme_property_def_t*)my_darray_get(sheet->property_defs,
                                                       index);
}

const my_css_rule_t* my_css_rule(const my_css_sheet_t* sheet, size_t index) {
  if (sheet == NULL || index >= my_darray_size(sheet->rules)) {
    return NULL;
  }
  return (const my_css_rule_t*)my_darray_get(sheet->rules, index);
}

size_t my_css_selector_count(const my_css_rule_t* rule) {
  return rule != NULL ? my_darray_size(rule->selectors) : 0;
}

const my_css_selector_t* my_css_selector(const my_css_rule_t* rule,
                                         size_t index) {
  if (rule == NULL || index >= my_darray_size(rule->selectors)) {
    return NULL;
  }
  return (const my_css_selector_t*)my_darray_get(rule->selectors, index);
}

size_t my_css_decl_count(const my_css_rule_t* rule) {
  return rule != NULL ? my_darray_size(rule->decls) : 0;
}

const my_css_decl_t* my_css_decl(const my_css_rule_t* rule, size_t index) {
  if (rule == NULL || index >= my_darray_size(rule->decls)) {
    return NULL;
  }
  return (const my_css_decl_t*)my_darray_get(rule->decls, index);
}

/* ---------------- theme bridge ---------------- */

static bool css_bounded_cstr_len(const char* css, size_t* length) {
  size_t i;
  for (i = 0; i < MY_CSS_MAX_BYTES; i++) {
    if (css[i] == '\0') {
      *length = i;
      return true;
    }
  }
  return false;
}

/* R671: register one @property definition into a theme (last wins). */
static my_ret_t css_theme_register_property_def(
    my_theme_t* theme, const my_theme_property_def_t* def) {
  size_t i, n = my_darray_size(theme->property_defs);
  for (i = 0u; i < n; i++) {
    my_theme_property_def_t* existing =
        (my_theme_property_def_t*)my_darray_get(theme->property_defs, i);
    if (my_str_eq(existing->name, def->name)) {
      memcpy(existing, def, sizeof(*existing));
      return MY_RET_OK;
    }
  }
  {
    my_theme_property_def_t* copy = (my_theme_property_def_t*)my_mem_alloc(
        theme->allocator, sizeof(*copy));
    if (copy == NULL) {
      return MY_RET_OOM;
    }
    memcpy(copy, def, sizeof(*copy));
    return my_darray_push(theme->property_defs, copy);
  }
}

static my_css_rule_t* css_rule_clone_decls(const my_allocator_t* allocator,
                                           const my_css_rule_t* source) {
  size_t i, n = my_darray_size(source->decls);
  my_css_rule_t* copy = css_rule_new(allocator, source->layer_order);
  if (copy == NULL) return NULL;
  for (i = 0u; i < n; i++) {
    const my_css_decl_t* d =
        (const my_css_decl_t*)my_darray_get(source->decls, i);
    my_css_decl_t* c =
        (my_css_decl_t*)my_mem_calloc(allocator, 1, sizeof(*c));
    if (c == NULL) {
      css_rule_destroy(allocator, copy);
      return NULL;
    }
    memcpy(c->key, d->key, sizeof(c->key));
    c->important = d->important;
    my_value_init(&c->value, allocator);
    if (my_value_copy(&c->value, &d->value) != MY_RET_OK ||
        my_darray_push(copy->decls, c) != MY_RET_OK) {
      my_value_reset(&c->value);
      my_mem_free(allocator, c);
      css_rule_destroy(allocator, copy);
      return NULL;
    }
  }
  return copy;
}

static my_css_keyframes_t* css_keyframes_clone(
    const my_allocator_t* allocator, const my_css_keyframes_t* source) {
  size_t i;
  my_css_keyframes_t* copy =
      (my_css_keyframes_t*)my_mem_calloc(allocator, 1, sizeof(*copy));
  if (copy == NULL) return NULL;
  memcpy(copy->name, source->name, sizeof(copy->name));
  for (i = 0u; i < source->stop_count; i++) {
    size_t j;
    copy->stops[i].offset = source->stops[i].offset;
    copy->stops[i].body = NULL;
    for (j = 0u; j < i; j++) {
      if (source->stops[j].body == source->stops[i].body) {
        copy->stops[i].body = copy->stops[j].body;
        break;
      }
    }
    if (copy->stops[i].body == NULL) {
      copy->stops[i].body =
          css_rule_clone_decls(allocator, source->stops[i].body);
      if (copy->stops[i].body == NULL) {
        copy->stop_count = i;
        css_keyframes_destroy(allocator, copy);
        return NULL;
      }
    }
    copy->stop_count = i + 1u;
  }
  return copy;
}

static my_css_sheet_t* css_sheet_new_empty(const my_allocator_t* allocator) {
  my_css_sheet_t* sheet =
      (my_css_sheet_t*)my_mem_calloc(allocator, 1, sizeof(*sheet));
  if (sheet == NULL) return NULL;
  sheet->allocator = allocator;
  sheet->rules = my_darray_create(allocator, 0);
  sheet->property_defs = my_darray_create(allocator, 0);
  sheet->keyframes = my_darray_create(allocator, 0);
  sheet->font_faces = my_darray_create(allocator, 0);
  if (sheet->rules == NULL || sheet->property_defs == NULL ||
      sheet->keyframes == NULL || sheet->font_faces == NULL) {
    my_css_sheet_destroy(sheet);
    return NULL;
  }
  return sheet;
}

/* Adds every keyframes rule of `source` to `target`, replacing same names
 * in place. All-or-nothing: on failure `target` is unchanged. */
static my_ret_t css_keyframes_merge(my_css_sheet_t* target,
                                    const my_css_sheet_t* source) {
  size_t i, n = my_css_keyframes_count(source);
  size_t added = 0u;
  my_css_keyframes_t* copies[MY_CSS_MAX_KEYFRAMES];
  if (n > MY_CSS_MAX_KEYFRAMES) return MY_RET_FAIL;
  for (i = 0u; i < n; i++) {
    copies[i] = css_keyframes_clone(target->allocator,
                                    my_css_keyframes_at(source, i));
    if (copies[i] == NULL) {
      while (i > 0u) css_keyframes_destroy(target->allocator, copies[--i]);
      return MY_RET_OOM;
    }
    if (my_css_keyframes_find(target, copies[i]->name) == NULL) added++;
  }
  if (my_css_keyframes_count(target) + added > MY_CSS_MAX_KEYFRAMES) {
    for (i = 0u; i < n; i++) css_keyframes_destroy(target->allocator, copies[i]);
    return MY_RET_FAIL;
  }
  for (i = 0u; i < n; i++) {
    size_t j, m = my_darray_size(target->keyframes);
    bool replaced = false;
    for (j = 0u; j < m; j++) {
      my_css_keyframes_t* old =
          (my_css_keyframes_t*)my_darray_get(target->keyframes, j);
      if (my_str_eq(old->name, copies[i]->name)) {
        my_css_keyframes_t tmp = *old;
        *old = *copies[i];
        *copies[i] = tmp;
        css_keyframes_destroy(target->allocator, copies[i]);
        replaced = true;
        break;
      }
    }
    if (!replaced && my_darray_push(target->keyframes, copies[i]) != MY_RET_OK) {
      /* capacity was checked; a push failure here is OOM mid-commit */
      size_t k;
      css_keyframes_destroy(target->allocator, copies[i]);
      for (k = i + 1u; k < n; k++) {
        css_keyframes_destroy(target->allocator, copies[k]);
      }
      return MY_RET_OOM;
    }
  }
  return MY_RET_OK;
}

my_css_sheet_t* my_css_keyframes_sheet_clone(const my_allocator_t* allocator,
                                             const my_css_sheet_t* source) {
  my_css_sheet_t* sheet;
  if (source == NULL) return NULL;
  sheet = css_sheet_new_empty(allocator);
  if (sheet == NULL) return NULL;
  if (css_keyframes_merge(sheet, source) != MY_RET_OK) {
    my_css_sheet_destroy(sheet);
    return NULL;
  }
  return sheet;
}

const my_css_keyframes_t* my_theme_keyframes_find(const my_theme_t* theme,
                                                  const char* name) {
  return theme != NULL ? my_css_keyframes_find(theme->keyframe_sheet, name)
                       : NULL;
}

static my_ret_t my_theme_load_css_internal(
    my_theme_t* theme, const char* css,
    const my_css_parse_options_t* options) {
  my_css_sheet_t* sheet;
  my_theme_t* candidate;
  my_darray_t* old_entries;
  my_theme_t* target;
  size_t ri, si, di, layer_pass;
  my_ret_t ret = MY_RET_OK;
  size_t css_len;
  if (theme == NULL || css == NULL) {
    return MY_RET_INVALID_PARAMS;
  }
  if (!css_bounded_cstr_len(css, &css_len)) {
    return MY_RET_FAIL;
  }
  sheet = my_css_parse_with_options(theme->allocator, css, css_len, options,
                                    NULL);
  if (sheet == NULL) {
    return MY_RET_FAIL;
  }
  candidate = my_theme_clone(theme);
  if (candidate == NULL) {
    my_css_sheet_destroy(sheet);
    return MY_RET_OOM;
  }
  target = candidate;
  /* R654: declaration tiers are applied in three phases — layered normal
   * (rank order), unlayered normal, then ALL important declarations in one
   * final flat pass. Same-entry conflicts resolve by overwrite order (the
   * theme's documented later-wins rule), so the important pass must come
   * last; cross-entry conflicts still compare the boosted specificity. */
  for (layer_pass = 0u; layer_pass <= MY_CSS_MAX_LAYERS + 1u; ++layer_pass) {
    bool important_pass = layer_pass == MY_CSS_MAX_LAYERS + 1u;
    uint32_t wanted_layer = layer_pass == MY_CSS_MAX_LAYERS
                                ? MY_CSS_UNLAYERED_ORDER
                                : (uint32_t)layer_pass;
    for (ri = 0; ri < my_css_rule_count(sheet); ri++) {
      const my_css_rule_t* rule = my_css_rule(sheet, ri);
      if (!important_pass && rule->layer_order != wanted_layer) continue;
    for (si = 0; si < my_css_selector_count(rule); si++) {
      const my_css_selector_t* sel = my_css_selector(rule, si);
      my_theme_ancestor_t ancestors[MY_THEME_MAX_ANCESTORS];
      my_theme_scope_limit_t scope_limits[MY_THEME_MAX_SCOPE_LIMITS];
      size_t scope_limit_root_indices[MY_THEME_MAX_SCOPE_LIMITS];
      int32_t specificity = rule->layer_order == MY_CSS_UNLAYERED_ORDER
                                ? 0
                                : -((int32_t)(MY_CSS_MAX_LAYERS -
                                              rule->layer_order) *
                                    MY_CSS_LAYER_SPECIFICITY_STRIDE);
      const char* p;
      size_t ai;
      memset(ancestors, 0, sizeof(ancestors));
      memset(scope_limits, 0, sizeof(scope_limits));
      memset(scope_limit_root_indices, 0, sizeof(scope_limit_root_indices));
      for (ai = 0; ai < sel->ancestor_count; ai++) {
        snprintf(ancestors[ai].widget_type, sizeof(ancestors[ai].widget_type),
                 "%s", sel->ancestors[ai].widget_type);
        snprintf(ancestors[ai].name, sizeof(ancestors[ai].name), "%s",
                 sel->ancestors[ai].id);
        snprintf(ancestors[ai].style_class,
                 sizeof(ancestors[ai].style_class), "%s",
                 sel->ancestors[ai].style_class);
      }
      for (ai = 0u; ai < sel->scope_limit_count; ++ai) {
        size_t li;
        if (ai >= MY_THEME_MAX_SCOPE_LIMITS ||
            sel->scope_limits[ai].ancestor_count > MY_THEME_MAX_ANCESTORS ||
            (sel->scope_limit_root_index[ai] != MY_CSS_SCOPE_ROOT_IMPLICIT &&
             sel->scope_limit_root_index[ai] >= sel->ancestor_count)) {
          ret = MY_RET_INVALID_PARAMS;
          break;
        }
        snprintf(scope_limits[ai].subject.widget_type,
                 sizeof(scope_limits[ai].subject.widget_type), "%s",
                 sel->scope_limits[ai].widget_type);
        snprintf(scope_limits[ai].subject.name,
                 sizeof(scope_limits[ai].subject.name), "%s",
                 sel->scope_limits[ai].id);
        snprintf(scope_limits[ai].subject.style_class,
                 sizeof(scope_limits[ai].subject.style_class), "%s",
                 sel->scope_limits[ai].style_class);
        scope_limits[ai].ancestor_count = sel->scope_limits[ai].ancestor_count;
        for (li = 0u; li < sel->scope_limits[ai].ancestor_count; ++li) {
          snprintf(scope_limits[ai].ancestors[li].widget_type,
                   sizeof(scope_limits[ai].ancestors[li].widget_type), "%s",
                   sel->scope_limits[ai].ancestors[li].widget_type);
          snprintf(scope_limits[ai].ancestors[li].name,
                   sizeof(scope_limits[ai].ancestors[li].name), "%s",
                   sel->scope_limits[ai].ancestors[li].id);
          snprintf(scope_limits[ai].ancestors[li].style_class,
                   sizeof(scope_limits[ai].ancestors[li].style_class), "%s",
                   sel->scope_limits[ai].ancestors[li].style_class);
          scope_limits[ai].ancestor_direct_path[li] =
              sel->scope_limits[ai].ancestor_direct_path[li];
        }
        scope_limit_root_indices[ai] = sel->scope_limit_root_index[ai];
      }
      if (ret != MY_RET_OK) break;
      if (sel->id[0] != '\0') {
        specificity += 10000;
      }
      for (p = sel->style_class; *p != '\0'; p++) {
        if (*p != ' ' && (p == sel->style_class || p[-1] == ' ')) {
          specificity += 100;
        }
      }
      if (sel->widget_type[0] != '\0') {
        specificity += 1;
      }
      if (sel->ancestor_count > 0u) {
        for (ai = 0; ai < sel->ancestor_count; ai++) {
          if (sel->ancestors[ai].id[0] != '\0') {
            specificity += 10000;
          }
          for (p = sel->ancestors[ai].style_class; *p != '\0'; p++) {
            if (*p != ' ' && (p == sel->ancestors[ai].style_class ||
                              p[-1] == ' ')) {
              specificity += 100;
            }
          }
          if (sel->ancestors[ai].widget_type[0] != '\0') {
            specificity += 1;
          }
        }
      } else if (sel->ancestor_type[0] != '\0') {
        specificity += 1;
        for (p = sel->ancestor_type; *p != '\0'; p++) {
          if (*p == '.') {
            specificity += 100;
          }
        }
      }
      for (di = 0; di < my_css_decl_count(rule); di++) {
        const my_css_decl_t* d = my_css_decl(rule, di);
        const int32_t decl_specificity =
            specificity + (d->important ? MY_CSS_IMPORTANT_SPECIFICITY : 0);
        if (important_pass != d->important) continue;
        if (sel->state >= 0) {
          ret = my_theme_set_ex8(
              target, sel->widget_type, sel->id, sel->style_class,
              ancestors, sel->ancestor_count, sel->ancestor_direct_path,
              scope_limits, sel->scope_limit_count,
              scope_limit_root_indices, (my_widget_state_t)sel->state,
              d->key, &d->value, decl_specificity + 100,
              rule->container_query, rule->container_name,
              rule->container_query2, rule->container_name2);
        } else {
          /* no pseudo: write ONLY the normal slot — the state->normal
           * fallback covers the rest, so pseudo rules (more specific)
           * always win regardless of source order (CSS specificity) */
          ret = my_theme_set_ex8(
              target, sel->widget_type, sel->id, sel->style_class,
              ancestors, sel->ancestor_count, sel->ancestor_direct_path,
              scope_limits, sel->scope_limit_count,
              scope_limit_root_indices, MY_STATE_NORMAL, d->key, &d->value,
              decl_specificity, rule->container_query, rule->container_name,
              rule->container_query2, rule->container_name2);
        }
        if (ret != MY_RET_OK) {
          break;
        }
      }
      if (ret != MY_RET_OK) {
        break;
      }
    }
      if (ret != MY_RET_OK) {
        break;
      }
    }
    if (ret != MY_RET_OK) break;
  }
  if (ret == MY_RET_OK && !candidate->has_motion) {
    size_t r, dn;
    for (r = 0u; r < my_darray_size(sheet->rules) && !candidate->has_motion;
         r++) {
      const my_css_rule_t* rule =
          (const my_css_rule_t*)my_darray_get(sheet->rules, r);
      dn = my_darray_size(rule->decls);
      for (di = 0u; di < dn; di++) {
        const my_css_decl_t* d =
            (const my_css_decl_t*)my_darray_get(rule->decls, di);
        if (my_str_eq(d->key, MY_STYLE_ANIMATION) ||
            my_str_eq(d->key, MY_STYLE_TRANSITION)) {
          candidate->has_motion = true;
          break;
        }
      }
    }
  }
  if (ret == MY_RET_OK && my_css_keyframes_count(sheet) > 0u) {
    if (candidate->keyframe_sheet == NULL) {
      candidate->keyframe_sheet = css_sheet_new_empty(candidate->allocator);
    }
    ret = candidate->keyframe_sheet == NULL
              ? MY_RET_OOM
              : css_keyframes_merge(candidate->keyframe_sheet, sheet);
  }
  if (ret == MY_RET_OK) {
    for (di = 0u; di < my_darray_size(sheet->property_defs); di++) {
      ret = css_theme_register_property_def(
          candidate, (const my_theme_property_def_t*)my_darray_get(
                         sheet->property_defs, di));
      if (ret != MY_RET_OK) {
        break;
      }
    }
  }
  my_css_sheet_destroy(sheet);
  if (ret != MY_RET_OK) {
    my_theme_destroy(candidate);
    return ret;
  }
  old_entries = theme->entries;
  theme->entries = candidate->entries;
  candidate->entries = old_entries;
  {
    my_darray_t* old_defs = theme->property_defs;
    struct my_css_sheet_t* old_keyframes = theme->keyframe_sheet;
    theme->property_defs = candidate->property_defs;
    candidate->property_defs = old_defs;
    theme->keyframe_sheet = candidate->keyframe_sheet;
    candidate->keyframe_sheet = old_keyframes;
    theme->has_motion = candidate->has_motion;
  }
  my_theme_destroy(candidate);
  return ret;
}

my_ret_t my_theme_load_css(my_theme_t* theme, const char* css) {
  return my_theme_load_css_with_options(theme, css, NULL);
}

/* R671: the theme's @property registry (linear scan — the registry is
 * tiny by design). */
static const my_theme_property_def_t* css_theme_property_def(
    const my_theme_t* theme, const char* name) {
  size_t i, n;
  if (theme == NULL) {
    return NULL;
  }
  n = my_darray_size(theme->property_defs);
  for (i = 0u; i < n; i++) {
    const my_theme_property_def_t* def =
        (const my_theme_property_def_t*)my_darray_get(theme->property_defs,
                                                      i);
    if (my_str_eq(def->name, name)) {
      return def;
    }
  }
  return NULL;
}

/* Interpolation syntax for a key: its @property registration, else the
 * built-in key's domain; NULL when the key does not interpolate. */
static const char* css_theme_interpolation_syntax(const my_theme_t* theme,
                                                  const char* key) {
  const my_theme_property_def_t* def = css_theme_property_def(theme, key);
  return def != NULL ? def->syntax : css_builtin_key_syntax(key);
}

/* R666: var() lookup-time substitution. A custom property's value is the
 * element's own cascade first, then DOM inheritance (nearest ancestor
 * wins); only raw string values participate (R665 stores them as such).
 * R671: a registered inherits:false property stays local. */
static const my_value_t* css_var_custom_value(const my_theme_t* theme,
                                              const my_widget_t* widget,
                                              my_widget_state_t state,
                                              const char* name) {
  const my_widget_t* w = widget;
  const my_theme_property_def_t* def = css_theme_property_def(theme, name);
  while (w != NULL) {
    const my_value_t* v = my_theme_get_for_widget(theme, w, state, name);
    if (v != NULL) {
      return my_value_type(v) == MY_VALUE_STR ? v : NULL;
    }
    if (def != NULL && !def->inherits) {
      break;
    }
    w = w->parent;
  }
  return NULL;
}

#define CSS_VAR_MAX_DEPTH 8u
#define CSS_VAR_MAX_VISITING 16u
#define CSS_VAR_MAX_SUBST_BYTES 1024u

static bool css_var_emit(char* out, size_t cap, size_t* out_len, char c) {
  if (*out_len + 1u >= cap) {
    return false;
  }
  out[(*out_len)++] = c;
  return true;
}

/* Textually substitute var() references in text[0..length) into out.
 * visiting[] holds the custom-property names currently being expanded
 * (cycle detection: a re-entrant name is invalid → its fallback applies,
 * or the whole substitution fails). */
static bool css_var_substitute(const my_theme_t* theme,
                               const my_widget_t* widget,
                               my_widget_state_t state, const char* text,
                               size_t length, char* out, size_t cap,
                               size_t* out_len,
                               char visiting[][MY_STYLE_KEY_LEN],
                               unsigned visiting_count, unsigned depth) {
  size_t i = 0u;
  char quote = '\0';
  while (i < length) {
    char c = text[i];
    if (quote != '\0') {
      if (!css_var_emit(out, cap, out_len, c)) {
        return false;
      }
      if (c == '\\' && i + 1u < length) {
        i++;
        if (!css_var_emit(out, cap, out_len, text[i])) {
          return false;
        }
      } else if (c == quote) {
        quote = '\0';
      }
      i++;
      continue;
    }
    if (c == '\'' || c == '"') {
      quote = c;
      if (!css_var_emit(out, cap, out_len, c)) {
        return false;
      }
      i++;
      continue;
    }
    if (c == 'v' && (i == 0u || !c_ident_char((unsigned char)text[i - 1u])) &&
        i + 3u < length && text[i + 1u] == 'a' && text[i + 2u] == 'r' &&
        text[i + 3u] == '(') {
      size_t j = i + 4u;
      char name[MY_STYLE_KEY_LEN];
      size_t name_len = 0u;
      const char* fallback = NULL;
      size_t fallback_len = 0u;
      unsigned parens;
      bool cyclic = false;
      bool resolved = false;
      unsigned vi;
      while (j < length &&
             (text[j] == ' ' || text[j] == '\t' || text[j] == '\r' ||
              text[j] == '\n')) {
        j++;
      }
      if (j + 1u >= length || text[j] != '-' || text[j + 1u] != '-') {
        return false; /* malformed var(): a custom property name is due */
      }
      while (j < length && c_ident_char((unsigned char)text[j])) {
        if (name_len + 1u >= sizeof(name)) {
          return false;
        }
        name[name_len++] = text[j++];
      }
      name[name_len] = '\0';
      while (j < length &&
             (text[j] == ' ' || text[j] == '\t' || text[j] == '\r' ||
              text[j] == '\n')) {
        j++;
      }
      if (j < length && text[j] == ',') {
        size_t fb_start;
        size_t fb_end;
        char fb_quote = '\0';
        j++;
        while (j < length &&
               (text[j] == ' ' || text[j] == '\t' || text[j] == '\r' ||
                text[j] == '\n')) {
          j++;
        }
        fb_start = j;
        parens = 1u;
        while (j < length) {
          char fc = text[j];
          if (fb_quote != '\0') {
            if (fc == '\\' && j + 1u < length) {
              j += 2u;
              continue;
            }
            if (fc == fb_quote) {
              fb_quote = '\0';
            }
          } else if (fc == '\'' || fc == '"') {
            fb_quote = fc;
          } else if (fc == '(') {
            parens++;
          } else if (fc == ')') {
            parens--;
            if (parens == 0u) {
              break;
            }
          }
          j++;
        }
        if (parens != 0u) {
          return false; /* unbalanced fallback */
        }
        fb_end = j;
        while (fb_end > fb_start &&
               (text[fb_end - 1u] == ' ' || text[fb_end - 1u] == '\t' ||
                text[fb_end - 1u] == '\r' || text[fb_end - 1u] == '\n')) {
          fb_end--;
        }
        fallback = text + fb_start;
        fallback_len = fb_end - fb_start;
      } else if (j >= length || text[j] != ')') {
        return false; /* malformed var(): ',' or ')' is due */
      }
      if (j >= length) {
        return false;
      }
      i = j + 1u; /* past ')' */
      if (depth >= CSS_VAR_MAX_DEPTH) {
        return false;
      }
      for (vi = 0u; vi < visiting_count; vi++) {
        if (my_str_eq(visiting[vi], name)) {
          cyclic = true;
          break;
        }
      }
      if (!cyclic && visiting_count < CSS_VAR_MAX_VISITING) {
        const my_value_t* cv =
            css_var_custom_value(theme, widget, state, name);
        if (cv != NULL) {
          const char* cv_text = my_value_get_str(cv);
          const my_theme_property_def_t* def =
              css_theme_property_def(theme, name);
          /* R672: a registered property whose value fails its syntax is
           * guaranteed-invalid — the initial/fallback path takes over. */
          if (def == NULL ||
              css_property_syntax_check(def->syntax, cv_text)) {
            snprintf(visiting[visiting_count], MY_STYLE_KEY_LEN, "%s",
                     name);
            resolved = css_var_substitute(
                theme, widget, state, cv_text, strlen(cv_text), out, cap,
                out_len, visiting, visiting_count + 1u, depth + 1u);
          }
        }
        if (!resolved) {
          /* R671: an unset registered property falls back to its
           * initial value (before the var() fallback). */
          const my_theme_property_def_t* def =
              css_theme_property_def(theme, name);
          if (def != NULL && def->has_initial) {
            snprintf(visiting[visiting_count], MY_STYLE_KEY_LEN, "%s",
                     name);
            resolved = css_var_substitute(
                theme, widget, state, def->initial, strlen(def->initial),
                out, cap, out_len, visiting, visiting_count + 1u,
                depth + 1u);
          }
        }
      }
      if (!resolved && fallback != NULL) {
        resolved = css_var_substitute(theme, widget, state, fallback,
                                      fallback_len, out, cap, out_len,
                                      visiting, visiting_count, depth);
      }
      if (!resolved) {
        return false;
      }
      continue;
    }
    if (!css_var_emit(out, cap, out_len, c)) {
      return false;
    }
    i++;
  }
  return quote == '\0';
}

static bool css_value_copy_typed(const my_value_t* src, my_value_t* out) {
  switch (my_value_type(src)) {
    case MY_VALUE_UINT32:
      return my_value_set_uint32(out, my_value_get_uint32(src)) == MY_RET_OK;
    case MY_VALUE_INT32:
      return my_value_set_int32(out, my_value_get_int32(src)) == MY_RET_OK;
    case MY_VALUE_DOUBLE:
      return my_value_set_double(out, my_value_get_double(src)) == MY_RET_OK;
    case MY_VALUE_STR: {
      const char* s = my_value_get_str(src);
      return s != NULL && my_value_set_str(out, s) == MY_RET_OK;
    }
    default:
      return false;
  }
}

/* R670: does an ancestor's container_name list hold `name` (word-set
 * membership over the raw ident list)? */
static bool css_container_name_matches(const my_theme_t* theme,
                                       const my_widget_t* ancestor,
                                       const char* name) {
  const my_value_t* v =
      my_theme_get_for_widget(theme, ancestor, MY_STATE_NORMAL,
                              "container_name");
  const char* list;
  size_t name_len;
  if (v == NULL || my_value_type(v) != MY_VALUE_STR) {
    return false;
  }
  list = my_value_get_str(v);
  if (list == NULL) {
    return false;
  }
  name_len = strlen(name);
  while (*list != '\0') {
    const char* start;
    while (*list == ' ' || *list == '\t' || *list == '\r' ||
           *list == '\n') {
      list++;
    }
    start = list;
    while (*list != '\0' && *list != ' ' && *list != '\t' &&
           *list != '\r' && *list != '\n') {
      list++;
    }
    if ((size_t)(list - start) == name_len &&
        memcmp(start, name, name_len) == 0) {
      return true;
    }
  }
  return false;
}

/* R673/R677: evaluate one style() condition against a specific
 * ancestor — the custom property resolves there through the var()
 * machinery (own cascade → DOM inheritance, registered
 * inherits/initial honored); a registered property compares computed
 * values (typed by its syntax primitive), an unregistered property
 * compares whitespace-normalized raw text. */
static bool css_container_style_cond_matches(const my_theme_t* theme,
                                             const my_widget_t* ancestor,
                                             const char* cond,
                                             size_t cond_length) {
  char prop[MY_STYLE_KEY_LEN];
  char ref[MY_STYLE_KEY_LEN + 8u];
  const char* want;
  size_t want_length;
  char subst[CSS_VAR_MAX_SUBST_BYTES];
  size_t subst_length = 0u;
  char visiting[CSS_VAR_MAX_VISITING][MY_STYLE_KEY_LEN];
  int ref_length;
  if (!css_container_style_query_parse(cond, cond_length, prop,
                                       sizeof(prop), &want,
                                       &want_length)) {
    return false;
  }
  ref_length = snprintf(ref, sizeof(ref), "var(%s)", prop);
  if (ref_length < 0 || (size_t)ref_length >= sizeof(ref)) {
    return false;
  }
  if (!css_var_substitute(theme, ancestor, MY_STATE_NORMAL, ref,
                          (size_t)ref_length, subst, sizeof(subst),
                          &subst_length, visiting, 0u, 0u)) {
    return false;
  }
  {
    const my_theme_property_def_t* def = css_theme_property_def(theme, prop);
    if (want == NULL) {
      /* R682: the bare form asks whether the computed value differs
       * from the initial value. An unset property fails the
       * substitution above; an unset registered one resolves to its
       * initial and compares equal here. */
      if (def == NULL || !def->has_initial) {
        return true; /* any set value is non-initial */
      }
      return !css_container_style_typed_eq(def->syntax, subst, subst_length,
                                           def->initial,
                                           strlen(def->initial));
    }
    if (def != NULL) {
      return css_container_style_typed_eq(def->syntax, subst, subst_length,
                                          want, want_length);
    }
  }
  return css_container_style_value_eq(subst, subst_length, want,
                                      want_length);
}

bool my_theme_container_matches(const my_theme_t* theme,
                                const struct my_widget_t* anchor,
                                const char* container_query,
                                const char* container_name) {
  const my_widget_t* a = anchor;
  unsigned hops = 0u;
  const char* conds[MY_CSS_MAX_CONTAINER_CONDS];
  size_t cond_lens[MY_CSS_MAX_CONTAINER_CONDS];
  size_t n, ci;
  bool has_size = false;
  bool is_or = false;
  if (theme == NULL || container_query == NULL ||
      container_query[0] == '\0') {
    return false;
  }
  /* R681/R684: a same-connective condition list (and or or) evaluates
   * on one query container — a conjunction needs every leg, a
   * disjunction needs any; a single condition degenerates to the
   * R670/R673 paths (merged here). An unsplittable whole string (a
   * leading `not` composition) evaluates through the media machinery
   * as before. */
  n = css_container_split_connective(container_query,
                                     strlen(container_query), conds,
                                     cond_lens, MY_CSS_MAX_CONTAINER_CONDS,
                                     true);
  if (n > 1u) {
    is_or = true;
  } else {
    n = css_container_split_connective(container_query,
                                       strlen(container_query), conds,
                                       cond_lens,
                                       MY_CSS_MAX_CONTAINER_CONDS, false);
    if (n == 0u) {
      conds[0] = container_query;
      cond_lens[0] = strlen(container_query);
      n = 1u;
    }
  }
  for (ci = 0u; ci < n; ci++) {
    if (!css_container_query_is_style(conds[ci], cond_lens[ci])) {
      has_size = true;
      break;
    }
  }
  /* R673: pure-style lists take every ancestor as a candidate query
   * container (container-type gates size legs only); a list holding a
   * size leg resolves on the nearest size-qualified container so the
   * size legs have a rect to read. The name filters in both shapes;
   * the nearest qualifying container decides the whole list. */
  while (a != NULL && hops++ < 16u) {
    if (has_size) {
      const my_value_t* type_v = my_theme_get_for_widget(
          theme, a, MY_STATE_NORMAL, "container_type");
      const char* type =
          (type_v != NULL && my_value_type(type_v) == MY_VALUE_STR)
              ? my_value_get_str(type_v)
              : NULL;
      if (type != NULL &&
          (my_str_eq(type, "size") || my_str_eq(type, "inline-size")) &&
          (container_name == NULL || container_name[0] == '\0' ||
           css_container_name_matches(theme, a, container_name))) {
        uint32_t w = a->rect.w > 0 ? (uint32_t)a->rect.w : 0u;
        uint32_t h = a->rect.h > 0 ? (uint32_t)a->rect.h : 0u;
        /* R683: an inline-size container only exposes its inline axis
         * — a block-axis size leg evaluates to false on it (the
         * rect.h read was R670's documented approximation). R684: the
         * per-leg gate makes unknown propagation through `or`
         * spec-exact. */
        bool inline_only = my_str_eq(type, "inline-size");
        for (ci = 0u; ci < n; ci++) {
          bool leg = false;
          if (css_container_query_is_style(conds[ci], cond_lens[ci])) {
            leg = css_container_style_cond_matches(theme, a, conds[ci],
                                                   cond_lens[ci]);
          } else if (inline_only &&
                     css_container_query_has_block_axis(conds[ci],
                                                        cond_lens[ci])) {
            leg = false;
          } else {
            bool verdict = false;
            leg = css_container_eval_size_query(conds[ci], cond_lens[ci],
                                                w, h, &verdict) &&
                  verdict;
          }
          if (is_or) {
            if (leg) {
              return true;
            }
          } else if (!leg) {
            return false;
          }
        }
        return !is_or;
      }
    } else if (container_name == NULL || container_name[0] == '\0' ||
               css_container_name_matches(theme, a, container_name)) {
      for (ci = 0u; ci < n; ci++) {
        bool leg =
            css_container_style_cond_matches(theme, a, conds[ci],
                                             cond_lens[ci]);
        if (is_or) {
          if (leg) {
            return true;
          }
        } else if (!leg) {
          return false;
        }
      }
      return !is_or;
    }
    a = a->parent;
  }
  return false;
}

bool my_theme_get_for_widget_var(const my_theme_t* theme,
                                 const struct my_widget_t* widget,
                                 my_widget_state_t state, const char* key,
                                 my_value_t* out) {
  const my_value_t* v;
  const char* raw;
  char subst[CSS_VAR_MAX_SUBST_BYTES];
  size_t subst_len = 0u;
  char visiting[CSS_VAR_MAX_VISITING][MY_STYLE_KEY_LEN];
  css_p_t probe;
  if (theme == NULL || widget == NULL || key == NULL || out == NULL) {
    return false;
  }
  v = my_theme_get_for_widget(theme, widget, state, key);
  if (v == NULL) {
    return false;
  }
  if (my_value_type(v) != MY_VALUE_STR) {
    return css_value_copy_typed(v, out);
  }
  raw = my_value_get_str(v);
  if (raw == NULL) {
    return false;
  }
  if (strstr(raw, "var(") == NULL) {
    return css_value_copy_typed(v, out);
  }
  if (!css_var_substitute(theme, widget, state, raw, strlen(raw), subst,
                          sizeof(subst), &subst_len, visiting, 0u, 0u)) {
    return false;
  }
  subst[subst_len] = '\0';
  memset(&probe, 0, sizeof(probe));
  probe.s = subst;
  probe.len = subst_len;
  probe.line = 1;
  probe.col = 1;
  c_ws(&probe);
  if (!css_value(&probe, out)) {
    return false;
  }
  c_ws(&probe);
  return c_peek(&probe) < 0;
}

/* R687/R691: does a stored transition text (comma groups) hold a
 * group targeting `key`? Fills the spec (duration/delay/easing). */
static bool css_transition_targets(const char* text, const char* key,
                                   css_transition_spec_t* spec) {
  size_t len = strlen(text);
  size_t i = 0u;
  size_t depth = 0u;
  size_t start = 0u;
  while (i <= len) {
    char c = i < len ? text[i] : ',';
    if (depth == 0u && (c == ',' || i == len)) {
      css_transition_spec_t group;
      if (css_transition_group_parse(text + start, i - start, &group) &&
          my_str_eq(group.name, key)) {
        *spec = group;
        return true;
      }
      if (i == len) {
        break;
      }
      start = i + 1u;
    } else if (c == '(') {
      depth++;
    } else if (c == ')') {
      if (depth == 0u) {
        return false;
      }
      depth--;
    }
    i++;
  }
  return false;
}

/* R691: the cubic-bezier easing curve — solve t for x(t)=progress by
 * bisection (x monotone for x1,x2 in [0,1]), then y(t). */
static double css_transition_bezier_y(double x1, double y1, double x2,
                                      double y2, double progress) {
  double lo = 0.0;
  double hi = 1.0;
  double t = progress;
  int i;
  for (i = 0; i < 48; i++) {
    double u = 1.0 - t;
    double xt = 3.0 * u * u * t * x1 + 3.0 * u * t * t * x2 + t * t * t;
    if (xt < progress) {
      lo = t;
    } else {
      hi = t;
    }
    t = (lo + hi) * 0.5;
  }
  {
    double u = 1.0 - t;
    return 3.0 * u * u * t * y1 + 3.0 * u * t * t * y2 + t * t * t;
  }
}

/* R687: render a typed value back to interpolation-domain text. */
static bool css_value_to_text(const my_value_t* v, char* buf, size_t cap) {
  switch (my_value_type(v)) {
    case MY_VALUE_UINT32:
      snprintf(buf, cap, "#%08x", my_value_get_uint32(v));
      return true;
    case MY_VALUE_INT32:
      snprintf(buf, cap, "%d", my_value_get_int32(v));
      return true;
    case MY_VALUE_DOUBLE: {
      double d = my_value_get_double(v);
      if (d == (double)(long long)d) {
        snprintf(buf, cap, "%lld", (long long)d);
      } else {
        snprintf(buf, cap, "%.12g", d);
        my_str_c_decimal(buf);
      }
      return true;
    }
    case MY_VALUE_STR:
      snprintf(buf, cap, "%s", my_value_get_str(v));
      return true;
    default:
      return false;
  }
}

/* R691/R699/R702: map linear progress t in [0, 1] through the spec's
 * easing (cubic-bezier or steps), clamped to [0, 1]. */
static double css_transition_ease(const css_transition_spec_t* spec,
                                  double t) {
  if (spec->steps_count > 0) {
    /* R699/R702: the discrete staircase — jump-end holds
     * floor(p*n)/n (p=1 reaches 1), jump-start jumps to
     * (floor(p*n)+1)/n (y(0)=1/n), jump-none maps floor(p*n)/(n-1)
     * (no jump at either end, n>=2), jump-both maps
     * (floor(p*n)+1)/(n+1) (jumps at both ends). */
    double n = (double)spec->steps_count;
    double step;
    if (spec->steps_pos == 2) {
      step = t >= 1.0 ? n - 1.0 : floor(t * n);
      t = step / (n - 1.0);
    } else if (spec->steps_pos == 3) {
      step = t >= 1.0 ? n + 1.0 : floor(t * n) + 1.0;
      t = step / (n + 1.0);
    } else if (spec->steps_pos == 1) {
      step = t >= 1.0 ? n : floor(t * n) + 1.0;
      t = step / n;
    } else {
      step = t >= 1.0 ? n : floor(t * n);
      t = step / n;
    }
  } else {
    t = css_transition_bezier_y(spec->x1, spec->y1, spec->x2, spec->y2, t);
  }
  if (!(t >= 0.0)) {
    t = 0.0;
  }
  if (t > 1.0) {
    t = 1.0;
  }
  return t;
}

bool my_theme_get_for_widget_var_transitioning(
    const my_theme_t* theme, const struct my_widget_t* widget,
    my_widget_state_t state, const char* key, const char* from_text,
    double elapsed_ms, my_value_t* out) {
  const my_value_t* tv;
  const char* syntax;
  css_transition_spec_t spec;
  double t;
  char to_text[CSS_VAR_MAX_SUBST_BYTES];
  char blended[CSS_VAR_MAX_SUBST_BYTES];
  css_p_t probe;
  if (theme == NULL || widget == NULL || key == NULL ||
      from_text == NULL || out == NULL) {
    return false;
  }
  /* the widget's transition configuration must target this key. */
  tv = my_theme_get_for_widget(theme, widget, state, "transition");
  if (tv == NULL || my_value_type(tv) != MY_VALUE_STR) {
    return false;
  }
  if (!css_transition_targets(my_value_get_str(tv), key, &spec)) {
    return false;
  }
  /* the target needs an interpolation track (a registered property or a
   * built-in key with a domain). */
  syntax = css_theme_interpolation_syntax(theme, key);
  if (syntax == NULL) {
    return false;
  }
  /* resolve the target value through the ordinary var machinery. */
  if (!my_theme_get_for_widget_var(theme, widget, state, key, out)) {
    return false;
  }
  if (!css_value_to_text(out, to_text, sizeof(to_text))) {
    return false;
  }
  /* R691: the delay holds the from value; the span then advances
   * through the easing curve. */
  if (elapsed_ms < spec.delay_ms) {
    t = 0.0;
  } else if (spec.duration_ms > 0.0) {
    t = (elapsed_ms - spec.delay_ms) / spec.duration_ms;
  } else {
    t = 1.0;
  }
  if (!(t >= 0.0)) {
    t = 0.0;
  }
  if (t > 1.0) {
    t = 1.0;
  }
  t = css_transition_ease(&spec, t);
  if (!my_css_property_interpolate(syntax, from_text, to_text, t,
                                   blended, sizeof(blended))) {
    /* uninterpolable sides: jump straight to the target. */
    snprintf(blended, sizeof(blended), "%s", to_text);
  }
  memset(&probe, 0, sizeof(probe));
  probe.s = blended;
  probe.len = strlen(blended);
  probe.line = 1;
  probe.col = 1;
  c_ws(&probe);
  if (!css_value(&probe, out)) {
    return false;
  }
  c_ws(&probe);
  return c_peek(&probe) < 0;
}

/* R695: probe one full value text into a typed out (the
 * get_for_widget_var tail shape). */
static bool css_probe_full_value(const char* text, my_value_t* out) {
  css_p_t probe;
  memset(&probe, 0, sizeof(probe));
  probe.s = text;
  probe.len = strlen(text);
  probe.line = 1;
  probe.col = 1;
  c_ws(&probe);
  if (!css_value(&probe, out)) {
    return false;
  }
  c_ws(&probe);
  return c_peek(&probe) < 0;
}

/* Evaluates `key` for a parsed animation list, each group at its own
 * elapsed time; the last group applying a value wins. */
static bool css_animation_eval(const my_theme_t* theme,
                               const css_animation_spec_t* specs,
                               size_t count, const double* elapsed,
                               const char* key, my_value_t* out) {
  const char* syntax = css_theme_interpolation_syntax(theme, key);
  char blended[CSS_VAR_MAX_SUBST_BYTES];
  size_t i;
  if (syntax == NULL) {
    return false;
  }
  for (i = count; i > 0u; i--) {
    const css_animation_spec_t* spec = &specs[i - 1u];
    const my_css_keyframes_t* keyframes =
        my_theme_keyframes_find(theme, spec->name);
    double t;
    if (keyframes == NULL ||
        !css_animation_progress(spec, elapsed[i - 1u], &t)) {
      continue;
    }
    if (css_keyframes_sample_eased(keyframes, key, syntax, t,
                                   &spec->timing, blended,
                                   sizeof(blended))) {
      return css_probe_full_value(blended, out);
    }
  }
  return false;
}

bool my_theme_get_for_widget_var_animating(const my_theme_t* theme,
                                           const struct my_widget_t* widget,
                                           my_widget_state_t state,
                                           const char* key,
                                           double elapsed_ms,
                                           my_value_t* out) {
  const my_value_t* av;
  css_animation_spec_t specs[MY_CSS_MAX_ANIMATIONS];
  double elapsed[MY_CSS_MAX_ANIMATIONS];
  size_t count;
  size_t i;
  if (theme == NULL || widget == NULL || key == NULL || out == NULL) {
    return false;
  }
  av = my_theme_get_for_widget(theme, widget, state, MY_STYLE_ANIMATION);
  if (av == NULL || my_value_type(av) != MY_VALUE_STR ||
      !css_animation_list_parse(my_value_get_str(av), specs, &count)) {
    return false;
  }
  for (i = 0u; i < count; i++) elapsed[i] = elapsed_ms;
  return css_animation_eval(theme, specs, count, elapsed, key, out);
}


bool my_theme_transition_step(const my_theme_t* theme,
                              const struct my_widget_t* widget,
                              my_widget_state_t state, const char* key,
                              double now_ms, my_value_t* out,
                              my_theme_transition_state_t* state_box) {
  char current[MY_THEME_MAX_PROPERTY_VALUE_BYTES + 1u];
  my_theme_transition_slot_t* slot = NULL;
  size_t i;
  if (theme == NULL || widget == NULL || key == NULL || out == NULL ||
      state_box == NULL) {
    return false;
  }
  if (!my_theme_get_for_widget_var_text(theme, widget, state, key,
                                        current, sizeof(current))) {
    return false; /* no value: nothing to transition */
  }
  for (i = 0u; i < MY_THEME_TRANSITION_TRACKED; i++) {
    if (state_box->slots[i].active &&
        my_str_eq(state_box->slots[i].key, key)) {
      slot = &state_box->slots[i];
      break;
    }
  }
  if (slot == NULL) {
    for (i = 0u; i < MY_THEME_TRANSITION_TRACKED; i++) {
      if (!state_box->slots[i].active) {
        slot = &state_box->slots[i];
        break;
      }
    }
  }
  if (slot == NULL) {
    /* every slot busy and this key unseen: fall back to the plain
     * typed lookup (the box is host-sized; overflow keys jump-cut) */
    return css_probe_full_value(current, out);
  }
  if (!slot->active || !my_str_eq(slot->to, current)) {
    /* a new span: the previous target becomes the from value; a
     * first sight starts already settled (from == to). */
    snprintf(slot->from, sizeof(slot->from), "%s",
             slot->active ? slot->to : current);
    snprintf(slot->to, sizeof(slot->to), "%s", current);
    snprintf(slot->key, sizeof(slot->key), "%s", key);
    slot->start_ms = now_ms;
    slot->active = true;
  }
  if (my_str_eq(slot->from, slot->to)) {
    return css_probe_full_value(current, out);
  }
  if (my_theme_get_for_widget_var_transitioning(
          theme, widget, state, key, slot->from, now_ms - slot->start_ms,
          out)) {
    return true;
  }
  /* no transition configuration / no interpolation track: jump-cut */
  return css_probe_full_value(current, out);
}

/* Whether two parsed lists differ in anything but play state. */
static bool css_animation_lists_same_but_play(const css_animation_spec_t* a,
                                              size_t a_count,
                                              const css_animation_spec_t* b,
                                              size_t b_count) {
  size_t i;
  if (a_count != b_count) return false;
  for (i = 0u; i < a_count; i++) {
    const css_transition_spec_t* x = &a[i].timing;
    const css_transition_spec_t* y = &b[i].timing;
    if (!my_str_eq(a[i].name, b[i].name) ||
        a[i].iterations != b[i].iterations ||
        a[i].direction != b[i].direction || a[i].fill != b[i].fill ||
        x->duration_ms != y->duration_ms || x->delay_ms != y->delay_ms ||
        x->x1 != y->x1 || x->y1 != y->y1 || x->x2 != y->x2 ||
        x->y2 != y->y2 || x->steps_count != y->steps_count ||
        x->steps_pos != y->steps_pos) {
      return false;
    }
  }
  return true;
}

/* Brings the driver state up to date with the widget's current
 * `animation` value at now_ms and parses it into specs. */
static void css_animation_sync(const my_theme_t* theme,
                               const struct my_widget_t* widget,
                               my_widget_state_t state, double now_ms,
                               my_theme_animation_state_t* state_box,
                               css_animation_spec_t* specs, size_t* count_out) {
  const my_value_t* av;
  const char* animation;
  size_t count = 0u;
  av = my_theme_get_for_widget(theme, widget, state, MY_STYLE_ANIMATION);
  animation = av != NULL && my_value_type(av) == MY_VALUE_STR
                  ? my_value_get_str(av)
                  : NULL;
  if (animation == NULL || !css_animation_list_parse(animation, specs, &count)) {
    state_box->animation[0] = '\0';
    count = 0u;
  } else if (!my_str_eq(state_box->animation, animation)) {
    css_animation_spec_t old_specs[MY_CSS_MAX_ANIMATIONS];
    size_t old_count = 0u;
    size_t i;
    /* a zeroed box holds "", which never parses */
    bool keep = css_animation_list_parse(state_box->animation, old_specs,
                                         &old_count) &&
                css_animation_lists_same_but_play(old_specs, old_count, specs,
                                                  count);
    for (i = 0u; i < count; i++) {
      my_theme_animation_group_t* group = &state_box->groups[i];
      if (!keep) {
        group->start_ms = now_ms;
        group->frozen_ms = 0.0;
        group->paused = specs[i].paused;
      } else if (specs[i].paused && !group->paused) {
        group->frozen_ms = now_ms - group->start_ms;
        group->paused = true;
      } else if (!specs[i].paused && group->paused) {
        group->start_ms = now_ms - group->frozen_ms;
        group->paused = false;
      }
    }
    snprintf(state_box->animation, sizeof(state_box->animation), "%s",
             animation);
  }
  *count_out = count;
}

void my_theme_animation_sync(const my_theme_t* theme,
                             const struct my_widget_t* widget,
                             my_widget_state_t state, double now_ms,
                             my_theme_animation_state_t* state_box) {
  css_animation_spec_t specs[MY_CSS_MAX_ANIMATIONS];
  size_t count;
  if (theme == NULL || widget == NULL || state_box == NULL) {
    return;
  }
  css_animation_sync(theme, widget, state, now_ms, state_box, specs, &count);
}

bool my_theme_get_for_widget_var_animating_at(
    const my_theme_t* theme, const struct my_widget_t* widget,
    my_widget_state_t state, const char* key, double now_ms,
    my_theme_animation_state_t* state_box, my_value_t* out) {
  css_animation_spec_t specs[MY_CSS_MAX_ANIMATIONS];
  size_t count = 0u;
  if (theme == NULL || widget == NULL || key == NULL || out == NULL ||
      state_box == NULL) {
    return false;
  }
  css_animation_sync(theme, widget, state, now_ms, state_box, specs, &count);
  if (count > 0u) {
    double elapsed[MY_CSS_MAX_ANIMATIONS];
    size_t i;
    for (i = 0u; i < count; i++) {
      const my_theme_animation_group_t* group = &state_box->groups[i];
      elapsed[i] = group->paused ? group->frozen_ms : now_ms - group->start_ms;
    }
    return css_animation_eval(theme, specs, count, elapsed, key, out);
  }
  return false;
}

bool my_theme_animation_step(const my_theme_t* theme,
                             const struct my_widget_t* widget,
                             my_widget_state_t state, const char* key,
                             double now_ms, my_value_t* out,
                             my_theme_animation_state_t* state_box) {
  char current[MY_THEME_MAX_PROPERTY_VALUE_BYTES + 1u];
  if (theme == NULL || widget == NULL || key == NULL || out == NULL ||
      state_box == NULL) {
    return false;
  }
  if (my_theme_get_for_widget_var_animating_at(theme, widget, state, key,
                                               now_ms, state_box, out)) {
    return true;
  }
  if (!my_theme_get_for_widget_var_text(theme, widget, state, key, current,
                                        sizeof(current))) {
    return false;
  }
  return css_probe_full_value(current, out);
}

bool my_theme_motion_running(const my_theme_t* theme,
                              const struct my_widget_t* widget,
                              my_widget_state_t state, double now_ms,
                              const my_theme_animation_state_t* animation,
                              const my_theme_transition_state_t* transition) {
  const my_value_t* v;
  size_t i;
  if (theme == NULL || widget == NULL) {
    return false;
  }
  v = my_theme_get_for_widget(theme, widget, state, MY_STYLE_ANIMATION);
  if (v != NULL && my_value_type(v) == MY_VALUE_STR) {
    css_animation_spec_t specs[MY_CSS_MAX_ANIMATIONS];
    size_t count;
    if (css_animation_list_parse(my_value_get_str(v), specs, &count)) {
      /* not yet seen by the driver: it starts on the next lookup */
      if (animation == NULL ||
          !my_str_eq(animation->animation, my_value_get_str(v))) {
        return true;
      }
      for (i = 0u; i < count; i++) {
        const my_theme_animation_group_t* group = &animation->groups[i];
        double end = specs[i].timing.delay_ms +
                     specs[i].timing.duration_ms * specs[i].iterations;
        if (!group->paused && now_ms - group->start_ms < end) {
          return true;
        }
      }
    }
  }
  if (transition != NULL) {
    v = my_theme_get_for_widget(theme, widget, state, "transition");
    for (i = 0u; i < MY_THEME_TRANSITION_TRACKED; i++) {
      const my_theme_transition_slot_t* slot = &transition->slots[i];
      css_transition_spec_t spec;
      if (!slot->active || my_str_eq(slot->from, slot->to) || v == NULL ||
          my_value_type(v) != MY_VALUE_STR ||
          !css_transition_targets(my_value_get_str(v), slot->key, &spec)) {
        continue;
      }
      if (now_ms - slot->start_ms < spec.delay_ms + spec.duration_ms) {
        return true;
      }
    }
  }
  return false;
}

my_ret_t my_theme_load_css_ex(my_theme_t* theme, const char* css,
                              uint32_t flags) {
  my_css_parse_options_t options = {flags, NULL, NULL, NULL, NULL};
  return my_theme_load_css_internal(theme, css, &options);
}

bool my_theme_get_for_widget_var_text(const my_theme_t* theme,
                                      const struct my_widget_t* widget,
                                      my_widget_state_t state,
                                      const char* key, char* out,
                                      size_t cap) {
  const my_value_t* v;
  const char* raw;
  char subst[CSS_VAR_MAX_SUBST_BYTES];
  size_t subst_len = 0u;
  char visiting[CSS_VAR_MAX_VISITING][MY_STYLE_KEY_LEN];
  if (theme == NULL || widget == NULL || key == NULL || out == NULL ||
      cap == 0u) {
    return false;
  }
  v = my_theme_get_for_widget(theme, widget, state, key);
  if (v == NULL) {
    /* R705: an unset registered property falls back to its initial
     * value (the R671/R687 semantics — var_text used to miss this and
     * disagree with my_theme_get_for_widget_var). The initial text
     * resolves through the full var machinery (it may itself use
     * var()). */
    const my_theme_property_def_t* def = css_theme_property_def(theme, key);
    char ref[MY_STYLE_KEY_LEN + 8u];
    int ref_length;
    if (def == NULL || !def->has_initial) {
      return false;
    }
    ref_length = snprintf(ref, sizeof(ref), "var(%s)", key);
    if (ref_length < 0 || (size_t)ref_length >= sizeof(ref)) {
      return false;
    }
    if (!css_var_substitute(theme, widget, state, ref,
                            (size_t)ref_length, subst, sizeof(subst),
                            &subst_len, visiting, 0u, 0u)) {
      return false;
    }
    if (subst_len >= cap) {
      return false;
    }
    memcpy(out, subst, subst_len);
    out[subst_len] = '\0';
    return true;
  }
  if (my_value_type(v) != MY_VALUE_STR) {
    return css_value_to_text(v, out, cap);
  }
  raw = my_value_get_str(v);
  if (raw == NULL) {
    return false;
  }
  if (strstr(raw, "var(") == NULL) {
    snprintf(out, cap, "%s", raw);
    return true;
  }
  if (!css_var_substitute(theme, widget, state, raw, strlen(raw), subst,
                          sizeof(subst), &subst_len, visiting, 0u, 0u)) {
    return false;
  }
  if (subst_len >= cap) {
    return false;
  }
  memcpy(out, subst, subst_len);
  out[subst_len] = '\0';
  return true;
}

my_ret_t my_theme_load_css_media_ex(
    my_theme_t* theme, const char* css, uint32_t flags,
    const my_css_media_context_t* media) {
  if (media == NULL) return MY_RET_INVALID_PARAMS;
  {
    my_css_parse_options_t options = {flags, NULL, NULL, NULL, NULL};
    my_css_media_context_ex_t extended = {*media, 0u};
    options.media = &extended;
    return my_theme_load_css_internal(theme, css, &options);
  }
}

my_ret_t my_theme_load_css_media_ex2(
    my_theme_t* theme, const char* css, uint32_t flags,
    const my_css_media_context_ex_t* media) {
  if (media == NULL) return MY_RET_INVALID_PARAMS;
  {
    my_css_parse_options_t options = {flags, media, NULL, NULL, NULL};
    return my_theme_load_css_internal(theme, css, &options);
  }
}

my_ret_t my_theme_load_css_with_options(
    my_theme_t* theme, const char* css,
    const my_css_parse_options_t* options) {
  return my_theme_load_css_internal(theme, css, options);
}

#define CSS_FONT_CHAIN_PATH_BYTES 1024u

/* every parsed `unicode-range` must fit the font wrapper */
_Static_assert(MY_CSS_MAX_FONT_RANGES <= MY_FONT_RANGED_MAX_RANGES,
               "unicode-range limit exceeds my_font_create_ranged");

my_font_t* my_css_font_face_create_chain(
    const my_allocator_t* allocator, const my_css_sheet_t* sheet,
    const char* base_dir, const char* const* families, size_t family_count,
    uint32_t weight, bool italic, size_t cache_capacity, size_t* loaded) {
  const my_css_font_face_t* picked[MY_CSS_MAX_FONT_FACES];
  char (*paths)[CSS_FONT_CHAIN_PATH_BYTES];
  my_font_source_t sources[MY_CSS_MAX_FONT_FACES];
  my_font_t* chain;
  size_t count = 0u, i, j;
  size_t dir_len;
  bool slash;
  if (loaded != NULL) *loaded = 0u;
  if (sheet == NULL || base_dir == NULL || families == NULL) return NULL;
  paths = (char (*)[CSS_FONT_CHAIN_PATH_BYTES])my_mem_calloc(
      allocator, MY_CSS_MAX_FONT_FACES, CSS_FONT_CHAIN_PATH_BYTES);
  if (paths == NULL) return NULL;
  dir_len = strlen(base_dir);
  slash = dir_len > 0u && base_dir[dir_len - 1u] == '/';
  for (i = 0u; i < family_count && count < MY_CSS_MAX_FONT_FACES; i++) {
    const my_css_font_face_t* best;
    size_t k;
    if (families[i] == NULL) continue;
    best = my_css_font_face_match(sheet, families[i], weight, italic);
    if (best == NULL) continue;
    /* The matched rule and every other rule with the same family, style
     * and weight range form one composite face (CSS Fonts: such rules
     * differ only in unicode-range). Newest rule first. */
    for (k = my_css_font_face_count(sheet); k > 0u &&
                                            count < MY_CSS_MAX_FONT_FACES;
         k--) {
      const my_css_font_face_t* face = my_css_font_face_at(sheet, k - 1u);
      bool seen = false;
      FILE* file;
      int written;
      if (face->italic != best->italic || face->weight != best->weight ||
          face->weight_max != best->weight_max ||
          !css_font_family_eq(face->family, best->family)) {
        continue;
      }
      for (j = 0u; j < count; j++) {
        if (picked[j] == face) seen = true;
      }
      if (seen) continue;
      written = snprintf(paths[count], sizeof(paths[count]), "%s%s%s",
                         base_dir, slash ? "" : "/", face->src);
      if (written < 0 || (size_t)written >= sizeof(paths[count])) continue;
      file = fopen(paths[count], "rb");
      if (file == NULL) continue;
      fclose(file);
      picked[count] = face;
      sources[count].path = paths[count];
      sources[count].face_index = 0;
      count++;
    }
  }
  chain = NULL;
  if (count > 0u) {
    /* load each face; a face with a `unicode-range` is wrapped so the
     * chain routes code points outside its range to later faces */
    my_font_t* fonts[MY_CSS_MAX_FONT_FACES];
    for (j = 0u; j < count; j++) {
      fonts[j] = my_font_load_source(allocator, &sources[j], cache_capacity);
      if (fonts[j] != NULL && picked[j]->range_count > 0u) {
        fonts[j] = my_font_create_ranged(allocator, fonts[j],
                                         picked[j]->ranges,
                                         picked[j]->range_count);
      }
    }
    chain = my_font_create_chain_from_fonts(allocator, fonts, count);
  }
  my_mem_free(allocator, paths);
  if (chain != NULL && loaded != NULL) *loaded = count;
  return chain;
}

typedef struct css_font_registry_entry_t {
  my_css_font_family_list_t families;
  uint32_t weight;
  bool italic;
  my_font_t* font; /* NULL for a remembered miss */
} css_font_registry_entry_t;

struct my_css_font_registry_t {
  const my_allocator_t* allocator;
  const my_css_sheet_t* sheet;
  const char* base_dir;
  size_t cache_capacity;
  css_font_registry_entry_t* entries;
  size_t count;
};

my_css_font_registry_t* my_css_font_registry_create(
    const my_allocator_t* allocator, const my_css_sheet_t* sheet,
    const char* base_dir, size_t cache_capacity) {
  my_css_font_registry_t* reg;
  if (sheet == NULL || base_dir == NULL) return NULL;
  reg = (my_css_font_registry_t*)my_mem_calloc(allocator, 1, sizeof(*reg));
  if (reg == NULL) return NULL;
  reg->entries = (css_font_registry_entry_t*)my_mem_calloc(
      allocator, MY_CSS_MAX_FONT_REGISTRY, sizeof(*reg->entries));
  if (reg->entries == NULL) {
    my_mem_free(allocator, reg);
    return NULL;
  }
  reg->allocator = allocator;
  reg->sheet = sheet;
  reg->base_dir = base_dir;
  reg->cache_capacity = cache_capacity;
  return reg;
}

void my_css_font_registry_destroy(my_css_font_registry_t* registry) {
  size_t i;
  if (registry == NULL) return;
  for (i = 0u; i < registry->count; i++) {
    if (registry->entries[i].font != NULL) {
      my_font_destroy(registry->entries[i].font);
    }
  }
  my_mem_free(registry->allocator, registry->entries);
  my_mem_free(registry->allocator, registry);
}

static bool css_font_registry_same(const css_font_registry_entry_t* entry,
                                   const my_css_font_family_list_t* families,
                                   uint32_t weight, bool italic) {
  size_t i;
  if (entry->weight != weight || entry->italic != italic ||
      entry->families.count != families->count) {
    return false;
  }
  for (i = 0u; i < families->count; i++) {
    if (!css_font_family_eq(entry->families.names[i], families->names[i])) {
      return false;
    }
  }
  return true;
}

my_font_t* my_css_font_registry_get(my_css_font_registry_t* registry,
                                    const char* family_value,
                                    uint32_t weight, bool italic) {
  my_css_font_family_list_t families;
  css_font_registry_entry_t* entry;
  size_t i;
  if (registry == NULL ||
      !my_css_font_family_list_parse(family_value, &families)) {
    return NULL;
  }
  for (i = 0u; i < registry->count; i++) {
    if (css_font_registry_same(&registry->entries[i], &families, weight,
                               italic)) {
      return registry->entries[i].font;
    }
  }
  if (registry->count >= MY_CSS_MAX_FONT_REGISTRY) return NULL;
  entry = &registry->entries[registry->count];
  entry->families = families;
  for (i = 0u; i < entry->families.count; i++) {
    entry->families.ptrs[i] = entry->families.names[i];
  }
  entry->weight = weight;
  entry->italic = italic;
  entry->font = my_css_font_face_create_chain(
      registry->allocator, registry->sheet, registry->base_dir,
      entry->families.ptrs, entry->families.count, weight, italic,
      registry->cache_capacity, NULL);
  registry->count++;
  return entry->font;
}

size_t my_css_font_registry_count(const my_css_font_registry_t* registry) {
  return registry != NULL ? registry->count : 0u;
}

my_font_t* my_css_font_registry_get_for_widget(
    my_css_font_registry_t* registry, my_widget_t* widget,
    my_widget_state_t state) {
  const my_value_t* family;
  const my_value_t* weight_value;
  const my_value_t* style_value;
  uint32_t weight = 400u;
  bool italic = false;
  if (registry == NULL || widget == NULL) return NULL;
  family = my_widget_style_get(widget, state, "font-family");
  if (family == NULL || my_value_type(family) != MY_VALUE_STR) return NULL;
  weight_value = my_widget_style_get(widget, state, "font-weight");
  if (weight_value != NULL) {
    if (my_value_type(weight_value) == MY_VALUE_INT32) {
      int32_t w = my_value_get_int32(weight_value);
      if (w >= 1 && w <= 1000) weight = (uint32_t)w;
    } else if (my_value_type(weight_value) == MY_VALUE_STR) {
      const char* text = my_value_get_str(weight_value);
      uint32_t parsed;
      if (css_font_weight_token(text, strlen(text), &parsed)) {
        weight = parsed;
      }
    }
  }
  style_value = my_widget_style_get(widget, state, "font-style");
  if (style_value != NULL && my_value_type(style_value) == MY_VALUE_STR) {
    const char* text = my_value_get_str(style_value);
    bool parsed = false;
    if (css_font_style(text, strlen(text), &parsed)) italic = parsed;
  }
  return my_css_font_registry_get(registry, my_value_get_str(family), weight,
                                  italic);
}

my_font_t* my_css_font_registry_widget_resolver(void* user, my_widget_t* widget,
                                                my_widget_state_t state) {
  return my_css_font_registry_get_for_widget((my_css_font_registry_t*)user,
                                             widget, state);
}
