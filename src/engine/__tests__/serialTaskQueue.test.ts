import { describe, expect, it } from "vitest";
import { SerialTaskQueue } from "../serialTaskQueue";

describe("SerialTaskQueue", () => {
  it("runs concurrent tasks one at a time in submission order", async () => {
    const queue = new SerialTaskQueue();
    const events: string[] = [];
    let releaseFirst!: () => void;
    const firstGate = new Promise<void>((resolve) => { releaseFirst = resolve; });

    const first = queue.run(async () => {
      events.push("first:start");
      await firstGate;
      events.push("first:end");
      return 1;
    });
    const second = queue.run(async () => {
      events.push("second");
      return 2;
    });

    await Promise.resolve();
    expect(events).toEqual(["first:start"]);
    releaseFirst();
    await expect(Promise.all([first, second])).resolves.toEqual([1, 2]);
    expect(events).toEqual(["first:start", "first:end", "second"]);
  });


  it("runs high-priority live gameplay before queued analysis without interrupting active work", async () => {
    const queue = new SerialTaskQueue();
    const events: string[] = [];
    let releaseFirst!: () => void;
    const gate = new Promise<void>((resolve) => { releaseFirst = resolve; });

    const active = queue.run(async () => {
      events.push("active:start");
      await gate;
      events.push("active:end");
    });
    const analysis = queue.run(async () => { events.push("analysis"); }, "normal");
    const aiTurn = queue.run(async () => { events.push("ai-turn"); }, "high");

    await Promise.resolve();
    expect(events).toEqual(["active:start"]);
    releaseFirst();
    await Promise.all([active, analysis, aiTurn]);
    expect(events).toEqual(["active:start", "active:end", "ai-turn", "analysis"]);
  });

  it("preserves FIFO order for tasks with equal high priority", async () => {
    const queue = new SerialTaskQueue();
    const events: number[] = [];
    let release!: () => void;
    const gate = new Promise<void>((resolve) => { release = resolve; });
    const active = queue.run(async () => gate);
    const first = queue.run(async () => { events.push(1); }, "high");
    const second = queue.run(async () => { events.push(2); }, "high");
    release();
    await Promise.all([active, first, second]);
    expect(events).toEqual([1, 2]);
  });

  it("continues processing after a task rejects", async () => {
    const queue = new SerialTaskQueue();
    const first = queue.run(async () => { throw new Error("engine failed"); });
    const second = queue.run(async () => "recovered");

    await expect(first).rejects.toThrow("engine failed");
    await expect(second).resolves.toBe("recovered");
  });
});
