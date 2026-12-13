import { afterEach, describe, expect, it, vi } from "vitest";
import { HedgeHogClient, HedgeHogShardedClient } from "../hedgehog";

class OgxmCodecWorker {
  static instances: OgxmCodecWorker[] = [];
  static requests: Array<{ id: number; action: string; params?: Record<string, unknown> }> = [];
  onmessage: ((event: MessageEvent) => void) | null = null;
  onerror: ((event: ErrorEvent) => void) | null = null;
  onmessageerror: ((event: MessageEvent) => void) | null = null;
  terminated = false;

  constructor() {
    OgxmCodecWorker.instances.push(this);
    queueMicrotask(() => this.onmessage?.({ data: { type: "ready", success: true } } as MessageEvent));
  }

  postMessage(message: { id: number; action: string; params?: Record<string, unknown> }): void {
    OgxmCodecWorker.requests.push(message);
    const result = message.action === "ogxmParse"
      ? { success: true, json: { format: "OGXM/2", games: [] } }
      : message.action === "ogxmSerialize"
        ? { success: true, data: new Uint8Array([79, 71, 88, 77]).buffer }
        : { success: false, error: "Unexpected action" };
    queueMicrotask(() => this.onmessage?.({
      data: { id: message.id, type: "result", result },
    } as MessageEvent));
  }

  terminate(): void {
    this.terminated = true;
  }
}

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

describe("HedgeHogClient OGXM binary codec", () => {
  afterEach(() => {
    vi.unstubAllGlobals();
    OgxmCodecWorker.instances = [];
    OgxmCodecWorker.requests = [];
  });

  it("parses and serializes official OGXM binary through the worker without loading a model", async () => {
    vi.stubGlobal("Worker", OgxmCodecWorker as unknown as typeof Worker);
    const client = new HedgeHogClient();
    const document = await client.parseOgxm(new Uint8Array([79, 71, 88, 77]).buffer);
    const binary = await client.serializeOgxm(document);

    expect(document).toEqual({ format: "OGXM/2", games: [] });
    expect(Array.from(new Uint8Array(binary))).toEqual([79, 71, 88, 77]);
    expect(OgxmCodecWorker.requests.map((request) => request.action)).toEqual([
      "ogxmParse",
      "ogxmSerialize",
    ]);
    expect(OgxmCodecWorker.requests[0].params?.data).toBeInstanceOf(ArrayBuffer);
    expect(OgxmCodecWorker.requests[1].params?.json).toBe(JSON.stringify(document));
    client.dispose();
  });

  it("rejects an empty OGXM buffer before starting the worker", async () => {
    vi.stubGlobal("Worker", OgxmCodecWorker as unknown as typeof Worker);
    const client = new HedgeHogClient();

    await expect(client.parseOgxm(new ArrayBuffer(0))).rejects.toThrow("non-empty OGXM");
    expect(OgxmCodecWorker.instances).toHaveLength(0);
    client.dispose();
  });
});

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


class ShardReplyWorker {
  static instances: ShardReplyWorker[] = [];
  static requests: Array<{ id: number; action: string; params?: Record<string, unknown> }> = [];
  onmessage: ((event: MessageEvent) => void) | null = null;
  onerror: ((event: ErrorEvent) => void) | null = null;
  onmessageerror: ((event: MessageEvent) => void) | null = null;
  terminated = false;

  constructor() {
    ShardReplyWorker.instances.push(this);
    queueMicrotask(() => this.onmessage?.({ data: { type: "ready", success: true } } as MessageEvent));
  }

  postMessage(message: { id: number; action: string; params?: Record<string, unknown> }): void {
    ShardReplyWorker.requests.push(message);
    const result = message.action === "loadModel"
      ? { success: true }
      : message.action === "getMovesShard"
        ? { success: true, moves: [{ resulting_ogid: "shard-result", shard_index: message.params?.shard as number }] }
        : { success: false, error: "Unexpected action" };
    queueMicrotask(() => this.onmessage?.({
      data: { id: message.id, type: "result", result },
    } as MessageEvent));
  }

