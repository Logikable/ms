// The site's server side, run by Cloudflare Pages as _worker.js: Google
// sign-in, the cloud save, and the music, which only a signed-in player gets.
// Everything else is the static site (env.ASSETS).
//
// Bindings, set on the Pages project (tools/deploy_web.py):
//   DB                    D1 database holding the saves
//   GOOGLE_CLIENT_ID      the OAuth web client
//   GOOGLE_CLIENT_SECRET  its secret, for exchanging the sign-in code
//   SESSION_KEY           signs the session cookie
//   DEV_LOGIN             "1" only in tools' local test server: allows
//                         /api/auth/dev, a sign-in without Google
"use strict";

const SESSION_COOKIE = "ms_session";
const STATE_COOKIE = "ms_oauth_state";
const SESSION_SECONDS = 30 * 24 * 3600;
// A save is a few tens of KB; anything near this is not one.
const MAX_SAVE_BYTES = 1 << 20;
// A copy of the save is kept at most this often, and this many are kept, so
// one can be restored by hand. Uploads come every few minutes; copying every
// one would spend the free plan's daily writes.
const HISTORY_EVERY_MS = 3600 * 1000;
const HISTORY_KEPT = 10;

const SCHEMA = [
  `CREATE TABLE IF NOT EXISTS saves (
     account TEXT PRIMARY KEY, version INTEGER NOT NULL,
     saved_at INTEGER NOT NULL, bytes BLOB NOT NULL)`,
  // Which device may write the account's save: the one that opened it last.
  `CREATE TABLE IF NOT EXISTS leases (
     account TEXT PRIMARY KEY, device TEXT NOT NULL,
     claimed_at INTEGER NOT NULL)`,
  `CREATE TABLE IF NOT EXISTS history (
     account TEXT NOT NULL, version INTEGER NOT NULL,
     saved_at INTEGER NOT NULL, bytes BLOB NOT NULL,
     PRIMARY KEY (account, version))`,
];
let schemaReady = null;

const encoder = new TextEncoder();

const base64url = (data) => {
  const bytes = new Uint8Array(data);
  let text = "";
  // In pieces: spreading a whole save into one call can overflow the stack.
  for (let i = 0; i < bytes.length; i += 0x8000) {
    text += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  }
  return btoa(text).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
};

const fromBase64url = (text) =>
  Uint8Array.from(atob(text.replace(/-/g, "+").replace(/_/g, "/")),
                  (c) => c.charCodeAt(0));

const hmac = async (env, text) => {
  const key = await crypto.subtle.importKey(
    "raw", encoder.encode(env.SESSION_KEY), { name: "HMAC", hash: "SHA-256" },
    false, ["sign"]);
  return base64url(await crypto.subtle.sign("HMAC", key, encoder.encode(text)));
};

const cookies = (request) => {
  const out = {};
  for (const part of (request.headers.get("Cookie") || "").split(";")) {
    const at = part.indexOf("=");
    if (at > 0) out[part.slice(0, at).trim()] = part.slice(at + 1).trim();
  }
  return out;
};

const cookie = (name, value, seconds) =>
  `${name}=${value}; Path=/; Max-Age=${seconds}; HttpOnly; Secure; SameSite=Lax`;

// The session cookie: the account and an expiry, signed.
const makeSession = async (env, account) => {
  const body = base64url(encoder.encode(JSON.stringify({
    a: account, e: Math.floor(Date.now() / 1000) + SESSION_SECONDS,
  })));
  return cookie(SESSION_COOKIE, body + "." + await hmac(env, body),
                SESSION_SECONDS);
};

// The signed-in account, or null.
const sessionAccount = async (env, request) => {
  const value = cookies(request)[SESSION_COOKIE];
  if (!value) return null;
  const [body, signature] = value.split(".");
  if (!body || !signature || signature !== await hmac(env, body)) return null;
  try {
    const { a, e } = JSON.parse(new TextDecoder().decode(fromBase64url(body)));
    return e > Date.now() / 1000 && typeof a === "string" ? a : null;
  } catch {
    return null;
  }
};

