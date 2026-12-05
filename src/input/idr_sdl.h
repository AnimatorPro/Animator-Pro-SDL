#ifndef IDR_SDL_H
#define IDR_SDL_H

#include "stdtypes.h"

struct idriver;

extern Errcode init_sdl_idriver(struct idriver* idr);

/* Wait up to millis for input to arrive, without taking it. */
void pj_wait_input_event(int millis);

/* Sleep millis, whatever arrives. */
void pj_sleep_millis(int millis);

/* For tests: fn(millis) is either wait instead (NULL: the real one). */
void pj_set_input_wait_hook(void (*fn)(int millis));

#endif
