#include "font_desc_xml.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum Element {
    ELEMENT_UNKNOWN = 0,
    ELEMENT_FONT,
    ELEMENT_EFFECT,
    ELEMENT_PASS,
    ELEMENT_PASS_COLOR,
    ELEMENT_PASS_POSOFFSET,
    ELEMENT_PASS_BLEND,
} Element;

typedef struct Parser {
    const BreakXmlDocument *doc;
    FontDesc *desc;
    Element element;
    FontEffect *effect;
    FontPass *pass;
    FontDescStatus status;
} Parser;

/* GetBlendModeFromString: the reference returns GS_BLSRC_ONE for anything
 * else, and the colour modes ignore dst. */
static i32 blend_mode(const char *s, bool dst) {
    if (strcmp(s, "zero") == 0) return dst ? FONT_BLDST_ZERO : FONT_BLSRC_ZERO;
    if (strcmp(s, "one") == 0) return dst ? FONT_BLDST_ONE : FONT_BLSRC_ONE;
    if (strcmp(s, "srcalpha") == 0 || strcmp(s, "src_alpha") == 0) {
        return dst ? FONT_BLDST_SRCALPHA : FONT_BLSRC_SRCALPHA;
    }
    if (strcmp(s, "invsrcalpha") == 0 || strcmp(s, "inv_src_alpha") == 0) {
        return dst ? FONT_BLDST_ONEMINUSSRCALPHA : FONT_BLSRC_ONEMINUSSRCALPHA;
    }
    if (strcmp(s, "dstalpha") == 0 || strcmp(s, "dst_alpha") == 0) {
        return dst ? FONT_BLDST_DSTALPHA : FONT_BLSRC_DSTALPHA;
    }
    if (strcmp(s, "invdstalpha") == 0 || strcmp(s, "inv_dst_alpha") == 0) {
        return dst ? FONT_BLDST_ONEMINUSDSTALPHA : FONT_BLSRC_ONEMINUSDSTALPHA;
    }
    if (strcmp(s, "dstcolor") == 0 || strcmp(s, "dst_color") == 0) return FONT_BLSRC_DSTCOL;
    if (strcmp(s, "srccolor") == 0 || strcmp(s, "src_color") == 0) return FONT_BLDST_SRCCOL;
    if (strcmp(s, "invdstcolor") == 0 || strcmp(s, "inv_dst_color") == 0) {
        return FONT_BLSRC_ONEMINUSDSTCOL;
    }
    if (strcmp(s, "invsrccolor") == 0 || strcmp(s, "inv_src_color") == 0) {
        return FONT_BLDST_ONEMINUSSRCCOL;
    }
    return FONT_BLSRC_ONE;
}

static FontPass *new_pass(Parser *p, FontEffect *effect) {
    FontPass *pass;
    if (effect->pass_count >= FONT_LAYOUT_MAX_PASSES) {
        p->status = FONT_DESC_OVERLOAD;
        return NULL;
    }
    pass = &effect->passes[effect->pass_count++];
    pass->r = pass->g = pass->b = pass->a = 0xffu;
    pass->offset.x = 0.0f;
    pass->offset.y = 0.0f;
    pass->blend_src = FONT_BLSRC_SRCALPHA;
    pass->blend_dst = FONT_BLDST_ONEMINUSSRCALPHA;
    return pass;
}

/* FoundElement */
static void found_element(Parser *p, const char *name) {
    if (strcmp(name, "font") == 0) {
        p->element = ELEMENT_FONT;
    } else if (strcmp(name, "effect") == 0) {
        p->element = ELEMENT_EFFECT;
    } else if (strcmp(name, "pass") == 0) {
        p->pass = NULL;
        p->element = ELEMENT_PASS;
        if (p->effect) p->pass = new_pass(p, p->effect);
    } else if (strcmp(name, "color") == 0) {
        p->element = ELEMENT_PASS_COLOR;
    } else if (strcmp(name, "pos") == 0 || strcmp(name, "offset") == 0) {
        p->element = ELEMENT_PASS_POSOFFSET;
    } else if (strcmp(name, "blend") == 0 || strcmp(name, "blending") == 0) {
        p->element = ELEMENT_PASS_BLEND;
    } else {
        p->element = ELEMENT_UNKNOWN;
    }
}

/* (uint8)((float)atof(v) * 255.0f), clamped to 0..255 (NaN is 0) */
static u8 colour(const char *v) {
    const f32 c = (f32)atof(v) * 255.0f;
    if (!(c > 0.0f)) return 0u;
    if (c >= 255.0f) return 255u;
    return (u8)c;
}

/* (long)atof(v), clamped to the i32 range (NaN is 0) */
static i32 whole(const char *v) {
    const f64 d = atof(v);
    if (d != d) return 0;
    if (d <= -2147483648.0) return INT32_MIN;
    if (d >= 2147483647.0) return INT32_MAX;
    return (i32)d;
}

/* atoi(v), clamped to the i32 range */
static i32 integer(const char *v) {
    const long long l = strtoll(v, NULL, 10);
    if (l < INT32_MIN) return INT32_MIN;
    if (l > INT32_MAX) return INT32_MAX;
    return (i32)l;
}

