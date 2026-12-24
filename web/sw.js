// Keeps the game playable offline. The page and this file always come from
// the network when it's there; a version's own files (/v/<version>/) never
// change, so they come from the cache; a music track is kept once it has
// played. The bundler writes the version and its file list in.
"use strict";

const VERSION = "@VERSION@";
const FILES = @FILES@;
const GAME_CACHE = "game-" + VERSION;
const MUSIC_CACHE = "music";

// Threads need these on the page, and a host that doesn't send them gets
// them here.
const isolate = (response) => {
  const headers = new Headers(response.headers);
  headers.set("Cross-Origin-Opener-Policy", "same-origin");
  headers.set("Cross-Origin-Embedder-Policy", "require-corp");
  return new Response(response.body, {
    status: response.status,
    statusText: response.statusText,
    headers,
  });
};

self.addEventListener("install", (event) => {
  event.waitUntil((async () => {
    const cache = await caches.open(GAME_CACHE);
    await cache.addAll(["./", ...FILES]);
    await self.skipWaiting();
  })());
});

self.addEventListener("activate", (event) => {
  event.waitUntil((async () => {
    for (const name of await caches.keys()) {
      if (name !== GAME_CACHE && name !== MUSIC_CACHE) {
        await caches.delete(name);
      }
    }
    await self.clients.claim();
  })());
});

// A cached track answered as the byte range the <audio> element asked for.
const ranged = async (request, response) => {
  const range = request.headers.get("Range");
  const match = range && /bytes=(\d*)-(\d*)/.exec(range);
  if (!match) return response;
  const blob = await response.blob();
  const start = match[1] ? Number(match[1]) : 0;
  const end = match[2] ? Number(match[2]) : blob.size - 1;
  return new Response(blob.slice(start, end + 1), {
    status: 206,
    headers: {
      "Content-Type": response.headers.get("Content-Type") || "audio/mpeg",
      "Content-Range": `bytes ${start}-${end}/${blob.size}`,
      "Content-Length": String(end - start + 1),
    },
  });
};

self.addEventListener("fetch", (event) => {
  const url = new URL(event.request.url);
  // The server side (sign-in, the cloud save) is never cached: a sign-in
  // navigation stored as the page would replace the game. Nor is the live
  // version, which tells a running page it is out of date.
  if (url.origin !== location.origin || event.request.method !== "GET" ||
      url.pathname.startsWith("/api/") || url.pathname === "/version") {
    return;
  }
  if (event.request.mode === "navigate") {
    event.respondWith((async () => {
      try {
        const response = await fetch(event.request);
        const cache = await caches.open(GAME_CACHE);
        await cache.put("./", response.clone());
        return isolate(response);
      } catch {
        const cached = await caches.match("./");
        return cached ? isolate(cached) : Response.error();
      }
    })());
    return;
  }
  if (url.pathname.includes("/bgm/")) {
    event.respondWith((async () => {
      const cache = await caches.open(MUSIC_CACHE);
      let response = await cache.match(url.pathname);
      if (!response) {
        // The whole file, whatever range was asked for, so the cache holds a
        // track that plays from anywhere.
        response = await fetch(url.pathname);
        if (!response.ok) return response;
        await cache.put(url.pathname, response.clone());
      }
      return ranged(event.request, response);
    })());
    return;
  }
  event.respondWith((async () => {
    const cached = await caches.match(event.request);
    return cached || fetch(event.request);
  })());
});
