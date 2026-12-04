/**
 * @file screen_sim_pal.c
 * @brief Host-simulation PAL entry: always builds the Screen port.
 *
 * The sim archive links myui_core, which exports its compile-time PAL as a
 * PUBLIC define (MYUI_PAL_WAYLAND / MYUI_PAL_COCOA on the wayland/cocoa lanes).
 * Compiling the shared mypal/my_pal.c here would inherit that define and
 * dispatch my_pal_create() to the wrong port. This dispatcher hardcodes the
 * Screen port so the host simulation is independent of MYUI_PAL, and keeps the
 * shared my_pal.c / my_pal_dummy.c objects out of the sim archive.
 */
#include "mypal/my_pal.h"
#include "mypal/screen/my_pal_screen.h"

my_pal_t* my_pal_create(const my_allocator_t* allocator) {
  return my_pal_screen_create(allocator);
}