/* FoundAttribute: the reference only reports attributes with a non-empty
 * name and value. */
static void found_attribute(Parser *p, const char *name, const char *value) {
    FontDesc *d = p->desc;
    if (!name[0] || !value[0]) return;
    switch (p->element) {
    case ELEMENT_FONT:
        if (strcmp(name, "path") == 0) {
            snprintf(d->path, sizeof(d->path), "%s", value);
        } else if (strcmp(name, "w") == 0) {
            d->texture_width = whole(value);
        } else if (strcmp(name, "h") == 0) {
            d->texture_height = whole(value);
        } else if (strcmp(name, "norescale") == 0) {
            if (integer(value) != 0) d->no_rescale = true;
        } else if (strcmp(name, "smooth") == 0) {
            if (strcmp(value, "blur") == 0) d->smooth = FONT_SMOOTH_BLUR;
            else if (strcmp(value, "supersample") == 0) d->smooth = FONT_SMOOTH_SUPERSAMPLE;
            else if (strcmp(value, "none") == 0) d->smooth = FONT_SMOOTH_NONE;
        } else if (strcmp(name, "smooth_amount") == 0) {
            d->smooth_amount = whole(value);
        }
        break;
    case ELEMENT_EFFECT:
        if (strcmp(name, "name") != 0) break;
        if (strcmp(value, "default") == 0) {
            /* SetEffect(NULL) then reuse it, cleared */
            font_desc_set_effect(d, NULL);
            p->effect = &d->effects[d->current_effect];
            snprintf(p->effect->name, sizeof(p->effect->name), "default");
            p->effect->pass_count = 0u;
        } else {
            if (d->effect_count >= FONT_DESC_MAX_EFFECTS) {
                p->status = FONT_DESC_OVERLOAD;
                p->effect = NULL;
                break;
            }
            p->effect = &d->effects[d->effect_count++];
            memset(p->effect, 0, sizeof(*p->effect));
            snprintf(p->effect->name, sizeof(p->effect->name), "%s", value);
        }
        break;
    case ELEMENT_PASS_COLOR:
        if (!p->pass) break;
        if (strcmp(name, "r") == 0) p->pass->r = colour(value);
        else if (strcmp(name, "g") == 0) p->pass->g = colour(value);
        else if (strcmp(name, "b") == 0) p->pass->b = colour(value);
        else if (strcmp(name, "a") == 0) p->pass->a = colour(value);
        break;
    case ELEMENT_PASS_POSOFFSET:
        if (!p->pass) break;
        if (strcmp(name, "x") == 0) p->pass->offset.x = (f32)integer(value);
        else if (strcmp(name, "y") == 0) p->pass->offset.y = (f32)integer(value);
        break;
    case ELEMENT_PASS_BLEND:
        if (!p->pass) break;
        if (strcmp(name, "src") == 0) {
            p->pass->blend_src = blend_mode(value, false);
        } else if (strcmp(name, "dst") == 0) {
            p->pass->blend_dst = blend_mode(value, true);
        } else if (strcmp(name, "type") == 0) {
            if (strcmp(value, "modulate") == 0) {
                p->pass->blend_src = FONT_BLSRC_SRCALPHA;
                p->pass->blend_dst = FONT_BLDST_ONEMINUSSRCALPHA;
            } else if (strcmp(value, "additive") == 0) {
                p->pass->blend_src = FONT_BLSRC_SRCALPHA;
                p->pass->blend_dst = FONT_BLDST_ONE;
            }
        }
        break;
    case ELEMENT_PASS:
    case ELEMENT_UNKNOWN:
    default:
        break;
    }
}

/* The reference loads the TrueType file when the next element starts after
 * a <font>; the texture size defaults to 512 there. */
static void finish_font(Parser *p) {
    if (p->element != ELEMENT_FONT) return;
    if (!p->desc->texture_width || !p->desc->texture_height) {
        p->desc->texture_width = 512;
        p->desc->texture_height = 512;
    }
}

static void walk(Parser *p, u32 node) {
    for (u32 c = node; c != BREAK_XML_NONE; c = break_xml_next_sibling(p->doc, c)) {
        const u32 count = break_xml_attribute_count(p->doc, c);
        if (break_xml_kind(p->doc, c) != BREAK_XML_ELEMENT) continue;
        finish_font(p);
        found_element(p, break_xml_name(p->doc, c));
        for (u32 i = 0u; i < count; ++i) {
            const char *name = NULL;
            const char *value = NULL;
            if (break_xml_attribute(p->doc, c, i, &name, &value)) found_attribute(p, name, value);
        }
        walk(p, break_xml_first_child(p->doc, c));
    }
}

FontDescStatus font_desc_load_xml(const BreakXmlDocument *document, FontDesc *out) {
    Parser p;
    if (!document || !out) return FONT_DESC_INVALID;
    font_desc_init(out);
    memset(&p, 0, sizeof(p));
    p.doc = document;
    p.desc = out;
    if (break_xml_root(document) == BREAK_XML_NONE) return FONT_DESC_INVALID;
    walk(&p, break_xml_root(document));
    finish_font(&p);
    font_desc_set_effect(out, "default");
    return p.status;
}
