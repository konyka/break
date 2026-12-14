/**
 * @file myui_break_input.h
 * @brief Platform-key to myui-key mapping used by the BreakUI bridge.
 */
#ifndef MYUI_BREAK_INPUT_H
#define MYUI_BREAK_INPUT_H

#include "core/types.h"

/** @brief Translate a Break InputState key index to a myui key code. */
uint32_t break_ui_map_key(i32 key);

/**
 * @brief Whether key slot @a i is a keyboard key BreakUI forwards as
 *        MY_EVENT_KEY_*: false for the mouse button slots (300..304, owned
 *        by the pointer path) and for Shift/Ctrl/Alt (289/290/316, carried
 *        as modifiers). The keyboard pass must not touch the mouse slots' edge
 *        state either, or the pointer pass never sees a press.
 */
bool break_ui_key_slot_is_keyboard(u32 i);

/**
 * @brief myui modifier bits (MY_KEYMOD_SHIFT/CTRL/ALT) from the held state
 *        of the Shift (289), Ctrl (290) and Alt (INPUT_KEY_ALT) slots, read
 *        through @a key_down. 0 for a NULL callback.
 */
u32 break_ui_modifiers_from(bool (*key_down)(void *user, u32 key), void *user);

/**
 * @brief myui pointer button number (1 left, 2 middle, 3 right, 4/5 extra)
 *        for a Break mouse key slot (INPUT_MOUSE_LEFT/RIGHT/MIDDLE/4/5);
 *        0 for any other slot.
 */
uint8_t break_ui_map_mouse_button(u32 slot);

/**
 * @brief myui key/button events for one InputState slot between two pumps.
 *
 * @a prev is the slot value seen by the previous pump, @a now the current
 * one (0 up, 1 just released, 2 held, 3 just pressed; platform/input.h).
 * @a new_frame is true when input_new_frame ran in between, so an edge
 * value (1 or 3) equal to @a prev is a fresh edge, not a stale one.
 * A press and release inside one poll leaves 1 with @a prev up: that is a
 * DOWN then an UP. A release and re-press leaves 3 with @a prev down: an
 * UP then a DOWN. Writes the events in order to @a out_down (true = DOWN,
 * false = UP) and returns how many (0..2).
 */
u32 break_ui_key_edge_events(uint8_t prev, uint8_t now, bool new_frame,
                             bool out_down[2]);

/**
 * @brief MY_EVENT_POINTER_WHEEL rows for one frame's InputState scroll
 *        accumulators (dy wins over dx, + is up).
 *
 * Rounded to the nearest row, but any non-zero scroll gives at least one
 * row in its direction: Cocoa reports about 0.1 per wheel notch and the
 * consumers (scroll view, list view, node view) step in whole rows, like
 * the native myui PALs that send +-1 per wheel event. Clamped to
 * +-32767 rows; 0 means no event (also for NaN).
 */
int32_t break_ui_wheel_rows(f32 scroll_dx, f32 scroll_dy);

/**
 * @brief Wheel rows BreakUI sends for this pump (0 = no event).
 *
 * input_new_frame zeroes the scroll accumulators every poll, so any
 * non-zero value in a new frame (@a frame_number != *@a last_frame) is
 * fresh wheel input, even when it equals the previous frame's value
 * (repeated notches of the same size). A second pump inside the same frame
 * returns 0 so the input is not replayed. Updates *@a last_frame.
 */
int32_t break_ui_wheel_event_rows(u64 *last_frame, u64 frame_number,
                                  f32 scroll_dx, f32 scroll_dy);

/** @brief Whether a physical key should still be dispatched while IME is on. */
bool break_ui_should_dispatch_key(i32 key, uint8_t modifiers,
                                  bool ime_enabled);

/**
 * @brief Number of UTF-8 codepoints before @a byte (clamped).
 *
 * IME transports report preedit cursor positions in platform-specific
 * units: Wayland text-input-v3 uses BYTE offsets while myui's
 * MY_EVENT_IME_PREEDIT expects a caret in codepoints.
 */
i32 break_utf8_byte_to_cp(const char* s, i32 byte);

/** @brief Number of Unicode codepoints before a UTF-16 unit offset. */
i32 break_utf16_units_to_cp(const uint16_t* s, i32 units);

#endif /* MYUI_BREAK_INPUT_H */
