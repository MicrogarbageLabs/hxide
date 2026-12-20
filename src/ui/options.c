/* options.c -- Build Options: the project file's build settings as a form.
 *
 * Across the top, where a setting goes: the whole project (the top of the
 * file), one of its targets, or one of its configurations. Below, a field for
 * each key that place takes, showing what the file says there. Apply or OK
 * writes only the keys that changed, each into its own section, keeping the
 * file's spacing and comments (proj_text_set), then reads the project again.
 * If the project file then doesn't load, the old text goes back and the error
 * is shown. At the bottom: the compile and link commands in effect for the
 * loaded target and the configuration in view.
 */
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W        HXU_DP(720)
#define TITLE_H  HXU_DP(34)
#define CHIPS_H  HXU_DP(52)
#define ROW_H    HXU_DP(30)
#define LABEL_W  HXU_DP(176)
#define EFFECT_H HXU_DP(92)
#define BTNS_H   HXU_DP(44)

enum { TOP = 1, TGT = 2, CFG = 4 };

static const struct { const char *key, *label, *hint; int where; } KEYS[] = {
    { "name",     "Program name",      "what's built is called this",                  TOP | TGT },
    { "defines",  "Defines",           "NAME or NAME=VALUE, a space between",         TOP | TGT | CFG },
    { "incdir",   "Include folders",   "folders, from the project's root",            TOP | TGT },
    { "cflags",   "C and C++ flags",   "-Wall -O2 ...",                               TOP | TGT | CFG },
    { "cxxflags", "C++ only flags",    "-fno-exceptions ...",                         TOP | TGT | CFG },
    { "ldflags",  "Link flags",        "-static -Wl,... ",                            TOP | TGT | CFG },
    { "libs",     "Libraries",         "m pthread (each one is -l)",                  TOP | TGT | CFG },
    { "std.c",    "C standard",        "c99, c17 ...",                                         TOP | TGT },
    { "std.cxx",  "C++ standard",      "c++20",                                       TOP | TGT },
    { "cc",       "C compiler",        "clang, gcc, x86_64-w64-mingw32-gcc ...",      TOP | TGT },
    { "cxx",      "C++ compiler",      "clang++, g++ ...",                            TOP | TGT },
    { "kind",     "Kind",              "exe, lib (static) or shared",                 TOP | TGT },
    { "args",     "Program arguments", "what the program is given when it's debugged", TOP | TGT },
    { "env",      "Environment",       "NAME=VALUE ... for the tests and the program debugged", TOP | TGT },
};
#define NKEYS ((int)(sizeof KEYS / sizeof KEYS[0]))

typedef struct { char *label, *section; int kind; hxu_rect r; int missing; } scope;

static struct {
    int     open;
    scope  *sc;
    int     nsc, cur, hover;          /* hover: a chip (0..), or -2 Cancel, -3 Apply, -4 OK */
    char  **orig, **edit;             /* [scope * NKEYS + key]: what the file says; what's typed (NULL: untouched) */
    field   f[NKEYS];
    hxu_surface *fs[NKEYS];
    char    hints[NKEYS][200];      /* a target's empty field: what the whole project says there */
    char    msg[600];
    int     msg_bad;
    hxu_surface *prev_focus;
} O = { .hover = -1 };

static hxu_surface *scrim, *box;

static int shows(int k) { return (KEYS[k].where & O.sc[O.cur].kind) != 0; }

static void field_set(app *a, int k, const char *text) {
    ed_free(&O.f[k].ed);
    ed_init(&O.f[k].ed);
    if (text && *text) ed_insert(&O.f[k].ed, text, strlen(text));
    ed_set_cursor(&O.f[k].ed, (epos){ 0, 0 }, 0);
    O.f[k].x = 0;
    (void)a;
}

static const char *value_of(int s, int k) {
    const char *e = O.edit[s * NKEYS + k];
    return e ? e : O.orig[s * NKEYS + k] ? O.orig[s * NKEYS + k] : "";
}

