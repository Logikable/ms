"""Builds the browser game and publishes it to Cloudflare Pages (msidle.logikable.com).

  python3 tools/deploy_web.py             # build, smoke test, publish
  python3 tools/deploy_web.py --dry-run   # everything but the publish
  python3 tools/deploy_web.py --site DIR  # leave the assembled site in DIR

Steps: build //web:site; encode the music for the web into
~/.cache/ms-web-bgm (once per track); lay the site out with the music under
bgm/; play it in headless Chromium (tools/web_smoke.js); upload it with
wrangler. The Cloudflare token is read from ~/.config/ms/cloudflare_token.
"""

import argparse
import contextlib
import os
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BGM_SRC = os.path.join(ROOT, "bgm")
BGM_WEB = os.path.expanduser("~/.cache/ms-web-bgm")
SMOKE_DEPS = os.path.expanduser("~/.cache/ms-web-smoke")
TOKEN_FILE = os.path.expanduser("~/.config/ms/cloudflare_token")
ACCOUNT_ID = "6f226497da78b76ee8a168eeeb309899"
PROJECT = "msidle"
# A track above this is re-encoded down to it; one at or below is copied.
# 96 kbps stereo keeps the music clean at about half the download.
WEB_BITRATE = 96000


def run(cmd, **kwargs):
    print("+", " ".join(cmd), flush=True)
    return subprocess.run(cmd, check=True, **kwargs)


def build_site():
    run(["bazelisk", "build", "//web:site"], cwd=ROOT)
    out = subprocess.run(
        ["bazelisk", "cquery", "--output=files", "//web:site"], cwd=ROOT,
        check=True, capture_output=True, text=True).stdout.strip()
    return os.path.join(ROOT, out)


def bitrate(path):
    out = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "a:0",
         "-show_entries", "stream=bit_rate", "-of", "csv=p=0", path],
        check=True, capture_output=True, text=True).stdout.strip()
    return int(out) if out.isdigit() else 0


def encode_music():
    """Brings ~/.cache/ms-web-bgm up to date with bgm/."""
    os.makedirs(BGM_WEB, exist_ok=True)
    names = sorted(n for n in os.listdir(BGM_SRC) if n.endswith(".mp3"))
    for name in names:
        src = os.path.join(BGM_SRC, name)
        dst = os.path.join(BGM_WEB, name)
        if (os.path.exists(dst) and
                os.path.getmtime(dst) >= os.path.getmtime(src)):
            continue
        if bitrate(src) <= WEB_BITRATE:
            shutil.copyfile(src, dst)
            continue
        tmp = dst + ".tmp.mp3"
        run(["ffmpeg", "-v", "error", "-y", "-i", src, "-map", "0:a",
             "-b:a", str(WEB_BITRATE), "-map_metadata", "-1", tmp])
        os.replace(tmp, dst)
    stale = set(os.listdir(BGM_WEB)) - set(names)
    for name in stale:
        os.remove(os.path.join(BGM_WEB, name))
    total = sum(os.path.getsize(os.path.join(BGM_WEB, n)) for n in names)
    print("music: %d tracks, %.0f MB" % (len(names), total / 1e6))


def assemble(site_tar, out):
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)
    with tarfile.open(site_tar) as tar:
        tar.extractall(out, filter="data")
    shutil.copytree(BGM_WEB, os.path.join(out, "bgm"))
    with open(os.path.join(out, "version")) as f:
        return f.read().strip()


def smoke_env():
    """Playwright and Chromium, installed once outside the repo."""
    modules = os.path.join(SMOKE_DEPS, "node_modules")
    if not os.path.isdir(os.path.join(modules, "playwright")):
        os.makedirs(SMOKE_DEPS, exist_ok=True)
        run(["npm", "init", "-y"], cwd=SMOKE_DEPS, stdout=subprocess.DEVNULL)
        run(["npm", "i", "playwright"], cwd=SMOKE_DEPS)
        run(["npx", "playwright", "install", "chromium"], cwd=SMOKE_DEPS)
    env = dict(os.environ, NODE_PATH=modules)
    # Chromium's own libraries, unpacked without root where the system lacks
    # them (see memory: browser_port).
    libs = os.path.expanduser(
        "~/.cache/ms-playwright/libs/root/usr/lib/x86_64-linux-gnu")
    if os.path.isdir(libs):
        env["LD_LIBRARY_PATH"] = libs
    return env


def free_port():
    with contextlib.closing(socket.socket()) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def smoke(site):
    """Plays the site against a local game server, which must see it arrive."""
    run(["bazelisk", "build", "//server:ms_server"], cwd=ROOT)
    game_port = free_port()
    logs = tempfile.mkdtemp(prefix="ms-web-server-")
    game = subprocess.Popen(
        [os.path.join(ROOT, "bazel-bin", "server", "ms_server"),
         "--port=%d" % game_port, "--log_dir=" + logs],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    port = free_port()
    page = subprocess.Popen(
        [sys.executable, os.path.join(ROOT, "tools", "web_serve.py"), site,
         str(port)])
    try:
        time.sleep(1)
        run(["node", os.path.join(ROOT, "tools", "web_smoke.js"),
             "http://127.0.0.1:%d/?server=127.0.0.1:%d" % (port, game_port)],
            env=smoke_env())
    finally:
        page.terminate()
        page.wait()
        game.terminate()
        game.wait()
    log = "".join(open(os.path.join(logs, name)).read()
                  for name in os.listdir(logs))
    shutil.rmtree(logs, ignore_errors=True)
    # The first tab, and the fresh browser that imported its save.
    arrived = log.count(" arrived at level ")
    if arrived < 2:
        raise SystemExit("smoke: the server saw %d browser players arrive, "
                         "not 2" % arrived)
    print("smoke: the server saw %d browser players arrive" % arrived)


def publish(site, version):
    with open(TOKEN_FILE) as f:
        token = f.read().strip()
    env = dict(os.environ, CLOUDFLARE_API_TOKEN=token,
               CLOUDFLARE_ACCOUNT_ID=ACCOUNT_ID)
    run(["npx", "--yes", "wrangler@4", "pages", "deploy", site,
         "--project-name", PROJECT, "--branch", "main",
         "--commit-message", "web " + version, "--commit-dirty=true"],
        # Outside the repo: wrangler leaves a .wrangler cache where it runs.
        env=env, cwd=os.path.expanduser("~/.cache"))


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawTextHelpFormatter)
    ap.add_argument("--dry-run", action="store_true",
                    help="build and test, but don't publish")
    ap.add_argument("--site", help="where to assemble the site (kept)")
    args = ap.parse_args()

    site_tar = build_site()
    encode_music()
    keep = args.site is not None
    site = args.site or tempfile.mkdtemp(prefix="ms-web-")
    try:
        version = assemble(site_tar, site)
        smoke(site)
        if args.dry_run:
            print("dry run: version %s tested, not published" % version)
            return
        publish(site, version)
        print("published version %s to https://msidle.logikable.com (project %s)" %
              (version, PROJECT))
    finally:
        if not keep:
            shutil.rmtree(site, ignore_errors=True)


if __name__ == "__main__":
    main()
