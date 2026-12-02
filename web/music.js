// The game's music, played for src/audio/music_player_web.cc. Two <audio>
// elements crossfade like the desktop player's two sounds; the browser streams
// each track the first time it plays and the service worker keeps it.
"use strict";

window.msMusic = (() => {
  const players = [new Audio(), new Audio()];
  for (const p of players) {
    p.preload = "auto";
  }
  let live = 0;
  let master = 0.1;
  // Each element's fade level, multiplied by the master volume.
  const gain = [0, 0];
  const fades = [null, null];
  // Browsers refuse to start sound before the player has pressed something.
  // What was asked for meanwhile starts on the first key or touch.
  let blocked = null;

  const apply = (i) => {
    players[i].volume = Math.max(0, Math.min(1, master * gain[i]));
  };

  const fade = (i, to, ms, then) => {
    clearInterval(fades[i]);
    const from = gain[i];
    const start = performance.now();
    fades[i] = setInterval(() => {
      const t = Math.min(1, (performance.now() - start) / ms);
      gain[i] = from + (to - from) * t;
      apply(i);
      if (t >= 1) {
        clearInterval(fades[i]);
        fades[i] = null;
        if (then) then();
      }
    }, 20);
  };

  const start = (p) => {
    p.play().catch((e) => {
      if (e.name === "NotAllowedError") blocked = p;
    });
  };

  const unblock = () => {
    if (blocked) {
      const p = blocked;
      blocked = null;
      start(p);
    }
  };
  window.addEventListener("keydown", unblock, true);
  window.addEventListener("pointerdown", unblock, true);

  const url = (name) => "bgm/" + encodeURIComponent(name) + ".mp3";

  return {
    play(name, looping, fadeMs) {
      const old = live;
      live = 1 - live;
      fade(old, 0, fadeMs, () => players[old].pause());
      const p = players[live];
      clearInterval(fades[live]);
      p.src = url(name);
      p.loop = looping;
      gain[live] = 0;
      apply(live);
      start(p);
      fade(live, 1, fadeMs);
    },
    setLooping(looping) {
      players[live].loop = looping;
    },
    pause() {
      players[live].pause();
    },
    resume() {
      start(players[live]);
    },
    seek(seconds) {
      players[live].currentTime = seconds;
    },
    fadeOut(fadeMs) {
      const i = live;
      fade(i, 0, fadeMs, () => players[i].pause());
    },
    stop() {
      for (const p of players) p.pause();
    },
    position() {
      return players[live].currentTime || 0;
    },
    ending(fadeMs) {
      const p = players[live];
      if (p.ended) return true;
      if (!p.duration || isNaN(p.duration)) return false;
      return p.duration - p.currentTime <= fadeMs / 1000;
    },
    setVolume(v) {
      master = v;
      apply(0);
      apply(1);
    },
  };
})();
