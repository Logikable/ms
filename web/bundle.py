"""Lays the browser build out as the site Cloudflare Pages serves.

Everything a version needs goes under v/<version>/, named by a hash of its
contents, so a browser can keep those files forever and never pair an old
game with new data. index.html and sw.js stay at the root, always fetched
fresh, and name the version. Music isn't here: tools/deploy_web.py adds it.
"""

import argparse
import hashlib
import io
import json
import os
import tarfile

# Served from v/<version>/ under these names.
_VERSIONED = ["ms.js", "ms.wasm", "main.js", "music.js", "xterm.js",
              "xterm.css", "addon-webgl.js", "favicon.svg", "favicon.png",
              "apple-touch-icon.png"]


def _add(tar, name, data):
    info = tarfile.TarInfo(name)
    info.size = len(data)
    info.mtime = 0
    info.mode = 0o644
    tar.addfile(info, io.BytesIO(data))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", required=True)
    ap.add_argument("--index", required=True)
    ap.add_argument("--sw", required=True)
    ap.add_argument("--headers", required=True)
    ap.add_argument("--worker", required=True,
                    help="the site's server side, served as _worker.js")
    ap.add_argument("files", nargs="+",
                    help="the game's build outputs and the page's scripts")
    args = ap.parse_args()

    by_name = {}
    for path in args.files:
        name = os.path.basename(path)
        if name in _VERSIONED:
            by_name[name] = open(path, "rb").read()
    missing = sorted(set(_VERSIONED) - set(by_name))
    if missing:
        raise SystemExit("bundle: missing %s" % ", ".join(missing))

    digest = hashlib.sha256()
    for name in _VERSIONED:
        digest.update(name.encode())
        digest.update(by_name[name])
    version = digest.hexdigest()[:12]
    base = "v/" + version

    index = open(args.index).read().replace("@BASE@", base)
    files = [base + "/" + name for name in _VERSIONED]
    sw = (open(args.sw).read().replace("@VERSION@", version)
          .replace("@FILES@", json.dumps(files)))

    with tarfile.open(args.out, "w") as tar:
        _add(tar, "index.html", index.encode())
        _add(tar, "sw.js", sw.encode())
        _add(tar, "_headers", open(args.headers, "rb").read())
        _add(tar, "_worker.js", open(args.worker, "rb").read())
        _add(tar, "version", version.encode())
        for name in _VERSIONED:
            _add(tar, base + "/" + name, by_name[name])


if __name__ == "__main__":
    main()
