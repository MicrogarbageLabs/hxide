/* rpc.h -- a child process that talks in Content-Length framed messages on its
 * stdin and stdout: what language servers (LSP) and debug adapters (DAP) do.
 *
 * A thread reads what the child says and calls `wake` (from that thread) when
 * there's something to take; the owner takes messages with rpc_take on its
 * own thread. The child runs in its own process group, so Ctrl+C in a
 * terminal is for hxide alone.
 */
#ifndef HXIDE_RPC_H
#define HXIDE_RPC_H

typedef struct rpc rpc;

/* argv[0] is looked up in $PATH; the child's stderr goes to log (may be NULL).
   NULL if there's no pipe or thread to be had; a program that isn't there
   still starts, and is soon not alive. */
rpc  *rpc_start(char *const argv[], const char *log, void (*wake)(void *ctx), void *ctx);
void  rpc_send(rpc *r, const char *body);       /* framed and written; dropped once the child is gone */
char *rpc_take(rpc *r);                         /* the next message's body, NULL if none yet; free it */
int   rpc_alive(const rpc *r);                  /* the child hasn't gone away */
void  rpc_stop(rpc *r, int wait_ms);            /* closes its input, waits up to wait_ms, then kills; frees r */

#endif
