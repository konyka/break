#pragma once

/* Loads a font description from the reference XML (CXmlFontShader in the
 * reference FFontXML.cpp): <font path w h norescale smooth smooth_amount>,
 * <effect name> with <pass> children holding <color r g b a>,
 * <pos|offset x y> and <blend|blending src dst type>. */

#include "font_layout.h"

#include <system/break_xml.h>

typedef enum FontDescStatus {
    FONT_DESC_OK = 0,
    FONT_DESC_INVALID,
    FONT_DESC_OVERLOAD, /* more effects or passes than the fixed capacity */
} FontDescStatus;

/* Walks the document in order, as the reference stream parser reports it,
 * then SetEffect("default"). The passes of an effect past the capacity are
 * dropped; numbers clamp to their field's range (NaN is 0). */
FontDescStatus font_desc_load_xml(const BreakXmlDocument *document, FontDesc *out);