/* fields at their rows: the ones this scope takes, the rest hidden */
static void layout(app *a) {
    hxu_unit y = TITLE_H + CHIPS_H;
    for (int k = 0; k < NKEYS; k++) {
        if (!shows(k)) { hxu_set_flags(O.fs[k], HXU_HIDDEN, 0); continue; }
        hxu_set_flags(O.fs[k], 0, HXU_HIDDEN);
        hxu_set_anchor(O.fs[k], (hxu_anchor){ 0, 0, 65536, 0 }, LABEL_W + HXU_DP(14), y + HXU_DP(3), -HXU_DP(14), y + ROW_H - HXU_DP(3));
        field_set(a, k, value_of(O.cur, k));
        const char *top = value_of(0, k);
        if (O.sc[O.cur].kind == TGT && *top) {
            int list = strcmp(KEYS[k].key, "std.c") && strcmp(KEYS[k].key, "std.cxx") && strcmp(KEYS[k].key, "cc")
                    && strcmp(KEYS[k].key, "cxx") && strcmp(KEYS[k].key, "kind") && strcmp(KEYS[k].key, "name");
            snprintf(O.hints[k], sizeof O.hints[k], "%s: %s", list ? "adds to the whole project's" : "the whole project's", top);
            O.f[k].hint = O.hints[k];
        } else O.f[k].hint = KEYS[k].hint;
        y += ROW_H;
    }
    if (O.sc[O.cur].missing) y += HXU_DP(22);       /* the note under the fields */
    hxu_unit h = y + HXU_DP(8) + EFFECT_H + BTNS_H;
    hxu_unit top = HXU_DP(60);
    hxu_set_anchor(box, (hxu_anchor){ 32768, 0, 32768, 0 }, -W / 2, top, W / 2, top + h);
    hxu_invalidate(box);
    for (int k = 0; k < NKEYS; k++) hxu_invalidate(O.fs[k]);
}

static void free_state(void) {
    for (int i = 0; i < O.nsc; i++) { free(O.sc[i].label); free(O.sc[i].section); }
    for (int i = 0; i < O.nsc * NKEYS; i++) { free(O.orig[i]); free(O.edit[i]); }
    free(O.sc); free(O.orig); free(O.edit);
    O.sc = NULL; O.orig = O.edit = NULL; O.nsc = 0;
}

static void join(buf *b, const strv *v) {
    for (int i = 0; i < v->n; i++) {
        int q = strchr(v->v[i], ' ') != NULL;
        buf_addf(b, "%s%s%s%s", b->n ? " " : "", q ? "\"" : "", v->v[i], q ? "\"" : "");
    }
}

/* what the file says, for every scope; a config with no section shows what it gets anyway ([debug]'s -O0 -g3) */
static void read_file_values(app *a) {
    const project *p = &a->w->proj;
    char *text = read_file(p->file, NULL);
    for (int s = 0; s < O.nsc; s++) {
        O.sc[s].missing = 0;
        for (int k = 0; k < NKEYS; k++) {
            free(O.orig[s * NKEYS + k]);
            O.orig[s * NKEYS + k] = text ? proj_text_value(text, O.sc[s].section, KEYS[k].key) : NULL;
        }
        if (O.sc[s].kind != CFG || !text) continue;
        int any = 0;
        for (int k = 0; k < NKEYS; k++) any |= O.orig[s * NKEYS + k] != NULL;
        const flagset *f = proj_config(p, O.sc[s].section + 7);
        if (any || !f) continue;
        if (proj_text_has(text, O.sc[s].section)) continue;
        O.sc[s].missing = 1;                       /* show its built-in flags, and write them with any change */
        const strv *v[] = { &f->defines, NULL, &f->cflags, &f->cxxflags, &f->ldflags, &f->libs };
        for (int k = 0; k < 6; k++) {
            if (!v[k] || !v[k]->n) continue;
            buf b = { 0 };
            join(&b, v[k]);
            buf_add(&b, "", 0);
            O.orig[s * NKEYS + k] = b.s;
        }
    }
    free(text);
}

static void trim_copy(char **dst, const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    free(*dst);
    *dst = xprintf("%.*s", (int)n, s);
}

static void changed(app *a, field *f) {
    int k = (int)(f - O.f);
    char *t = ed_text(&f->ed, NULL);
    trim_copy(&O.edit[O.cur * NKEYS + k], t);
    free(t);
    O.msg[0] = 0;
    hxu_invalidate(box);
    (void)a;
}

