
import { afterEach, describe, expect, it, vi } from "vitest";
import { HedgeHogClient } from "../hedgehog";

class PublicApiWorker {
  static requests: Array<{ id: number; action: string; params?: Record<string, unknown> }> = [];
  onmessage: ((event: MessageEvent) => void) | null = null;
  onerror: ((event: ErrorEvent) => void) | null = null;
  onmessageerror: ((event: MessageEvent) => void) | null = null;

  constructor() {
    queueMicrotask(() => this.onmessage?.({ data: { type: "ready", success: true } } as MessageEvent));
  }

  postMessage(message: { id: number; action: string; params?: Record<string, unknown> }): void {
    PublicApiWorker.requests.push(message);
    const responses: Record<string, unknown> = {
      loadModel: { success: true },
      engineVersion: { success: true, version: "OGXEngine test", ogxmReaderMajor: 2 },
      getScoreInfo: { success: true, cubeAvailable: true, gammonPrice: 0.4 },
      canDouble: { success: true, available: true, freeCube: true },
      getRollLuck: { luck: 0.025 },
      getEngineSettings: { success: true, settings: { cubeful: true, ply: 2 } },
      getCubeEfficiency: { success: true, hasTable: true, default: 0.68, classes: { race: 0.7 } },
      loadRaceTable: { success: true, stats: { positions: 100 } },
      hasRaceTable: { loaded: true },
      loadCubeRaceTable: { success: true, stats: { positions: 80 } },
      hasCubeRaceTable: { loaded: true },
      setCubePly: { success: true, cubePly: 2 },
      getCubefulOrder: { success: true, cubefulOrder: 1 },
      setCubefulFused: { success: true, cubefulFused: true },
      setJacoby: { success: true, jacoby: true },
      setCubeLimit: { success: true, limit: 8 },
      marketLoserPair: { success: true, verdict: "market-loser", margin: 0.1 },
      marketLoserPlays: { success: true, terminal: false, replyBoards: [], replyMoves: [] },

      getLastLoadError: { error: "" },
      isModelLoaded: { loaded: true },
      isEnsemble: { success: true, isEnsemble: true },
      getNetworkConfig: { config: { input_size: 200, h1_size: 128 } },
      getModelMetadata: { metadata: { supports_probabilities: true, supports_cube: true } },
      isValidOgid: { valid: true },
      getStartingPosition: { ogid: "opening-ogid" },
      getOpeningRoll: { openingRoll: { startingColor: 1, dice: [6, 3] } },
      countMoves: { count: 7 },
      getExpertFeatures: { success: true, features: { pip_count_us: 167, contact: true } },
      getActivations: { success: true, arch: { input_size: 200 }, input: { indices: [1], counts: [1], num_active: 1 }, hidden1: [0.1], hidden2: [0.2], expert_features: [0.3], expert_names: ["race"], expert_hidden: [0.4], output: [0.5] },
      findBestMove: { success: true, move: { resulting_ogid: "next", move_notation: "24/21", ply: 2, equity_nply: 0.12, eval: { win: 0.6, gammon_win: 0.1, bg_win: 0.01, gammon_loss: 0.02, bg_loss: 0, equity: 0.12 } } },
      shouldDouble: { success: true, shouldDouble: true, action: "Double" },
      shouldTake: { success: true, shouldTake: true, takePoint: 0.25, winProb: 0.55, equity: 0.1, cubeDisabled: false },
      getMoves: { success: true, moves: [{ resulting_ogid: "next", move_notation: "24/21", move: [], ply: 2, equity_nply: 0.12, eval: { win: 0.6, gammon_win: 0.1, bg_win: 0.01, gammon_loss: 0.02, bg_loss: 0, equity: 0.12 } }] },
      ogxmParse: { success: true, json: { version: 2, games: [] } },
      ogxmSerialize: { success: true, data: new Uint8Array([79, 71, 88, 77]).buffer },
    };
    const result = responses[message.action] ?? { success: false, error: "Unexpected action" };
    queueMicrotask(() => this.onmessage?.({ data: { id: message.id, type: "result", result } } as MessageEvent));
  }

  terminate(): void {}
}

afterEach(() => {
  vi.unstubAllGlobals();
  PublicApiWorker.requests = [];
});

