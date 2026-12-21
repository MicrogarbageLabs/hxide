/* debug.c -- see debug.h. */
#define _XOPEN_SOURCE 700
#include "debug.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { P_NONE, P_INIT, P_LAUNCH, P_CONFIG, P_BPS, P_STACK, P_SCOPES, P_VARS, P_EVAL, P_EVAL_QUIET, P_PEEK, P_STEP };

/* ---- nodes ---------------------------------------------------------------------- */

static dnode *node_new(const char *key, const char *name) {
    dnode *n = xmalloc(sizeof *n);
    memset(n, 0, sizeof *n);
    n->key = xstrdup(key);
    n->name = xstrdup(name);
    n->value = xstrdup("");
    return n;
}

static void kids_free(dnode *n);

static void node_free(dnode *n) {
    if (!n) return;
    kids_free(n);
    free(n->key); free(n->name); free(n->value); free(n->type); free(n->path);
    free(n);
}

static void kids_free(dnode *n) {
    for (int i = 0; i < n->nkids; i++) node_free(n->kids[i]);
    free(n->kids);
    n->kids = NULL;
    n->nkids = 0;
}

static dnode *find_in(dnode *n, const char *key) {
    size_t k = strlen(n->key);
    if (strncmp(key, n->key, k)) return NULL;
    if (!key[k]) return n;
    if (key[k] != '/') return NULL;
    for (int i = 0; i < n->nkids; i++) {
        dnode *f = find_in(n->kids[i], key);
        if (f) return f;
    }
    return NULL;
}

dnode *dbg_node(dbg *d, const char *key) {
    for (int i = 0; i < d->nframes; i++) { dnode *f = find_in(d->frames[i], key); if (f) return f; }
    for (int i = 0; i < d->nwatches; i++) { dnode *f = find_in(d->watches[i], key); if (f) return f; }
    return NULL;
}

static void snapshot(dbg *d, dnode *n) {
    sv_push(&d->old_k, n->key);
    sv_push(&d->old_v, n->value);
    for (int i = 0; i < n->nkids; i++) snapshot(d, n->kids[i]);
}

static const char *old_value(const dbg *d, const char *key) {
    for (int i = 0; i < d->old_k.n; i++) if (!strcmp(d->old_k.v[i], key)) return d->old_v.v[i];
    return NULL;
}

static void set_value(dbg *d, dnode *n, const char *value, int quiet) {
    const char *was = quiet ? NULL : old_value(d, n->key);
    n->changed = was && *was && strcmp(was, value);   /* nothing before isn't a change */
    free(n->value);
    n->value = xstrdup(value);
}

static void sv_remove(strv *s, const char *str) {
    for (int i = 0; i < s->n; i++)
        if (!strcmp(s->v[i], str)) { free(s->v[i]); s->v[i] = s->v[--s->n]; return; }
}

static int wants_open(const dbg *d, const dnode *n, int dflt) {
    if (sv_has(&d->closed, n->key)) return 0;
    if (sv_has(&d->opened, n->key)) return 1;
    return dflt;
}

/* ---- talking to the adapter ---------------------------------------------------------- */

static int req(dbg *d, const char *cmd, const char *args, int kind, const char *key) {
    if (!d->r) return 0;
    int seq = ++d->seq;
    buf b = { 0 };
    buf_addf(&b, "{\"seq\":%d,\"type\":\"request\",\"command\":", seq);
    json_put_str(&b, cmd);
    buf_addf(&b, ",\"arguments\":%s}", args && *args ? args : "{}");
    rpc_send(d->r, b.s);
    buf_free(&b);
    if (kind) {
        d->pend = xrealloc(d->pend, sizeof *d->pend * (size_t)(d->npend + 1));
        d->pend[d->npend++] = (struct pend){ seq, kind, key ? xstrdup(key) : NULL };
    }
    return seq;
}

static void say(dbg *d, int what, const char *text) { if (d->notify) d->notify(d->ctx, what, text); }

/* A frame's locals: its scopes, then the variables of the one that's its
   locals. lldb-dap gives each frame's scopes the same handles, meaning the
   frame last asked about, so one frame at a time, start to finish. */
static void fetch_frame(dbg *d, dnode *f) {
    char args[64];
    snprintf(args, sizeof args, "{\"frameId\":%d}", f->frame_id);
    d->frame_busy = 1;
    req(d, "scopes", args, P_SCOPES, f->key);
}

