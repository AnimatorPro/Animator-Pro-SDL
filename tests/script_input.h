/* script_input.h - a scripted input driver for headless tests.
 *
 * install_driver() replaces the input driver with one that plays a list of
 * steps.  Each read of the driver (one poll of the input loop) feeds the next
 * step: its probe runs first, so it sees the screen as the earlier steps left
 * it, then the mouse moves to x,y (pencel coordinates) with the step's
 * buttons down, and a non-zero key is typed (icb.inkey, KEYHIT).  When the
 * steps run out the mouse stays where the last one left it and no key is
 * typed.  remove_driver() puts the real driver back.
 */
#ifndef SCRIPT_INPUT_H
#define SCRIPT_INPUT_H

#include <stdbool.h>

#include "stdtypes.h"

typedef struct {
	SHORT x, y;
	LONG buttons;
	void (*probe)(void);
	USHORT key; /* key code typed on this step, 0 for none */
} Input_step;

/* Replace the input driver with one that plays steps, starting held at
 * x,y with no buttons, mouse coordinates relative to the pencel. */
void install_driver(SHORT x, SHORT y, const Input_step* steps, int count);

/* Put the driver install_driver() replaced back (nothing if none). */
void remove_driver(void);

/* Steps not yet fed to the input loop. */
int script_steps_left(void);

#endif