static int dirty(void) {
    for (int i = 0; i < O.nsc * NKEYS; i++)
        if (O.edit[i] && strcmp(O.edit[i], O.orig[i] ? O.orig[i] : "")) return 1;
    return 0;
}

static void say(int bad, const char *fmt, const char *arg) {
    snprintf(O.msg, sizeof O.msg, fmt, arg);
    O.msg_bad = bad;
    hxu_invalidate(box);
}

/* 0: written and read again (or nothing to write) */
static int apply(app *a) {
    if (!dirty()) return 0;
    const char *file = a->w->proj.file;
    char *old = read_file(file, NULL);
    if (!old) { say(1, "can't read %s", file); return -1; }
    char *text = xstrdup(old);
    for (int s = 0; s < O.nsc; s++) {
        int scope_dirty = 0;
        for (int k = 0; k < NKEYS; k++) {
            const char *e = O.edit[s * NKEYS + k];
            scope_dirty |= e && strcmp(e, O.orig[s * NKEYS + k] ? O.orig[s * NKEYS + k] : "");
        }
        if (!scope_dirty) continue;
        for (int k = 0; k < NKEYS; k++) {
            if (!(KEYS[k].where & O.sc[s].kind)) continue;
            const char *e = O.edit[s * NKEYS + k], *was = O.orig[s * NKEYS + k] ? O.orig[s * NKEYS + k] : "";
            /* a config with no section yet gets what it showed too: writing [debug] drops its built-in flags */
            if (!(e && strcmp(e, was)) && !(O.sc[s].missing && *was)) continue;
            char *n = proj_text_set(text, O.sc[s].section, KEYS[k].key, e ? e : was);
            free(text);
            text = n;
        }
    }
    int rc = 0;
    if (strcmp(text, old)) {
        if (write_file(file, text, strlen(text))) { say(1, "can't write %s", file); rc = -1; }
        else {
            project chk;                                /* does it load? if not, put the file back as it was */
            char err[1024];
            if (proj_load_target(file, a->w->proj.target, &chk, err, sizeof err)) {
                write_file(file, old, strlen(old));
                const char *base = strrchr(file, '/');
                size_t fl = strlen(file);
                char why[500];                          /* "/long/path/x.hxproj:9: ..." as "x.hxproj:9: ..." */
                snprintf(why, sizeof why, "%.80s%.400s", !strncmp(err, file, fl) && base ? base + 1 : "", !strncmp(err, file, fl) ? err + fl : err);
                say(1, "not saved: %s", why);
                rc = -1;
            } else {
                proj_free(&chk);
                char *t = a->w->proj.target ? xstrdup(a->w->proj.target) : NULL;
                rc = app_set_target(a, t);
                free(t);
            }
        }
    }
    free(text);
    free(old);
    if (!rc) {
        for (int i = 0; i < O.nsc * NKEYS; i++) { free(O.edit[i]); O.edit[i] = NULL; }
        read_file_values(a);
        layout(a);
        say(0, "saved to %s; the project is read again", strrchr(file, '/') ? strrchr(file, '/') + 1 : file);
        app_status(a, DIAG_OK, "build options saved (build to bring clangd and the debugger up to date)");
    }
    return rc;
}

void options_close(app *a) {
    if (!O.open) return;
    O.open = 0;
    hxu_set_flags(scrim, HXU_HIDDEN, 0);
    hxu_focus(O.prev_focus ? O.prev_focus : a->code_body);
    free_state();
}

int options_is_open(app *a) { (void)a; return O.open; }

static void pick(app *a, int s) {
    if (s < 0 || s >= O.nsc || s == O.cur) return;
    O.cur = s;
    layout(a);
    for (int k = 0; k < NKEYS; k++) if (shows(k)) { hxu_focus(O.fs[k]); break; }
}

