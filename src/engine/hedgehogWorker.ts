/// <reference lib="webworker" />

// Dedicated Web Worker for optional local HedgeHog WASM (OGXEngine + OGXF model).
// Expects user-supplied non-commercial assets at /wasm/ogx.js and /wasm/model.ogxf.

interface OgxModule {
  OGXEngine: new () => {
    loadModelData: (ptr: number, len: number) => void;
    evaluate?: (ogid: string) => { equity?: number };
    getBestMove?: (ogid: string) => unknown;
  };
  _malloc: (len: number) => number;
  _free: (ptr: number) => void;
  HEAPU8: Uint8Array;
}

let engineInstance: InstanceType<OgxModule["OGXEngine"]> | null = null;
let initError: string | null = null;

async function ensureInitialized(): Promise<{ ready: boolean; reason?: string }> {
  if (engineInstance) return { ready: true };
  if (initError) return { ready: false, reason: initError };

  try {
    const wasmUrl = "/wasm/ogx.js";
    const mod = (await import(/* @vite-ignore */ wasmUrl)) as {
      default?: () => Promise<OgxModule>;
    };
    const createOgx = mod.default;
    if (typeof createOgx !== "function") {
      initError = "HedgeHog WASM loader (/wasm/ogx.js) missing default export.";
      return { ready: false, reason: initError };
    }
    const ogx = await createOgx();
    const eng = new ogx.OGXEngine();

    const modelRes = await fetch("/wasm/model.ogxf");
    if (!modelRes.ok) {
      initError = "HedgeHog OGXF model (/wasm/model.ogxf) not found.";
      return { ready: false, reason: initError };
    }
    const buf = await modelRes.arrayBuffer();
    const ptr = ogx._malloc(buf.byteLength);
    ogx.HEAPU8.set(new Uint8Array(buf), ptr);
    eng.loadModelData(ptr, buf.byteLength);
    ogx._free(ptr);

    engineInstance = eng;
    return { ready: true };
  } catch (e) {
    initError = `HedgeHog WASM unavailable (${String(e)}). Place ogx.js + model.ogxf in public/wasm/.`;
    return { ready: false, reason: initError };
  }
}

self.onmessage = async (ev: MessageEvent<{ id: number; type: string; ogid?: string }>) => {
  const { id, type, ogid } = ev.data;
  if (type === "status") {
    const res = await ensureInitialized();
    self.postMessage({ id, ...res });
    return;
  }
  if (type === "evaluate" && ogid) {
    const status = await ensureInitialized();
    if (!status.ready || !engineInstance?.evaluate) {
      self.postMessage({ id, ok: false, error: status.reason ?? "Engine not ready" });
      return;
    }
    try {
      const evalRes = engineInstance.evaluate(ogid);
      self.postMessage({ id, ok: true, result: evalRes });
    } catch (e) {
      self.postMessage({ id, ok: false, error: String(e) });
    }
    return;
  }
  if (type === "bestMove" && ogid) {
    const status = await ensureInitialized();
    if (!status.ready || !engineInstance?.getBestMove) {
      self.postMessage({ id, ok: false, error: status.reason ?? "Engine not ready" });
      return;
    }
    try {
      const move = engineInstance.getBestMove(ogid);
      self.postMessage({ id, ok: true, result: move });
    } catch (e) {
      self.postMessage({ id, ok: false, error: String(e) });
    }
  }
};