static void frame_done(dbg *d) {
    d->frame_busy = 0;
    while (d->frame_q.n && !d->frame_busy) {
        char *key = d->frame_q.v[0];
        memmove(d->frame_q.v, d->frame_q.v + 1, sizeof *d->frame_q.v * (size_t)--d->frame_q.n);
        dnode *f = dbg_node(d, key);
        if (f && f->frame_id) fetch_frame(d, f);
        free(key);
    }
}

static void vars(dbg *d, dnode *n) {
    char args[96];
    snprintf(args, sizeof args, "{\"variablesReference\":%d,\"start\":0,\"count\":1000}", n->ref);
    req(d, "variables", args, P_VARS, n->key);
}

/* lldb-dap says "point @ 0x7ffd..." for a struct or array: what's in it says more.
   Its members are asked for once, without going deeper, to make "{x=1, y=2}". */
static int bare(const dnode *n) {
    const char *at = strstr(n->value, " @ 0x");
    return n->ref > 0 && at && !strchr(at + 5, ' ');
}

static void peek(dbg *d, dnode *n) {
    if (!bare(n)) return;
    char args[96];
    snprintf(args, sizeof args, "{\"variablesReference\":%d,\"start\":0,\"count\":16}", n->ref);
    req(d, "variables", args, P_PEEK, n->key);
}

static void on_peek(dbg *d, dnode *n, const json *body) {
    const json *vs = json_get(body, "variables");
    int count = json_len(vs);
    if (!count) return;
    int array = json_str(json_get(json_at(vs, 0), "name"), "")[0] == '[';
    buf b = { 0 };
    buf_adds(&b, "{");
    for (int i = 0; i < count; i++) {
        const json *v = json_at(vs, i);
        const char *val = json_str(json_get(v, "value"), "?");
        const char *at = strstr(val, " @ 0x");
        if (at && !strchr(at + 5, ' ')) val = "{...}";
        if (i) buf_adds(&b, ", ");
        if (b.n > 70) { buf_adds(&b, "..."); break; }
        if (array) buf_adds(&b, val);
        else buf_addf(&b, "%s=%s", json_str(json_get(v, "name"), "?"), val);
    }
    if (count == 16 && b.n <= 70) buf_adds(&b, ", ...");
    buf_adds(&b, "}");
    set_value(d, n, b.s, 0);
    buf_free(&b);
}

static void fetch(dbg *d, dnode *n) {
    n->loading = 1;
    if (n->frame_id) {
        if (d->frame_busy) { if (!sv_has(&d->frame_q, n->key)) sv_push(&d->frame_q, n->key); }
        else fetch_frame(d, n);
    } else if (n->ref > 0) vars(d, n);
    else n->loading = 0;
}

static void eval_watch(dbg *d, dnode *w, int quiet) {
    kids_free(w);
    w->ref = 0;
    if (d->state != DBG_STOPPED || d->sel >= d->nframes) { free(w->value); w->value = xstrdup(""); return; }
    buf b = { 0 };
    buf_adds(&b, "{\"expression\":");
    json_put_str(&b, w->name);
    buf_addf(&b, ",\"frameId\":%d,\"context\":\"watch\"}", d->frames[d->sel]->frame_id);
    w->loading = 1;
    req(d, "evaluate", b.s, quiet ? P_EVAL_QUIET : P_EVAL, w->key);
    buf_free(&b);
}

static void send_bps(dbg *d, const char *path) {
    buf b = { 0 };
    buf_adds(&b, "{\"source\":{\"path\":");
    json_put_str(&b, path);
    buf_adds(&b, "},\"breakpoints\":[");
    int n = 0;
    for (int i = 0; i < d->nbps; i++)
        if (!strcmp(d->bps[i].path, path)) buf_addf(&b, "%s{\"line\":%d}", n++ ? "," : "", d->bps[i].line);
    buf_adds(&b, "]}");
    req(d, "setBreakpoints", b.s, P_BPS, path);
    buf_free(&b);
}

static void frames_free(dbg *d) {
    for (int i = 0; i < d->nframes; i++) node_free(d->frames[i]);
    free(d->frames);
    d->frames = NULL;
    d->nframes = d->total_frames = 0;
}

