/* thermo.c -- see thermo.h. */
#include "thermo.h"

#include <math.h>
#include <stdio.h>

#define BAND 0.3          /* hysteresis: on below setpoint - BAND, off above setpoint + BAND */
#define WARM 0.12         /* °C a second while heating */
#define LOSS 0.004        /* of the difference to outside, lost a second */

double thermo_min(void) {
#ifdef THERMO_PRO
    return 5;
#else
    return 15;
#endif
}

double thermo_max(void) {
#ifdef THERMO_PRO
    return 30;
#else
    return 25;
#endif
}

const char *thermo_variant(void) {
#ifdef THERMO_PRO
    return "pro";
#else
    return "basic";
#endif
}

void thermo_init(thermo *t) {
    t->setpoint = 20;
    t->room = 17;
    t->outside = 8;
    t->heating = 0;
    t->boost_s = 0;
    thermo_control(t);
}

void thermo_set(thermo *t, double c) {
    c = round(c * 2) / 2;
    if (c < thermo_min()) c = thermo_min();
    if (c > thermo_max()) c = thermo_max();
    t->setpoint = c;
}

int thermo_control(thermo *t) {
    if (t->boost_s > 0) t->heating = 1;
    else if (t->room < t->setpoint - BAND) t->heating = 1;
    else if (t->room > t->setpoint + BAND) t->heating = 0;
    return t->heating;                            /* in the band: carry on as before */
}

void thermo_tick(thermo *t, double seconds) {
    t->room += (t->outside - t->room) * LOSS * seconds;
    if (t->heating) t->room += WARM * seconds;
    if (t->boost_s > 0) t->boost_s = seconds >= t->boost_s ? 0 : t->boost_s - seconds;
    thermo_control(t);
}

void thermo_boost(thermo *t, double seconds) {
#ifdef THERMO_PRO
    t->boost_s = seconds;
    thermo_control(t);
#else
    (void)t; (void)seconds;
#endif
}

double thermo_to_f(double c) { return c * 9 / 5 + 32; }

void thermo_format(double c, int fahrenheit, char *out, size_t n) {
    snprintf(out, n, "%.1f\xC2\xB0%c", fahrenheit ? thermo_to_f(c) : c, fahrenheit ? 'F' : 'C');
}
