import { spawn } from "node:child_process";
import { setTimeout as delay } from "node:timers/promises";
import { chromium } from "playwright";

const port = 4175;
const origin = `http://127.0.0.1:${port}`;
const server = spawn(process.execPath, ["node_modules/vite/bin/vite.js", "--host", "127.0.0.1", "--port", String(port), "--strictPort"], { stdio: "ignore", windowsHide: true });
let browser;
try {
  let ready = false;
  for (let attempt = 0; attempt < 60; attempt += 1) {
    try { const response = await fetch(`${origin}/board-animation-smoke.html`); if (response.ok) { ready = true; break; } } catch {}
    await delay(500);
  }
  if (!ready) throw new Error("Vite did not become ready for the board animation smoke test.");

  browser = await chromium.launch({ headless: true });
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 } });
  const errors = [];
  page.on("pageerror", error => errors.push(error.message));
  await page.goto(`${origin}/board-animation-smoke.html`);
  await page.getByText("Board animation smoke").waitFor();

  await page.evaluate(() => {
    const samples = [];
    const started = new WeakMap();
    const observer = new MutationObserver(records => {
      for (const record of records) {
        for (const node of record.addedNodes) {
          if (node instanceof HTMLElement && node.matches(".flying-checker")) {
            started.set(node, performance.now());
            const animations = node.getAnimations();
            samples.push({ type: "started", at: performance.now(), animationCount: animations.length,
              durations: animations.map(animation => animation.effect?.getTiming().duration) });
          }
        }
        for (const node of record.removedNodes) {
          if (node instanceof HTMLElement && node.matches(".flying-checker")) {
            samples.push({ type: "removed", at: performance.now(), startedAt: started.get(node) ?? null });
          }
        }
      }
    });
    observer.observe(document.querySelector("#root"), { childList: true, subtree: true });
    window.__boardAnimationSamples = samples;
  });

  const source = page.getByTestId("point-7").first();
  const destination = page.getByTestId("point-4").first();
  const sourceBox = await source.boundingBox();
  const destinationBox = await destination.boundingBox();
  if (!sourceBox || !destinationBox) throw new Error("Could not measure Play drag source/destination.");
  await page.mouse.move(sourceBox.x + sourceBox.width / 2, sourceBox.y + sourceBox.height / 2);
  await page.mouse.down();
  await page.mouse.move(destinationBox.x + destinationBox.width / 2, destinationBox.y + destinationBox.height / 2, { steps: 6 });
  await page.mouse.up();
  await page.waitForFunction(() => window.__boardAnimationSamples?.filter(sample => sample.type === "started").length >= 1);
  await page.waitForFunction(() => window.__boardAnimationSamples?.filter(sample => sample.type === "removed").length >= 1, null, { timeout: 1500 });

  // Stage the second legal die step so the full two-die move remains pending
  // for explicit Space confirmation instead of auto-committing a forced partial roll.
  const secondSource = page.getByTestId("point-5").first();
  const secondSourceBox = await secondSource.boundingBox();
  if (!secondSourceBox) throw new Error("Could not measure the second Play checker source.");
  await page.mouse.move(secondSourceBox.x + secondSourceBox.width / 2, secondSourceBox.y + secondSourceBox.height / 2);
  await page.mouse.down();
  await page.mouse.move(destinationBox.x + destinationBox.width / 2, destinationBox.y + destinationBox.height / 2, { steps: 6 });
  await page.mouse.up();
  await page.waitForFunction(() => window.__boardAnimationSamples?.filter(sample => sample.type === "started").length >= 2);
  await page.waitForFunction(() => window.__boardAnimationSamples?.filter(sample => sample.type === "removed").length >= 2, null, { timeout: 1500 });
  await page.waitForFunction(() => document.querySelectorAll(".die-btn-confirm").length === 2);
  await page.keyboard.press("Space");
  await page.waitForFunction(() => window.__playerMoveConfirmed?.length === 2);
  const confirmedMove = await page.evaluate(() => window.__playerMoveConfirmed);
  if (!confirmedMove || confirmedMove[0].from !== 8 || confirmedMove[0].to !== 5 ||
      confirmedMove[1].from !== 6 || confirmedMove[1].to !== 5) {
    throw new Error(`Space did not confirm the complete staged Play move: ${JSON.stringify(confirmedMove)}`);
  }
  const playerResult = await page.evaluate(() => {
    const samples = window.__boardAnimationSamples;
    const start = samples.find(sample => sample.type === "started");
    const end = samples.find(sample => sample.type === "removed");
    return { start, end, elapsedMs: start && end ? Math.round((end.at - start.at) * 100) / 100 : null };
  });
  if (!playerResult.start || !playerResult.end || playerResult.start.animationCount !== 1 ||
      !playerResult.start.durations.includes(145) || playerResult.elapsedMs < 145 || playerResult.elapsedMs > 500) {
    throw new Error(`Player checker animation lifecycle failed: ${JSON.stringify(playerResult)}`);
  }

  await page.evaluate(() => {
    window.__aiTriggerAt = performance.now();
    document.querySelector("#trigger-ai-move")?.click();
  });
  await page.waitForFunction(() => window.__boardAnimationSamples?.filter(sample => sample.type === "started").length >= 4, null, { timeout: 1500 });
  await page.waitForFunction(() => window.__boardAnimationSamples?.filter(sample => sample.type === "removed").length >= 4, null, { timeout: 1500 });
  const aiResult = await page.evaluate(() => {
    const samples = window.__boardAnimationSamples;
    const starts = samples.filter(sample => sample.type === "started");
    const ends = samples.filter(sample => sample.type === "removed");
    const firstStart = starts[2];
    const firstEnd = ends[2];
    const secondStart = starts[3];
    const secondEnd = ends[3];
    return {
      firstStart,
      firstEnd,
      secondStart,
      secondEnd,
      firstPropToFlightMs: Math.round((firstStart.at - window.__aiTriggerAt) * 100) / 100,
      secondPropToFlightMs: Math.round((secondStart.at - window.__aiTriggerAt) * 100) / 100,
      firstElapsedMs: firstStart && firstEnd ? Math.round((firstEnd.at - firstStart.at) * 100) / 100 : null,
      secondElapsedMs: secondStart && secondEnd ? Math.round((secondEnd.at - secondStart.at) * 100) / 100 : null,
      visibleFlyingCheckersAfter: document.querySelectorAll(".flying-checker").length,
    };
  });
  const aiFlights = [
    { start: aiResult.firstStart, end: aiResult.firstEnd, delay: aiResult.firstPropToFlightMs, elapsed: aiResult.firstElapsedMs },
    { start: aiResult.secondStart, end: aiResult.secondEnd, delay: aiResult.secondPropToFlightMs, elapsed: aiResult.secondElapsedMs },
  ];
  if (aiFlights.some(flight => !flight.start || !flight.end || flight.start.animationCount !== 1 ||
      !flight.start.durations.includes(145) || flight.delay < 0 || flight.delay > 250 ||
      flight.elapsed < 145 || flight.elapsed > 500) ||
      aiResult.visibleFlyingCheckersAfter !== 0 || errors.length) {
    throw new Error(`External AI checker animation lifecycle failed: ${JSON.stringify({ playerResult, aiResult, errors })}`);
  }
  console.log(`PASS real Play drag plus player and external-AI checker animations: 145ms duration; player flight ${playerResult.elapsedMs}ms; AI flights ${aiResult.firstElapsedMs}ms/${aiResult.secondElapsedMs}ms; both AI checkers removed.`);
  await page.close();
} finally {
  if (browser) await browser.close();
  server.kill();
}
