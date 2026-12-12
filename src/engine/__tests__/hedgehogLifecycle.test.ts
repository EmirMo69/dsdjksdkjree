import { afterEach, describe, expect, it, vi } from "vitest";
import { HedgeHogClient } from "../hedgehog";

class PendingWorker {
  static instances: PendingWorker[] = [];
  onmessage: ((event: MessageEvent) => void) | null = null;
  onerror: ((event: ErrorEvent) => void) | null = null;
  terminated = false;

  constructor() {
    PendingWorker.instances.push(this);
  }

  postMessage(): void {
    // This test intentionally leaves worker startup pending.
  }

  terminate(): void {
    this.terminated = true;
  }
}

afterEach(() => {
  vi.unstubAllGlobals();
  PendingWorker.instances = [];
});

describe("HedgeHogClient lifecycle", () => {
  it("rejects startup and queued model tasks immediately on dispose", async () => {
    vi.stubGlobal("Worker", PendingWorker as unknown as typeof Worker);
    const client = new HedgeHogClient();

    const startingTask = client.loadModel("fox");
    // Let the first serialized task enter ensureWorker and wait for its ready event.
    await Promise.resolve();
    expect(PendingWorker.instances).toHaveLength(1);

    const queuedTask = client.loadModel("aureus");
    client.dispose();

    await expect(startingTask).rejects.toThrow("HedgeHog client disposed");
    await expect(queuedTask).rejects.toThrow("HedgeHog client disposed");
    expect(PendingWorker.instances[0].terminated).toBe(true);

    // A stale queued task must not recreate a worker after disposal.
    await Promise.resolve();
    expect(PendingWorker.instances).toHaveLength(1);
  });
});
