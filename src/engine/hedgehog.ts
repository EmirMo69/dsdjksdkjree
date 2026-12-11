/**
 * Offline HedgeHog WebAssembly client.
 *
 * The worker, WASM binary and model are bundled under /hedgehog. No CDN,
 * remote API, telemetry, or runtime download is used: fetch() is same-origin
 * and reads the model shipped with the application.
 */

import { EngineTaskPriority, SerialTaskQueue } from "./serialTaskQueue";

export interface HedgeHogEval {
  win: number;
  gammon_win: number;
  bg_win: number;
  gammon_loss: number;
  bg_loss: number;
  equity: number;
  cubeful_equity?: number;
}

export type HedgeHogCubeOwner = "center" | "self" | "opponent";

export interface HedgeHogBestMove {
  resulting_ogid: string;
  move_notation: string;
  ply: number;
  equity_nply: number;
  cubeful_equity_nply?: number;
  eval: HedgeHogEval;
}
export interface HedgeHogShouldDouble { shouldDouble: boolean; action: string; }
export interface HedgeHogShouldTake {
  shouldTake: boolean; takePoint?: number; winProb?: number; equity?: number;
  cubeDisabled: boolean; reason?: string;
}
export interface HedgeHogCubeContext {
  ogid: string; cubeValue?: number; cubeOwner?: HedgeHogCubeOwner;
  matchLength?: number; myScore?: number; oppScore?: number; isCrawford?: boolean;
}
export interface HedgeHogOpeningRoll { startingColor: 0 | 1; dice: [number, number]; }
export interface HedgeHogActivations {
  arch: Record<string, number>;
  input: { indices: number[]; counts: number[]; num_active: number };
  hidden1: number[]; hidden2: number[]; expert_features: number[];
  expert_names: string[]; expert_hidden: number[]; output: number[];
  [key: string]: unknown;
}

export interface HedgeHogEngineVersion {
  version: string | null;
  ogxmReaderMajor: number | null;
}
export interface HedgeHogCubeAvailability {
  available: boolean;
  freeCube: boolean;
}
export interface HedgeHogCubeEfficiency {
  hasTable: boolean;
  default: number;
  classes: Record<string, number>;
}
export type HedgeHogEngineSettings = Record<string, unknown>;
export type HedgeHogScoreInfo = Record<string, unknown>;


export interface HedgeHogCubeDecision {
  action: string;
  shouldDouble: boolean;
  shouldTake: boolean;
  cubeDisabled: boolean;
  reason?: string;
  noDoubleEquity?: number;
  doubleTakeEquity?: number;
  doublePassEquity?: number;
  noDoubleNormEq?: number;
  doubleTakeNormEq?: number;
  doublePassNormEq?: number;
  emgAnchors?: [number, number];
  takePoint?: number;
  cashPoint?: number;
  windowStatic?: number;
  doublePoint?: number;
  winProb?: number;
  equity?: number;
  eval?: {
    win: number;
    gammon_win: number;
    bg_win: number;
    gammon_loss: number;
    bg_loss: number;
  } | null;
}

export interface HedgeHogMove {
  resulting_ogid: string;
  move: Array<{ from: number; pips: number }>;
  move_notation: string;
  ply: number;
  equity_nply: number;
  cubeful_equity_nply?: number;
  currency?: string;
  /** Match-winning chance from the engine's MET-aware match-play evaluation. */
  mwc?: number;
  cubeless_mwc?: number;
  emg_anchors?: [number, number];
  cubeless_equity?: number;
  checkers_off?: number;
  shard_index?: number;
  board_set?: boolean;
  eval: HedgeHogEval;
}

interface WorkerReply<T> {
  id?: number;
  type: "ready" | "result" | "error";
  success?: boolean;
  result?: T;
  error?: string;
}

interface WorkerRequest {
  id: number;
  action: string;
  params?: Record<string, unknown>;
}

const WORKER_URL = "/hedgehog/ogx_worker.js";
const MODEL_URLS = {
  fox: "/hedgehog/fox_v1.0_2026-11-02_2.ogxf",
  aureus: "/hedgehog/aureus_v0.12_2026-09-26.ogxf",
} as const;

export type HedgeHogModelId = keyof typeof MODEL_URLS;

export class HedgeHogClient {
  private worker: Worker | null = null;
  private nextId = 1;
  private readyPromise: Promise<void> | null = null;
  private loadedModel: HedgeHogModelId | null = null;
  private lifecycleGeneration = 0;
  private startupCancel: (() => void) | null = null;
  // The worker has one active network. Serialize model selection and the
  // evaluation that depends on it as one operation to prevent cross-model races.
  private engineQueue = new SerialTaskQueue();
  private pending = new Map<number, {
    resolve: (value: unknown) => void;
    reject: (reason: Error) => void;
    timer: ReturnType<typeof setTimeout>;
  }>();

