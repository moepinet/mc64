/*
 * geos.h - the pointer of GEOS, which a mouse of the host moves directly.
 *
 * GEOS needs an input driver for a mouse, and the oldest versions have no place for
 * one. But all of them keep the position of the pointer in the zero page, and the
 * interrupt that moves it with the joystick puts it back into its limits. So a
 * position written there is enough, and the pointer can follow the one of the host.
 * Only facts about the running system are used; nothing of it is part of this.
 */
#ifndef GEOS_H
#define GEOS_H

#include "c64.h"

/* 1 = GEOS is running and shows a pointer; x (0-319) and y (0-199) may be NULL */
int geos_pointer(const c64 *m, int *x, int *y);

/* Moves it, for a point outside of the screen to its edge. Buttons: joystick in port 1.
 * 0 = not possible in this cycle (an interrupt is running), try again. */
int geos_move_pointer(c64 *m, int x, int y);

#endif
