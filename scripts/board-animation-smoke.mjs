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

  await page.getByTestId("point-7").click();
  await page.waitForFunction(() => window.__boardAnimationSamples?.some(sample => sample.type === "started"));
  await page.waitForFunction(() => window.__boardAnimationSamples?.filter(sample => sample.type === "removed").length >= 1, null, { timeout: 1500 });
  const result = await page.evaluate(() => {
    const samples = window.__boardAnimationSamples;
    const start = samples.find(sample => sample.type === "started");
    const end = samples.find(sample => sample.type === "removed");
    return { start, end, elapsedMs: start && end ? Math.round((end.at - start.at) * 100) / 100 : null,
      visibleFlyingCheckersAfter: document.querySelectorAll(".flying-checker").length };
  });
  if (!result.start || !result.end || result.start.animationCount !== 1 ||
      !result.start.durations.includes(145) || result.elapsedMs < 145 || result.elapsedMs > 500 ||
      result.visibleFlyingCheckersAfter !== 0 || errors.length) {
    throw new Error(`Board animation lifecycle failed: ${JSON.stringify({ result, errors })}`);
  }
  console.log(`PASS board checker animation: Web Animations API duration 145ms; DOM flight lifetime ${result.elapsedMs}ms; checker removed after landing.`);
  await page.close();
} finally {
  if (browser) await browser.close();
  server.kill();
}