const json = (value, status = 200, headers = {}) =>
  new Response(JSON.stringify(value), {
    status,
    headers: { "Content-Type": "application/json", "Cache-Control": "no-store",
               ...headers },
  });

const redirect = (location, headers = {}) =>
  new Response(null, { status: 302, headers: { Location: location, ...headers } });

const callbackUrl = (request) => new URL("/api/auth/callback", request.url).href;

// The account is Google's subject id, never the email: it never changes, and
// nothing about the player beyond it is stored.
const accountFor = (sub) => "g:" + sub;

const startSignIn = (request, env) => {
  const state = base64url(crypto.getRandomValues(new Uint8Array(16)));
  const url = new URL("https://accounts.google.com/o/oauth2/v2/auth");
  url.search = new URLSearchParams({
    client_id: env.GOOGLE_CLIENT_ID,
    redirect_uri: callbackUrl(request),
    response_type: "code",
    scope: "openid",
    state,
    prompt: "select_account",
  });
  return redirect(url.href, { "Set-Cookie": cookie(STATE_COOKIE, state, 600) });
};

const finishSignIn = async (request, env) => {
  const url = new URL(request.url);
  const state = url.searchParams.get("state");
  const code = url.searchParams.get("code");
  if (!code || !state || state !== cookies(request)[STATE_COOKIE]) {
    return redirect("/?signin=failed");
  }
  // The code is traded for the ID token straight from Google over TLS, so the
  // token needs no signature check of its own.
  const response = await fetch("https://oauth2.googleapis.com/token", {
    method: "POST",
    headers: { "Content-Type": "application/x-www-form-urlencoded" },
    body: new URLSearchParams({
      code,
      client_id: env.GOOGLE_CLIENT_ID,
      client_secret: env.GOOGLE_CLIENT_SECRET,
      redirect_uri: callbackUrl(request),
      grant_type: "authorization_code",
    }),
  });
  if (!response.ok) return redirect("/?signin=failed");
  const { id_token } = await response.json();
  let claims = null;
  try {
    claims = JSON.parse(new TextDecoder().decode(
      fromBase64url(id_token.split(".")[1])));
  } catch {
    return redirect("/?signin=failed");
  }
  if (claims.aud !== env.GOOGLE_CLIENT_ID || !claims.sub) {
    return redirect("/?signin=failed");
  }
  const headers = new Headers({ Location: "/" });
  headers.append("Set-Cookie", await makeSession(env, accountFor(claims.sub)));
  headers.append("Set-Cookie", cookie(STATE_COOKIE, "", 0));
  return new Response(null, { status: 302, headers });
};

// The local test server's sign-in: no Google, any test account. Refused
// unless the server was started with DEV_LOGIN and is on this machine.
const devSignIn = async (request, env) => {
  const url = new URL(request.url);
  const local = url.hostname === "127.0.0.1" || url.hostname === "localhost";
  if (env.DEV_LOGIN !== "1" || !local) {
    return new Response("Not found", { status: 404 });
  }
  const who = url.searchParams.get("account") || "tester";
  return redirect("/", { "Set-Cookie": await makeSession(env, "dev:" + who) });
};

const ensureSchema = (env) => {
  if (!schemaReady) {
    schemaReady = env.DB.batch(SCHEMA.map((sql) => env.DB.prepare(sql)))
      .catch((e) => { schemaReady = null; throw e; });
  }
  return schemaReady;
};