void options_open(app *a) {
    if (O.open) return;
    if (a->w->proj.cargo) { app_status(a, DIAG_WARNING, "a Rust project's build options are cargo's: edit Cargo.toml"); return; }
    menu_close(a);
    const project *p = &a->w->proj;
    O.nsc = 1 + p->targets.n + p->nconfigs;
    O.sc = xmalloc(sizeof *O.sc * (size_t)O.nsc);
    memset(O.sc, 0, sizeof *O.sc * (size_t)O.nsc);
    O.orig = xmalloc(sizeof(char *) * (size_t)(O.nsc * NKEYS));
    O.edit = xmalloc(sizeof(char *) * (size_t)(O.nsc * NKEYS));
    memset(O.orig, 0, sizeof(char *) * (size_t)(O.nsc * NKEYS));
    memset(O.edit, 0, sizeof(char *) * (size_t)(O.nsc * NKEYS));
    int n = 0;
    O.sc[n++] = (scope){ xstrdup("Whole project"), NULL, TOP, { 0 }, 0 };
    O.cur = 0;
    for (int i = 0; i < p->targets.n; i++) {
        if (p->target && !strcmp(p->target, p->targets.v[i])) O.cur = n;
        O.sc[n++] = (scope){ xstrdup(p->targets.v[i]), xprintf("target %s", p->targets.v[i]), TGT, { 0 }, 0 };
    }
    for (int i = 0; i < p->nconfigs; i++)
        O.sc[n++] = (scope){ xstrdup(p->configs[i].name), xprintf("config %s", p->configs[i].name), CFG, { 0 }, 0 };
    read_file_values(a);
    O.open = 1;
    O.msg[0] = 0;
    O.hover = -1;
    O.prev_focus = hxu_focused(a->ui);
    hxu_set_flags(scrim, 0, HXU_HIDDEN);
    hxu_raise(scrim);
    layout(a);
    for (int k = 0; k < NKEYS; k++) if (shows(k)) { hxu_focus(O.fs[k]); break; }
    caret_kick(a);
}

/* ---- drawing ------------------------------------------------------------------------------ */

static void chips(app *a, hxu_rect b) {         /* where each scope's chip is: the project, targets, configs */
    hxu_unit x = HXU_DP(14), y = TITLE_H + HXU_DP(18), h = HXU_DP(24);
    int kind = 0;
    for (int s = 0; s < O.nsc; s++) {
        if (s && O.sc[s].kind != kind) x += HXU_DP(14);
        kind = O.sc[s].kind;
        hxu_unit w = text_width(a->sans, HXU_DP(12), O.sc[s].label) + HXU_DP(20);
        if (x + w > b.w - HXU_DP(14)) w = b.w - HXU_DP(14) - x;   /* many targets: squeezed, not lost */
        O.sc[s].r = (hxu_rect){ x, y, w > HXU_DP(24) ? w : HXU_DP(24), h };
        x += O.sc[s].r.w + HXU_DP(6);
    }
}

static void button_rects(app *a, hxu_rect b, hxu_rect *r) {   /* Cancel, Apply, OK */
    hxu_unit y = b.h - BTNS_H + HXU_DP(8), h = BTNS_H - HXU_DP(16);
    const char *lab[3] = { "Cancel", "Apply", "OK" };
    hxu_unit x = b.w - HXU_DP(14);
    for (int i = 2; i >= 0; i--) {
        hxu_unit w = text_width(a->sans, a->fs, lab[i]) + HXU_DP(30);
        x -= w;
        r[i] = (hxu_rect){ x, y, w, h };
        x -= HXU_DP(8);
    }
}

/* the compile and link commands in effect: the loaded target, and the config in view (else the one picked) */
static void effect(app *a, buf *cc, buf *ld, char *what, size_t n) {
    const project *p = &a->w->proj;
    const char *cfgname = O.sc[O.cur].kind == CFG ? O.sc[O.cur].label : a->w->config;
    const flagset *f = proj_config(p, cfgname);
    snprintf(what, n, "In effect for %s%s%s (as saved):", p->target ? p->target : "", p->target ? " / " : "", cfgname);
    buf_addf(cc, "%s -std=%s", p->cc, p->std_c);
    strv v = { 0 };
    sv_append(&v, &p->base.cflags);
    if (f) sv_append(&v, &f->cflags);
    for (int i = 0; i < p->base.defines.n; i++) sv_push_own(&v, xprintf("-D%s", p->base.defines.v[i]));
    if (f) for (int i = 0; i < f->defines.n; i++) sv_push_own(&v, xprintf("-D%s", f->defines.v[i]));
    for (int i = 0; i < p->incdirs.n; i++) sv_push_own(&v, xprintf("-I%s", p->incdirs.v[i]));
    for (int i = 0; i < v.n; i++) buf_addf(cc, " %s", v.v[i]);
    buf_adds(cc, " -c FILE.c");
    sv_free(&v);
    buf_addf(ld, "%s", p->cc);
    sv_append(&v, &p->base.ldflags);
    if (f) sv_append(&v, &f->ldflags);
    for (int i = 0; i < v.n; i++) buf_addf(ld, " %s", v.v[i]);
    buf_adds(ld, " OBJECTS -o PROGRAM");
    sv_free(&v);
    for (int i = 0; i < p->base.libs.n; i++) buf_addf(ld, " -l%s", p->base.libs.v[i]);
    if (f) for (int i = 0; i < f->libs.n; i++) buf_addf(ld, " -l%s", f->libs.v[i]);
}

