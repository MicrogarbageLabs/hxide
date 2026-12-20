/* debug.h -- debugging a program through a debug adapter (lldb-dap), over the
 * Debug Adapter Protocol.
 *
 * The session knows the breakpoints and watches (kept between runs), and while
 * the program is stopped, its call stack: every frame, and in each frame that's
 * open, its locals. What shows is a tree of nodes. A node is fetched when it's
 * opened, and stays open across steps, found again by its key: frames are
 * counted from the bottom of the stack, so a caller keeps its key while the
 * functions it calls come and go above it. After a step, every value that
 * differs from what the same key had at the last stop is marked changed: a
 * pointer passed down shows its target changing in the caller.
 *
 * Nothing here blocks or touches the window. The adapter's thread calls `wake`;
 * the owner then calls dbg_pump on its own thread, which handles what came and
 * tells the owner through `notify`.
 */
#ifndef HXIDE_DEBUG_H
#define HXIDE_DEBUG_H

#include "json.h"
#include "rpc.h"

enum { DBG_OFF, DBG_STARTING, DBG_RUNNING, DBG_STOPPED };

/* what notify says */
enum {
    DBG_N_OUTPUT,    /* text: the program said it */
    DBG_N_CONSOLE,   /* text: the debugger said it */
    DBG_N_STATE,     /* the state changed; text: what happened, for the status bar */
    DBG_N_STOPPED,   /* stopped and the frames are in: show where */
    DBG_N_TREE,      /* values came in: redraw */
    DBG_N_ERROR      /* text: something went wrong */
};

typedef struct dnode {
    char   *key;                  /* "F2:main/where/x", "W:count + 1/[0]" */
    char   *name, *value, *type;
    int     ref;                  /* the adapter's handle for its children; 0 none */
    int     open, changed, loading, error;   /* error: value says why it has none */
    int     frame_id, line;       /* frames: where it is */
    char   *path;                 /* frames: the source, absolute; NULL if unknown */
    struct dnode **kids;
    int     nkids;
} dnode;

typedef struct { char *path; int line, verified; } dbp;   /* line is 1-based */

typedef struct dbg {
    rpc    *r;
    int     state, seq, configured;
    int     thread;               /* the stopped thread */
    int     exit_code;            /* -1 until it exits */
    dnode **frames;
    int     nframes, total_frames, sel;   /* sel: the frame looked at; watches are evaluated in it */
    dnode **watches;
    int     nwatches;
    dbp    *bps;
    int     nbps;
    char   *program, *reason;
    strv    opened, closed;       /* keys the user opened or closed */
    strv    old_k, old_v;         /* values at the last stop */
    strv    frame_q;              /* frames waiting for their locals: one at a time (see debug.c) */
    int     frame_busy;
    struct pend { int seq, kind; char *key; } *pend;
    int     npend;
    void  (*notify)(void *ctx, int what, const char *text);
    void   *ctx;
} dbg;

void dbg_init(dbg *d, void (*notify)(void *ctx, int what, const char *text), void *ctx);
void dbg_free(dbg *d);            /* stops it too */

/* The adapter: HXIDE_LLDB_DAP, else lldb-dap or lldb-vscode (any version) in
   $PATH. NULL if there's none; the caller frees it. */
char *dbg_find_adapter(void);

/* Runs program (with args, in cwd) under the adapter; 0 if it's starting, else
   err says why. init (may be NULL) are lldb commands run first, such as loading
   Rust's formatters. log takes the adapter's stderr (may be NULL). */
int  dbg_start(dbg *d, const char *adapter, const char *program, const strv *args, const strv *env, const strv *init, const char *cwd,
               const char *log, void (*wake)(void *ctx), void *wake_ctx, char *err, size_t nerr);
void dbg_pump(dbg *d);            /* handle what the adapter said */
void dbg_stop(dbg *d);            /* ends the program and the adapter */
int  dbg_busy(const dbg *d);      /* waiting on the adapter */

void dbg_continue(dbg *d);
void dbg_pause(dbg *d);
void dbg_next(dbg *d);            /* step over */
void dbg_step_in(dbg *d);
void dbg_step_out(dbg *d);

int  dbg_bp_find(const dbg *d, const char *path, int line);   /* index, -1 none */
void dbg_bp_toggle(dbg *d, const char *path, int line);
void dbg_bp_clear(dbg *d);
/* Lines were added (delta > 0) or taken out after line `after` (1-based) of a
   file: its breakpoints below move with their code; one on a line taken out
   goes to `after`, the line what was left of it joined. */
void dbg_bp_shift(dbg *d, const char *path, int after, int delta);
void dbg_bp_move(dbg *d, const char *old, const char *new_);   /* a file or folder was moved or renamed */

void dbg_watch_add(dbg *d, const char *expr);
void dbg_watch_remove(dbg *d, int i);

void dbg_toggle(dbg *d, dnode *n); /* open or close; opening fetches its children */
void dbg_select(dbg *d, int frame);
dnode *dbg_node(dbg *d, const char *key);   /* NULL if it isn't there now */

#endif
