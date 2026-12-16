#!/usr/bin/env python3
"""Fetch the network files that models/<name>.json descriptions name.

usage: python3 scripts/fetch_models.py [folder ...]    (default: the repo's models/)

For every *.json directly in each folder, reads "model", "source" and "sha256" of each network
block and puts the file next to the description, checked against the hash. A description's network
blocks are its top level when it has a "model" key, and every top-level value that is an object
with a "model" key (mediapipe_hand has two: "detector" and "landmarks"). Prints one line per
block:
  ok <file>       the network file is there with the right hash
  fetched <file>  downloaded, hash matched
  error ...       a bad description, a hash mismatch, a failed download
Exit status 0 only when every block ended ok. Standard library only.
"""
import hashlib
import json
import os
import re
import sys
import urllib.request

HEX64 = re.compile(r"^[0-9a-f]{64}$")


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def blocks_of(desc_path):
    """Returns (blocks, error): the (prefix, block) pairs of a description, prefix "" or "name."."""
    try:
        with open(desc_path, encoding="utf-8") as f:
            d = json.load(f)
    except (OSError, ValueError) as e:
        return None, "error %s: cannot read: %s" % (desc_path, e)
    if not isinstance(d, dict):
        return None, "error %s: not a JSON object" % desc_path
    if "model" in d:
        return [("", d)], None
    found = [(k + ".", v) for k, v in d.items() if isinstance(v, dict) and "model" in v]
    if not found:
        return None, ('error %s: no network block (a "model" key at the top level or one level '
                      'down)' % desc_path)
    return found, None


def handle(desc_path, where, d):
    """One network block d, its keys named with the prefix `where`. Returns (ok, message)."""
    for key in ("model", "source", "sha256"):
        if not isinstance(d.get(key), str):
            return False, 'error %s: "%s%s" must be a string' % (desc_path, where, key)
    if not HEX64.match(d["sha256"]):
        return False, ('error %s: "%ssha256" must be 64 lowercase hex digits'
                       % (desc_path, where))
    if ("/" in d["model"] or os.sep in d["model"]
            or not d["model"].endswith((".onnx", ".tflite"))):
        return False, ('error %s: "%smodel" must be a plain file name ending .onnx or .tflite'
                       % (desc_path, where))

    target = os.path.join(os.path.dirname(desc_path), d["model"])
    if os.path.exists(target):
        have = sha256_of(target)
        if have == d["sha256"]:
            return True, "ok %s" % target
        return False, ("error %s: has sha256 %s, the description says %s "
                       "(delete it to fetch again)" % (target, have, d["sha256"]))

    part = target + ".part"
    try:
        with urllib.request.urlopen(d["source"]) as r, open(part, "wb") as out:
            # read(n) returns short, not an error, when the connection ends early.
            expected = r.headers.get("Content-Length")
            size = 0
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                out.write(chunk)
                size += len(chunk)
        if expected is not None and expected.isdigit() and size != int(expected):
            os.remove(part)
            return False, ("error %s: the download from %s stopped after %d of %s bytes"
                           % (target, d["source"], size, expected))
    except (OSError, ValueError) as e:
        if os.path.exists(part):
            os.remove(part)
        return False, "error %s: download from %s failed: %s" % (target, d["source"], e)
    got = sha256_of(part)
    if got != d["sha256"]:
        os.remove(part)
        return False, "error %s: downloaded sha256 %s, expected %s" % (target, got, d["sha256"])
    os.rename(part, target)
    return True, "fetched %s" % target


def main(argv):
    here = os.path.dirname(os.path.abspath(__file__))
    folders = argv or [os.path.normpath(os.path.join(here, "..", "models"))]
    all_ok = True
    for folder in folders:
        try:
            names = sorted(n for n in os.listdir(folder) if n.endswith(".json"))
        except OSError as e:
            print("error %s: %s" % (folder, e))
            all_ok = False
            continue
        for name in names:
            path = os.path.join(folder, name)
            blocks, error = blocks_of(path)
            if error:
                print(error)
                all_ok = False
                continue
            for where, block in blocks:
                ok, message = handle(path, where, block)
                print(message)
                all_ok = all_ok and ok
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
