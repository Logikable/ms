"""Builds the browser game and publishes it to Cloudflare Pages (msidle.logikable.com).

  python3 tools/deploy_web.py             # build, smoke test, publish
  python3 tools/deploy_web.py --dry-run   # everything but the publish
  python3 tools/deploy_web.py --site DIR  # leave the assembled site in DIR

Steps: check the live game server runs this tree's multiplayer stamp
(tools/multiplayer_stamp.py); build //web:site with it; encode the music for the web into
~/.cache/ms-web-bgm (once per track); lay the site out with the music under
bgm/; play it in headless Chromium (tools/web_smoke.js) against a local copy
of the site's server side (wrangler pages dev) and game server; give the
Pages project its bindings; upload it with wrangler.

Secrets, all under ~/.config/ms (mode 600): cloudflare_token (deploys),
google_oauth (client_id= and client_secret= lines), session_key (signs the
session cookie; made on first use, and replacing it signs everyone out).
"""

import argparse
import contextlib
import json
import os
import secrets
import shutil
import signal
import socket
import subprocess
import tarfile
import tempfile
import time
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BGM_SRC = os.path.join(ROOT, "bgm")
BGM_WEB = os.path.expanduser("~/.cache/ms-web-bgm")
SMOKE_DEPS = os.path.expanduser("~/.cache/ms-web-smoke")
TOKEN_FILE = os.path.expanduser("~/.config/ms/cloudflare_token")
OAUTH_FILE = os.path.expanduser("~/.config/ms/google_oauth")
SESSION_KEY_FILE = os.path.expanduser("~/.config/ms/session_key")
ACCOUNT_ID = "6f226497da78b76ee8a168eeeb309899"
PROJECT = "msidle"
SITE_URL = "https://msidle.logikable.com"
# The cloud saves (web/worker.js makes its tables).
D1_DATABASE = "28f95900-fdf1-42e2-9d18-da3cfb2eb8fb"
WRANGLER = ["npx", "--yes", "wrangler@4"]
# A track above this is re-encoded down to it; one at or below is copied.
# 96 kbps stereo keeps the music clean at about half the download.
WEB_BITRATE = 96000


def run(cmd, **kwargs):
    print("+", " ".join(cmd), flush=True)
    return subprocess.run(cmd, check=True, **kwargs)


def build(stamp, target, *flags):
    """Builds `target` with the multiplayer stamp and returns its file."""
    run(["bazelisk", "build", stamp, *flags, target], cwd=ROOT)
    out = subprocess.run(
        ["bazelisk", "cquery", stamp, *flags, "--output=files", target],
        cwd=ROOT,
        check=True, capture_output=True, text=True).stdout.strip()
    return os.path.join(ROOT, out.splitlines()[-1])


def check_live(stamp):
    """Asks the live game server whether it takes this build: it must already
    run the same stamp, which only tools/deploy_server.sh changes."""
    probe = build(stamp, "//server:probe")
    if subprocess.run([probe, "--action=check", "--seconds=15"]).returncode != 0:
        raise SystemExit("The live server would turn this build away: run "
                         "tools/deploy_server.sh first.")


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


def wait_for(url, seconds=120):
    deadline = time.time() + seconds
    while time.time() < deadline:
        try:
            urllib.request.urlopen(url, timeout=2)
            return
        except urllib.error.HTTPError:
            return
        except OSError:
            time.sleep(1)
    raise SystemExit("smoke: %s never answered" % url)


