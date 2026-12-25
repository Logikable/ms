// Plays the browser build in headless Chromium against a local copy of the
// site's server side (wrangler pages dev with DEV_LOGIN): it asks for a
// sign-in, starts, takes keys, saves to the cloud, comes back after a reload,
// opens on a second device from the cloud, which stops the first, and starts
// a new account from a save file. Run by tools/deploy_web.py before anything
// goes up.
//
//   node tools/web_smoke.js <url>
//
// Needs Playwright (`npm i playwright && npx playwright install chromium`),
// found through NODE_PATH.
const { chromium } = require("playwright");

const fail = (why, text) => {
  console.error("web_smoke: " + why + (text ? "\n" + text : ""));
  process.exit(1);
};

const screen = (page) => page.evaluate(
    () => (window.msPage && msPage.screenText) ? msPage.screenText() : "");

const waitFor = async (page, what, test, seconds = 30) => {
  for (let i = 0; i < seconds * 4; ++i) {
    const text = await screen(page);
    if (test(text)) return text;
    await page.waitForTimeout(250);
  }
  fail("timed out waiting for " + what, await screen(page));
};

// The EXP bar's own line: "<exp> (<percent>%)".
const expLine = (text) => {
  const m = /^\s*([\d,]+) \(([\d.]+)%\)\s*$/m.exec(text);
  return m ? m[1] : null;
};

// A save of level 50 characters, the first with the offline check: SaveGame in
// src/protos/save.proto, written by hand since nothing here can read a .proto.
const rosterSave = (names) => {
  const field = (number, bytes) => [number << 3 | 2, bytes.length, ...bytes];
  const characters = names.map((name) =>
      field(9, field(1, [...field(1, [...Buffer.from(name)]), 2 << 3, 50])));
  return Buffer.from([1 << 3, 5, ...characters.flat()]);
};

