/* script_input.c - a scripted input driver for headless tests. */

#define INPUT_INTERNALS

#include <string.h>

#include "errcodes.h"
#include "idriver.h"
#include "input.h"
#include "jimk.h"
#include "pjbasics.h"
#include "wndo.h"

#include "script_input.h"

static const Input_step *script, *script_end;
static LONG drv_pos[3], drv_min[3], drv_max[3], drv_clipmax[3];
static UBYTE drv_flags[3];
static Idriver script_drv;
static Idriver* saved_drv;
static LONG saved_p[2], saved_q[2];
static Mouset saved_mset;
static procmouse_func saved_procmouse;
static bool driver_installed;

static Errcode script_input(Idriver* idr)
{
	idr->key_code = 0;
	if (script < script_end) {
		const Input_step* s = script++;

		if (s->probe != NULL) {
			s->probe();
		}
		idr->pos[0] = PENWNDO->x + s->x;
		idr->pos[1] = PENWNDO->y + s->y;
		idr->buttons = s->buttons;
		idr->key_code = s->key;
	}
	return Success;
}

static Idr_library script_lib = {NULL, NULL, script_input, NULL};

void install_driver(SHORT x, SHORT y, const Input_step* steps, int count)
{
	int i;

	memset(&script_drv, 0, sizeof(script_drv));
	script_drv.lib = &script_lib;
	script_drv.channel_count = 2;
	script_drv.does_keys = 1;
	script_drv.pos = drv_pos;
	script_drv.min = drv_min;
	script_drv.max = drv_max;
	script_drv.clipmax = drv_clipmax;
	script_drv.flags = drv_flags;
	for (i = 0; i < 2; i++) {
		drv_min[i] = 0;
		drv_max[i] = drv_clipmax[i] = 4000;
		saved_p[i] = icb.p[i];
		saved_q[i] = icb.q[i];
		icb.p[i] = icb.q[i] = 1;
	}
	drv_pos[0] = PENWNDO->x + x;
	drv_pos[1] = PENWNDO->y + y;
	saved_drv = icb.idriver;
	saved_mset = icb.mset;
	saved_procmouse = icb.procmouse;
	icb.idriver = &script_drv;
	icb.procmouse = NULL;
	icb.mset.oset.x = PENWNDO->x;
	icb.mset.oset.y = PENWNDO->y;
	driver_installed = true;
	script = NULL;
	script_end = NULL;
	check_input(ANY_INPUT);
	script = steps;
	script_end = steps + count;
}

void remove_driver(void)
{
	int i;

	if (!driver_installed) {
		return;
	}
	icb.idriver = saved_drv;
	icb.mset = saved_mset;
	icb.procmouse = saved_procmouse;
	for (i = 0; i < 2; i++) {
		icb.p[i] = saved_p[i];
		icb.q[i] = saved_q[i];
	}
	driver_installed = false;
	script = script_end = NULL;
}

int script_steps_left(void)
{
	return driver_installed && script != NULL ? (int)(script_end - script) : 0;
}
