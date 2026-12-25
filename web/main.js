// Starts the game in the page: one tab at a time, its save in the browser's
// storage, its screen in an xterm.js terminal at the size the game is laid out
// for (src/frontend/main_layout.h), scaled to fill the window.
"use strict";

(async () => {
  const BASE = document.currentScript.dataset.base;
  const params = new URLSearchParams(location.search);
  // The grid grows with the window from the game's minimum, 120x30, to where
  // nothing shows more: 291 columns (the bag adds columns up to 240, beside
  // the character panel's 51) and 56 rows (an item's Inspect screen with its
  // comparison and set card). Measured 2026-12-02 with every column on; the
  // EX column (2026-12-19) added 5.
  const COLS = 120;
  const ROWS = 30;
  const MAX_COLS = 291;
  const MAX_ROWS = 56;
  // The font size the grid grows at. It shrinks only when the window can't
  // hold 120x30 at it, and grows only once the grid is at its maximum.
  const FONT_SIZE = 16;
  const SAVE_DIR = "/save";
  const SAVE_PATH = SAVE_DIR + "/ms.save";
  // A save reaches the cloud at most this often while playing, and whenever
  // the tab is hidden or closed.
  const UPLOAD_EVERY_MS = 5 * 60 * 1000;
  // How often the page checks that no other device has opened the save.
  const LEASE_CHECK_MS = 60 * 1000;
  // A new version reloads the page once the player has been away from the keys
  // this long, and no sooner than this after it was first seen, so every edge
  // of the site has it. `?update_ms=` shortens every update timing for tests.
  const UPDATE_MS = Number(params.get("update_ms")) || 0;
  const UPDATE_IDLE_MS = UPDATE_MS || 60 * 1000;
  // How often the page asks for the live version: usually, and once the server
  // has refused this one. The server deploys first, so the page may be behind.
  const VERSION_CHECK_MS = UPDATE_MS || 5 * 60 * 1000;
  const OUTDATED_CHECK_MS = UPDATE_MS || 30 * 1000;
  const UPDATE_TICK_MS = UPDATE_MS || 5 * 1000;
  const VERSION = BASE.split("/").pop();
  // The version this tab last reloaded for, so one that won't load can't
  // reload it forever.
  const UPDATED_KEY = "ms-updated-to";
  // The game's note to itself across that reload: who was in play, and their
  // Battle Analysis (src/protos/reload_note.proto).
  const NOTE_KEY = "ms-reload-note";
  const NOTE_PATH = "/reload_note";
  // What this browser knows of its save beside the cloud's: whose it is, the
  // cloud version it was last in step with, and whether it has moved on since.
  // `chosen` names a file the player loaded that the game hasn't read yet:
  // it stays off the cloud until it has, so a wrong file can't follow them.
  const META_KEY = "ms-cloud";

  const overlay = document.getElementById("overlay");
  const termElement = document.getElementById("terminal");
  const stage = document.getElementById("stage");
  const pad = document.getElementById("pad");
  // A phone or tablet: the game is shown landscape and played with on-screen
  // controls. `?touch=1` forces it, for testing on a desktop.
  const TOUCH = params.get("touch") === "1" ||
                matchMedia("(pointer: coarse)").matches;
  // The room the game has: the window, turned a quarter on an upright touch
  // screen so the game is always landscape (an iPhone can't lock the screen's
  // orientation, and Android only in fullscreen).
  let roomW = innerWidth;
  let roomH = innerHeight;
  const layoutStage = () => {
    const turned = TOUCH && innerHeight > innerWidth;
    roomW = turned ? innerHeight : innerWidth;
    roomH = turned ? innerWidth : innerHeight;
    stage.classList.toggle("turned", turned);
    stage.style.width = roomW + "px";
    stage.style.height = roomH + "px";
  };
  layoutStage();
  addEventListener("resize", layoutStage);

  // Shows `text` over the page, with `buttons` ([label, onClick]) under it.
  // Null text hides it.
  const show = (text, buttons = [], detail = "") => {
    // The controls hide while a dialog covers the game.
    pad.style.visibility = text === null ? "" : "hidden";
    if (text === null) {
      overlay.hidden = true;
      return;
    }
    const box = document.createElement("div");
    box.className = "box";
    const p = document.createElement("p");
    p.textContent = text;
    box.appendChild(p);
    if (detail) {
      const pre = document.createElement("pre");
      pre.textContent = detail;
      box.appendChild(pre);
    }
    for (const [label, onClick] of buttons) {
      const b = document.createElement("button");
      b.textContent = label;
      b.addEventListener("click", onClick);
      box.appendChild(b);
    }
    overlay.replaceChildren(box);
    overlay.hidden = false;
    const first = box.querySelector("button");
    if (first) first.focus();
  };

  // The on-screen controls: a d-pad and Enter, Esc and Tab, sending the bytes
  // a keyboard would, and a button for the phone's own keyboard when there is
  // something to type.
  const touchControls = (term, stdin) => {
    const BYTES = {
      up: [0x1b, 0x5b, 0x41], down: [0x1b, 0x5b, 0x42],
      right: [0x1b, 0x5b, 0x43], left: [0x1b, 0x5b, 0x44],
      enter: [0x0d], esc: [0x1b], tab: [0x09],
    };
    // A held direction repeats, for long lists.
    const REPEAT_AFTER_MS = 400;
    const REPEAT_EVERY_MS = 90;
    const IDLE_AFTER_MS = 3000;
    // The phone's keyboard stays down until the keyboard button asks for it: a
    // touch on the game would otherwise raise it over half the screen.
    const textarea = term.textarea;
    let typing = false;
    const setTyping = (on) => {
      typing = on;
      textarea.readOnly = !on;
      textarea.setAttribute("inputmode", on ? "text" : "none");
    };
    setTyping(false);
    // Closed by the phone itself (its back key, a tap elsewhere).
    textarea.addEventListener("blur", () => setTyping(false));
    // Touches never reach the terminal, which would take focus for itself and
    // flash the keyboard up and down.
    for (const type of ["pointerdown", "mousedown", "touchstart", "touchend", "click"]) {
      termElement.addEventListener(type, (e) => {
        e.preventDefault();
        e.stopPropagation();
      }, { capture: true, passive: false });
    }
    let idleTimer = null;
    pad.hidden = false;
    pad.classList.add("idle");
    let triedFullscreen = false;
    for (const button of pad.querySelectorAll("button")) {
      const key = button.dataset.key;
      let repeat = null;
      const stop = () => {
        clearTimeout(repeat);
        clearInterval(repeat);
        repeat = null;
        button.classList.remove("active");
      };
      button.addEventListener("pointerdown", (e) => {
        e.preventDefault();
        button.setPointerCapture(e.pointerId);
        button.classList.add("active");
        pad.classList.remove("idle");
        clearTimeout(idleTimer);
        idleTimer = setTimeout(() => pad.classList.add("idle"), IDLE_AFTER_MS);
        if (key === "keyboard") return;
        stdin.push(...BYTES[key]);
        if (["up", "down", "left", "right"].includes(key)) {
          repeat = setTimeout(() => {
            repeat = setInterval(() => stdin.push(...BYTES[key]),
                                 REPEAT_EVERY_MS);
          }, REPEAT_AFTER_MS);
        }
      });
      // On release, not press: a touch's press doesn't count as the player
      // acting, so the browser would refuse both the keyboard and fullscreen.
      button.addEventListener("pointerup", () => {
        stop();
        // Fullscreen where the browser allows it, and on Android the screen
        // can then be held landscape. Asked once, on the first press.
        if (!triedFullscreen && document.fullscreenEnabled &&
            !document.fullscreenElement) {
          triedFullscreen = true;
          document.documentElement.requestFullscreen({ navigationUI: "hide" })
            .then(() => screen.orientation && screen.orientation.lock &&
                        screen.orientation.lock("landscape"))
            .catch(() => {});
        }
        if (key === "keyboard") {
          if (typing) {
            textarea.blur();
          } else {
            setTyping(true);
            textarea.focus();
          }
        }
      });
      // The buttons never take focus from the terminal: that would close the
      // keyboard as soon as it opened.
      button.tabIndex = -1;
      button.addEventListener("mousedown", (e) => e.preventDefault());
      button.addEventListener("pointercancel", stop);
      button.addEventListener("contextmenu", (e) => e.preventDefault());
    }
  };

  // The service worker keeps the game for offline play, and adds the two
  // headers threads need on a host that doesn't send them.
  if ("serviceWorker" in navigator) {
    try {
      await navigator.serviceWorker.register("sw.js");
    } catch (e) {
      console.warn("No service worker:", e);
    }
  }
  if (!window.crossOriginIsolated) {
    if (navigator.serviceWorker && navigator.serviceWorker.controller === null &&
        !sessionStorage.getItem("ms-reloaded")) {
      sessionStorage.setItem("ms-reloaded", "1");
      location.reload();
      return;
    }
    show("This browser can't run the game: it needs SharedArrayBuffer. " +
         "Try a current Chrome, Edge, Firefox or Safari.");
    return;
  }
  sessionStorage.removeItem("ms-reloaded");

  // One tab at a time: two would each write their own copy of the save.
  if (!navigator.locks) {
    show("This browser is too old to run the game.");
    return;
  }
  navigator.locks.request("ms-game", { ifAvailable: true }, (lock) => {
    if (lock === null) {
      show("The game is already open in another tab. Close that one first.",
           [["Try again", () => location.reload()]]);
      return;
    }
    // Held for as long as this tab lives.
    return new Promise(() => start());
  });

  // The signed-in account, or null; throws when the site can't be reached.
  const signedIn = async () => {
    const response = await fetch("/api/me");
    if (!response.ok) throw new Error("status " + response.status);
    return (await response.json()).account;
  };

  async function start() {
    show("Loading…");
    // Left by an update's reload, for this launch only.
    const reloadNote = sessionStorage.getItem(NOTE_KEY);
    sessionStorage.removeItem(NOTE_KEY);
    // Signing in comes first: the save lives in the player's account.
    let account = null;
    try {
      account = await signedIn();
    } catch (e) {
      show("Can't reach the game's site. Check your connection and try again.",
           [["Try again", () => location.reload()]], String(e));
      return;
    }
    if (account === null) {
      show(params.get("signin") === "failed"
             ? "Signing in didn't work. Try again."
             : "Sign in to play. Your game is saved to your Google account.",
           [["Sign in with Google", () => { location.href = "/api/auth/start"; }]]);
      return;
    }
    // This tab's claim on the save: the cloud lets only the device that opened
    // it last write to it.
    const device = crypto.randomUUID();
    let cloud = null;
    try {
      const response = await fetch("/api/claim", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ device }),
      });
      if (!response.ok) throw new Error("status " + response.status);
      cloud = await response.json();
    } catch (e) {
      show("Couldn't load your save. Try again in a moment.",
           [["Try again", () => location.reload()]], String(e));
      return;
    }
    let meta = {};
    try {
      meta = JSON.parse(localStorage.getItem(META_KEY)) || {};
    } catch {}
    const storeMeta = () => localStorage.setItem(META_KEY, JSON.stringify(meta));
    // Keys waiting for the game, which sleeps until told there are some.
    let wakeGame = () => {};
    const stdin = {
      bytes: [],
      push(...bytes) {
        this.bytes.push(...bytes);
        wakeGame();
      },
    };
    const term = new Terminal({
      cols: COLS,
      rows: ROWS,
      scrollback: 0,
      cursorBlink: false,
      fontFamily: '"Cascadia Mono", Consolas, "DejaVu Sans Mono", ' +
                  'Menlo, "Noto Sans Mono", monospace',
      theme: { background: "#000000" },
      // For term.unicode, which takes the game's character widths.
      allowProposedApi: true,
    });
    term.open(termElement);
    // The browser's developer tools keep their keys: the game binds none of
    // them, and xterm would otherwise swallow them.
    term.attachCustomKeyEventHandler((e) =>
      !(e.key === "F12" ||
        (e.ctrlKey && e.shiftKey && ["I", "J", "C"].includes(e.key.toUpperCase()))));
    // WebGL drawn in software (acceleration off, or a blocklisted GPU) took
    // 7.5 cores in a measured run, against 0.2 for the DOM renderer.
    const gpuWebgl = () => {
      const gl = document.createElement("canvas")
          .getContext("webgl2", { failIfMajorPerformanceCaveat: true });
      if (!gl) return false;
      const info = gl.getExtension("WEBGL_debug_renderer_info");
      const name = info ? gl.getParameter(info.UNMASKED_RENDERER_WEBGL) : "";
      gl.getExtension("WEBGL_lose_context")?.loseContext();
      return !/swiftshader|llvmpipe|software|basic render/i.test(name);
    };
    try {
      if (gpuWebgl()) {
        term.loadAddon(new WebglAddon.WebglAddon());
      } else {
        console.info("WebGL isn't on a GPU here: drawing with the DOM renderer");
      }
    } catch (e) {
      console.warn("No WebGL, drawing with the DOM renderer:", e);
    }

    const screenSize = () => {
      const s = termElement.querySelector(".xterm-screen");
      return [s.offsetWidth, s.offsetHeight];
    };
    let cols = COLS;
    let rows = ROWS;
    // Tells the game the grid changed, once it is running.
    let tellGame = () => {};
    // A cell's size per pixel of font. Measured once, on the 120x30 grid at a
    // large size: a wider grid at that size can outgrow its container.
    const probe = 40;
    term.options.fontSize = probe;
    const [probeW, probeH] = screenSize();
    const cellW = probeW / COLS / probe;
    const cellH = probeH / ROWS / probe;
    const fit = () => {
      const fitting = (size, min, max, room, cell) =>
        Math.min(max, Math.max(min, Math.floor(room / (cell * size))));
      const largest = (c, r) =>
        Math.floor(Math.min(roomW / (cellW * c), roomH / (cellH * r)));
      let size = Math.max(6, Math.min(FONT_SIZE, largest(COLS, ROWS)));
      size = Math.max(size, largest(MAX_COLS, MAX_ROWS));
      const nextCols = fitting(size, COLS, MAX_COLS, roomW, cellW);
      const nextRows = fitting(size, ROWS, MAX_ROWS, roomH, cellH);
      if (nextCols !== term.cols || nextRows !== term.rows) {
        term.resize(nextCols, nextRows);
      }
      term.options.fontSize = size;
      // Rounding can leave it a pixel too big.
      while (size > 6) {
        const [w2, h2] = screenSize();
        if (w2 <= roomW && h2 <= roomH) break;
        term.options.fontSize = --size;
      }
      if (nextCols !== cols || nextRows !== rows) {
        cols = nextCols;
        rows = nextRows;
        tellGame();
      }
    };
    fit();
    addEventListener("resize", () => {
      layoutStage();
      fit();
    });
    termElement.classList.add("ready");
    termElement.addEventListener("pointerdown", () => term.focus());
    // A key pressed while the terminal has lost focus (a click outside it, a
    // closed dialog) would otherwise go nowhere. It takes focus back, and an
    // Escape still reaches the game.
    addEventListener("keydown", (e) => {
      if (!overlay.hidden || e.target === term.textarea) return;
      if (e.key === "Escape") {
        stdin.push(0x1b);
        e.preventDefault();
      }
      term.focus();
    }, true);

    if (TOUCH) touchControls(term, stdin);

    // Keys go to the game as the bytes a terminal would send.
    const encoder = new TextEncoder();
    term.onData((s) => {
      stdin.push(...encoder.encode(s));
    });
    term.onBinary((s) => {
      for (let i = 0; i < s.length; ++i) stdin.push(s.charCodeAt(i) & 0xff);
    });

    // ftxui ends every frame with a NUL, so the screen is written whole.
    let stdout = [];
    const stderr = [];
    const onStdout = (bytes) => {
      for (let end; (end = bytes.indexOf(0)) !== -1;
           bytes = bytes.subarray(end + 1)) {
        for (const part of stdout) term.write(part);
        stdout = [];
        if (end > 0) term.write(bytes.subarray(0, end));
      }
      if (bytes.length > 0) stdout.push(bytes);
    };
    const decoder = new TextDecoder();
    const stderrText = () => decoder.decode(new Uint8Array(stderr)).trim();

    // Writes to /save reach the browser's storage only when synced. Syncs run
    // one at a time, and one asked for during another runs after it.
    let syncing = Promise.resolve();
    let queued = null;
    const persist = () => {
      if (queued) return queued;
      queued = syncing.then(() => new Promise((resolve) => {
        queued = null;
        game.FS.syncfs(false, (err) => {
          if (err) console.error("Could not store the save:", err);
          saved();
          resolve();
        });
      }));
      syncing = queued;
      return queued;
    };

    // --- The cloud save ---
    // Set once another device opens the save: this tab stops writing it.
    let lost = false;
    // Set once the site says the player is signed out.
    let signedOut = false;
    let lastUpload = 0;
    let uploading = null;
    let uploadTimer = null;
    const loseLease = () => {
      if (lost) return;
      lost = true;
      // The cloud's copy is the one to play from now on, here as anywhere.
      meta.dirty = false;
      meta.base = -1;
      storeMeta();
      if (window.msMusic) msMusic.pause();
      show("Your save was opened on another device, so this tab stopped. " +
           "Your progress up to then is saved.",
           [["Play here instead", () => location.reload()]]);
    };
    const upload = async (keepalive = false) => {
      if (lost || !meta.dirty || meta.chosen || !game) return;
      let bytes;
      try {
        bytes = game.FS.readFile(SAVE_PATH);
      } catch {
        return;
      }
      const savedAt = meta.saved_at;
      lastUpload = Date.now();
      try {
        const response = await fetch(
          `/api/save?device=${device}&saved_at=${savedAt}`,
          { method: "PUT", body: bytes, keepalive: keepalive && bytes.length < 60000 });
        if (response.status === 409) return loseLease();
        if (response.status === 401) {
          signedOut = true;
          show("You were signed out. Sign in again to keep saving.",
               [["Sign in with Google", () => { location.href = "/api/auth/start"; }]]);
          return;
        }
        if (!response.ok) throw new Error("status " + response.status);
        const { version } = await response.json();
        meta.base = version;
        if (meta.saved_at === savedAt) meta.dirty = false;
        storeMeta();
      } catch (e) {
        // Kept for the next try: the save is still here, marked unsent.
        console.warn("Couldn't reach the cloud save:", e);
      }
    };
    // Uploads now, or once UPLOAD_EVERY_MS has passed since the last one.
    const sync = (force = false) => {
      if (lost || !meta.dirty) return Promise.resolve();
      const wait = force ? 0 : lastUpload + UPLOAD_EVERY_MS - Date.now();
      if (wait > 0) {
        if (!uploadTimer) {
          uploadTimer = setTimeout(() => { uploadTimer = null; sync(); }, wait);
        }
        return Promise.resolve();
      }
      if (!uploading) {
        uploading = upload().finally(() => { uploading = null; });
      }
      return uploading;
    };
    // The game wrote its save and the browser stored it.
    const saved = () => {
      if (lost) return;
      meta.dirty = true;
      meta.saved_at = Date.now();
      // The game saves as soon as it has loaded, so the chosen file was read.
      delete meta.chosen;
      storeMeta();
      sync();
    };
    setInterval(async () => {
      if (lost) return;
      try {
        const response = await fetch(`/api/lease?device=${device}`);
        if (response.ok && !(await response.json()).held) loseLease();
      } catch {}
    }, LEASE_CHECK_MS);

    let game = null;

    // --- Updates ---
    // Called once the game has written its save and its note.
    let onReady = () => {};
    // Reloads into a newer version once the player pauses. Everything is saved
    // and in the cloud first; if that fails, it tries again later.
    const updateWhenIdle = () => {
      const notice = document.getElementById("update");
      let lastInput = Date.now();
      for (const type of ["keydown", "pointerdown"]) {
        addEventListener(type, () => { lastInput = Date.now(); },
                         { capture: true });
      }
      let lastCheck = Date.now();
      let next = null;
      let seenAt = 0;
      let notBefore = 0;
      const check = async () => {
        lastCheck = Date.now();
        const response = await fetch("/version", { cache: "no-store" });
        if (!response.ok) return;
        const live = (await response.text()).trim();
        // Anything else is an error page.
        if (!/^[0-9a-f]{12}$/.test(live)) return;
        if (live === VERSION || live === sessionStorage.getItem(UPDATED_KEY)) {
          next = null;
        } else if (live !== next) {
          next = live;
          seenAt = Date.now();
        }
      };
      const update = async () => {
        show("Updating…");
        const ready = new Promise((resolve) => { onReady = resolve; });
        game._ms_prepare_reload();
        const wrote = await Promise.race([
          ready.then(() => persist()).then(() => true),
          new Promise((resolve) => setTimeout(() => resolve(false), 10000)),
        ]);
        if (uploading) await uploading;
        await upload();
        // Each of these has its own message up.
        if (lost || signedOut || over) return;
        if (!wrote || meta.dirty || game._ms_reload_interrupts()) {
          show(null);
          term.focus();
          notBefore = Date.now() + UPDATE_IDLE_MS;
          return;
        }
        sessionStorage.setItem(UPDATED_KEY, next);
        sessionStorage.setItem(
          NOTE_KEY, String.fromCharCode(...game.FS.readFile(NOTE_PATH)));
        location.reload();
        // The page lives on for a moment; nothing more should start in it.
        await new Promise(() => {});
      };
      const tick = async () => {
        if (lost || signedOut || over) {
          notice.hidden = true;
          return;
        }
        const every = game._ms_outdated() ? OUTDATED_CHECK_MS : VERSION_CHECK_MS;
        if (Date.now() - lastCheck >= every) await check();
        notice.hidden = next === null;
        const now = Date.now();
        if (next !== null && now - lastInput >= UPDATE_IDLE_MS &&
            now - seenAt >= UPDATE_IDLE_MS && now >= notBefore &&
            !game._ms_reload_interrupts()) {
          await update();
        }
      };
      const loop = async () => {
        try {
          await tick();
        } catch (e) {
          console.warn("Couldn't check for an update:", e);
        }
        setTimeout(loop, UPDATE_TICK_MS);
      };
      loop();
    };

    window.msPage = {
      persist,
      readyToReload: () => onReady(),
      // Behind the save's own persist, which the game asked for first.
      async signOut() {
        show("Signing out…");
        if (window.msMusic) msMusic.pause();
        await persist();
        if (uploading) await uploading;
        await upload();
        location.href = "/api/auth/signout";
      },
      download(bytes) {
        const url = URL.createObjectURL(new Blob([bytes]));
        const a = document.createElement("a");
        a.href = url;
        a.download = "ms.save";
        a.click();
        setTimeout(() => URL.revokeObjectURL(url), 10000);
      },
      // The save as stored, for the smoke test to load into another account.
      readSave() {
        return Array.from(game.FS.readFile(SAVE_PATH));
      },
      // Sends the save to the cloud now, for the smoke test.
      sync: () => sync(true),
      // What this browser knows of its cloud save, for the smoke test.
      cloudState: () => ({ ...meta, lost }),
      // Asks the game for a save now, as hiding the tab does.
      save() {
        game._ms_request_save();
      },
      // What the terminal shows, for the smoke test (tools/web_smoke.js).
      // The grid's size and font, for tests.
      grid() {
        return { cols: term.cols, rows: term.rows, font: term.options.fontSize };
      },
      screenText() {
        const buffer = term.buffer.active;
        const lines = [];
        for (let y = 0; y < buffer.length; ++y) {
          lines.push(buffer.getLine(y).translateToString(true));
        }
        return lines.join("\n");
      },
    };

    // What to do when the game stops: show why, and the ways forward.
    let over = false;
    const stopped = () => {
      over = true;
      if (meta.chosen) {
        // The file the player chose at the welcome didn't load: back there,
        // to choose another or start anew.
        show("The game stopped.",
             [["Back", () => {
               try { runtime.FS.unlink(SAVE_PATH); } catch {}
               meta = {};
               storeMeta();
               runtime.FS.syncfs(false, () => location.reload());
             }]],
             stderrText().replaceAll(SAVE_PATH, meta.chosen));
        return;
      }
      const exists = (() => {
        try { return game.FS.analyzePath(SAVE_PATH).exists; } catch { return false; }
      })();
      const buttons = [["Reload", () => location.reload()]];
      if (exists) {
        buttons.push(["Download the save", () => {
          msPage.download(game.FS.readFile(SAVE_PATH));
        }]);
      }
      show("The game stopped.", buttons, stderrText());
    };

    // An account with no save yet: a new game, or one the player already has
    // as a file. The game waits on the answer.
    const welcome = (module) => {
      const begin = () => {
        show("Loading…");
        module.removeRunDependency("save");
      };
      const input = document.createElement("input");
      input.type = "file";
      input.addEventListener("change", async () => {
        const file = input.files[0];
        if (!file) return;
        module.FS.writeFile(SAVE_PATH,
                            new Uint8Array(await file.arrayBuffer()));
        meta = { account, base: 0, dirty: true, saved_at: Date.now(),
                 chosen: file.name };
        storeMeta();
        await new Promise((resolve) => module.FS.syncfs(false, resolve));
        begin();
      });
      show("Welcome! Start a new save, or load an ms.save file you already have.",
           [["New save", begin], ["Load ms.save…", () => input.click()]]);
    };

    // Picks the save to play: the cloud's, unless this browser holds a newer
    // one that hasn't reached it yet. Returns false when there is neither.
    const chooseSave = (module) => {
      const exists = module.FS.analyzePath(SAVE_PATH).exists;
      if (exists && meta.account !== account) {
        // Another account's save: kept aside, never played or sent here.
        module.FS.rename(SAVE_PATH, SAVE_PATH + "." + (meta.account || "unknown")
                         .replace(/[^A-Za-z0-9_.-]/g, "_"));
        meta = {};
      }
      const local = exists && meta.account === account;
      if (cloud.save) {
        // A save this browser played on but never sent wins if it grew from
        // the cloud's current copy, or if both moved on and it was played more
        // recently.
        const keepLocal = local && meta.dirty &&
          (meta.base === cloud.version || meta.saved_at > cloud.saved_at);
        if (!keepLocal) {
          const text = atob(cloud.save.replace(/-/g, "+").replace(/_/g, "/"));
          module.FS.writeFile(SAVE_PATH,
                              Uint8Array.from(text, (c) => c.charCodeAt(0)));
          meta = { account, base: cloud.version, dirty: false,
                   saved_at: cloud.saved_at };
          storeMeta();
        }
        return true;
      }
      if (local) {
        // Played here but never sent: it goes up as soon as the game runs.
        meta.dirty = true;
        storeMeta();
        return true;
      }
      return false;
    };

    // Characters take the columns the game's own layout gives them. xterm.js
    // would otherwise draw most emoji one column wide and shift the row.
    const useGameWidths = (module) => {
      const known = new Uint8Array(0x110000).fill(255);
      const wcwidth = (cp) => {
        let w = known[cp];
        if (w === 255) {
          w = Math.max(0, Math.min(2, module._ms_glyph_width(cp)));
          known[cp] = w;
        }
        return w;
      };
      term.unicode.register({
        version: "ftxui",
        wcwidth,
        // As xterm's Unicode 11 provider: a zero-width character joins the
        // one before it.
        charProperties(cp, preceding) {
          let width = wcwidth(cp);
          let join = width === 0 && preceding !== 0;
          if (join) {
            const before = (preceding >> 1) & 3;
            if (before === 0) join = false;
            else if (before > width) width = before;
          }
          return (width << 1) | (join ? 1 : 0);
        },
      });
      term.unicode.activeVersion = "ftxui";
    };

    const script = document.createElement("script");
    script.src = BASE + "/ms.js";
    await new Promise((resolve, reject) => {
      script.onload = resolve;
      script.onerror = reject;
      document.head.appendChild(script);
    });

    let runtime = null;
    game = await createGame({
      locateFile: (path) => BASE + "/" + path,
      // A test page names its own server (?server=127.0.0.1:21711); the game
      // otherwise connects to the one it was built with.
      arguments: params.get("server") ? ["--server=" + params.get("server")] : [],
      // The game's socket is carried over a WebSocket: secure from a secure
      // page, as browsers require, and plain for a local test server.
      websocket: {
        url: location.protocol === "https:" ? "wss://" : "ws://",
        subprotocol: "binary",
      },
      preRun: [(module) => {
        runtime = module;
        // 0 when there's nothing: ftxui reads one byte at a time until it
        // gets a NUL, and an empty read would leave its last byte in place.
        module.FS.init(() => (stdin.bytes.length ? stdin.bytes.shift() : 0),
                       null, (code) => stderr.push(code));
        if (reloadNote) {
          module.FS.writeFile(
            NOTE_PATH, Uint8Array.from(reloadNote, (c) => c.charCodeAt(0)));
        }
        module.FS.mkdir(SAVE_DIR);
        module.FS.mount(module.IDBFS, { autoPersist: false }, SAVE_DIR);
        module.addRunDependency("save");
        module.FS.syncfs(true, (err) => {
          if (err) console.error("Could not read the save:", err);
          if (chooseSave(module)) {
            module.removeRunDependency("save");
          } else {
            welcome(module);
          }
        });
      }],
      onRuntimeInitialized() {
        // The runtime's own stdout hands over one byte at a time. The copy is
        // needed: the heap is shared, and the game writes on.
        const out = runtime.FS.streams[1];
        out.stream_ops = {
          ...out.stream_ops,
          write(stream, buffer, offset, length) {
            // The heap's bytes come signed, which xterm.js misreads.
            onStdout(new Uint8Array(buffer.subarray(offset, offset + length)));
            return length;
          },
        };
        // Before main runs, so the game lays itself out at this size.
        runtime._ftxui_on_resize(cols, rows);
        tellGame = () => runtime._ftxui_on_resize(cols, rows);
        wakeGame = () => runtime._ftxui_on_input();
        useGameWidths(runtime);
      },
      print: (s) => console.log(s),
      printErr: (s) => console.error(s),
      onExit: stopped,
      onAbort: stopped,
    });
    show(null);
    term.focus();
    // A save kept from before (played here, never sent) goes up now.
    sync(true);

    updateWhenIdle();

    // A hidden tab may never come back, so the game saves on the way out, and
    // the save goes to the cloud as the tab goes.
    document.addEventListener("visibilitychange", () => {
      if (document.visibilityState === "hidden") {
        msPage.save();
        setTimeout(() => sync(true), 1500);
      }
    });
    addEventListener("pagehide", () => {
      msPage.save();
      if (!lost && meta.dirty) upload(/*keepalive=*/true);
    });
  }
})();