static void finish(dbg *d, const char *why) {
    if (d->r) {
        if (rpc_alive(d->r)) req(d, "disconnect", "{\"terminateDebuggee\":true}", P_NONE, NULL);
        rpc_stop(d->r, 1000);
        d->r = NULL;
    }
    for (int i = 0; i < d->npend; i++) free(d->pend[i].key);
    d->npend = 0;
    sv_free(&d->frame_q);
    d->frame_busy = 0;
    frames_free(d);
    d->state = DBG_OFF;
    for (int i = 0; i < d->nwatches; i++) eval_watch(d, d->watches[i], 1);   /* nothing to show */
    for (int i = 0; i < d->nbps; i++) d->bps[i].verified = 0;
    d->configured = 0;
    say(d, DBG_N_STATE, why);
}

/* ---- what the adapter says ---------------------------------------------------------------- */

static void on_stack(dbg *d, const json *body) {
    frames_free(d);
    const json *fs = json_get(body, "stackFrames");
    int n = json_len(fs);
    int total = (int)json_num(json_get(body, "totalFrames"), n);
    if (total < n) total = n;
    d->frames = xmalloc(sizeof *d->frames * (size_t)(n ? n : 1));
    for (int i = 0; i < n; i++) {
        const json *f = json_at(fs, i);
        char key[300];
        snprintf(key, sizeof key, "F%d:%s", total - 1 - i, json_str(json_get(f, "name"), "?"));
        dnode *fr = node_new(key, json_str(json_get(f, "name"), "?"));
        fr->frame_id = (int)json_num(json_get(f, "id"), 0);
        fr->line = (int)json_num(json_get(f, "line"), 0);
        const char *path = json_str(json_path(f, "source.path"), NULL);
        if (path && px_is_abs(path)) {
            fr->path = xstrdup(path);
#ifdef _WIN32                                               /* lldb-dap may say d:\x\y.c; hxide's paths are D:/x/y.c */
            for (char *c = fr->path; *c; c++) if (*c == '\\') *c = '/';
            if (fr->path[0] >= 'a' && fr->path[0] <= 'z' && fr->path[1] == ':') fr->path[0] = (char)(fr->path[0] - 'a' + 'A');
#endif
            path = fr->path;
        }
        const char *base = path ? strrchr(path, '/') : NULL;
        char *where = path ? xprintf("%s:%d", base ? base + 1 : path, fr->line) : xstrdup("");
        free(fr->value);
        fr->value = where;
        d->frames[d->nframes++] = fr;
    }
    d->total_frames = total;
    d->sel = 0;
    for (int i = 0; i < d->nframes; i++) {
        dnode *fr = d->frames[i];
        fr->open = wants_open(d, fr, i == 0);
        if (fr->open) fetch(d, fr);
    }
    for (int i = 0; i < d->nwatches; i++) eval_watch(d, d->watches[i], 0);
    say(d, DBG_N_STOPPED, d->reason);
}

static void on_vars(dbg *d, dnode *n, const json *body) {
    kids_free(n);
    const json *vs = json_get(body, "variables");
    int count = json_len(vs);
    n->kids = xmalloc(sizeof *n->kids * (size_t)(count ? count : 1));
    for (int i = 0; i < count; i++) {
        const json *v = json_at(vs, i);
        const char *name = json_str(json_get(v, "name"), "?");
        char *key = xprintf("%s/%s", n->key, name);
        dnode *k = node_new(key, name);
        free(key);
        set_value(d, k, json_str(json_get(v, "value"), ""), 0);
        const char *type = json_str(json_get(v, "type"), NULL);
        if (type) k->type = xstrdup(type);
        k->ref = (int)json_num(json_get(v, "variablesReference"), 0);
        n->kids[n->nkids++] = k;
        peek(d, k);
        k->open = k->ref > 0 && wants_open(d, k, 0);
        if (k->open) fetch(d, k);
    }
    n->loading = 0;
}