  private failAll(error: Error) {
    for (const entry of this.pending.values()) {
      clearTimeout(entry.timer);
      entry.reject(error);
    }
    this.pending.clear();
  }

  private failWorker(worker: Worker, error: Error): void {
    // A late event from a worker that has already been replaced must not
    // reject requests belonging to the new worker instance.
    if (this.worker !== worker) {
      worker.terminate();
      return;
    }
    this.failAll(error);
    worker.terminate();
    this.worker = null;
    this.readyPromise = null;
    this.loadedModel = null;
  }

  private assertGeneration(generation: number): void {
    if (generation !== this.lifecycleGeneration) {
      throw new Error("HedgeHog client disposed.");
    }
  }

  private ensureWorker(): Promise<void> {
    if (this.readyPromise) return this.readyPromise;

    this.readyPromise = new Promise<void>((resolve, reject) => {
      try {
        this.worker = new Worker(WORKER_URL, { type: "module", name: "hedgehog-engine" });
      } catch (error) {
        this.readyPromise = null;
        reject(new Error(`Could not start HedgeHog worker: ${String(error)}`));
        return;
      }

      const worker = this.worker;
      let settled = false;
      let startupTimer: ReturnType<typeof setTimeout>;
      const clearStartup = () => {
        clearTimeout(startupTimer);
        if (this.startupCancel === cancelStartup) this.startupCancel = null;
      };
      const cancelStartup = () => {
        if (settled) return;
        settled = true;
        clearStartup();
        worker.terminate();
        if (this.worker === worker) this.worker = null;
        this.readyPromise = null;
        reject(new Error("HedgeHog client disposed."));
      };
      this.startupCancel = cancelStartup;
      startupTimer = setTimeout(() => {
        if (settled) return;
        settled = true;
        clearStartup();
        const error = new Error("HedgeHog worker startup timed out.");
        this.failWorker(worker, error);
        reject(error);
      }, 30000);

      worker.onmessage = (event: MessageEvent<WorkerReply<unknown>>) => {
        const message = event.data;
        if (message.type === "ready") {
          if (settled) return;
          settled = true;
          clearStartup();
          if (message.success) resolve();
          else {
            const error = new Error(message.error || "HedgeHog WASM initialization failed.");
            this.failWorker(worker, error);
            reject(error);
          }
          return;
        }

        if (typeof message.id !== "number") return;
        const pending = this.pending.get(message.id);
        if (!pending) return;
        clearTimeout(pending.timer);
        this.pending.delete(message.id);
        if (message.type === "error") pending.reject(new Error(message.error || "HedgeHog request failed."));
        else pending.resolve(message.result);
      };

      worker.onerror = (event) => {
        const wasStarting = !settled;
        if (wasStarting) {
          settled = true;
          clearStartup();
        }
        const error = new Error(event.message || "HedgeHog worker crashed.");
        this.failWorker(worker, error);
        if (wasStarting) reject(error);
      };

      worker.onmessageerror = () => {
        const error = new Error("HedgeHog worker returned an unreadable message.");
        const wasStarting = !settled;
        if (wasStarting) {
          settled = true;
          clearStartup();
        }
        this.failWorker(worker, error);
        if (wasStarting) reject(error);
      };
    });

    return this.readyPromise;
  }

  private async request<T>(action: string, params: Record<string, unknown> = {}, transfer: Transferable[] = []): Promise<T> {
    await this.ensureWorker();
    if (!this.worker) throw new Error("HedgeHog worker is unavailable.");

    const id = this.nextId++;
    return new Promise<T>((resolve, reject) => {
      const worker = this.worker!;
      const timer = setTimeout(() => {
        const error = new Error(`HedgeHog request timed out: ${action}`);
        this.pending.delete(id);
        reject(error);
        // A timed-out WASM call may still be occupying the worker. Recreate it
        // before allowing the serialized queue to send another request.
        this.failWorker(worker, error);
      }, 120000);
      this.pending.set(id, { resolve: resolve as (value: unknown) => void, reject, timer });
      const request: WorkerRequest = { id, action, params };
      try {
        worker.postMessage(request, transfer);
      } catch (reason) {
        const error = new Error(`Could not send HedgeHog request (${action}): ${String(reason)}`);
        clearTimeout(timer);
        this.pending.delete(id);
        reject(error);
        this.failWorker(worker, error);
      }
    });
  }