def smoke(site, stamp):
    """Plays the site against local copies of its server side (wrangler, with a
    throwaway database and sign-in without Google) and of the game server,
    which must see it arrive."""
    server = build(stamp, "//server:ms_server")
    game_port = free_port()
    scratch = tempfile.mkdtemp(prefix="ms-web-smoke-")
    logs = os.path.join(scratch, "logs")
    os.makedirs(logs)
    game = subprocess.Popen(
        [server, "--port=%d" % game_port, "--log_dir=" + logs],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    port = free_port()
    page = subprocess.Popen(
        WRANGLER + ["pages", "dev", site, "--ip", "127.0.0.1",
                    "--port", str(port), "--d1", "DB",
                    "--persist-to", os.path.join(scratch, "state"),
                    "--binding", "DEV_LOGIN=1",
                    "--binding", "GOOGLE_CLIENT_ID=local",
                    "--binding", "SESSION_KEY=local",
                    "--show-interactive-dev-session=false"],
        # Outside the repo: wrangler leaves a .wrangler cache where it runs.
        cwd=scratch, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        start_new_session=True)
    try:
        wait_for("http://127.0.0.1:%d/" % port)
        run(["node", os.path.join(ROOT, "tools", "web_smoke.js"),
             "http://127.0.0.1:%d/?server=127.0.0.1:%d" % (port, game_port)],
            env=smoke_env())
    finally:
        # wrangler runs workerd under it: end the whole group.
        os.killpg(page.pid, signal.SIGTERM)
        page.wait()
        game.terminate()
        game.wait()
    log = "".join(open(os.path.join(logs, name)).read()
                  for name in os.listdir(logs))
    shutil.rmtree(scratch, ignore_errors=True)
    # The first device and the second, each arriving at least once.
    arrived = log.count(" arrived at level ")
    if arrived < 2:
        raise SystemExit("smoke: the server saw %d browser players arrive, "
                         "not 2" % arrived)
    print("smoke: the server saw %d browser players arrive" % arrived)


def secret_lines(path):
    with open(path) as f:
        return dict(line.strip().split("=", 1) for line in f if "=" in line)


def session_key():
    if not os.path.exists(SESSION_KEY_FILE):
        old = os.umask(0o077)
        try:
            with open(SESSION_KEY_FILE, "w") as f:
                f.write(secrets.token_urlsafe(48))
        finally:
            os.umask(old)
    with open(SESSION_KEY_FILE) as f:
        return f.read().strip()


def configure(token):
    """Gives the Pages project the database and secrets web/worker.js uses."""
    oauth = secret_lines(OAUTH_FILE)
    env_vars = {
        "GOOGLE_CLIENT_ID": {"type": "plain_text", "value": oauth["client_id"]},
        "GOOGLE_CLIENT_SECRET": {"type": "secret_text",
                                 "value": oauth["client_secret"]},
        "SESSION_KEY": {"type": "secret_text", "value": session_key()},
    }
    body = {"deployment_configs": {"production": {
        "d1_databases": {"DB": {"id": D1_DATABASE}},
        "env_vars": env_vars,
    }}}
    request = urllib.request.Request(
        "https://api.cloudflare.com/client/v4/accounts/%s/pages/projects/%s" %
        (ACCOUNT_ID, PROJECT),
        data=json.dumps(body).encode(), method="PATCH",
        headers={"Authorization": "Bearer " + token,
                 "Content-Type": "application/json"})
    with urllib.request.urlopen(request) as response:
        if not json.load(response).get("success"):
            raise SystemExit("could not configure the Pages project")
    print("configured the Pages project's bindings")


def publish(site, version):
    with open(TOKEN_FILE) as f:
        token = f.read().strip()
    configure(token)
    env = dict(os.environ, CLOUDFLARE_API_TOKEN=token,
               CLOUDFLARE_ACCOUNT_ID=ACCOUNT_ID)
    run(WRANGLER + ["pages", "deploy", site,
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

    # Kept out of the suite for speed (see src/data_test/BUILD).
    run(["bazelisk", "test", "//src/data_test:bis_slow_test"], cwd=ROOT)
    stamp = "--define=MULTIPLAYER_STAMP=" + subprocess.run(
        ["python3", os.path.join(ROOT, "tools", "multiplayer_stamp.py")],
        check=True, capture_output=True, text=True).stdout.strip()
    check_live(stamp)
    site_tar = build(stamp, "//web:site", "--config=web")
    encode_music()
    keep = args.site is not None
    site = args.site or tempfile.mkdtemp(prefix="ms-web-")
    try:
        version = assemble(site_tar, site)
        smoke(site, stamp)
        if args.dry_run:
            print("dry run: version %s tested, not published" % version)
            return
        publish(site, version)
        print("published version %s to %s" % (version, SITE_URL))
    finally:
        if not keep:
            shutil.rmtree(site, ignore_errors=True)


if __name__ == "__main__":
    main()
