// Plays the browser build in headless Chromium: it starts, takes keys, saves
// to the browser's storage, comes back after a reload, and comes back again
// with the network off. Run by tools/deploy_web.py before anything goes up.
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

  await page.goto(url);
  await page.getByRole("button", { name: "New game" }).click();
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

  // And again with the network gone.
  await context.setOffline(true);
  await page.reload();
  await waitFor(page, "the game offline", (t) => t.includes("Combat"));
  await context.setOffline(false);

  // A browser with no save takes this one in from the first-visit choice.
  const bytes = await page.evaluate(() => msPage.readSave());
  await page.close();
  const fresh = await browser.newContext({
    viewport: { width: 1600, height: 900 },
  });
  const other = await fresh.newPage();
  other.on("pageerror", (e) => errors.push(e.message));
  await other.goto(url);
  const chooser = other.waitForEvent("filechooser");
  await other.getByRole("button", { name: "Import ms.save…" }).click();
  await (await chooser).setFiles({
    name: "ms.save",
    mimeType: "application/octet-stream",
    buffer: Buffer.from(bytes),
  });
  text = await waitFor(other, "the imported game", (t) => expLine(t) !== null);
  if (BigInt(expLine(text).replace(/,/g, "")) <
      BigInt(saved.replace(/,/g, ""))) {
    fail("the imported save lost EXP: had " + saved, text);
  }

  if (errors.length) fail("page errors", errors.join("\n"));
  await browser.close();
  console.log("web_smoke: ok (EXP " + saved + " survived a reload and " +
              "the game opened offline and imported elsewhere)");
})().catch((e) => fail(e.stack || String(e)));