  private enqueueModelTask<T>(modelId: HedgeHogModelId, task: () => Promise<T>, priority: EngineTaskPriority = "normal"): Promise<T> {
    const generation = this.lifecycleGeneration;
    return this.engineQueue.run(async () => {
      this.assertGeneration(generation);
      await this.ensureModelLoaded(modelId, generation);
      this.assertGeneration(generation);
      return task();
    }, priority);
  }

  private enqueueWorkerTask<T>(task: () => Promise<T>, priority: EngineTaskPriority = "normal"): Promise<T> {
    const generation = this.lifecycleGeneration;
    return this.engineQueue.run(async () => {
      this.assertGeneration(generation);
      await this.ensureWorker();
      this.assertGeneration(generation);
      return task();
    }, priority);
  }

  private async ensureModelLoaded(modelId: HedgeHogModelId, generation: number): Promise<void> {
    this.assertGeneration(generation);
    if (this.loadedModel === modelId) return;
    await this.ensureWorker();
    this.assertGeneration(generation);
    const response = await fetch(MODEL_URLS[modelId], { credentials: "same-origin", cache: "force-cache" });
    if (!response.ok) throw new Error(`Could not load bundled HedgeHog model (${response.status}).`);
    const data = await response.arrayBuffer();
    // dispose() may have run while the model was being fetched. Never let an
    // obsolete task recreate the worker or load a model after disposal.
    this.assertGeneration(generation);
    const result = await this.request<{ success: boolean; error?: string }>(
      "loadModel",
      { data },
      [data]
    );
    this.assertGeneration(generation);
    if (!result.success) throw new Error(result.error || "HedgeHog rejected the model file.");
    this.loadedModel = modelId;
  }

  async loadModel(modelId: HedgeHogModelId = "fox"): Promise<void> {
    await this.enqueueModelTask(modelId, async () => undefined);
  }