static void on_response(dbg *d, const json *m) {
    int seq = (int)json_num(json_get(m, "request_seq"), -1);
    int at = -1;
    for (int i = 0; i < d->npend; i++) if (d->pend[i].seq == seq) { at = i; break; }
    if (at < 0) return;
    struct pend p = d->pend[at];
    d->pend[at] = d->pend[--d->npend];
    int ok = json_num(json_get(m, "success"), 0) != 0;
    const json *body = json_get(m, "body");
    const char *msg = json_str(json_path(m, "body.error.format"), json_str(json_get(m, "message"), "failed"));
    if (starts_with(msg, "error: <user expression")) {   /* "error: <user expression 0>:1:1: use of undeclared ..." */
        const char *t = strstr(msg, ">:");
        for (int colons = 0; t && *t && colons < 3; t++) if (*t == ':') colons++;
        if (t && *t) msg = t + (*t == ' ');
    }
    dnode *n = p.key && p.kind >= P_SCOPES && p.kind <= P_PEEK ? dbg_node(d, p.key) : NULL;

    switch (p.kind) {
    case P_INIT:
        if (!ok) finish(d, "the debugger wouldn't start");
        break;
    case P_LAUNCH:
        if (!ok) { char *e = xprintf("can't start %s: %s", d->program, msg); say(d, DBG_N_ERROR, e); free(e); finish(d, "not started"); }
        break;
    case P_CONFIG:
        if (ok && d->state == DBG_STARTING) { d->state = DBG_RUNNING; say(d, DBG_N_STATE, "running"); }
        break;
    case P_BPS: {
        const json *bs = json_get(body, "breakpoints");
        for (int i = 0, k = 0; i < d->nbps; i++) {
            if (strcmp(d->bps[i].path, p.key)) continue;
            const json *b = json_at(bs, k++);
            if (!b) break;
            d->bps[i].verified = json_num(json_get(b, "verified"), 0) != 0;
            int line = (int)json_num(json_get(b, "line"), 0);
            if (line > 0 && line != d->bps[i].line && dbg_bp_find(d, p.key, line) < 0) d->bps[i].line = line;   /* where it could go */
        }
        say(d, DBG_N_TREE, NULL);
        break;
    }
    case P_STACK:
        if (ok) on_stack(d, body);
        break;
    case P_SCOPES: {
        if (!n || !ok) { if (n) n->loading = 0; frame_done(d); break; }
        const json *ss = json_get(body, "scopes");
        const json *pick = json_at(ss, 0);
        for (int i = 0; i < json_len(ss); i++)
            if (!strcmp(json_str(json_get(json_at(ss, i), "presentationHint"), ""), "locals")) { pick = json_at(ss, i); break; }
        n->ref = (int)json_num(json_get(pick, "variablesReference"), 0);
        if (n->ref > 0) vars(d, n);
        else { n->loading = 0; frame_done(d); }
        break;
    }
    case P_VARS:
        if (n) { if (ok) on_vars(d, n, body); else n->loading = 0; }
        if (n && n->frame_id) frame_done(d);
        break;
    case P_EVAL: case P_EVAL_QUIET:
        if (!n) break;
        n->loading = 0;
        set_value(d, n, ok ? json_str(json_get(body, "result"), "") : msg, p.kind == P_EVAL_QUIET);
        n->error = !ok;
        free(n->type);
        n->type = ok && json_get(body, "type") ? xstrdup(json_str(json_get(body, "type"), "")) : NULL;
        n->ref = ok ? (int)json_num(json_get(body, "variablesReference"), 0) : 0;
        peek(d, n);
        if (n->open && n->ref > 0) fetch(d, n);
        break;
    case P_PEEK:
        if (n && ok) on_peek(d, n, body);
        break;
    case P_STEP:
        if (!ok) { char *e = xprintf("%s", msg); say(d, DBG_N_ERROR, e); free(e); }
        break;
    }
    free(p.key);
    if (d->r) say(d, DBG_N_TREE, NULL);
}