(async () => {
  const url = process.argv[2];
  const browser = await chromium.launch();
  const context = await browser.newContext({
    viewport: { width: 1600, height: 900 },
  });
  const page = await context.newPage();
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.message));
  const music = [];
  page.on("response", (r) => {
    if (r.url().includes("/bgm/")) music.push(r.status());
  });

  const origin = new URL(url).origin;
  // Each run its own accounts, so a kept local database can't confuse it.
  const run = Date.now().toString(36);
  const signIn = async (p, who, options = "") => {
    await p.goto(origin + "/api/auth/dev?account=" + who + "-" + run);
    await p.goto(url + options);
  };
  const overlayText = (p) => p.evaluate(
      () => document.getElementById("overlay").innerText);

  // Signed out: the sign-in is the only way in, and there's no music.
  await page.goto(url);
  await page.getByRole("button", { name: "Sign in with Google" }).waitFor();
  const track = await page.evaluate(async () =>
      (await fetch("/bgm/")).status);
  if (track !== 401) fail("music answered a signed-out player with " + track);

  // A new account starts with the choice of a new save or a file.
  await signIn(page, "first");
  await page.getByRole("button", { name: "New save" }).click();
  await waitFor(page, "the main screen", (t) => t.includes("Combat"));
  if (!(await page.evaluate(() => crossOriginIsolated))) {
    fail("the page isn't cross-origin isolated");
  }

  // Focus starts on Combat: Enter opens the maps, Down is the first one with
  // monsters, and Enter, Enter moves there.
  for (const key of ["Enter", "ArrowDown", "Enter", "Enter"]) {
    await page.keyboard.press(key);
    await page.waitForTimeout(300);
  }
  text = await waitFor(page, "EXP from fighting",
                       (t) => expLine(t) !== null && expLine(t) !== "0", 60);
  // Escape closes the map picker while the mouse moves over the page: mouse
  // reports used to merge with it and swallow it.
  await page.keyboard.press("Enter");
  await waitFor(page, "the map picker", (t) => t.includes("╭ Maps"));
  let moving = true;
  const mover = (async () => {
    for (let i = 0; moving; ++i) {
      await page.mouse.move(200 + (i % 50) * 20, 300 + (i % 7) * 30);
      await page.waitForTimeout(5);
    }
  })();
  await page.waitForTimeout(300);
  await page.keyboard.press("Escape");
  await waitFor(page, "Escape to close the map picker",
                (t) => !t.includes("╭ Maps"), 1);
  moving = false;
  await mover;

  // And with the terminal unfocused, as after a click outside it.
  await page.keyboard.press("Enter");
  await waitFor(page, "the map picker", (t) => t.includes("╭ Maps"));
  await page.evaluate(() => document.activeElement.blur());
  await page.keyboard.press("Escape");
  await waitFor(page, "an unfocused Escape to close the map picker",
                (t) => !t.includes("╭ Maps"), 1);

  if (!music.some((status) => status === 200 || status === 206)) {
    fail("no music was fetched: " + JSON.stringify(music));
  }
  const playing = await page.evaluate(
      () => [...document.querySelectorAll("audio")].length === 0 &&
            msMusic.position() > 0);
  if (!playing) fail("the music isn't playing");
  await page.evaluate(() => msPage.save());
  await page.waitForTimeout(2000);
  const saved = expLine(await screen(page));
  await page.evaluate(() => msPage.sync());
  const state = await page.evaluate(() => msPage.cloudState());
  if (state.dirty || !(state.base >= 1)) {
    fail("the save didn't reach the cloud: " + JSON.stringify(state));
  }

  // A second tab is turned away while this one holds the game.
  const second = await context.newPage();
  await second.goto(url);
  await second.waitForTimeout(3000);
  const turnedAway = await second.evaluate(
      () => document.getElementById("overlay").innerText);
  if (!turnedAway.includes("already open")) {
    fail("a second tab wasn't turned away", turnedAway);
  }
  await second.close();

  // Back after a reload, with the EXP the save had.
  await page.reload();
  text = await waitFor(page, "the reloaded game", (t) => expLine(t) !== null);
  if (BigInt(expLine(text).replace(/,/g, "")) <
      BigInt(saved.replace(/,/g, ""))) {
    fail("the save didn't survive a reload: had " + saved, text);
  }

  // A new version reloads an idle page by itself, with its progress, and only
  // once: here the version never really arrives. A busy player is left alone.
  await page.context().route("**/version", (route) =>
      route.fulfill({ body: "0123456789ab" }));
  await page.goto(url + "&update_ms=3000");
  await waitFor(page, "the game before an update", (t) => expLine(t) !== null);
  await page.evaluate(() => { window.beforeUpdate = true; });
  let announced = false;
  for (let i = 0; i < 10; ++i) {
    await page.keyboard.press("ArrowDown");
    await page.waitForTimeout(1000);
    announced ||= (await screen(page)).includes("Refresh to download update");
  }
  if (!(await page.evaluate(() => window.beforeUpdate))) {
    fail("an update reloaded the page under a player pressing keys");
  }
  if (!announced) {
    fail("a waiting update wasn't announced");
  }
  await page.waitForFunction(() => !window.beforeUpdate, null,
                             { timeout: 30000 });
  text = await waitFor(page, "the updated game", (t) => expLine(t) !== null);
  if (BigInt(expLine(text).replace(/,/g, "")) <
      BigInt(saved.replace(/,/g, ""))) {
    fail("the update lost EXP: had " + saved, text);
  }
  await page.evaluate(() => { window.beforeUpdate = true; });
  await page.waitForTimeout(12000);
  if (!(await page.evaluate(() => window.beforeUpdate))) {
    fail("the page reloaded twice for one version");
  }
  await page.context().unroute("**/version");
  await page.goto(url);
  await waitFor(page, "the game after an update", (t) => expLine(t) !== null);

  // An update brings back an alt without the offline check, their party and
  // their Battle Analysis. A reload by hand still opens on the check.
  const roster = await browser.newContext({
    viewport: { width: 1600, height: 900 },
  });
  const alt = await roster.newPage();
  alt.on("pageerror", (e) => errors.push(e.message));
  const press = async (...keys) => {
    for (const key of keys) {
      await alt.keyboard.press(key);
      await alt.waitForTimeout(300);
    }
  };
  await signIn(alt, "alt", "&update_ms=3000");
  const picker = alt.waitForEvent("filechooser");
  await alt.getByRole("button", { name: "Load ms.save…" }).click();
  await (await picker).setFiles({
    name: "ms.save",
    mimeType: "application/octet-stream",
    buffer: rosterSave(["Mainly", "Altern"]),
  });
  await waitFor(alt, "the first character", (t) => t.includes("Mainly"));
  await press("Tab", "Tab", "ArrowRight", "ArrowRight", "Enter", "ArrowDown",
              "Enter", "ArrowDown", "Enter", "Enter");
  await waitFor(alt, "the switch to the alt", (t) => t.includes("Altern"));
  await press("Tab", "Tab", "ArrowLeft", "Enter", "ArrowDown", "ArrowDown",
              "Enter", "Enter");
  await waitFor(alt, "a party", (t) => t.includes("Leave Party"));
  await press("Escape", "Escape", "ArrowLeft", "Enter", "ArrowDown", "Enter");
  await waitFor(alt, "a running analysis", (t) => /> Stop\b/.test(t));
  await alt.evaluate(() => { window.beforeUpdate = true; });
  await roster.route("**/version", (route) =>
      route.fulfill({ body: "0123456789ab" }));
  await alt.waitForFunction(() => !window.beforeUpdate, null,
                            { timeout: 30000 });
  await waitFor(alt, "the alt after an update", (t) => t.includes("Altern"));
  await press("Tab", "Tab", "Enter");
  await waitFor(alt, "the analysis still running after an update",
                (t) => /[│>] +Stop\b/.test(t), 5);
  await press("Escape", "ArrowRight", "Enter", "ArrowDown", "ArrowDown",
              "Enter");
  await waitFor(alt, "the party after an update",
                (t) => t.includes("♛") && t.includes("Leave Party"), 5);
  await alt.reload();
  await waitFor(alt, "the checked character after a reload by hand",
                (t) => t.includes("Mainly"));
  await roster.close();

  // Another device, signed in to the same account, opens the cloud's save
  // straight away...
  const bytes = await page.evaluate(() => msPage.readSave());
  const device = await browser.newContext({
    viewport: { width: 1600, height: 900 },
  });
  const other = await device.newPage();
  other.on("pageerror", (e) => errors.push(e.message));
  await signIn(other, "first");
  text = await waitFor(other, "the cloud save on another device",
                       (t) => expLine(t) !== null);
  if (BigInt(expLine(text).replace(/,/g, "")) <
      BigInt(saved.replace(/,/g, ""))) {
    fail("the other device lost EXP: had " + saved, text);
  }
  // ...and the first stops at its next upload.
  await page.evaluate(() => msPage.save());
  await page.waitForTimeout(2000);
  await page.evaluate(() => msPage.sync());
  const stopped = await overlayText(page);
  if (!stopped.includes("another device")) {
    fail("the first device kept playing a save opened elsewhere", stopped);
  }
  await page.close();

  // A new account can start from a save file.
  const third = await browser.newContext({
    viewport: { width: 1600, height: 900 },
  });
  const loader = await third.newPage();
  loader.on("pageerror", (e) => errors.push(e.message));
  await signIn(loader, "second");
  // A file that isn't a save stops the game under its own name, stays off the
  // cloud, and Back returns to the welcome for another.
  const wrong = loader.waitForEvent("filechooser");
  await loader.getByRole("button", { name: "Load ms.save…" }).click();
  await (await wrong).setFiles({
    name: "ms.exe",
    mimeType: "application/octet-stream",
    buffer: Buffer.from([0x4d, 0x5a, 0x0a, 0x7f]),
  });
  await loader.getByRole("button", { name: "Back" }).waitFor();
  const refused = await overlayText(loader);
  if (!refused.includes("damaged and cannot be read: ms.exe")) {
    fail("a wrong file didn't stop the game under its name", refused);
  }
  await loader.waitForTimeout(1000);
  await loader.getByRole("button", { name: "Back" }).click();
  await loader.getByRole("button", { name: "New save" }).waitFor();
  const chooser = loader.waitForEvent("filechooser");
  await loader.getByRole("button", { name: "Load ms.save…" }).click();
  await (await chooser).setFiles({
    name: "ms.save",
    mimeType: "application/octet-stream",
    buffer: Buffer.from(bytes),
  });
  text = await waitFor(loader, "the loaded save", (t) => expLine(t) !== null);
  if (BigInt(expLine(text).replace(/,/g, "")) <
      BigInt(saved.replace(/,/g, ""))) {
    fail("the loaded save lost EXP: had " + saved, text);
  }

  // A phone held upright: the game turns to landscape and plays from the
  // on-screen controls, and the phone's keyboard stays down.
  const phone = await browser.newContext({
    viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true,
  });
  const mobile = await phone.newPage();
  mobile.on("pageerror", (e) => errors.push(e.message));
  await signIn(mobile, "phone");
  await mobile.getByRole("button", { name: "New save" }).tap();
  await waitFor(mobile, "the game on a phone", (t) => t.includes("Combat"));
  const turned = await mobile.evaluate(() => [
    document.getElementById("stage").classList.contains("turned"),
    document.querySelector(".xterm-helper-textarea").getAttribute("inputmode"),
  ]);
  if (!turned[0] || turned[1] !== "none") {
    fail("an upright phone isn't turned, or its keyboard can rise: " + turned);
  }
  // A tap on the game leaves the keyboard down; the keyboard button raises
  // it, and lowers it again.
  const keyboard = () => mobile.evaluate(() => {
    const t = document.querySelector(".xterm-helper-textarea");
    return [document.activeElement === t, t.getAttribute("inputmode"),
            t.readOnly].join(" ");
  });
  await mobile.locator("#terminal").tap({ position: { x: 300, y: 100 } });
  if (!(await keyboard()).endsWith("none true")) {
    fail("a tap on the game could raise the keyboard: " + await keyboard());
  }
  await mobile.locator("#pad [data-key=keyboard]").tap();
  if (await keyboard() !== "true text false") {
    fail("the keyboard button didn't raise the keyboard: " + await keyboard());
  }
  await mobile.locator("#pad [data-key=keyboard]").tap();
  if (await keyboard() !== "false none true") {
    fail("the keyboard button didn't lower the keyboard: " + await keyboard());
  }
  await mobile.locator("#pad [data-key=enter]").tap();
  await waitFor(mobile, "Enter on the pad to open the maps",
                (t) => t.includes("╭ Maps"));
  await mobile.locator("#pad [data-key=esc]").tap();
  await waitFor(mobile, "Esc on the pad to close them",
                (t) => !t.includes("╭ Maps"));
  await phone.close();

  if (errors.length) fail("page errors", errors.join("\n"));
  await browser.close();
  console.log("web_smoke: ok (EXP " + saved + " reached the cloud, survived " +
              "a reload, moved to another device, refused a wrong file, loaded from a file and played on a phone)");
})().catch((e) => fail(e.stack || String(e)));
