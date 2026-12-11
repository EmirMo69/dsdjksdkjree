import { readFile, writeFile } from "node:fs/promises";
import { execFileSync } from "node:child_process";
import { chromium } from "playwright";

const browser = await chromium.launch({ headless: true });
try {
  const context = await browser.newContext();
  const page = await context.newPage();
  const ogxmFixture = await readFile("tests/fixtures/hedgehog/analysis.ogxm");
  const movegenFixture = JSON.parse(execFileSync(
    "cargo",
    ["run", "--quiet", "--manifest-path", "src-tauri/Cargo.toml", "--example", "movegen_fixture"],
    { encoding: "utf8", maxBuffer: 32 * 1024 * 1024 }
  ));
  await page.addInitScript((payload) => {
    window.__ogxmFixtureBase64 = payload.ogxm;
    window.__movegenFixtureBase64 = payload.movegen;
  }, {
    ogxm: ogxmFixture.toString("base64"),
    movegen: Buffer.from(JSON.stringify(movegenFixture), "utf8").toString("base64")
  });
  const origin = "http://127.0.0.1:4173";
  const requested = new Set();
  const externalRequests = [];
  page.setDefaultTimeout(300_000);
  context.on("request", (request) => {
    const url = new URL(request.url());
    if (url.origin !== origin) externalRequests.push(request.url());
    else requested.add(url.pathname);
  });
  await context.route("**/*", (route) => {
    const url = new URL(route.request().url());
    if (url.origin !== origin) return route.abort("blockedbyclient");
    return route.continue();
  });
  page.on("console", (message) => {
    if (message.type() === "error") console.error("[browser]", message.text());
  });
  page.on("pageerror", (error) => console.error("[pageerror]", error.stack || error));
  await page.goto(`${origin}/hedgehog-smoke.html`, { waitUntil: "domcontentloaded" });
  await page.waitForFunction(() => window.__hedgehogSmokeResult !== undefined, null, { timeout: 300_000 });
  const result = await page.evaluate(() => window.__hedgehogSmokeResult);
  const cubeDiagnostics = result.engineFixture ?? (
    result.diagnostics?.referencePositionRaw
      ? { referencePositions: result.diagnostics.referencePositionRaw }
      : null
  );
  if (cubeDiagnostics) {
    await writeFile("hedgehog-smoke-fixture.json", JSON.stringify(cubeDiagnostics, null, 2));
  }
  const requiredAssets = [
    "/hedgehog/ogx_worker.js",
    "/hedgehog/ogx.js",
    "/hedgehog/ogx.wasm",
    "/hedgehog/fox_v1.0_2026-11-02_2.ogxf",
  ];
  const missingAssets = requiredAssets.filter((asset) => !requested.has(asset));
  const offline = externalRequests.length === 0 && missingAssets.length === 0;
  console.log(JSON.stringify({ ...result, offline, requested: [...requested], externalRequests, missingAssets }, null, 2));
  if (!result.success || !offline) process.exitCode = 1;
} finally {
  await browser.close();
}