static void on_event(dbg *d, const json *m) {
    const char *ev = json_str(json_get(m, "event"), "");
    const json *body = json_get(m, "body");
    if (!strcmp(ev, "initialized")) {
        strv done = { 0 };                           /* every file with breakpoints, then go */
        for (int i = 0; i < d->nbps; i++)
            if (!sv_has(&done, d->bps[i].path)) { sv_push(&done, d->bps[i].path); send_bps(d, d->bps[i].path); }
        sv_free(&done);
        d->configured = 1;
        req(d, "configurationDone", NULL, P_CONFIG, NULL);
    } else if (!strcmp(ev, "stopped")) {
        d->state = DBG_STOPPED;
        int t = (int)json_num(json_get(body, "threadId"), 0);
        if (t) d->thread = t;
        free(d->reason);
        const char *why = json_str(json_get(body, "reason"), "stopped");
        const char *desc = json_str(json_get(body, "description"), NULL);
        const char *text = json_str(json_get(body, "text"), NULL);
        d->reason = !strcmp(why, "exception") && (text || desc) ? xprintf("%s", text ? text : desc) : xstrdup(why);
        sv_free(&d->old_k); sv_free(&d->old_v);     /* what each shown value was, to mark what a step changed */
        for (int i = 0; i < d->nframes; i++) snapshot(d, d->frames[i]);
        for (int i = 0; i < d->nwatches; i++) snapshot(d, d->watches[i]);
        for (int i = 0; i < d->npend; i++)          /* answers about the last stop won't come to anything */
            if (d->pend[i].kind >= P_SCOPES && d->pend[i].kind <= P_PEEK) { free(d->pend[i].key); d->pend[i--] = d->pend[--d->npend]; }
        sv_free(&d->frame_q);
        d->frame_busy = 0;
        char args[96];
        snprintf(args, sizeof args, "{\"threadId\":%d,\"startFrame\":0,\"levels\":1000}", d->thread);
        req(d, "stackTrace", args, P_STACK, NULL);
    } else if (!strcmp(ev, "continued")) {
        if (d->state == DBG_STOPPED) { d->state = DBG_RUNNING; say(d, DBG_N_STATE, "running"); }
    } else if (!strcmp(ev, "output")) {
        const char *cat = json_str(json_get(body, "category"), "console");
        const char *out = json_str(json_get(body, "output"), "");
        if (!strcmp(cat, "telemetry")) return;
        int program = !strcmp(cat, "stdout") || !strcmp(cat, "stderr");
        if (!strcmp(cat, "stderr") && starts_with(out, "error: ") && strstr(out, ": DW_")) return;   /* lldb on libc's debug info */
        if (d->state == DBG_STARTING && !program && (starts_with(out, "Running initCommands:") || starts_with(out, "(lldb) ")))
            return;                                   /* the start-up commands said back */
        say(d, program ? DBG_N_OUTPUT : DBG_N_CONSOLE, out);
    } else if (!strcmp(ev, "exited")) {
        d->exit_code = (int)json_num(json_get(body, "exitCode"), 0);
    } else if (!strcmp(ev, "terminated")) {
        char why[64];
        if (d->exit_code >= 0) snprintf(why, sizeof why, "exited with code %d", d->exit_code);
        else snprintf(why, sizeof why, "ended");
        finish(d, why);
    } else if (!strcmp(ev, "thread")) {
        if (!d->thread) d->thread = (int)json_num(json_get(body, "threadId"), 0);
    }
}

void dbg_pump(dbg *d) {
    while (d->r) {
        char *raw = rpc_take(d->r);
        if (!raw) {
            if (!rpc_alive(d->r)) {
                if (d->state == DBG_STARTING && !d->configured) say(d, DBG_N_ERROR, "the debugger stopped before it started (see build/lldb-dap.log)");
                finish(d, d->exit_code >= 0 ? "exited" : "the debugger went away");
            }
            return;
        }
        json *m = json_parse(raw, strlen(raw));
        free(raw);
        if (!m) continue;
        const char *type = json_str(json_get(m, "type"), "");
        if (!strcmp(type, "response")) on_response(d, m);
        else if (!strcmp(type, "event")) on_event(d, m);
        else if (!strcmp(type, "request")) {            /* the adapter asking us something: no */
            buf b = { 0 };
            buf_addf(&b, "{\"seq\":%d,\"type\":\"response\",\"request_seq\":%d,\"success\":false,\"command\":", ++d->seq,
                     (int)json_num(json_get(m, "seq"), 0));
            json_put_str(&b, json_str(json_get(m, "command"), ""));
            buf_adds(&b, ",\"message\":\"not supported\"}");
            rpc_send(d->r, b.s);
            buf_free(&b);
        }
        json_free(m);
    }
}

/* ---- the session ------------------------------------------------------------------------------ */

void dbg_init(dbg *d, void (*notify)(void *, int, const char *), void *ctx) {
    memset(d, 0, sizeof *d);
    d->notify = notify;
    d->ctx = ctx;
    d->exit_code = -1;
}

