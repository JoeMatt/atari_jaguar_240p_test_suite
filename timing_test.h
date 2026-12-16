#ifndef TIMING_TEST
#define TIMING_TEST

#include <jagdefs.h>
#include <jagtypes.h>
#include <stdlib.h>
#include <string.h>
#include <interrupt.h>
#include <display.h>
#include <sprite.h>
#include <joypad.h>
#include <screen.h>

#include "common_assets.h"
#include "help.h"
#include "timing_core.h"

/* ---------------------------------------------------------------------------
 * Timing Test (68000 and blitter cost vs a real console)
 *
 * Times a handful of 68000 instructions and blitter modes on whatever
 * the suite is running on and prints each next to the figure measured
 * on real Jaguars, with the difference in percent. On a console the
 * rows should agree within a few percent; on an emulator, a clone or
 * an FPGA core the DIFF column shows how far its bus and blitter
 * timing are from the hardware.
 *
 * Reference figures: Budfolk's Atari Jaguar Almanac,
 * https://atari-jaguar.com, CC BY 4.0. See timing_core.c.
 *
 * Controls:
 *   A            -- measure again (the screen blanks while it runs)
 *   DOWN+OPTION  -- help
 *   OPTION       -- exit back to the Hardware menu
 * --------------------------------------------------------------------------- */

void TimingTest(void);

#endif