/* text that fits in w, ending in "..." if it didn't */
static void fit_text(app *a, hxu_canvas *c, hxu_font *font, hxu_unit fs, hxu_unit x, hxu_unit y, hxu_unit w, const char *t, hxu_color col) {
    int n = (int)strlen(t);
    if (text_width(font, fs, t) <= w) { hxu_draw_text(c, font, fs, x, y, t, n, col); return; }
    while (n > 0) {
        char *s = xprintf("%.*s...", n, t);
        int ok = text_width(font, fs, s) <= w;
        if (ok) hxu_draw_text(c, font, fs, x, y, s, -1, col);
        free(s);
        if (ok) return;
        n -= n > 40 ? 8 : 1;
    }
    (void)a;
}

static void box_draw(hxu_surface *s, hxu_canvas *c) {
    app *a = hxu_user(s);
    hxu_rect b = hxu_bounds(s);
    hxu_fill(c, b, HXU_DP(8), 0xFF2F3135u);
    hxu_stroke(c, b, HXU_DP(8), HXU_DP(1), 0xFF4A4D52u);
    char t[300];
    snprintf(t, sizeof t, "Build Options: %s", a->w->proj.name);
    hxu_draw_text(c, a->sans, a->fs, HXU_DP(14), HXU_DP(22), t, -1, C_TEXT);
    const char *where = O.sc[O.cur].kind == TOP ? "the top of the project file: every target and configuration"
                      : O.sc[O.cur].kind == TGT ? "[target] section: adds to the whole project's lists, replaces its single values"
                      : "[config] section: flags for this configuration only";
    hxu_unit ww = text_width(a->sans, HXU_DP(11), where);
    hxu_draw_text(c, a->sans, HXU_DP(11), b.w - HXU_DP(14) - ww, HXU_DP(22), where, -1, C_FAINT);

    chips(a, b);
    const char *caps[] = { NULL, "project", "targets", NULL, "configurations" };
    int kind = 0;
    for (int i = 0; i < O.nsc; i++) {
        scope *sc = &O.sc[i];
        if (sc->kind != kind) { hxu_draw_text(c, a->sans, HXU_DP(10), sc->r.x, sc->r.y - HXU_DP(5), caps[sc->kind], -1, C_FAINT); kind = sc->kind; }
        int cur = i == O.cur, hov = i == O.hover;
        int edited = 0;
        for (int k = 0; k < NKEYS; k++) {
            const char *e = O.edit[i * NKEYS + k];
            edited |= e && strcmp(e, O.orig[i * NKEYS + k] ? O.orig[i * NKEYS + k] : "");
        }
        hxu_fill(c, sc->r, HXU_DP(12), cur ? C_ACCENT : hov ? C_HOVER : 0xFF3A3D42u);
        int active = (sc->kind == TGT && a->w->proj.target && !strcmp(sc->label, a->w->proj.target))
                  || (sc->kind == CFG && !strcmp(sc->label, a->w->config));
        hxu_unit fs = HXU_DP(12);
        fit_text(a, c, a->sans, fs, sc->r.x + HXU_DP(10), sc->r.y + (sc->r.h + a->ascent) / 2 - HXU_DP(2), sc->r.w - HXU_DP(14),
                 sc->label, cur ? 0xFFFFFFFFu : active ? C_TEXT : C_DIM);
        if (edited) hxu_fill_ellipse(c, (hxu_rect){ sc->r.x + sc->r.w - HXU_DP(9), sc->r.y + HXU_DP(3), HXU_DP(6), HXU_DP(6) }, C_CHANGED);
    }

    hxu_unit y = TITLE_H + CHIPS_H;
    for (int k = 0; k < NKEYS; k++) {
        if (!shows(k)) continue;
        const char *e = O.edit[O.cur * NKEYS + k], *was = O.orig[O.cur * NKEYS + k] ? O.orig[O.cur * NKEYS + k] : "";
        int ch = e && strcmp(e, was);
        hxu_draw_text(c, a->sans, a->fs, HXU_DP(14), y + (ROW_H + a->ascent) / 2 - HXU_DP(1), KEYS[k].label, -1, ch ? C_CHANGED : C_TEXT);
        hxu_draw_text(c, a->mono, HXU_DP(10), HXU_DP(14) + text_width(a->sans, a->fs, KEYS[k].label) + HXU_DP(6),
                      y + (ROW_H + a->ascent) / 2 - HXU_DP(1), KEYS[k].key, -1, C_FAINT);
        y += ROW_H;
    }
    if (O.sc[O.cur].missing) {
        hxu_draw_text(c, a->sans, HXU_DP(11), LABEL_W + HXU_DP(14), y + HXU_DP(14),
                      "No section for it in the file yet: these are its built-in flags. A change writes them all.", -1, C_FAINT);
        y += HXU_DP(22);
    }

    hxu_unit ey = y + HXU_DP(8);                     /* what's in effect */
    hxu_rect er = { HXU_DP(10), ey, b.w - HXU_DP(20), EFFECT_H - HXU_DP(8) };
    hxu_fill(c, er, HXU_DP(6), C_BG);
    buf cc = { 0 }, ld = { 0 };
    char what[200];
    effect(a, &cc, &ld, what, sizeof what);
    hxu_draw_text(c, a->sans, HXU_DP(11), er.x + HXU_DP(10), er.y + HXU_DP(17), what, -1, C_DIM);
    fit_text(a, c, a->mono, HXU_DP(11), er.x + HXU_DP(10), er.y + HXU_DP(40), er.w - HXU_DP(20), cc.s, C_TEXT);
    fit_text(a, c, a->mono, HXU_DP(11), er.x + HXU_DP(10), er.y + HXU_DP(62), er.w - HXU_DP(20), ld.s, C_TEXT);
    buf_free(&cc); buf_free(&ld);

    hxu_rect r[3];
    button_rects(a, b, r);
    if (O.msg[0]) fit_text(a, c, a->sans, HXU_DP(12), HXU_DP(14), r[0].y + (r[0].h + a->ascent) / 2 - HXU_DP(1),
                           r[0].x - HXU_DP(24), O.msg, O.msg_bad ? C_ERROR : C_OK);
    const char *lab[3] = { "Cancel", "Apply", "OK" };
    for (int i = 0; i < 3; i++) {
        int hov = O.hover == -2 - i, main = i == 2;
        hxu_fill(c, r[i], HXU_DP(5), main ? (hov ? 0xFF4A86F5u : C_ACCENT) : hov ? C_HOVER : 0xFF3A3D42u);
        hxu_unit w = text_width(a->sans, a->fs, lab[i]);
        hxu_draw_text(c, a->sans, a->fs, r[i].x + (r[i].w - w) / 2, r[i].y + (r[i].h + a->ascent) / 2 - HXU_DP(1), lab[i], -1,
                      main ? 0xFFFFFFFFu : i == 1 && !dirty() ? C_FAINT : C_TEXT);
    }
}