  async evaluate(ogid: string, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogEval> {
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; eval?: HedgeHogEval; error?: string }>(
        "evaluate",
        { ogid }
      );
      if (!result.success || !result.eval) throw new Error(result.error || "HedgeHog could not evaluate this position.");
      return result.eval;
    });
  }

  /** Decode an OGXM binary match using the bundled public libogxm WASM bindings. */
  async parseOgxm(data: ArrayBuffer): Promise<unknown> {
    if (!(data instanceof ArrayBuffer) || data.byteLength === 0) {
      throw new Error("A non-empty OGXM binary buffer is required.");
    }
    return this.enqueueWorkerTask(async () => {
      const transferable = data.slice(0);
      const result = await this.request<{
        success: boolean;
        json?: unknown;
        error?: string;
        code?: string;
      }>("ogxmParse", { data: transferable }, [transferable]);
      if (!result.success || result.json === undefined) {
        const version = result.code === "VERSION_MISMATCH"
          ? " (engine reader is older than this OGXM file)"
          : "";
        throw new Error((result.error || "HedgeHog could not parse the OGXM match.") + version);
      }
      return result.json;
    });
  }

  /** Encode an OGXM JSON match into the bundled HedgeHog binary format. */
  async serializeOgxm(document: unknown): Promise<ArrayBuffer> {
    let json: string;
    try {
      const serialized = JSON.stringify(document);
      if (typeof serialized !== "string") throw new Error("OGXM document must be a JSON value.");
      json = serialized;
    } catch (error) {
      throw new Error(`OGXM document is not serializable: ${String(error)}`);
    }
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{
        success: boolean;
        data?: ArrayBuffer;
        error?: string;
      }>("ogxmSerialize", { json });
      if (!result.success || !(result.data instanceof ArrayBuffer) || result.data.byteLength === 0) {
        throw new Error(result.error || "HedgeHog could not serialize the OGXM match.");
      }
      return result.data;
    });
  }

  async getLastLoadError(): Promise<string> {
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ error?: string }>("getLastLoadError");
      return typeof result.error === "string" ? result.error : "";
    });
  }

  async isModelLoaded(): Promise<boolean> {
    return this.enqueueWorkerTask(async () => (await this.request<{ loaded: boolean }>("isModelLoaded")).loaded === true);
  }

  async isEnsemble(modelId: HedgeHogModelId = "fox"): Promise<boolean> {
    return this.enqueueModelTask(modelId, async () => (await this.request<{ isEnsemble: boolean }>("isEnsemble")).isEnsemble === true);
  }

  async getNetworkConfig(modelId: HedgeHogModelId = "fox"): Promise<string | Record<string, unknown>> {
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ config?: string | Record<string, unknown> }>("getNetworkConfig");
      if (result.config === undefined || result.config === null) throw new Error("HedgeHog did not return network configuration.");
      return result.config;
    });
  }

  async getModelMetadata(modelId: HedgeHogModelId = "fox"): Promise<Record<string, unknown>> {
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ metadata?: Record<string, unknown> }>("getModelMetadata");
      if (!result.metadata) throw new Error("HedgeHog did not return model metadata.");
      return result.metadata;
    });
  }

  async isValidOgid(ogid: string): Promise<boolean> {
    if (!ogid) return false;
    return this.enqueueWorkerTask(async () => (await this.request<{ valid: boolean }>("isValidOgid", { ogid })).valid === true);
  }

  async getStartingPosition(): Promise<string> {
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ ogid?: string }>("getStartingPosition");
      if (typeof result.ogid !== "string" || !result.ogid) throw new Error("HedgeHog did not return its starting position.");
      return result.ogid;
    });
  }

  async getOpeningRoll(): Promise<HedgeHogOpeningRoll> {
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ openingRoll?: HedgeHogOpeningRoll; success?: boolean; error?: string }>("getOpeningRoll");
      const roll = result.openingRoll;
      if (result.success === false || !roll || ![0, 1].includes(roll.startingColor) ||
          !Array.isArray(roll.dice) || roll.dice.length !== 2 ||
          !roll.dice.every((die) => Number.isInteger(die) && die >= 1 && die <= 6)) {
        throw new Error(result.error || `HedgeHog returned an invalid opening roll: ${JSON.stringify(roll)}`);
      }
      return { startingColor: roll.startingColor as 0 | 1, dice: [roll.dice[0], roll.dice[1]] };
    });
  }

  async countMoves(ogid: string, d1: number, d2: number): Promise<number> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    if (![d1, d2].every((die) => Number.isInteger(die) && die >= 1 && die <= 6)) throw new Error("Dice values must be integers from 1 to 6.");
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ count: number }>("countMoves", { ogid, d1, d2 });
      if (!Number.isInteger(result.count) || result.count < 0) throw new Error("HedgeHog returned an invalid legal-move count.");
      return result.count;
    });
  }

  async getExpertFeatures(ogid: string, modelId: HedgeHogModelId = "fox"): Promise<Record<string, number | string | boolean>> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; features?: Record<string, number | string | boolean>; error?: string }>("getExpertFeatures", { ogid });
      if (!result.success || !result.features) throw new Error(result.error || "HedgeHog could not extract expert features.");
      return result.features;
    });
  }

  async getActivations(ogid: string, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogActivations> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; error?: string } & Partial<HedgeHogActivations>>("getActivations", { ogid });
      if (!result.success || !result.arch || !result.input || !result.output) throw new Error(result.error || "HedgeHog could not return network activations.");
      return result as HedgeHogActivations;
    });
  }

  async findBestMove(ogid: string, d1: number, d2: number, ply = 1, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogBestMove> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    if (![d1, d2].every((die) => Number.isInteger(die) && die >= 1 && die <= 6)) throw new Error("Dice values must be integers from 1 to 6.");
    const safePly = Math.max(1, Math.min(2, Math.trunc(ply)));
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; move?: HedgeHogBestMove; error?: string }>("findBestMove", { ogid, d1, d2, ply: safePly });
      if (!result.success || !result.move) throw new Error(result.error || "HedgeHog could not find a best move.");
      return result.move;
    });
  }

  async shouldDouble(context: HedgeHogCubeContext, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogShouldDouble> {
    if (!context.ogid) throw new Error("A valid OGID position is required.");
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; shouldDouble?: boolean; action?: string; error?: string }>("shouldDouble", { ...context });
      if (!result.success || typeof result.shouldDouble !== "boolean" || typeof result.action !== "string") throw new Error(result.error || "HedgeHog could not determine the double decision.");
      return { shouldDouble: result.shouldDouble, action: result.action };
    });
  }

  async shouldTake(context: HedgeHogCubeContext, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogShouldTake> {
    if (!context.ogid) throw new Error("A valid OGID position is required.");
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; error?: string } & Partial<HedgeHogShouldTake>>("shouldTake", { ...context });
      if (!result.success || typeof result.shouldTake !== "boolean" || typeof result.cubeDisabled !== "boolean") throw new Error(result.error || "HedgeHog could not determine the take decision.");
      return result as HedgeHogShouldTake;
    });
  }

  async getMoves(ogid: string, d1: number, d2: number, ply = 2, playedBoard?: string, modelId: HedgeHogModelId = "fox", priority: EngineTaskPriority = "normal"): Promise<HedgeHogMove[]> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    if (![d1, d2].every((die) => Number.isInteger(die) && die >= 1 && die <= 6)) {
      throw new Error("Dice values must be integers from 1 to 6.");
    }
    return this.enqueueModelTask(modelId, async () => {
      // The public/community WASM build supports at most 2-ply.
      const safePly = Math.max(1, Math.min(2, Math.trunc(ply)));
      const result = await this.request<{
        success: boolean;
        moves?: HedgeHogMove[];
        error?: string;
      }>("getMoves", { ogid, d1, d2, ply: safePly, ...(playedBoard ? { board: playedBoard } : {}) });
      if (!result.success || !result.moves?.length) {
        throw new Error(result.error || "HedgeHog returned no legal moves.");
      }
      return result.moves;
    }, priority);
  }

  /** Exact public API alias for getMovesNPly. */
  async getMovesNPly(ogid: string, d1: number, d2: number, ply: 1 | 2 = 2, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogMove[]> {
    return this.getMoves(ogid, d1, d2, ply, undefined, modelId);
  }

  /** Exact public API alias for findBestMove2Ply. */
  async findBestMove2Ply(ogid: string, d1: number, d2: number, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogBestMove> {
    return this.findBestMove(ogid, d1, d2, 2, modelId);
  }

  /** Exact public API alias for findBestMoveNPly (community build clamps to 2-ply). */
  async findBestMoveNPly(ogid: string, d1: number, d2: number, ply: 1 | 2 = 2, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogBestMove> {
    return this.findBestMove(ogid, d1, d2, ply, modelId);
  }

  async getMovesShard(
    ogid: string,
    d1: number,
    d2: number,
    ply: number,
    shard: number,
    numShards: number,
    modelId: HedgeHogModelId = "fox",
    priority: EngineTaskPriority = "normal"
  ): Promise<HedgeHogMove[]> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    if (![d1, d2].every((die) => Number.isInteger(die) && die >= 1 && die <= 6)) {
      throw new Error("Dice values must be integers from 1 to 6.");
    }
    if (!Number.isInteger(shard) || !Number.isInteger(numShards) || numShards < 1 || shard < 0 || shard >= numShards) {
      throw new Error("Shard index must be within the requested shard count.");
    }
    return this.enqueueModelTask(modelId, async () => {
      // The public/community WASM build supports at most 2-ply.
      const safePly = Math.max(1, Math.min(2, Math.trunc(ply)));
      const result = await this.request<{
        success: boolean;
        moves?: HedgeHogMove[];
        error?: string;
      }>("getMovesShard", { ogid, d1, d2, ply: safePly, shard, numShards });
      if (!result.success || !Array.isArray(result.moves)) {
        throw new Error(result.error || "HedgeHog could not return this move-list shard.");
      }
      // Empty shards are valid; the worker's getMovesShard contract explicitly
      // distinguishes them from a failed whole move-list request.
      return result.moves;
    }, priority);
  }

  /** Engine build identity and OGXM reader compatibility, without loading a model. */
  async getEngineVersion(): Promise<HedgeHogEngineVersion> {
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ success: boolean; version?: string | null; ogxmReaderMajor?: number | null }>("engineVersion");
      if (!result.success) throw new Error("HedgeHog could not report its engine version.");
      return {
        version: typeof result.version === "string" ? result.version : null,
        ogxmReaderMajor: Number.isInteger(result.ogxmReaderMajor) ? result.ogxmReaderMajor! : null,
      };
    });
  }

  /** MET/cube price lookup. This is a table query and does not require a loaded neural model. */
  async getScoreInfo(
    matchLength: number,
    myScore: number,
    oppScore: number,
    isCrawford = false,
    cubeValue = 1
  ): Promise<HedgeHogScoreInfo> {
    if (![matchLength, myScore, oppScore].every(Number.isInteger) ||
        matchLength < 0 || myScore < 0 || oppScore < 0 ||
        !Number.isInteger(cubeValue) || cubeValue < 1 || cubeValue > 64 ||
        (cubeValue & (cubeValue - 1)) !== 0) {
      throw new Error("Match length, scores, and cube value are invalid.");
    }
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ success: boolean; error?: string; [key: string]: unknown }>(
        "getScoreInfo", { matchLength, myScore, oppScore, isCrawford, cubeValue }
      );
      if (!result.success) throw new Error(result.error || "HedgeHog score lookup failed.");
      const { success: _success, ...info } = result;
      return info;
    });
  }

  /** Ask HedgeHog's own rules engine whether the current player may double. */
  async canDouble(context: HedgeHogCubeContext): Promise<HedgeHogCubeAvailability> {
    if (!context.ogid) throw new Error("A valid OGID position is required.");
    const cubeValue = context.cubeValue ?? 1;
    const matchLength = context.matchLength ?? 0;
    const myScore = context.myScore ?? 0;
    const oppScore = context.oppScore ?? 0;
    if (!Number.isInteger(cubeValue) || cubeValue < 1 || cubeValue > 64 ||
        (cubeValue & (cubeValue - 1)) !== 0 ||
        ![matchLength, myScore, oppScore].every(Number.isInteger) ||
        matchLength < 0 || myScore < 0 || oppScore < 0) {
      throw new Error("Cube context contains invalid values.");
    }
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ success: boolean; available?: boolean; freeCube?: boolean; error?: string }>(
        "canDouble", { ...context, cubeValue, matchLength, myScore, oppScore }
      );
      if (!result.success || typeof result.available !== "boolean" || typeof result.freeCube !== "boolean") {
        throw new Error(result.error || "HedgeHog could not determine cube availability.");
      }
      return { available: result.available, freeCube: result.freeCube };
    });
  }

  /** Roll luck in the same convention used by HedgeHog's analysis engine. */
  async getRollLuck(ogid: string, d1: number, d2: number, modelId: HedgeHogModelId = "fox"): Promise<number | null> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    if (![d1, d2].every((die) => Number.isInteger(die) && die >= 1 && die <= 6)) {
      throw new Error("Dice values must be integers from 1 to 6.");
    }
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ luck: number | null }>("getRollLuck", { ogid, d1, d2 });
      return typeof result.luck === "number" && Number.isFinite(result.luck) ? result.luck : null;
    });
  }

  /** Snapshot the effective engine settings used for a match length. */
  async getEngineSettings(matchLength: number, modelId: HedgeHogModelId = "fox"): Promise<HedgeHogEngineSettings> {
    if (!Number.isInteger(matchLength) || matchLength < 0) throw new Error("Match length must be a non-negative integer.");
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; settings?: HedgeHogEngineSettings; error?: string }>(
        "getEngineSettings", { matchLength }
      );
      if (!result.success || !result.settings || typeof result.settings !== "object") {
        throw new Error(result.error || "HedgeHog could not report engine settings.");
      }
      return result.settings;
    });
  }

  /** Read the loaded network's Janowski cube calibration, when available. */
  async getCubeEfficiency(modelId: HedgeHogModelId = "fox"): Promise<HedgeHogCubeEfficiency> {
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; hasTable?: boolean; default?: number; classes?: Record<string, number>; error?: string }>(
        "getCubeEfficiency"
      );
      if (!result.success || typeof result.hasTable !== "boolean" ||
          typeof result.default !== "number" || !Number.isFinite(result.default) ||
          !result.classes || typeof result.classes !== "object") {
        throw new Error(result.error || "HedgeHog could not report cube calibration.");
      }
      return { hasTable: result.hasTable, default: result.default, classes: result.classes };
    });
  }

  /** Load the optional exact cubeless race bearoff table into the shared worker. */
  async loadRaceTable(data: ArrayBuffer): Promise<Record<string, unknown>> {
    if (!(data instanceof ArrayBuffer) || data.byteLength === 0) throw new Error("A non-empty race table buffer is required.");
    return this.enqueueWorkerTask(async () => {
      const transferable = data.slice(0);
      const result = await this.request<{ success: boolean; stats?: Record<string, unknown>; error?: string }>(
        "loadRaceTable", { data: transferable }, [transferable]
      );
      if (!result.success || !result.stats) throw new Error(result.error || "HedgeHog could not load the race table.");
      return result.stats;
    });
  }

  async hasRaceTable(): Promise<boolean> {
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ loaded: boolean }>("hasRaceTable");
      return result.loaded === true;
    });
  }

  /** Load the optional exact cubeful race table; its solver window must match the WASM build. */
  async loadCubeRaceTable(data: ArrayBuffer): Promise<Record<string, unknown>> {
    if (!(data instanceof ArrayBuffer) || data.byteLength === 0) throw new Error("A non-empty cube race table buffer is required.");
    return this.enqueueWorkerTask(async () => {
      const transferable = data.slice(0);
      const result = await this.request<{ success: boolean; stats?: Record<string, unknown>; error?: string }>(
        "loadCubeRaceTable", { data: transferable }, [transferable]
      );
      if (!result.success || !result.stats) throw new Error(result.error || "HedgeHog could not load the cube race table.");
      return result.stats;
    });
  }

  async hasCubeRaceTable(): Promise<boolean> {
    return this.enqueueWorkerTask(async () => {
      const result = await this.request<{ loaded: boolean }>("hasCubeRaceTable");
      return result.loaded === true;
    });
  }

  async setCubePly(ply: number, modelId: HedgeHogModelId = "fox"): Promise<number> {
    if (!Number.isInteger(ply) || ply < 0 || ply > 2) throw new Error("Cube ply must be 0, 1, or 2.");
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; cubePly?: number; error?: string }>("setCubePly", { ply });
      if (!result.success || !Number.isInteger(result.cubePly)) throw new Error(result.error || "HedgeHog could not set cube ply.");
      return result.cubePly!;
    });
  }

  async getCubefulOrder(modelId: HedgeHogModelId = "fox"): Promise<number> {
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; cubefulOrder?: number; error?: string }>("getCubefulOrder");
      if (!result.success || !Number.isInteger(result.cubefulOrder)) throw new Error(result.error || "HedgeHog could not report cubeful order.");
      return result.cubefulOrder!;
    });
  }

  async setCubefulFused(on: boolean, modelId: HedgeHogModelId = "fox"): Promise<boolean> {
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; cubefulFused?: boolean; error?: string }>("setCubefulFused", { on });
      if (!result.success || ![true, false, 0, 1].includes(result.cubefulFused as boolean | number)) throw new Error(result.error || "HedgeHog could not set fused cubeful evaluation.");
      return Boolean(result.cubefulFused);
    });
  }

  async setJacoby(jacoby: boolean, modelId: HedgeHogModelId = "fox"): Promise<boolean> {
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; jacoby?: boolean; error?: string }>("setJacoby", { jacoby });
      if (!result.success || ![true, false, 0, 1].includes(result.jacoby as boolean | number)) throw new Error(result.error || "HedgeHog could not set the Jacoby rule.");
      return Boolean(result.jacoby);
    });
  }

  async setCubeLimit(limit: number, modelId: HedgeHogModelId = "fox"): Promise<number> {
    if (!Number.isInteger(limit) || limit < 1 || limit > 64 || (limit & (limit - 1)) !== 0) {
      throw new Error("Cube limit must be a power of two between 1 and 64.");
    }
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; limit?: number; error?: string }>("setCubeLimit", { limit });
      if (!result.success || !Number.isInteger(result.limit)) throw new Error(result.error || "HedgeHog could not set the cube limit.");
      return result.limit!;
    });
  }

  async marketLoserPair(
    ogid: string, d1: number, d2: number, c: number, d: number,
    modelId: HedgeHogModelId = "fox"
  ): Promise<Record<string, unknown>> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    if (![d1, d2, c, d].every((v) => Number.isInteger(v) && v >= 1 && v <= 6)) {
      throw new Error("All market-loser dice must be integers from 1 to 6.");
    }
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; unavailable?: string; error?: string; [key: string]: unknown }>(
        "marketLoserPair", { ogid, d1, d2, c, d }
      );
      if (!result.success) throw new Error(result.error || result.unavailable || "HedgeHog market-loser pair analysis is unavailable.");
      const { success: _success, ...value } = result;
      return value;
    });
  }

  async marketLoserPlays(
    ogid: string, d1: number, d2: number, modelId: HedgeHogModelId = "fox"
  ): Promise<Record<string, unknown>> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    if (![d1, d2].every((v) => Number.isInteger(v) && v >= 1 && v <= 6)) {
      throw new Error("Dice values must be integers from 1 to 6.");
    }
    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; unavailable?: string; error?: string; [key: string]: unknown }>(
        "marketLoserPlays", { ogid, d1, d2 }
      );
      if (!result.success) throw new Error(result.error || result.unavailable || "HedgeHog market-loser play analysis is unavailable.");
      const { success: _success, ...value } = result;
      return value;
    });
  }

  async getCubeDecision(
    ogid: string,
    cubeValue: number,
    cubeOwner: HedgeHogCubeOwner,
    matchLength: number,
    myScore: number,
    oppScore: number,
    depth = 2,
    isCrawford = false,
    modelId: HedgeHogModelId = "fox",
    priority: EngineTaskPriority = "normal"
  ): Promise<HedgeHogCubeDecision> {
    if (!ogid) throw new Error("A valid OGID position is required.");
    if (!Number.isInteger(cubeValue) || cubeValue < 1 || cubeValue > 64 || (cubeValue & (cubeValue - 1)) !== 0) {
      throw new Error("Cube value must be a power of two between 1 and 64.");
    }
    if (!Number.isInteger(matchLength) || matchLength < 0 ||
        !Number.isInteger(myScore) || myScore < 0 ||
        !Number.isInteger(oppScore) || oppScore < 0) {
      throw new Error("Match length and scores must be non-negative integers.");
    }
    if (!Number.isInteger(depth) || depth < 0 || depth > 2) {
      throw new Error("HedgeHog community cube depth must be 0, 1, or 2.");
    }

    return this.enqueueModelTask(modelId, async () => {
      const result = await this.request<{ success: boolean; error?: string } & Partial<HedgeHogCubeDecision>>(
        "getCubeDecision",
        { ogid, cubeValue, cubeOwner, matchLength, myScore, oppScore, depth, isCrawford }
      );
      if (!result.success) throw new Error(result.error || "HedgeHog cube analysis failed.");
      if (typeof result.action !== "string" ||
          typeof result.shouldDouble !== "boolean" ||
          typeof result.shouldTake !== "boolean" ||
          typeof result.cubeDisabled !== "boolean") {
        throw new Error("HedgeHog returned an incomplete cube decision.");
      }
      return result as HedgeHogCubeDecision;
    }, priority);
  }

  /** Cancel current and queued work so a live turn can take exclusive engine time. */
  interrupt(): void {
    this.dispose();
  }

  dispose() {
    // Invalidate queued and in-flight work before tearing down the worker.
    // New calls after dispose() capture the new generation and may restart it.
    this.lifecycleGeneration += 1;
    this.startupCancel?.();
    this.startupCancel = null;
    this.failAll(new Error("HedgeHog client disposed."));
    this.worker?.terminate();
    this.worker = null;
    this.readyPromise = null;
    this.loadedModel = null;
  }
}