// Opening the game takes the save: this device becomes the one that may write
// it, and gets what the cloud holds.
const claim = async (env, account, request) => {
  const { device } = await request.json();
  if (typeof device !== "string" || device.length > 64) {
    return json({ error: "bad device" }, 400);
  }
  const now = Date.now();
  const [, found] = await env.DB.batch([
    env.DB.prepare(
      `INSERT INTO leases (account, device, claimed_at) VALUES (?1, ?2, ?3)
       ON CONFLICT (account) DO UPDATE SET device = ?2, claimed_at = ?3`)
      .bind(account, device, now),
    env.DB.prepare("SELECT version, saved_at, bytes FROM saves WHERE account = ?1")
      .bind(account),
  ]);
  const row = found.results[0];
  return json(row ? {
    version: row.version,
    saved_at: row.saved_at,
    save: base64url(row.bytes),
  } : { version: 0, saved_at: 0, save: null });
};

// Whether `device` still holds the lease.
const leaseHeld = async (env, account, device) => {
  const row = await env.DB.prepare(
    "SELECT device FROM leases WHERE account = ?1").bind(account).first();
  return row !== null && row.device === device;
};

const upload = async (env, account, request) => {
  const url = new URL(request.url);
  const device = url.searchParams.get("device") || "";
  const savedAt = Number(url.searchParams.get("saved_at")) || Date.now();
  const bytes = new Uint8Array(await request.arrayBuffer());
  if (bytes.length === 0 || bytes.length > MAX_SAVE_BYTES) {
    return json({ error: "bad save" }, 400);
  }
  // One statement, so the lease check and the write can't be split by another
  // device claiming in between.
  const written = await env.DB.prepare(
    `INSERT INTO saves (account, version, saved_at, bytes)
       SELECT ?1, 1, ?2, ?3
       WHERE (SELECT device FROM leases WHERE account = ?1) = ?4
     ON CONFLICT (account) DO UPDATE
       SET version = saves.version + 1, saved_at = ?2, bytes = ?3
     RETURNING version`).bind(account, savedAt, bytes, device).first();
  if (written === null) return json({ error: "elsewhere" }, 409);
  const last = await env.DB.prepare(
    "SELECT MAX(saved_at) AS at FROM history WHERE account = ?1")
    .bind(account).first();
  if (!last || last.at === null || savedAt - last.at >= HISTORY_EVERY_MS) {
    await env.DB.batch([
      env.DB.prepare(
        `INSERT OR REPLACE INTO history (account, version, saved_at, bytes)
         VALUES (?1, ?2, ?3, ?4)`).bind(account, written.version, savedAt, bytes),
      env.DB.prepare(
        `DELETE FROM history WHERE account = ?1 AND version NOT IN
           (SELECT version FROM history WHERE account = ?1
            ORDER BY version DESC LIMIT ?2)`).bind(account, HISTORY_KEPT),
    ]);
  }
  return json({ version: written.version });
};

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    const path = url.pathname;
    if (path === "/api/auth/start") return startSignIn(request, env);
    if (path === "/api/auth/callback") return finishSignIn(request, env);
    if (path === "/api/auth/dev") return devSignIn(request, env);
    if (path === "/api/auth/signout") {
      return redirect("/", { "Set-Cookie": cookie(SESSION_COOKIE, "", 0) });
    }

    const account = await sessionAccount(env, request);
    if (path.startsWith("/api/")) {
      if (path === "/api/me") {
        // Each visit renews the session, so a player who keeps playing is
        // never signed out.
        return account
          ? json({ account }, 200, { "Set-Cookie": await makeSession(env, account) })
          : json({ account: null });
      }
      if (!account) return json({ error: "signed out" }, 401);
      await ensureSchema(env);
      if (path === "/api/claim" && request.method === "POST") {
        return claim(env, account, request);
      }
      if (path === "/api/save" && request.method === "PUT") {
        return upload(env, account, request);
      }
      if (path === "/api/lease" && request.method === "GET") {
        return json({ held: await leaseHeld(env, account,
                                            url.searchParams.get("device")) });
      }
      return json({ error: "not found" }, 404);
    }
    if (path.startsWith("/bgm/") && !account) {
      return new Response("Sign in for music", { status: 401 });
    }
    return env.ASSETS.fetch(request);
  },
};
