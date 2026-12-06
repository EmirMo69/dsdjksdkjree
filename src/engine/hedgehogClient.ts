export interface HedgeHogStatus {
  ready: boolean;
  reason?: string;
}

class HedgeHogClient {
  private worker: Worker | null = null;
  private reqId = 1;
  private pending = new Map<number, (data: unknown) => void>();

  private getWorker(): Worker | null {
    if (typeof Worker === "undefined") return null;
    if (!this.worker) {
      this.worker = new Worker(new URL("./hedgehogWorker.ts", import.meta.url), {
        type: "module",
      });
      this.worker.onmessage = (ev: MessageEvent<{ id: number }>) => {
        const cb = this.pending.get(ev.data.id);
        if (cb) {
          this.pending.delete(ev.data.id);
          cb(ev.data);
        }
      };
    }
    return this.worker;
  }

  private callWorker<T>(payload: Record<string, unknown>): Promise<T> {
    const worker = this.getWorker();
    if (!worker) {
      return Promise.resolve({ ready: false, ok: false, reason: "Web Workers unsupported." } as T);
    }
    const id = this.reqId++;
    return new Promise((resolve) => {
      this.pending.set(id, (data) => resolve(data as T));
      worker.postMessage({ id, ...payload });
    });
  }

  async getStatus(): Promise<HedgeHogStatus> {
    return this.callWorker<HedgeHogStatus>({ type: "status" });
  }

  async evaluateOgid(ogid: string): Promise<{ ok: boolean; result?: unknown; error?: string }> {
    return this.callWorker({ type: "evaluate", ogid });
  }

  async getBestMoveOgid(ogid: string): Promise<{ ok: boolean; result?: unknown; error?: string }> {
    return this.callWorker({ type: "bestMove", ogid });
  }
}

export const hedgeHogClient = new HedgeHogClient();
