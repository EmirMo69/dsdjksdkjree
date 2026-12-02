import { chromium } from "playwright";

const browser = await chromium.launch({ headless: true });
try {
  const page = await browser.newPage();
  page.setDefaultTimeout(180_000);
  page.on("console", (message) => {
    if (message.type() === "error") console.error("[browser]", message.text());
  });
  page.on("pageerror", (error) => console.error("[pageerror]", error.stack || error));
  await page.goto("http://127.0.0.1:4173/hedgehog-smoke.html", { waitUntil: "domcontentloaded" });
  await page.waitForFunction(() => window.__hedgehogSmokeResult !== undefined, null, { timeout: 180_000 });
  const result = await page.evaluate(() => window.__hedgehogSmokeResult);
  console.log(JSON.stringify(result, null, 2));
  if (!result.success) process.exitCode = 1;
} finally {
  await browser.close();
}
