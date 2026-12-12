import assert from "node:assert/strict";
import { readFile, writeFile } from "node:fs/promises";
import { chromium } from "playwright";

const EXPECTED = {
  doubler_far_ahead: {
    money: { shouldTake: false, winProb: 0.00004539787187241018, takePoint: 0.4253230392932892, equity: -1.8616687059402466 },
    match: { shouldTake: false, winProb: 0.3821773827075958, takePoint: 0.41860297322273254, equity: -1.8766642808914185 },
    eval: { win: 0.00004539787187241018, gammon_loss: 0.8617141246795654, bg_loss: 0.00004539787187241018 }
  },
  balanced: {
    money: { shouldTake: true, winProb: 0.49871471524238586, takePoint: 0.252371221780777, equity: -0.017985718324780464 },
    match: { shouldTake: true, winProb: 0.4988517165184021, takePoint: 0.2564574182033539, equity: -0.01828974485397339 },
    eval: { win: 0.49871471524238586, gammon_loss: 0.08143626898527145, bg_loss: 0.0025393010582774878 }
  },
  gammon_heavy_against_taker: {
    money: { shouldTake: false, winProb: 0.2303546518087387, takePoint: 0.3800729811191559, equity: -1.0691380500793457 },
    match: { shouldTake: false, winProb: 0.43226224184036255, takePoint: 0.37614062428474426, equity: -1.078918695449829 },
    eval: { win: 0.2303546518087387, gammon_loss: 0.5680044889450073, bg_loss: 0.0061378213576972485 }
  }
};
const TOLERANCE = 1e-5;
let assertions = 0;
function close(actual, expected, label) {
  assert.equal(typeof actual, "number", label + " must be numeric");
  assert.ok(Number.isFinite(actual), label + " must be finite");
  assert.ok(Math.abs(actual - expected) <= TOLERANCE,
    label + ": expected " + expected + ", received " + actual);
  assertions++;
}
function verifyDecision(actual, expected, label) {
  assert.equal(actual.success, true, label + " shouldTake call must succeed");
  assert.equal(actual.shouldTake, expected.shouldTake, label + " shouldTake");
  assertions += 2;
  close(actual.winProb, expected.winProb, label + " winProb");
  close(actual.takePoint, expected.takePoint, label + " takePoint");
  close(actual.equity, expected.equity, label + " equity");
}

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
  assert.equal(result.success, true, "Chromium/WASM probe must complete: " + result.error);
  assert.equal(result.model, "bundled FOX v1.0 WASM");
  assert.equal(result.scanned_positions, 3);
  assert.equal(result.complete_positions, 3);
  assert.deepEqual(result.scenario_order, Object.keys(EXPECTED));
  assertions += 4;

  for (const [id, expected] of Object.entries(EXPECTED)) {
    const actual = result.selected[id];
    assert.ok(actual, "missing scenario " + id);
    assertions++;
    close(actual.eval.base.win, expected.eval.win, id + " eval.win");
    close(actual.eval.base.gammon_loss, expected.eval.gammon_loss, id + " eval.gammon_loss");
    close(actual.eval.base.bg_loss, expected.eval.bg_loss, id + " eval.bg_loss");
    close(actual.money.base.winProb, actual.eval.base.win, id + " Money winProb is taker's game-win probability");
    verifyDecision(actual.money.base, expected.money, id + " Money/base");
    verifyDecision(actual.match.base, expected.match, id + " 7-point Match/base");
    verifyDecision(actual.money.reversed, expected.money, id + " Money/reversed");
    verifyDecision(actual.match.reversed, expected.match, id + " 7-point Match/reversed");
    for (const mode of ["money", "match"]) {
      for (const field of ["winProb", "takePoint", "equity"]) {
        close(actual[mode].reversed[field], actual[mode].base[field], id + " " + mode + " mirror " + field);
      }
    }
    close(actual.eval.reversed.win, actual.eval.base.win, id + " mirrored eval.win");
    close(actual.eval.reversed.gammon_loss, actual.eval.base.gammon_loss, id + " mirrored eval.gammon_loss");
  }

  const balanced = result.selected.balanced;
  const gammonHeavy = result.selected.gammon_heavy_against_taker;
  assert.ok(gammonHeavy.eval.base.gammon_loss > balanced.eval.base.gammon_loss + 0.4,
    "gammon-heavy fixture must materially increase gammon losses against the taker");
  assert.ok(gammonHeavy.money.base.takePoint > balanced.money.base.takePoint + 0.1,
    "Money takePoint must rise on the real gammon-heavy position");
  assert.ok(gammonHeavy.match.base.takePoint > balanced.match.base.takePoint + 0.1,
    "Match takePoint must rise on the real gammon-heavy position");
  assertions += 3;
  assert.deepEqual(externalRequests, [], "the test must use only bundled local WASM/model assets");
  assertions++;

  const report = {
    success: true,
    assertions,
    source: result.source,
    model: result.model,
    cubeContext: { cubeValue: 1, cubeOwner: "center", beforeDouble: true, matchLength: 7, score: "0-0", isCrawford: false },
    interpretation: {
      moneyWinProb: "taker/on-roll game-win probability; equals evaluate().win",
      matchWinProb: "taker/on-roll match-winning chance (MWC), not this game's win probability",
      takePoint: "minimum winning probability needed by the taker; gammons shift the threshold"
    },
    selected: result.selected,
    externalRequests
  };
  await writeFile("cube-should-take-probe.json", JSON.stringify(report, null, 2));
  console.log(JSON.stringify({
    success: report.success,
    assertions,
    scenarios: Object.fromEntries(Object.entries(result.selected).map(([id, value]) => [id, {
      ogid: value.ogid,
      money: value.money.base,
      match: value.match.base,
      gammonLoss: value.eval.base.gammon_loss,
      bgLoss: value.eval.base.bg_loss
    }]))
  }, null, 2));
} finally {
  await browser.close();
}