/* ---- input -------------------------------------------------------------------------------- */

static int hit(app *a, hxu_unit x, hxu_unit y) {
    hxu_rect b = hxu_bounds(box), r[3];
    chips(a, b);
    for (int s = 0; s < O.nsc; s++) {
        hxu_rect q = O.sc[s].r;
        if (x >= q.x && x < q.x + q.w && y >= q.y && y < q.y + q.h) return s;
    }
    button_rects(a, b, r);
    for (int i = 0; i < 3; i++)
        if (x >= r[i].x && x < r[i].x + r[i].w && y >= r[i].y && y < r[i].y + r[i].h) return -2 - i;
    return -1;
}

static void press(app *a, int what) {
    if (what >= 0) pick(a, what);
    else if (what == -2) options_close(a);
    else if (what == -3) apply(a);
    else if (what == -4 && !apply(a)) options_close(a);
}

static void next_field(app *a, int back) {
    hxu_surface *f = hxu_focused(a->ui);
    int at = -1;
    for (int k = 0; k < NKEYS; k++) if (O.fs[k] == f) at = k;
    for (int i = 1; i <= NKEYS; i++) {
        int k = ((at < 0 ? 0 : at) + (back ? -i : i) + NKEYS * 2) % NKEYS;
        if (shows(k)) { hxu_focus(O.fs[k]); caret_kick(a); return; }
    }
}

