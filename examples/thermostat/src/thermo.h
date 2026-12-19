/* thermo.h -- the thermostat's logic, apart from its window, so tests can run it.
 *
 * The product comes in variants, picked when it's built (the project's targets):
 *   THERMO_BASIC  15 to 25 °C
 *   THERMO_PRO    5 to 30 °C, a boost button, and °F
 *
 * The room is simulated: it warms while the heating is on and cools towards
 * the outside while it's off.
 */
#ifndef THERMO_H
#define THERMO_H

#include <stddef.h>

typedef struct {
    double setpoint;      /* °C, what the user asked for */
    double room;          /* °C, now */
    double outside;       /* °C, what the room cools towards */
    int    heating;       /* the boiler is on */
    double boost_s;       /* pro: seconds of heating left, whatever the room says */
} thermo;

void   thermo_init(thermo *t);
double thermo_min(void);                          /* the variant's range */
double thermo_max(void);
void   thermo_set(thermo *t, double c);           /* clamped to the range, rounded to 0.5 */
int    thermo_control(thermo *t);                 /* decides heating (with 0.3 °C either side); returns it */
void   thermo_tick(thermo *t, double seconds);    /* the room changes, then control runs */
void   thermo_boost(thermo *t, double seconds);   /* pro: heat for this long; does nothing in basic */
double thermo_to_f(double c);
void   thermo_format(double c, int fahrenheit, char *out, size_t n);   /* "21.5°C", "70.7°F" */
const char *thermo_variant(void);                  /* "basic" or "pro" */

#endif
