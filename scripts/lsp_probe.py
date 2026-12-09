#!/usr/bin/env python3
"""Ask lua-language-server what VS Code would see, headless.

    scripts/lsp_probe.py 'local d = require("lib.sc.defs")
    d.tb303Filter({ | })'

The snippet is opened as a virtual (unsaved) file -- by default
proj/sc-basic/_lsp_probe.lua, so the project's synth_types.lua and .luarc.json
apply exactly as they do to a cue there -- and `|` marks the cursor. Prints the
completion items at the cursor (label, kind, detail), then hover at the cursor
with --hover, and the file's diagnostics with --diag. Nothing is written to disk.

Uses the LuaLS binary bundled with the VS Code extension (newest
sumneko.lua-*), or $LUALS. The workspace preloads in the background, so the
completion request is repeated until two answers in a row agree.
"""

import argparse
import glob
import json
import os
import pathlib
import subprocess
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent

KINDS = {1: "text", 2: "method", 3: "function", 4: "constructor", 5: "field",
         6: "variable", 7: "class", 9: "module", 10: "property", 12: "value",
         13: "enum", 14: "keyword", 15: "snippet", 20: "enummember", 21: "constant"}


def find_server():
    if os.environ.get("LUALS"):
        return os.environ["LUALS"]
    hits = sorted(glob.glob(os.path.expanduser(
        "~/.vscode/extensions/sumneko.lua-*/server/bin/lua-language-server")))
    if not hits:
        sys.exit("lua-language-server not found: install the VS Code Lua extension or set $LUALS")
    return hits[-1]


class Client:
    def __init__(self, cmd):
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL)
        self.next_id = 0
        self.replies = {}
        self.diags = {}
        self.cv = threading.Condition()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        out = self.p.stdout
        while True:
            length = None
            while True:
                line = out.readline()
                if not line:
                    return
                line = line.strip()
                if not line:
                    break
                if line.lower().startswith(b"content-length:"):
                    length = int(line.split(b":")[1])
            msg = json.loads(out.read(length))
            with self.cv:
                if "id" in msg and "method" not in msg:
                    self.replies[msg["id"]] = msg
                elif msg.get("method") == "textDocument/publishDiagnostics":
                    self.diags[msg["params"]["uri"]] = msg["params"]["diagnostics"]
                elif "id" in msg:  # a request from the server: answer null
                    self._send({"jsonrpc": "2.0", "id": msg["id"], "result": None})
                self.cv.notify_all()

    def _send(self, msg):
        body = json.dumps(msg).encode()
        self.p.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.p.stdin.flush()

    def notify(self, method, params):
        self._send({"jsonrpc": "2.0", "method": method, "params": params})

    def request(self, method, params, timeout=30):
        self.next_id += 1
        rid = self.next_id
        self._send({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})
        with self.cv:
            self.cv.wait_for(lambda: rid in self.replies, timeout)
            reply = self.replies.pop(rid, None)
        if reply is None:
            sys.exit(f"{method}: no reply in {timeout}s")
        return reply.get("result")


def split_cursor(text):
    i = text.index("|")
    before = text[:i]
    line = before.count("\n")
    col = len(before) - (before.rfind("\n") + 1)
    return text[:i] + text[i + 1:], {"line": line, "character": col}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("snippet", help="Lua source; `|` marks the cursor (or - for stdin)")
    ap.add_argument("--file", default="proj/sc-basic/_lsp_probe.lua",
                    help="where the virtual file pretends to live, relative to the repo")
    ap.add_argument("--hover", action="store_true", help="also print hover at the cursor")
    ap.add_argument("--diag", action="store_true", help="also print the file's diagnostics")
    ap.add_argument("--limit", type=int, default=60, help="max completion items printed")
    args = ap.parse_args()

    src = sys.stdin.read() if args.snippet == "-" else args.snippet
    text, pos = split_cursor(src)
    uri = (ROOT / args.file).as_uri()

    c = Client([find_server()])
    c.request("initialize", {
        "processId": os.getpid(), "rootUri": ROOT.as_uri(),
        "workspaceFolders": [{"uri": ROOT.as_uri(), "name": ROOT.name}],
        "capabilities": {"textDocument": {
            "completion": {"completionItem": {"snippetSupport": True}},
            "hover": {"contentFormat": ["markdown", "plaintext"]}}},
    }, timeout=60)
    c.notify("initialized", {})
    c.notify("textDocument/didOpen", {"textDocument": {
        "uri": uri, "languageId": "lua", "version": 1, "text": text}})

    doc = {"textDocument": {"uri": uri}, "position": pos}
    prev, items, deadline = None, [], time.time() + 90
    while time.time() < deadline:
        res = c.request("textDocument/completion", doc, timeout=60) or []
        items = res["items"] if isinstance(res, dict) else res
        key = [i["label"] for i in items]
        if key and key == prev:
            break
        prev = key
        time.sleep(1.5)

    print(f"completion at {pos['line'] + 1}:{pos['character'] + 1}: {len(items)} items")
    for i in items[:args.limit]:
        kind = KINDS.get(i.get("kind"), i.get("kind"))
        detail = (i.get("detail") or "").replace("\n", " ")
        print(f"  {i['label']:<28} {kind:<10} {detail}")
    if len(items) > args.limit:
        print(f"  ... {len(items) - args.limit} more")

    if args.hover:
        h = c.request("textDocument/hover", doc)
        print("hover:", (h or {}).get("contents", {}).get("value", h) if h else None)
    if args.diag:
        time.sleep(2)
        with c.cv:
            for d in c.diags.get(uri, []):
                print(f"  diag {d['range']['start']['line'] + 1}: [{d.get('code')}] {d['message']}")

    c.request("shutdown", None)
    c.notify("exit", None)


if __name__ == "__main__":
    main()