static int box_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->type == HXU_EV_KEY_DOWN && e->phase != HXU_PHASE_CAPTURE) {   /* the fields' keys that bubble: ours, none go further */
        hxu_key *k = e->data;
        int ctrl = (k->mods & HXU_MOD_CTRL) != 0, shift = (k->mods & HXU_MOD_SHIFT) != 0;
        if (k->key == HXU_KEY_ESCAPE) options_close(a);
        else if (k->key == HXU_KEY_ENTER) press(a, -4);
        else if (ctrl && k->key == 's') apply(a);
        else if (k->key == HXU_KEY_TAB) next_field(a, shift);
        else if (ctrl && k->key == HXU_KEY_PAGE_DOWN) pick(a, (O.cur + 1) % O.nsc);
        else if (ctrl && k->key == HXU_KEY_PAGE_UP) pick(a, (O.cur + O.nsc - 1) % O.nsc);
        else if (k->key == HXU_KEY_UP || k->key == HXU_KEY_DOWN) next_field(a, k->key == HXU_KEY_UP);
        return 1;
    }
    if (e->type == HXU_EV_TEXT) return e->phase == HXU_PHASE_BUBBLE;   /* the field took it on the way; nothing further */
    if (e->phase != HXU_PHASE_TARGET) return 0;
    if (e->type == HXU_EV_POINTER_MOVE || e->type == HXU_EV_ENTER || e->type == HXU_EV_LEAVE) {
        hxu_pointer *p = e->data;
        int h = e->type == HXU_EV_LEAVE ? -1 : hit(a, p->x, p->y);
        if (h != O.hover) { O.hover = h; hxu_invalidate(s); }
        return 1;
    }
    if (e->type == HXU_EV_POINTER_DOWN) { hxu_pointer *p = e->data; press(a, hit(a, p->x, p->y)); return 1; }
    return e->type == HXU_EV_POINTER_UP || e->type == HXU_EV_WHEEL;
}

static void scrim_draw(hxu_surface *s, hxu_canvas *c) { hxu_fill(c, hxu_bounds(s), 0, 0x50000000u); }

static int scrim_on(hxu_surface *s, hxu_event *e) {
    app *a = hxu_user(s);
    if (e->phase != HXU_PHASE_TARGET) return 0;
    if (e->type == HXU_EV_POINTER_DOWN) { if (!dirty()) options_close(a); return 1; }   /* edits aren't lost to a stray click */
    return e->type == HXU_EV_POINTER_UP || e->type == HXU_EV_WHEEL;
}

void options_build(app *a) {
    scrim = hxu_surface_new(hxu_root(a->ui), &(hxu_surface_desc){ .name = "options", .anchor = HXU_STRETCH,
        .flags = HXU_HIDDEN, .draw = scrim_draw, .on = scrim_on, .user = a });
    box = hxu_surface_new(scrim, &(hxu_surface_desc){ .name = "box", .anchor = HXU_PIN(0, 0),
        .flags = HXU_FOCUSABLE, .draw = box_draw, .on = box_on, .user = a });
    for (int k = 0; k < NKEYS; k++) {
        char name[32];
        snprintf(name, sizeof name, "%s", KEYS[k].key);
        for (char *c = name; *c; c++) if (*c == '.') *c = '_';
        O.fs[k] = field_new(a, &O.f[k], box, xstrdup(name), 0, KEYS[k].hint, changed, NULL);
    }
}

void options_free(app *a) {
    (void)a;
    free_state();
    for (int k = 0; k < NKEYS; k++) ed_free(&O.f[k].ed);
}
