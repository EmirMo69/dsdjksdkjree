/** Serializes access to a stateful engine while allowing live gameplay to jump queued analysis. */
export type EngineTaskPriority = "normal" | "high";

interface QueuedTask {
  priority: EngineTaskPriority;
  run: () => Promise<unknown>;
  resolve: (value: unknown) => void;
  reject: (reason: unknown) => void;
}

export class SerialTaskQueue {
  private pending: QueuedTask[] = [];
  private running = false;

  run<T>(task: () => Promise<T>, priority: EngineTaskPriority = "normal"): Promise<T> {
    return new Promise<T>((resolve, reject) => {
      const queued: QueuedTask = {
        priority,
        run: async () => task(),
        resolve: (value) => resolve(value as T),
        reject,
      };
      if (priority === "high") {
        // Insert before queued analysis, preserving FIFO among equally urgent tasks.
        const firstNormal = this.pending.findIndex((item) => item.priority === "normal");
        this.pending.splice(firstNormal < 0 ? this.pending.length : firstNormal, 0, queued);
      } else {
        this.pending.push(queued);
      }
      void this.drain();
    });
  }

  private async drain(): Promise<void> {
    if (this.running) return;
    this.running = true;
    try {
      while (this.pending.length > 0) {
        const task = this.pending.shift()!;
        try {
          task.resolve(await task.run());
        } catch (error) {
          task.reject(error);
        }
      }
    } finally {
      this.running = false;
      if (this.pending.length > 0) void this.drain();
    }
  }
}