char *dbg_find_adapter(void) {
    const char *e = getenv("HXIDE_LLDB_DAP");
    if (e && *e) return xstrdup(e);
    const char *base[] = { "lldb-dap", "lldb-vscode" };
    for (int b = 0; b < 2; b++) {
        if (find_in_path(base[b])) return xstrdup(base[b]);
        for (int v = 22; v >= 11; v--) {
            char name[32];
            snprintf(name, sizeof name, "%s-%d", base[b], v);
            if (find_in_path(name)) return xstrdup(name);
        }
    }
    return NULL;
}

int dbg_start(dbg *d, const char *adapter, const char *program, const strv *args, const strv *env, const strv *init, const char *cwd,
              const char *log, void (*wake)(void *), void *wake_ctx, char *err, size_t nerr) {
    if (d->r) { snprintf(err, nerr, "already debugging"); return -1; }
    char *argv[] = { (char *)adapter, NULL };
    d->r = rpc_start(argv, log, wake, wake_ctx);
    if (!d->r) { snprintf(err, nerr, "can't start %s", adapter); return -1; }
    free(d->program);
    d->program = xstrdup(program);
    d->state = DBG_STARTING;
    d->exit_code = -1;
    d->thread = 0;
    d->configured = 0;
    req(d, "initialize", "{\"clientID\":\"hxide\",\"clientName\":\"hxide\",\"adapterID\":\"lldb\",\"linesStartAt1\":true,"
                         "\"columnsStartAt1\":true,\"pathFormat\":\"path\",\"supportsVariableType\":true}", P_INIT, NULL);
    buf b = { 0 };
    buf_adds(&b, "{\"program\":");
    json_put_str(&b, program);
    buf_adds(&b, ",\"cwd\":");
    json_put_str(&b, cwd);
    buf_adds(&b, ",\"args\":[");
    for (int i = 0; args && i < args->n; i++) { if (i) buf_adds(&b, ","); json_put_str(&b, args->v[i]); }
    buf_adds(&b, "],\"env\":[");                     /* NAME=VALUE each, added to hxide's own */
    for (int i = 0; env && i < env->n; i++) { if (i) buf_adds(&b, ","); json_put_str(&b, env->v[i]); }
    buf_adds(&b, "],\"initCommands\":[");
    for (int i = 0; init && i < init->n; i++) { if (i) buf_adds(&b, ","); json_put_str(&b, init->v[i]); }
    buf_adds(&b, "],\"stopOnEntry\":false}");
    req(d, "launch", b.s, P_LAUNCH, NULL);       /* the adapter takes it after initialize */
    buf_free(&b);
    say(d, DBG_N_STATE, "starting");
    return 0;
}

void dbg_stop(dbg *d) { if (d->r) finish(d, "stopped"); }

int dbg_busy(const dbg *d) { return d->r && (d->state == DBG_STARTING || d->npend > 0); }

static void step(dbg *d, const char *cmd) {
    if (!d->r || d->state != DBG_STOPPED) return;
    char args[64];
    snprintf(args, sizeof args, "{\"threadId\":%d}", d->thread);
    req(d, cmd, args, P_STEP, NULL);
    d->state = DBG_RUNNING;                         /* "continued" is on its way */
}

void dbg_continue(dbg *d) { step(d, "continue"); }
void dbg_next(dbg *d) { step(d, "next"); }
void dbg_step_in(dbg *d) { step(d, "stepIn"); }
void dbg_step_out(dbg *d) { step(d, "stepOut"); }

void dbg_pause(dbg *d) {
    if (!d->r || d->state != DBG_RUNNING) return;
    char args[64];
    snprintf(args, sizeof args, "{\"threadId\":%d}", d->thread);
    req(d, "pause", args, P_STEP, NULL);
}

/* ---- breakpoints and watches ----------------------------------------------------------------- */

int dbg_bp_find(const dbg *d, const char *path, int line) {
    for (int i = 0; i < d->nbps; i++) if (d->bps[i].line == line && !strcmp(d->bps[i].path, path)) return i;
    return -1;
}

void dbg_bp_toggle(dbg *d, const char *path, int line) {
    int i = dbg_bp_find(d, path, line);
    if (i >= 0) {
        free(d->bps[i].path);
        memmove(d->bps + i, d->bps + i + 1, sizeof *d->bps * (size_t)(d->nbps - i - 1));
        d->nbps--;
    } else {
        d->bps = xrealloc(d->bps, sizeof *d->bps * (size_t)(d->nbps + 1));
        d->bps[d->nbps++] = (dbp){ xstrdup(path), line, 0 };
    }
    if (d->r && d->configured) send_bps(d, path);
}