const defaultShardedSearchPolicy = (): boolean =>
  typeof navigator !== "undefined" &&
  Number.isFinite(navigator.hardwareConcurrency) &&
  navigator.hardwareConcurrency >= 4;

/**
 * Uses HedgeHog's published getMovesShard API only for high-priority live AI.
 * Optional Tutor/analysis work stays on the regular single-worker client.
 */
export class HedgeHogShardedClient extends HedgeHogClient {
  private readonly shardWorker = new HedgeHogClient();
  private shardingDisabled = false;

  constructor(private readonly shouldUseShards: () => boolean = defaultShardedSearchPolicy) {
    super();
  }

  async preloadModel(modelId: HedgeHogModelId = "fox"): Promise<void> {
    if (!this.shouldUseShards() || this.shardingDisabled) {
      await super.loadModel(modelId);
      return;
    }
    // The primary worker is the correctness path; sharding is only an
    // optimization. Load the primary first so a secondary-worker startup or
    // model failure can never leave live Play without a ready fallback.
    await super.loadModel(modelId);
    try {
      await this.shardWorker.loadModel(modelId);
    } catch {
      this.disableSharding();
    }
  }

  override async getMoves(
    ogid: string,
    d1: number,
    d2: number,
    ply = 2,
    playedBoard?: string,
    modelId: HedgeHogModelId = "fox",
    priority: EngineTaskPriority = "normal"
  ): Promise<HedgeHogMove[]> {
    if (priority !== "high" || playedBoard || this.shardingDisabled || !this.shouldUseShards()) {
      return super.getMoves(ogid, d1, d2, ply, playedBoard, modelId, priority);
    }

    try {
      const [firstShard, secondShard] = await Promise.all([
        super.getMovesShard(ogid, d1, d2, ply, 0, 2, modelId, priority),
        this.shardWorker.getMovesShard(ogid, d1, d2, ply, 1, 2, modelId, priority),
      ]);
      const moves = [...firstShard, ...secondShard];
      const indexes = new Set<number>();
      const hasInvalidIndexes = moves.some((move) => {
        if (!Number.isInteger(move.shard_index) || indexes.has(move.shard_index!)) return true;
        indexes.add(move.shard_index!);
        return false;
      });
      const orderedMoves = moves.sort((a, b) => a.shard_index! - b.shard_index!);
      const hasMissingIndexes = orderedMoves.some((move, index) => move.shard_index !== index);
      if (moves.length === 0 || hasInvalidIndexes || hasMissingIndexes) {
        this.disableSharding();
        return super.getMoves(ogid, d1, d2, ply, playedBoard, modelId, priority);
      }
      return orderedMoves;
    } catch {
      // A shard is disposable acceleration, never a gameplay dependency.
      // Worker startup, model loading, transport, and unsupported-API errors
      // all fall back to the already-ready single-worker search. If that
      // primary search is itself broken, its own error still reaches the UI.
      this.disableSharding();
      return super.getMoves(ogid, d1, d2, ply, playedBoard, modelId, priority);
    }
  }

  override interrupt(): void {
    this.shardWorker.interrupt();
    super.dispose();
  }

  override dispose(): void {
    this.shardWorker.dispose();
    super.dispose();
  }

  private disableSharding(): void {
    this.shardingDisabled = true;
    this.shardWorker.dispose();
  }
}

export const hedgeHog = new HedgeHogClient();
export const hedgeHogSharded = new HedgeHogShardedClient();
