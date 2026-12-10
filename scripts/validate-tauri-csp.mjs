import assert from "node:assert/strict";
import { readFileSync } from "node:fs";

const config = JSON.parse(readFileSync(new URL("../src-tauri/tauri.conf.json", import.meta.url), "utf8"));
const csp = config.app?.security?.csp;
assert.equal(typeof csp, "string", "Tauri CSP must be an explicit string");

const directives = new Map(
  csp.split(";").map((part) => {
    const [name, ...values] = part.trim().split(/\\s+/);
    return [name, values];
  }),
);
const has = (directive, value) => directives.get(directive)?.includes(value) ?? false;

for (const directive of ["default-src", "script-src", "style-src", "img-src", "font-src", "connect-src", "worker-src", "object-src", "base-uri", "form-action", "frame-ancestors"]) {
  assert.ok(directives.has(directive), `Missing CSP directive: ${directive}`);
}
assert.ok(has("default-src", "'self'"));
assert.ok(has("script-src", "'self'"));
assert.ok(has("script-src", "'wasm-unsafe-eval'"), "Bundled HedgeHog WebAssembly requires wasm-unsafe-eval");
assert.ok(has("worker-src", "'self'"), "Bundled module worker must remain same-origin");
assert.ok(has("connect-src", "ipc:"), "Tauri IPC scheme must remain available");
assert.ok(has("connect-src", "http://ipc.localhost"), "Tauri Windows IPC endpoint must remain available");
assert.ok(has("connect-src", "ws://localhost:1420"), "Vite HMR WebSocket must remain available in development");
assert.ok(has("img-src", "asset:"), "Tauri asset protocol must remain available");
assert.ok(has("object-src", "'none'"));
assert.ok(has("base-uri", "'self'"));
assert.ok(has("frame-ancestors", "'none'"));
assert.ok(!csp.includes("*"), "Wildcard CSP sources are not allowed");
console.log("Tauri CSP validation passed: local app, IPC, HedgeHog worker/WASM, assets, and Vite HMR are covered.");