void dbg_bp_clear(dbg *d) {
    strv paths = { 0 };
    for (int i = 0; i < d->nbps; i++) { if (!sv_has(&paths, d->bps[i].path)) sv_push(&paths, d->bps[i].path); free(d->bps[i].path); }
    d->nbps = 0;
    if (d->r && d->configured) for (int i = 0; i < paths.n; i++) send_bps(d, paths.v[i]);
    sv_free(&paths);
}

void dbg_bp_shift(dbg *d, const char *path, int after, int delta) {
    int moved = 0;
    for (int i = 0; i < d->nbps; i++) {
        dbp *b = &d->bps[i];
        if (strcmp(b->path, path) || b->line <= after) continue;
        int to = b->line + delta;
        if (to <= after) to = after;                    /* its line went: into the one it joined */
        if (to != b->line) { b->line = to; moved = 1; }
    }
    for (int i = 0; i < d->nbps; i++)                   /* two on one line: one */
        for (int j = i + 1; j < d->nbps; j++)
            if (d->bps[j].line == d->bps[i].line && !strcmp(d->bps[j].path, d->bps[i].path)) {
                free(d->bps[j].path);
                d->bps[j--] = d->bps[--d->nbps];
            }
    if (moved && d->r && d->configured) send_bps(d, path);
}

void dbg_bp_move(dbg *d, const char *old, const char *new_) {
    size_t on = strlen(old);
    strv sent = { 0 };
    for (int i = 0; i < d->nbps; i++) {
        char *p = d->bps[i].path;
        if (strncmp(p, old, on) || (p[on] != '/' && p[on])) continue;
        if (d->r && d->configured && !sv_has(&sent, p)) sv_push(&sent, p);   /* the old file's go */
        d->bps[i].path = xprintf("%s%s", new_, p + on);
        free(p);
    }
    for (int i = 0; i < sent.n; i++) send_bps(d, sent.v[i]);
    if (sent.n) for (int i = 0; i < d->nbps; i++) if (!strncmp(d->bps[i].path, new_, strlen(new_))) { send_bps(d, d->bps[i].path); break; }
    sv_free(&sent);
}

void dbg_watch_add(dbg *d, const char *expr) {
    char *key = xprintf("W:%s", expr);
    for (int i = 0; i < d->nwatches; i++) if (!strcmp(d->watches[i]->key, key)) { free(key); return; }
    dnode *w = node_new(key, expr);
    free(key);
    d->watches = xrealloc(d->watches, sizeof *d->watches * (size_t)(d->nwatches + 1));
    d->watches[d->nwatches++] = w;
    eval_watch(d, w, 1);
}

void dbg_watch_remove(dbg *d, int i) {
    if (i < 0 || i >= d->nwatches) return;
    node_free(d->watches[i]);
    memmove(d->watches + i, d->watches + i + 1, sizeof *d->watches * (size_t)(d->nwatches - i - 1));
    d->nwatches--;
}

void dbg_toggle(dbg *d, dnode *n) {
    n->open = !n->open;
    sv_remove(n->open ? &d->closed : &d->opened, n->key);
    sv_push(n->open ? &d->opened : &d->closed, n->key);
    if (n->open && !n->nkids && d->state == DBG_STOPPED) fetch(d, n);
}

void dbg_select(dbg *d, int frame) {
    if (frame < 0 || frame >= d->nframes) return;
    d->sel = frame;
    dnode *f = d->frames[frame];
    if (!f->open) dbg_toggle(d, f);
    for (int i = 0; i < d->nwatches; i++) eval_watch(d, d->watches[i], 1);
}

void dbg_free(dbg *d) {
    dbg_stop(d);
    frames_free(d);
    for (int i = 0; i < d->nwatches; i++) node_free(d->watches[i]);
    free(d->watches);
    for (int i = 0; i < d->nbps; i++) free(d->bps[i].path);
    free(d->bps);
    for (int i = 0; i < d->npend; i++) free(d->pend[i].key);
    free(d->pend);
    free(d->program); free(d->reason);
    sv_free(&d->opened); sv_free(&d->closed); sv_free(&d->old_k); sv_free(&d->old_v); sv_free(&d->frame_q);
    memset(d, 0, sizeof *d);
}
