#!/usr/bin/env python3
# fake_lsp.py -- a pretend language server for tests/lsp_test.c: answers initialize,
# completion, definition and shutdown the way clangd does, and publishes a
# diagnostic for each document opened. Writes "early" if it gets anything but
# initialize before answering initialize.
import json, sys

inp, out = sys.stdin.buffer, sys.stdout.buffer
initialized = False

def read():
    length = None
    while True:
        line = inp.readline()
        if not line:
            return None
        line = line.strip()
        if not line:
            break
        if line.lower().startswith(b"content-length:"):
            length = int(line.split(b":")[1])
    return json.loads(inp.read(length))

def send(msg):
    body = json.dumps(msg).encode()
    out.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
    out.flush()

while True:
    m = read()
    if m is None:
        break
    method, mid = m.get("method"), m.get("id")
    if method == "initialize":
        sys.stderr.write("init\n")
        send({"jsonrpc": "2.0", "id": mid, "result": {"capabilities": {"positionEncoding": "utf-8",
             "completionProvider": {"triggerCharacters": [".", ">", ":"]}}}})
    elif method == "initialized":
        initialized = True
    elif not initialized:
        send({"jsonrpc": "2.0", "method": "window/logMessage", "params": {"type": 1, "message": "early " + str(method)}})
    elif method == "textDocument/didOpen":
        doc = m["params"]["textDocument"]
        send({"jsonrpc": "2.0", "method": "textDocument/publishDiagnostics", "params": {"uri": doc["uri"],
             "diagnostics": [{"range": {"start": {"line": 1, "character": 4}, "end": {"line": 1, "character": 9}},
                              "severity": 2, "message": "unused variable 'x'"}]}})
    elif method == "textDocument/completion":
        pos = m["params"]["position"]
        items = [{"label": " printf(const char *, ...)", "filterText": "printf", "kind": 3, "detail": "int",
                  "textEdit": {"newText": "printf", "range": {"start": {"line": pos["line"], "character": pos["character"] - 2},
                                                              "end": pos}}},
                 {"label": " print_me()", "insertText": "print_me", "kind": 3, "sortText": "2"}]
        send({"jsonrpc": "2.0", "id": mid, "result": {"isIncomplete": False, "items": items}})
    elif method == "textDocument/definition":
        send({"jsonrpc": "2.0", "id": mid, "result": [{"uri": "file:///tmp/x%20y/def.h",
             "range": {"start": {"line": 9, "character": 4}, "end": {"line": 9, "character": 8}}}]})
    elif method == "shutdown":
        send({"jsonrpc": "2.0", "id": mid, "result": None})
    elif method == "exit":
        break
