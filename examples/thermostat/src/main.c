/* main.c -- the thermostat's window, drawn with hxui.
 *
 * Up and Down (or the - and + buttons) change the setpoint; Esc closes it.
 * The pro variant adds Boost (heat for a while whatever the room says) and
 * a °C/°F switch. The room is simulated at 4 seconds a quarter second.
 *
 * Runs on Linux (X11) and Windows: the project's targets pick the platform.
 */
#include "hxui.h"
#include "thermo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BG     HXU_RGB(24, 27, 34)
#define CARD   HXU_RGB(34, 38, 48)
#define TEXT   HXU_RGB(235, 238, 245)
#define DIM    HXU_RGB(140, 146, 160)
#define HEAT   HXU_RGB(255, 120, 70)
#define ACCENT HXU_RGB(90, 160, 255)

enum { B_DOWN, B_UP, B_BOOST, B_UNITS };
#define TICK_US 250000                 /* the room is simulated four times a second... */
#define TICK_S  4.0                    /* ...at 4 seconds a time */

static hxu *ui;
static hxu_font *font;
static hxu_evt EV_CLICK;
static hxu_surface *root;
static thermo T;
static hxu_surface *buttons[4];
static int nbuttons;
static int fahrenheit;

/* ---- text ---------------------------------------------------------------------- */
static void load_font(void) {
    static const char *paths[] = { "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf",
                                   "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
                                   "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", NULL };
    const char *path = getenv("HXU_FONT");
    FILE *f = path ? fopen(path, "rb") : NULL;
    for (int i = 0; !f && paths[i]; i++) f = fopen(paths[i], "rb");
    if (!f) { fprintf(stderr, "thermostat: no font found (set HXU_FONT to a .ttf)\n"); return; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    static char *ttf;                  /* hxui keeps a pointer to the bytes */
    ttf = malloc((size_t)n);
    if (ttf && fread(ttf, 1, (size_t)n, f) == (size_t)n) font = hxu_font_new(ui, ttf, (size_t)n, 0);
    fclose(f);
}

/* text centred on x, its baseline at y */
static void centred(hxu_canvas *c, hxu_unit size, hxu_unit x, hxu_unit y, const char *t, hxu_color col) {
    if (!font) return;
    hxu_text_metrics m = hxu_text_measure(font, size, t, -1);
    hxu_draw_text(c, font, size, x - m.width / 2, y, t, -1, col);
}

/* ---- buttons ------------------------------------------------------------------- */
typedef struct { int id, hover, down; const char *text; } button;

static void draw_button(hxu_surface *s, hxu_canvas *c) {
    button *b = hxu_user(s);
    hxu_rect r = hxu_bounds(s);
    int lit = b->id == B_BOOST && T.boost_s > 0;
    hxu_color fill = b->down ? HXU_RGB(60, 66, 82) : b->hover ? HXU_RGB(52, 58, 72) : CARD;
    hxu_fill(c, r, HXU_DP(10), lit ? HEAT : fill);
    hxu_stroke(c, r, HXU_DP(10), HXU_DP(1), b->hover ? ACCENT : HXU_RGB(60, 66, 82));
    const char *t = b->id == B_UNITS ? (fahrenheit ? "\xC2\xB0" "F" : "\xC2\xB0" "C") : b->text;
    if (font) {
        hxu_unit size = b->id <= B_UP ? HXU_DP(28) : HXU_DP(15);
        hxu_text_metrics m = hxu_text_measure(font, size, t, -1);
        hxu_draw_text(c, font, size, (r.w - m.width) / 2, (r.h + m.ascent - m.descent) / 2, t, -1, TEXT);
    }
}

static int on_button(hxu_surface *s, hxu_event *e) {
    button *b = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    switch (e->type) {
    case HXU_EV_ENTER: b->hover = 1; hxu_invalidate(s); break;
    case HXU_EV_LEAVE: b->hover = 0; hxu_invalidate(s); break;
    case HXU_EV_POINTER_DOWN: b->down = 1; hxu_invalidate(s); return 1;
    case HXU_EV_POINTER_UP: {
        hxu_pointer *p = e->data;
        hxu_rect r = hxu_bounds(s);
        b->down = 0;
        hxu_invalidate(s);
        if (p->x >= 0 && p->y >= 0 && p->x < r.w && p->y < r.h) hxu_emit(s, EV_CLICK, &b->id, sizeof b->id);
        return 1;
    }
    }
    return 0;
}

static void add_button(const char *name, int id, const char *text, hxu_anchor a, hxu_unit l, hxu_unit t, hxu_unit r, hxu_unit bt) {
    button *b = calloc(1, sizeof *b);
    b->id = id;
    b->text = text;
    buttons[nbuttons++] = hxu_surface_new(root, &(hxu_surface_desc){ .name = name, .anchor = a, .l = l, .t = t, .r = r, .b = bt,
                                               .draw = draw_button, .on = on_button, .user = b });
}

/* ---- the window ---------------------------------------------------------------- */
static void draw(hxu_surface *s, hxu_canvas *c) {
    hxu_rect r = hxu_bounds(s);
    hxu_fill(c, r, 0, BG);
    char line[64], room[32];
    snprintf(line, sizeof line, "Thermostat %s", thermo_variant());
    centred(c, HXU_DP(15), r.w / 2, HXU_DP(36), line, DIM);

    hxu_unit cy = r.h / 2 - HXU_DP(20);           /* the setpoint, big, in a ring that's orange while heating */
    hxu_unit d = HXU_DP(180);
    hxu_rect ring = { r.w / 2 - d / 2, cy - d / 2, d, d };
    hxu_fill(c, ring, d / 2, CARD);
    hxu_stroke(c, ring, d / 2, HXU_DP(4), T.heating ? HEAT : HXU_RGB(60, 66, 82));
    thermo_format(T.setpoint, fahrenheit, line, sizeof line);
    centred(c, HXU_DP(40), r.w / 2, cy + HXU_DP(14), line, TEXT);
    centred(c, HXU_DP(13), r.w / 2, cy + HXU_DP(44), T.boost_s > 0 ? "boost" : T.heating ? "heating" : "idle",
            T.heating ? HEAT : DIM);

    thermo_format(T.room, fahrenheit, room, sizeof room);
    snprintf(line, sizeof line, "Room %s", room);
    centred(c, HXU_DP(17), r.w / 2, cy + d / 2 + HXU_DP(40), line, TEXT);
}

static void redraw(void) {
    hxu_invalidate(root);
    for (int i = 0; i < nbuttons; i++) hxu_invalidate(buttons[i]);
}

static void set(double c) {
    thermo_set(&T, c);
    thermo_control(&T);
    hxu_invalidate(root);
}

static int on(hxu_surface *s, hxu_event *e) {
    (void)s;
    if (e->type == EV_CLICK && e->phase == HXU_PHASE_BUBBLE) {
        switch (*(int *)e->data) {
        case B_DOWN: set(T.setpoint - 0.5); break;
        case B_UP: set(T.setpoint + 0.5); break;
        case B_BOOST: thermo_boost(&T, T.boost_s > 0 ? 0 : 120); break;
        case B_UNITS: fahrenheit = !fahrenheit; break;
        }
        redraw();
    } else if (e->type == HXU_EV_KEY_DOWN) {
        uint32_t k = ((hxu_key *)e->data)->key;
        if (k == HXU_KEY_UP) set(T.setpoint + 0.5);
        else if (k == HXU_KEY_DOWN) set(T.setpoint - 0.5);
        else if (k == HXU_KEY_ESCAPE) hxu_quit(ui, 0);
    } else if (e->type == HXU_EV_WAKE) {                /* the simulation's clock */
        thermo_tick(&T, TICK_S);
        redraw();
        hxu_wake_at(ui, hxu_time_us(ui) + TICK_US);
    }
    return 0;
}

int main(void) {
    thermo_init(&T);
    ui = hxu_open(&(hxu_desc){ .title = "Thermostat", .width = HXU_DP(340), .height = HXU_DP(460), .background = BG });
    if (!ui) { fprintf(stderr, "thermostat: no display\n"); return 1; }
    EV_CLICK = hxu_event_id(ui, "button.click");
    load_font();
    root = hxu_root(ui);
    hxu_set_draw(root, draw);
    hxu_set_handler(root, on);
    hxu_set_flags(root, HXU_FOCUSABLE, 0);
    hxu_focus(root);
    hxu_unit mid = HXU_DP(-20);                     /* beside the ring */
    add_button("down", B_DOWN, "\xE2\x88\x92", HXU_PIN(0, 0.5), HXU_DP(14), mid - HXU_DP(26), HXU_DP(66), mid + HXU_DP(26));
    add_button("up", B_UP, "+", HXU_PIN(1, 0.5), HXU_DP(-66), mid - HXU_DP(26), HXU_DP(-14), mid + HXU_DP(26));
#ifdef THERMO_PRO
    add_button("boost", B_BOOST, "Boost", HXU_PIN(0.5, 1), HXU_DP(-150), HXU_DP(-64), HXU_DP(-8), HXU_DP(-20));
    add_button("units", B_UNITS, NULL, HXU_PIN(0.5, 1), HXU_DP(8), HXU_DP(-64), HXU_DP(150), HXU_DP(-20));
#endif
    hxu_wake_at(ui, hxu_time_us(ui) + TICK_US);
    int code = hxu_run(ui);
    hxu_close(ui);
    return code;
}
