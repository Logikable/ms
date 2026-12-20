"""Prints the multiplayer stamp of this tree: a hash of every source file the
server is built from, which client and server must agree on.

  python3 tools/multiplayer_stamp.py

The deploys pass it as --define=MULTIPLAYER_STAMP=<n>. It changes with the
messages, the fight code and the game data, and with nothing else, so a
browser-only change keeps the live server's stamp and needs no server deploy.
"""

import hashlib
import os
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def stamp():
    labels = subprocess.run(
        ["bazelisk", "query", "--output=label",
         'kind("source file", deps(//server:ms_server))'],
        cwd=ROOT, check=True, capture_output=True, text=True).stdout.split()
    digest = hashlib.sha256()
    for label in sorted(labels):
        if not label.startswith("//"):
            continue  # an external repository's, pinned by MODULE.bazel.lock
        package, _, name = label[2:].partition(":")
        path = os.path.join(ROOT, package, name)
        if not os.path.isfile(path):
            continue
        digest.update(label.encode() + b"\0")
        with open(path, "rb") as f:
            digest.update(f.read())
        digest.update(b"\0")
    # Within int32, and at least kFirstStamp (src/multiplayer/protocol.h).
    return (1 << 29) | (int(digest.hexdigest(), 16) & ((1 << 29) - 1))


if __name__ == "__main__":
    print(stamp())
