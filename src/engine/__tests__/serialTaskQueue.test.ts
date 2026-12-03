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

  it("continues processing after a task rejects", async () => {
    const queue = new SerialTaskQueue();
    const first = queue.run(async () => { throw new Error("engine failed"); });
    const second = queue.run(async () => "recovered");

    await expect(first).rejects.toThrow("engine failed");
    await expect(second).resolves.toBe("recovered");
  });
});
