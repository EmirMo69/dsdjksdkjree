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


class ThrowingRequestWorker {
  static instances: ThrowingRequestWorker[] = [];
  onmessage: ((event: MessageEvent) => void) | null = null;
  onerror: ((event: ErrorEvent) => void) | null = null;
  onmessageerror: ((event: MessageEvent) => void) | null = null;
  terminated = false;

  constructor() {
    ThrowingRequestWorker.instances.push(this);
    queueMicrotask(() => this.onmessage?.({ data: { type: "ready", success: true } } as MessageEvent));
  }

  postMessage(): void {
    throw new Error("DataCloneError");
  }

  terminate(): void {
    this.terminated = true;
  }
}

describe("HedgeHogClient live-turn interruption", () => {
  it("cancels the active and queued analysis so the next live request can restart cleanly", async () => {
    vi.stubGlobal("Worker", PendingWorker as unknown as typeof Worker);
    const client = new HedgeHogClient();

    const activeAnalysis = client.loadModel("fox");
    await Promise.resolve();
    const queuedAnalysis = client.loadModel("aureus");
    client.interrupt();

    await expect(activeAnalysis).rejects.toThrow("HedgeHog client disposed");
    await expect(queuedAnalysis).rejects.toThrow("HedgeHog client disposed");
    expect(PendingWorker.instances[0].terminated).toBe(true);

    // The client remains reusable after interruption.
    const nextTask = client.loadModel("fox");
    await Promise.resolve();
    expect(PendingWorker.instances).toHaveLength(2);
    client.dispose();
    await expect(nextTask).rejects.toThrow("HedgeHog client disposed");
  });
});

describe("HedgeHogClient worker request failures", () => {
  afterEach(() => {
    vi.unstubAllGlobals();
    ThrowingRequestWorker.instances = [];
  });

  it("rejects a failed postMessage and resets the broken worker instead of leaving a pending request", async () => {
    vi.stubGlobal("Worker", ThrowingRequestWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogClient();

    await expect(client.loadModel("fox")).rejects.toThrow("Could not send HedgeHog request (loadModel)");
    expect(ThrowingRequestWorker.instances).toHaveLength(1);
    expect(ThrowingRequestWorker.instances[0].terminated).toBe(true);

    client.dispose();
  });
});