describe("HedgeHog published public API surface", () => {
  it("exposes model, position, feature, move and cube APIs through the serialized worker client", async () => {
    vi.stubGlobal("Worker", PublicApiWorker as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({ ok: true, arrayBuffer: async () => new ArrayBuffer(8) }));
    const client = new HedgeHogClient();

    const ogxmDocument = { version: 2, games: [] };
    expect(await client.parseOgxm(new Uint8Array([1, 2, 3]).buffer)).toEqual(ogxmDocument);
    expect(new Uint8Array(await client.serializeOgxm(ogxmDocument))).toEqual(new Uint8Array([79, 71, 88, 77]));
    expect(await client.getEngineVersion()).toEqual({ version: "OGXEngine test", ogxmReaderMajor: 2 });
    expect(await client.getScoreInfo(7, 2, 3)).toEqual({ cubeAvailable: true, gammonPrice: 0.4 });
    expect(await client.canDouble({ ogid: "valid", cubeValue: 1 })).toEqual({ available: true, freeCube: true });
    expect(await client.getRollLuck("valid", 6, 3)).toBe(0.025);
    expect(await client.getEngineSettings(7)).toEqual({ cubeful: true, ply: 2 });
    expect(await client.getCubeEfficiency()).toEqual({ hasTable: true, default: 0.68, classes: { race: 0.7 } });
    expect(await client.loadRaceTable(new ArrayBuffer(4))).toEqual({ positions: 100 });
    expect(await client.hasRaceTable()).toBe(true);
    expect(await client.loadCubeRaceTable(new ArrayBuffer(4))).toEqual({ positions: 80 });
    expect(await client.hasCubeRaceTable()).toBe(true);
    expect(await client.setCubePly(2)).toBe(2);
    expect(await client.getCubefulOrder()).toBe(1);
    expect(await client.setCubefulFused(true)).toBe(true);
    expect(await client.setJacoby(true)).toBe(true);
    expect(await client.setCubeLimit(8)).toBe(8);
    expect(await client.marketLoserPair("valid", 1, 2, 3, 4)).toMatchObject({ verdict: "market-loser" });
    expect(await client.marketLoserPlays("valid", 1, 2)).toMatchObject({ terminal: false });
    expect(await client.getLastLoadError()).toBe("");
    expect(await client.isModelLoaded()).toBe(true);
    expect(await client.isEnsemble()).toBe(true);
    expect(await client.getNetworkConfig()).toEqual({ input_size: 200, h1_size: 128 });
    expect(await client.getModelMetadata()).toEqual({ supports_probabilities: true, supports_cube: true });
    expect(await client.isValidOgid("valid")).toBe(true);
    expect(await client.getStartingPosition()).toBe("opening-ogid");
    expect(await client.getOpeningRoll()).toEqual({ startingColor: 1, dice: [6, 3] });
    expect(await client.countMoves("valid", 6, 3)).toBe(7);
    expect(await client.getExpertFeatures("valid")).toEqual({ pip_count_us: 167, contact: true });
    expect((await client.getActivations("valid")).output).toEqual([0.5]);
    expect((await client.findBestMoveNPly("valid", 6, 3, 2)).resulting_ogid).toBe("next");
    expect((await client.getMoves("valid", 6, 3))[0].resulting_ogid).toBe("next");
    expect((await client.getMovesNPly("valid", 6, 3, 2))[0].resulting_ogid).toBe("next");
    expect(await client.shouldDouble({ ogid: "valid" })).toEqual({ shouldDouble: true, action: "Double" });
    expect((await client.shouldTake({ ogid: "valid" })).shouldTake).toBe(true);

    const actions = PublicApiWorker.requests.map((request) => request.action);
    expect(actions).toContain("ogxmParse");
    expect(actions).toContain("ogxmSerialize");
    expect(actions).toContain("getLastLoadError");
    expect(actions).toContain("engineVersion");
    expect(actions).toContain("getScoreInfo");
    expect(actions).toContain("canDouble");
    expect(actions).toContain("getRollLuck");
    expect(actions).toContain("getEngineSettings");
    expect(actions).toContain("getCubeEfficiency");
    for (const action of ["loadRaceTable", "hasRaceTable", "loadCubeRaceTable", "hasCubeRaceTable",
      "setCubePly", "getCubefulOrder", "setCubefulFused", "setJacoby", "setCubeLimit",
      "marketLoserPair", "marketLoserPlays"]) expect(actions).toContain(action);

    expect(actions).toContain("getOpeningRoll");
    const directMoves = PublicApiWorker.requests.find((request) => request.action === "getMoves");
    expect(directMoves?.params?.ply).toBe(1);
    expect(actions).toContain("getActivations");
    expect(actions).toContain("shouldDouble");
    expect(actions).toContain("shouldTake");
    expect(actions.filter((action) => action === "loadModel")).toHaveLength(1);
    client.dispose();
  });

  it("validates the public opening-roll result instead of passing malformed data through", async () => {
    vi.stubGlobal("Worker", class extends PublicApiWorker {
      postMessage(message: { id: number; action: string; params?: Record<string, unknown> }): void {
        PublicApiWorker.requests.push(message);
        const result = message.action === "loadModel" ? { success: true } : { openingRoll: { startingColor: 1, dice: [6, 9] } };
        queueMicrotask(() => this.onmessage?.({ data: { id: message.id, type: "result", result } } as MessageEvent));
      }
    } as unknown as typeof Worker);
    vi.stubGlobal("fetch", vi.fn().mockResolvedValue({ ok: true, arrayBuffer: async () => new ArrayBuffer(8) }));
    const client = new HedgeHogClient();
    await expect(client.getOpeningRoll()).rejects.toThrow("invalid opening roll");
    client.dispose();
  });
});
