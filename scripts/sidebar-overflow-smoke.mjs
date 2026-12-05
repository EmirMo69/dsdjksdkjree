import { spawn } from "node:child_process";
import { setTimeout as delay } from "node:timers/promises";
import { chromium } from "playwright";

const port = 4174;
const origin = `http://127.0.0.1:${port}`;
const server = spawn(process.execPath, ["node_modules/vite/bin/vite.js", "--host", "127.0.0.1", "--port", String(port), "--strictPort"], { stdio: "ignore", windowsHide: true });
let browser;
try {
  let ready = false;
  for (let attempt = 0; attempt < 60; attempt += 1) {
    try { const response = await fetch(origin); if (response.ok) { ready = true; break; } } catch {}
    await delay(500);
  }
  if (!ready) throw new Error("Vite did not become ready for the sidebar layout check.");
  browser = await chromium.launch({ headless: true });
  for (const width of [1024, 1280, 1366, 1920]) {
    const page = await browser.newPage({ viewport: { width, height: 900 } });
    await page.setContent(`<!doctype html><html><head><link rel="stylesheet" href="${origin}/src/styles/app.css"></head><body><main class="app-shell"><div class="main-grid"><section class="board-section"><div style="height:540px"></div></section><aside class="sidebar"><section class="panel"><div class="rollout-box"><div class="rollout-actions"><button>Run rollout analysis</button><button>Cancel current rollout</button><button>Reset saved rollout checkpoint</button><button>Advanced settings</button></div></div></section></aside></div></main></body></html>`);
    await page.locator(".rollout-actions").waitFor();
    const metrics = await page.evaluate(() => ({ viewport: document.documentElement.clientWidth, document: document.documentElement.scrollWidth, body: document.body.scrollWidth, actions: getComputedStyle(document.querySelector(".rollout-actions")).flexWrap, sidebarMinWidth: getComputedStyle(document.querySelector(".sidebar")).minWidth, panelMinWidth: getComputedStyle(document.querySelector(".panel")).minWidth }));
    if (metrics.document > metrics.viewport || metrics.body > metrics.viewport || metrics.actions !== "wrap" || metrics.sidebarMinWidth !== "0px" || metrics.panelMinWidth !== "0px") {
      throw new Error(`Horizontal overflow at ${width}px: ${JSON.stringify(metrics)}`);
    }
    console.log(`PASS ${width}px: no horizontal overflow; rollout controls wrap.`);
    await page.close();
  }
} finally {
  if (browser) await browser.close();
  server.kill();
}
