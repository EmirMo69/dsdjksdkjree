import { readFile, writeFile } from "node:fs/promises";
import { chromium } from "playwright";

const fixture = await readFile("tests/fixtures/hedgehog/analysis.ogxm");
const browser = await chromium.launch({ headless: true });
try {
  const context = await browser.newContext();
  const page = await context.newPage();
  page.setDefaultTimeout(300_000);
  await page.addInitScript((base64) => { window.__ogxmFixtureBase64 = base64; }, fixture.toString("base64"));
  const origin = "http://127.0.0.1:4173";
  const externalRequests = [];
  context.on("request", (request) => {
    if (new URL(request.url()).origin !== origin) externalRequests.push(request.url());
  });
  await context.route("**/*", (route) => new URL(route.request().url()).origin === origin
    ? route.continue()
    : route.abort("blockedbyclient"));
  page.on("console", (message) => { if (message.type() === "error") console.error("[browser]", message.text()); });
  page.on("pageerror", (error) => console.error("[pageerror]", error.stack || error));
  await page.goto(`${origin}/cube-should-take-smoke.html`, { waitUntil: "domcontentloaded" });
  await page.waitForFunction(() => window.__cubeShouldTakeProbeResult !== undefined, null, { timeout: 300_000 });
  const result = await page.evaluate(() => window.__cubeShouldTakeProbeResult);
  const report = { ...result, externalRequests };
  await writeFile("cube-should-take-probe.json", JSON.stringify(report, null, 2));
  console.log(JSON.stringify({
    success: result.success,
    source: result.source,
    scanned_positions: result.scanned_positions,
    complete_positions: result.complete_positions,
    selected: result.selected,
    externalRequests
  }, null, 2));
  if (!result.success || externalRequests.length) process.exitCode = 1;
} finally {
  await browser.close();
}
