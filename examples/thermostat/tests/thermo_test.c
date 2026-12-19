/* thermo_test.c -- the thermostat's logic, tested with hxci's hxtests.h.
 *
 * `hxide test` runs each test in its own process, dependencies first.
 * simulate_a_day writes its log to its own folder; the tests that need it
 * read it from there, and are BLOCKED (not run) if it fails.
 */
#define HXTESTS_IMPLEMENTATION
#include "hxtests.h"
#include "thermo.h"

#include <stdio.h>
#include <string.h>

HXTEST(range_is_the_variants)
{
#ifdef THERMO_PRO
    HXCHECK_EQ_STR(thermo_variant(), "pro");
    HXCHECK_NEAR(thermo_min(), 5, 1e-9);
    HXCHECK_NEAR(thermo_max(), 30, 1e-9);
#else
    HXCHECK_EQ_STR(thermo_variant(), "basic");
    HXCHECK_NEAR(thermo_min(), 15, 1e-9);
    HXCHECK_NEAR(thermo_max(), 25, 1e-9);
#endif
}

HXTEST(setpoint_is_clamped_and_rounded, .deps = { "range_is_the_variants" })
{
    thermo t;
    thermo_init(&t);
    thermo_set(&t, 21.3);
    HXCHECK_NEAR(t.setpoint, 21.5, 1e-9);
    thermo_set(&t, 100);
    HXCHECK_NEAR(t.setpoint, thermo_max(), 1e-9);
    thermo_set(&t, -40);
    HXCHECK_NEAR(t.setpoint, thermo_min(), 1e-9);
}

HXTEST(heats_below_and_stops_above)
{
    thermo t;
    thermo_init(&t);
    t.setpoint = 20;
    t.room = 19.5;
    HXCHECK_EQ_INT(thermo_control(&t), 1);
    t.room = 20.1;                                 /* inside the band: keeps heating */
    HXCHECK_EQ_INT(thermo_control(&t), 1);
    t.room = 20.4;
    HXCHECK_EQ_INT(thermo_control(&t), 0);
    t.room = 19.9;                                 /* inside the band: stays off */
    HXCHECK_EQ_INT(thermo_control(&t), 0);
}

HXTEST(formats_both_units)
{
    char s[32];
    thermo_format(21.5, 0, s, sizeof s);
    HXCHECK_EQ_STR(s, "21.5\xC2\xB0" "C");
    thermo_format(21.5, 1, s, sizeof s);
    HXCHECK_EQ_STR(s, "70.7\xC2\xB0" "F");
}

/* a day, written a minute a line as minute,room,heating to day.csv in this test's folder */
HXTEST(simulate_a_day, .deps = { "heats_below_and_stops_above" }, .outputs = 1, .timeout_ms = 5000)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/day.csv", hxtests_dir());
    FILE *f = fopen(path, "w");
    HXREQUIRE(f != NULL);
    thermo t;
    thermo_init(&t);
    for (int minute = 0; minute < 24 * 60; minute++) {
        for (int step = 0; step < 6; step++) thermo_tick(&t, 10);   /* ten seconds at a time */
        fprintf(f, "%d,%.3f,%d\n", minute, t.room, t.heating);
    }
    fclose(f);
}

/* reads simulate_a_day's log: once warm, the room stays near the setpoint */
HXTEST(holds_the_setpoint, .deps = { "simulate_a_day" })
{
    char path[1024], line[64];
    snprintf(path, sizeof path, "%s/day.csv", hxtests_dep_dir("simulate_a_day"));
    FILE *f = fopen(path, "r");
    HXREQUIRE(f != NULL);
    double lo = 1e9, hi = -1e9;
    int rows = 0, minute, heating;
    double room;
    while (fgets(line, sizeof line, f) && sscanf(line, "%d,%lf,%d", &minute, &room, &heating) == 3) {
        rows++;
        if (minute < 60) continue;                 /* warming up */
        if (room < lo) lo = room;
        if (room > hi) hi = room;
    }
    fclose(f);
    HXCHECK_EQ_INT(rows, 24 * 60);
    hxtests_note("after the first hour the room stayed between %.2f and %.2f", lo, hi);
    HXCHECK(lo > 20 - 2);
    HXCHECK(hi < 20 + 2);
}

#ifdef THERMO_PRO
HXTEST(boost_heats_then_hands_back)
{
    thermo t;
    thermo_init(&t);
    t.room = 25;                                   /* warm enough already */
    thermo_control(&t);
    HXCHECK_EQ_INT(t.heating, 0);
    thermo_boost(&t, 120);
    HXCHECK_EQ_INT(t.heating, 1);
    thermo_tick(&t, 60);
    HXCHECK_EQ_INT(t.heating, 1);
    thermo_tick(&t, 60);                           /* boost over: the room is too warm, so off */
    HXCHECK_EQ_INT(t.heating, 0);
}
#endif

HXTESTS_MAIN()
