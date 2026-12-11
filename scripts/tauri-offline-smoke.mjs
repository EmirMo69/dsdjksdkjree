import { chromium } from "playwright";

const debugPort = Number(process.env.TAURI_SMOKE_DEBUG_PORT ?? 9222);
if (!Number.isInteger(debugPort) || debugPort < 1 || debugPort > 65535) {
  throw new Error(`Invalid TAURI_SMOKE_DEBUG_PORT: ${process.env.TAURI_SMOKE_DEBUG_PORT}`);
}
const debugUrl = `http://127.0.0.1:${debugPort}`;
const deadline = Date.now() + 120_000;
let version;
while (Date.now() < deadline) {
  try {
    const response = await fetch(`${debugUrl}/json/version`);
    if (response.ok) {
      version = await response.json();
      break;
    }
  } catch {
    // WebView2 has not opened its remote-debugging endpoint yet.
  }
  await new Promise((resolve) => setTimeout(resolve, 500));
}
if (!version) {
  throw new Error(`Installed Tauri WebView2 did not expose its debugging endpoint at ${debugUrl}. Set WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS before launching the installed app and inspect the WebView2 process command line.`);
}

const browser = await chromium.connectOverCDP(debugUrl);
try {
  const pageDeadline = Date.now() + 30_000;
  let page;
  while (Date.now() < pageDeadline && !page) {
    page = browser.contexts().flatMap((context) => context.pages()).find((candidate) => {
      const url = candidate.url();
      // WebView2 can expose an initial about:blank target before the
      // Tauri custom-protocol document has committed. Never mistake that
      // placeholder for the installed application page.
      return url !== "about:blank" &&
        !url.startsWith("devtools://") &&
        (url.startsWith("http://tauri.localhost") ||
          url.startsWith("https://tauri.localhost") ||
          url.startsWith("tauri://localhost"));
    });
    if (!page) await new Promise((resolve) => setTimeout(resolve, 250));
  }
  if (!page) {
    const targets = {};
    for (const endpoint of ["/json/list", "/json"]) {
      try {
        const response = await fetch(`${debugUrl}${endpoint}`);
        targets[endpoint] = {
          status: response.status,
          body: (await response.text()).slice(0, 12000),
        };
      } catch (error) {
        targets[endpoint] = { error: String(error) };
      }
    }
    const contextSummary = browser.contexts().map((context) => ({
      pages: context.pages().map((candidate) => candidate.url()),
    }));
    throw new Error(
      `Could not find the installed Tauri application WebView. CDP diagnostics: ${JSON.stringify({ targets, contextSummary, version })}`
    );
  }

  await page.waitForLoadState("domcontentloaded", { timeout: 30_000 }).catch(() => {});
  console.log(`Installed Tauri WebView URL: ${page.url()}`);
  const result = await page.evaluate(async () => {
    // Resolve assets against the actual installed document. Some WebView2 /
    // Tauri combinations expose a transient or opaque document base; report
    // the complete location state instead of hiding the cause in URL().
    const appAssetUrl = (path) => {
      const bases = [document.baseURI, window.location.href, window.location.origin];
      for (const base of bases) {
        try {
          if (base && base !== "null") return new URL(path, base).href;
        } catch {
          // Try the next browser-provided base.
        }
      }
      throw new Error(`Cannot resolve packaged asset ${path}; location=${JSON.stringify({
        href: window.location.href,
        baseURI: document.baseURI,
        origin: window.location.origin,
        protocol: window.location.protocol,
        host: window.location.host,
      })}`);
    };
    const assetPaths = [
      "/hedgehog/ogx_worker.js",
      "/hedgehog/ogx.js",
      "/hedgehog/ogx.wasm",
      "/hedgehog/fox_v1.0_2026-11-02_2.ogxf",
      "/hedgehog/aureus_v0.12_2026-09-26.ogxf",
    ];
    const assets = {};
    for (const path of assetPaths) {
      const response = await fetch(appAssetUrl(path), { cache: "no-store" });
      if (!response.ok) throw new Error(`Packaged asset request failed: ${path} (${response.status})`);
      const bytes = await response.arrayBuffer();
      if (bytes.byteLength < 1024) throw new Error(`Packaged asset is unexpectedly small: ${path}`);
      assets[path] = bytes.byteLength;
    }

    const worker = new Worker(appAssetUrl("/hedgehog/ogx_worker.js"), { type: "module", name: "offline-installed-hedgehog-smoke" });
    const waitFor = (id, expectedType) => new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error(`Timed out waiting for HedgeHog ${expectedType} (${id})`)), 90_000);
      const handler = (event) => {
        const message = event.data;
        if (message.type === "ready" && expectedType === "ready") {
          clearTimeout(timer);
          worker.removeEventListener("message", handler);
          if (!message.success) reject(new Error(message.error || "HedgeHog WASM initialization failed."));
          else resolve(message);
        } else if (message.id === id && message.type === "result") {
          clearTimeout(timer);
          worker.removeEventListener("message", handler);
          resolve(message.result);
        } else if (message.id === id && message.type === "error") {
          clearTimeout(timer);
          worker.removeEventListener("message", handler);
          reject(new Error(message.error || "HedgeHog worker request failed."));
        }
      };
      worker.addEventListener("message", handler);
    });

    try {
      await waitFor(0, "ready");
      const openingOgid = "11jjjjjhhhccccc:ooddddd88866666:N0N:62:B:R:0:0:1:1";
      const modelFiles = [
        { id: 1, name: "FOX", path: "/hedgehog/fox_v1.0_2026-11-02_2.ogxf" },
        { id: 2, name: "Aureus", path: "/hedgehog/aureus_v0.12_2026-09-26.ogxf" },
      ];
      const modelResults = {};
      let moveResult;
      for (const model of modelFiles) {
        const response = await fetch(appAssetUrl(model.path), { cache: "no-store" });
        if (!response.ok) throw new Error(`Could not fetch bundled ${model.name} model: ${response.status}`);
        const modelData = await response.arrayBuffer();
        const loadPromise = waitFor(model.id, "result");
        worker.postMessage({ id: model.id, action: "loadModel", params: { data: modelData } }, [modelData]);
        const loaded = await loadPromise;
        if (!loaded?.success) throw new Error(loaded?.error || `HedgeHog ${model.name} model did not load.`);
        modelResults[model.name] = { loaded: true, bytes: response.headers.get("content-length") || modelData.byteLength };

        const analysisId = model.id + 10;
        const analysisPromise = waitFor(analysisId, "result");
        worker.postMessage({
          id: analysisId,
          action: "getMoves",
          params: { ogid: openingOgid, d1: 6, d2: 2, ply: 2 },
        });
        const analysis = await analysisPromise;
        if (!analysis?.success || !Array.isArray(analysis.moves) || analysis.moves.length === 0) {
          throw new Error(analysis?.error || `Installed HedgeHog ${model.name} returned no move analysis.`);
        }
        modelResults[model.name].candidateCount = analysis.moves.length;
        if (model.name === "FOX") moveResult = analysis;
      }

      // Verify that the installed Tauri backend resolved the bundled GNUbg CLI.
      const tauriInvoke = window.__TAURI_INTERNALS__?.invoke;
      if (typeof tauriInvoke !== "function") {
        throw new Error("Installed Tauri IPC bridge is unavailable for GNUbg verification.");
      }
      const gnubgInfo = await tauriInvoke("get_engine_info");
      if (!gnubgInfo?.capabilities?.is_ready) {
        throw new Error("Installed app did not initialize the bundled GNU Backgammon engine.");
      }
      if (!gnubgInfo.executable_path?.toLowerCase().includes("gnubg-cli.exe")) {
        throw new Error(`Installed app resolved an unexpected GNUbg executable: ${gnubgInfo.executable_path}`);
      }

      // Exercise the actual installed Rust command path with networking blocked.
      // Load a deterministic, valid standard opening position through the
      // same public Tauri command used by the app's position-import flow.
      // XGID carries the 6-2 dice, so this test does not depend on a random
      // opening roll or on a non-existent/manual-only IPC command.
      const openingPosition = await tauriInvoke("load_xgid_position", {
        xgid: "XGID=-b----E-C---eE---c-e----B-:0:0:1:62:0:0:0:0:8",
      });
      if (
        openingPosition?.state?.phase !== "NeedMove" ||
        openingPosition?.state?.dice?.d1 !== 6 ||
        openingPosition?.state?.dice?.d2 !== 2
      ) {
        throw new Error(
          `Installed app did not load the deterministic 6-2 XGID position: ${JSON.stringify(openingPosition?.state)}`
        );
      }
      await tauriInvoke("set_active_engine_kind", { kind: "gnubg" });
      const gnubgAnalysis = await tauriInvoke("analyze_current_hint", { lookaheadRolls: 0 });
      if (
        !gnubgAnalysis?.moves?.length ||
        !gnubgAnalysis.engine_id?.includes("gnubg") ||
        !gnubgAnalysis.moves[0].steps
      ) {
        throw new Error(
          `Installed app did not complete a real GNUbg analysis: ${JSON.stringify(gnubgAnalysis)}`
        );
      }

      // Verify the Persian learning guide is part of the installed frontend,
      // not merely present in the repository or a separate development page.
      const guideButton = [...document.querySelectorAll("button")]
        .find((button) => button.textContent?.includes("راهنما و آموزش"));
      if (!guideButton) throw new Error("Persian guide entry point is missing from the installed app.");
      guideButton.click();
      // React may commit the state update after the click handler returns.
      // Wait for the modal to appear instead of querying synchronously in the
      // same JavaScript task as the synthetic click.
      const guideDeadline = Date.now() + 5_000;
      let guide = null;
      while (Date.now() < guideDeadline && !guide) {
        guide = document.querySelector('[role="dialog"][aria-labelledby="guide-title"]');
        if (!guide) await new Promise((resolve) => setTimeout(resolve, 50));
      }
      if (!guide) {
        throw new Error("Persian learning guide did not open in the installed app after clicking its entry point.");
      }
      const guideText = guide.textContent || "";
      const requiredGuidePhrases = [
        "راهنمای یادگیری تخته‌نرد",
        "احتمال بردن کل مسابقه",
        "۸٫۴۹ واحد درصد",
        "برنامه نباید برای آن نمره یا درجه حدس بزند",
        "راه‌اندازی GNU Backgammon در ویندوز",
      ];
      const missingGuidePhrases = requiredGuidePhrases.filter((phrase) => !guideText.includes(phrase));
      if (missingGuidePhrases.length) {
        throw new Error(`Installed Persian guide is incomplete; missing: ${missingGuidePhrases.join(", ")}`);
      }
      const closeGuide = guide.querySelector("button[aria-label='بستن راهنما']");
      if (!closeGuide) throw new Error("Installed Persian guide has no accessible close control.");
      closeGuide.click();

      return {
        success: true,
        assets,
        modelLoaded: true,
        models: modelResults,
        candidateCount: moveResult.moves.length,
        bestMove: moveResult.moves[0].move_notation,
        bestMwc: moveResult.moves[0].mwc,
        gnubgReady: gnubgInfo.capabilities.is_ready,
        gnubgVersion: gnubgInfo.capabilities.version,
        gnubgExecutable: gnubgInfo.executable_path,
        gnubgAnalysisEngine: gnubgAnalysis.engine_id,
        gnubgBestMove: gnubgAnalysis.moves[0].move_notation,
        gnubgCandidateCount: gnubgAnalysis.moves.length,
        persianGuideLoaded: true,
        verifiedGuideSections: requiredGuidePhrases,
        appOrigin: location.origin,
      };
    } finally {
      worker.terminate();
    }
  });

  console.log(JSON.stringify({ offlineInstalledAppSmoke: result }, null, 2));
  if (!result.success || !result.modelLoaded || result.candidateCount < 1) {
    throw new Error("Installed Tauri offline engine smoke test did not complete successfully.");
  }
} finally {
  await browser.close();
}