  terminate(): void {
    this.terminated = true;
  }
}

describe("HedgeHogClient sharded move-list API", () => {
  afterEach(() => {
    vi.unstubAllGlobals();
    ShardReplyWorker.instances = [];
    ShardReplyWorker.requests = [];
  });

  it("passes the exact shard coordinates to the public worker and accepts an empty shard", async () => {
    vi.stubGlobal("Worker", ShardReplyWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogClient();

    const moves = await client.getMovesShard(
      "valid-ogid",
      3,
      1,
      2,
      1,
      2,
      "fox",
      "high"
    );

    expect(moves).toEqual([{ resulting_ogid: "shard-result", shard_index: 1 }]);
    expect(ShardReplyWorker.requests.map((request) => request.action)).toEqual(["loadModel", "getMovesShard"]);
    expect(ShardReplyWorker.requests[1].params).toEqual({
      ogid: "valid-ogid",
      d1: 3,
      d2: 1,
      ply: 2,
      shard: 1,
      numShards: 2,
    });

    client.dispose();
  });

  it("rejects shard coordinates outside the requested count before starting a worker", async () => {
    vi.stubGlobal("Worker", ShardReplyWorker as unknown as typeof Worker);
    const client = new HedgeHogClient();

    await expect(client.getMovesShard("valid-ogid", 3, 1, 2, 2, 2)).rejects.toThrow("Shard index");
    expect(ShardReplyWorker.instances).toHaveLength(0);
    client.dispose();
  });
});


class CubeReplyWorker {
  static instances: CubeReplyWorker[] = [];
  static requests: Array<{ id: number; action: string; params?: Record<string, unknown> }> = [];
  onmessage: ((event: MessageEvent) => void) | null = null;
  onerror: ((event: ErrorEvent) => void) | null = null;
  onmessageerror: ((event: MessageEvent) => void) | null = null;

  constructor() {
    CubeReplyWorker.instances.push(this);
    queueMicrotask(() => this.onmessage?.({ data: { type: "ready", success: true } } as MessageEvent));
  }

  postMessage(message: { id: number; action: string; params?: Record<string, unknown> }): void {
    CubeReplyWorker.requests.push(message);
    const result = message.action === "loadModel"
      ? { success: true }
      : message.action === "getCubeDecision"
        ? {
            success: true,
            action: "No double",
            shouldDouble: false,
            shouldTake: true,
            cubeDisabled: false,
            noDoubleEquity: 0.12,
            doubleTakeEquity: 0.08,
            doublePassEquity: 1,
          }
        : { success: false, error: "Unexpected action" };
    queueMicrotask(() => this.onmessage?.({
      data: { id: message.id, type: "result", result },
    } as MessageEvent));
  }

  terminate(): void {}
}

describe("HedgeHogClient cube decision API", () => {
  afterEach(() => {
    vi.unstubAllGlobals();
    CubeReplyWorker.instances = [];
    CubeReplyWorker.requests = [];
  });

  it("passes cube ownership, match score, Crawford and depth to the published worker", async () => {
    vi.stubGlobal("Worker", CubeReplyWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogClient();

    const decision = await client.getCubeDecision(
      "valid-ogid",
      2,
      "opponent",
      7,
      3,
      2,
      1,
      true,
      "fox",
      "high"
    );

    expect(decision.shouldDouble).toBe(false);
    expect(decision.shouldTake).toBe(true);
    expect(CubeReplyWorker.requests[1].action).toBe("getCubeDecision");
    expect(CubeReplyWorker.requests[1].params).toEqual({
      ogid: "valid-ogid",
      cubeValue: 2,
      cubeOwner: "opponent",
      matchLength: 7,
      myScore: 3,
      oppScore: 2,
      depth: 1,
      isCrawford: true,
    });
    client.dispose();
  });

  it("rejects invalid cube values and unsupported community depths before starting a worker", async () => {
    vi.stubGlobal("Worker", CubeReplyWorker as unknown as typeof Worker);
    const client = new HedgeHogClient();

    await expect(client.getCubeDecision("valid-ogid", 3, "center", 0, 0, 0, 0)).rejects.toThrow("power of two");
    await expect(client.getCubeDecision("valid-ogid", 2, "center", 0, 0, 0, 3)).rejects.toThrow("depth");
    expect(CubeReplyWorker.instances).toHaveLength(0);
    client.dispose();
  });
});


class ParallelMoveWorker {
  static instances: ParallelMoveWorker[] = [];
  static requests: Array<{ id: number; action: string; params?: Record<string, unknown> }> = [];
  static shardSupported = true;
  static omitMiddleIndex = false;
  static failShardRequest = false;
  static failSecondaryModelLoad = false;
  private readonly instanceIndex: number;
  onmessage: ((event: MessageEvent) => void) | null = null;
  onerror: ((event: ErrorEvent) => void) | null = null;
  onmessageerror: ((event: MessageEvent) => void) | null = null;
  terminated = false;

  constructor() {
    this.instanceIndex = ParallelMoveWorker.instances.length;
    ParallelMoveWorker.instances.push(this);
    queueMicrotask(() => this.onmessage?.({ data: { type: "ready", success: true } } as MessageEvent));
  }

  postMessage(message: { id: number; action: string; params?: Record<string, unknown> }): void {
    ParallelMoveWorker.requests.push(message);
    let result: unknown;
    if (message.action === "loadModel") {
      result = ParallelMoveWorker.failSecondaryModelLoad && this.instanceIndex === 1
        ? { success: false, error: "Secondary worker model load failed" }
        : { success: true };
    } else if (message.action === "getMovesShard") {
      if (ParallelMoveWorker.failShardRequest && this.instanceIndex === 1) {
        result = { success: false, error: "Secondary shard worker failed" };
      } else if (!ParallelMoveWorker.shardSupported) {
        result = { success: false, error: "Engine has no getMovesShard" };
      } else {
        const shard = message.params?.shard as number;
        const moves = shard === 0
          ? [
              { resulting_ogid: "move-2", move_notation: "13/8", shard_index: 2 },
              { resulting_ogid: "move-0", move_notation: "24/18", shard_index: 0 },
            ]
          : ParallelMoveWorker.omitMiddleIndex
            ? [{ resulting_ogid: "move-2", move_notation: "13/8", shard_index: 2 }]
            : [{ resulting_ogid: "move-1", move_notation: "13/10", shard_index: 1 }];
        result = { success: true, moves };
      }
    } else if (message.action === "getMoves") {
      result = { success: true, moves: [{ resulting_ogid: "single-fallback", move_notation: "13/8" }] };
    } else {
      result = { success: false, error: "Unexpected action" };
    }
    queueMicrotask(() => this.onmessage?.({
      data: { id: message.id, type: "result", result },
    } as MessageEvent));
  }

  terminate(): void {
    this.terminated = true;
  }
}

describe("HedgeHogShardedClient", () => {
  afterEach(() => {
    vi.unstubAllGlobals();
    ParallelMoveWorker.instances = [];
    ParallelMoveWorker.requests = [];
    ParallelMoveWorker.shardSupported = true;
    ParallelMoveWorker.omitMiddleIndex = false;
    ParallelMoveWorker.failShardRequest = false;
    ParallelMoveWorker.failSecondaryModelLoad = false;
  });

  it("merges and restores the original order of two complete shards for live AI", async () => {
    vi.stubGlobal("Worker", ParallelMoveWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogShardedClient(() => true);

    const moves = await client.getMoves("valid-ogid", 6, 2, 2, undefined, "fox", "high");

    expect(moves.map((move) => move.shard_index)).toEqual([0, 1, 2]);
    expect(moves.map((move) => move.resulting_ogid)).toEqual(["move-0", "move-1", "move-2"]);
    expect(ParallelMoveWorker.requests.filter((request) => request.action === "getMovesShard")).toHaveLength(2);
    expect(ParallelMoveWorker.requests.some((request) => request.action === "getMoves")).toBe(false);
    client.dispose();
    expect(ParallelMoveWorker.instances.every((worker) => worker.terminated)).toBe(true);
  });

  it("falls back when shard results contain a missing candidate index", async () => {
    ParallelMoveWorker.omitMiddleIndex = true;
    vi.stubGlobal("Worker", ParallelMoveWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogShardedClient(() => true);

    const moves = await client.getMoves("valid-ogid", 6, 2, 2, undefined, "fox", "high");

    expect(moves).toEqual([{ resulting_ogid: "single-fallback", move_notation: "13/8" }]);
    expect(ParallelMoveWorker.requests.some((request) => request.action === "getMoves")).toBe(true);
    client.dispose();
  });

  it("falls back to the primary worker when the secondary shard request fails", async () => {
    ParallelMoveWorker.failShardRequest = true;
    vi.stubGlobal("Worker", ParallelMoveWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogShardedClient(() => true);

    const moves = await client.getMoves("valid-ogid", 6, 2, 2, undefined, "fox", "high");

    expect(moves).toEqual([{ resulting_ogid: "single-fallback", move_notation: "13/8" }]);
    expect(ParallelMoveWorker.instances[1].terminated).toBe(true);
    expect(ParallelMoveWorker.requests.some((request) => request.action === "getMoves")).toBe(true);
    client.dispose();
  });

  it("keeps the primary worker ready when secondary model preload fails", async () => {
    ParallelMoveWorker.failSecondaryModelLoad = true;
    vi.stubGlobal("Worker", ParallelMoveWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogShardedClient(() => true);

    await expect(client.preloadModel("fox")).resolves.toBeUndefined();
    const moves = await client.getMoves("valid-ogid", 6, 2, 2, undefined, "fox", "high");

    expect(moves[0].resulting_ogid).toBe("single-fallback");
    expect(ParallelMoveWorker.instances[1].terminated).toBe(true);
    expect(ParallelMoveWorker.requests.some((request) => request.action === "getMovesShard")).toBe(false);
    client.dispose();
  });

  it("keeps normal-priority Tutor analysis on a single worker", async () => {
    vi.stubGlobal("Worker", ParallelMoveWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogShardedClient(() => true);

    const moves = await client.getMoves("valid-ogid", 6, 2, 2, undefined, "fox", "normal");

    expect(moves[0].resulting_ogid).toBe("single-fallback");
    expect(ParallelMoveWorker.instances).toHaveLength(1);
    expect(ParallelMoveWorker.requests.some((request) => request.action === "getMovesShard")).toBe(false);
    client.dispose();
  });

  it("falls back to the full single-worker search if the WASM build lacks sharding", async () => {
    ParallelMoveWorker.shardSupported = false;
    vi.stubGlobal("Worker", ParallelMoveWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({
      ok: true,
      arrayBuffer: async () => new ArrayBuffer(8),
    }));
    const client = new HedgeHogShardedClient(() => true);

    const moves = await client.getMoves("valid-ogid", 6, 2, 2, undefined, "fox", "high");
    expect(moves[0].resulting_ogid).toBe("single-fallback");
    expect(ParallelMoveWorker.requests.some((request) => request.action === "getMoves")).toBe(true);

    const shardRequests = ParallelMoveWorker.requests.filter((request) => request.action === "getMovesShard").length;
    await client.getMoves("valid-ogid", 6, 2, 2, undefined, "fox", "high");
    expect(ParallelMoveWorker.requests.filter((request) => request.action === "getMovesShard")).toHaveLength(shardRequests);
    client.dispose();
  });
});
