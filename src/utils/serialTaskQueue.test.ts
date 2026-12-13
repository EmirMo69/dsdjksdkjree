import { describe, expect, it } from "vitest";
import { createSerialTaskQueue } from "./serialTaskQueue";

describe("createSerialTaskQueue", () => {
  it("runs queued tasks in submission order even when the first is still pending", async () => {
    const queue = createSerialTaskQueue();
    const calls: string[] = [];
    let releaseFirst!: () => void;
    const firstGate = new Promise<void>((resolve) => { releaseFirst = resolve; });

    const first = queue(async () => {
      calls.push("first:start");
      await firstGate;
      calls.push("first:end");
    });
    const second = queue(async () => {
      calls.push("second");
    });

    await Promise.resolve();
    expect(calls).toEqual(["first:start"]);
    releaseFirst();
    await Promise.all([first, second]);

    expect(calls).toEqual(["first:start", "first:end", "second"]);
  });

  it("continues processing after a failed task", async () => {
    const queue = createSerialTaskQueue();
    const calls: string[] = [];

    await expect(queue(async () => {
      calls.push("failed");
      throw new Error("write failed");
    })).rejects.toThrow("write failed");

    await queue(async () => { calls.push("next"); });
    expect(calls).toEqual(["failed", "next"]);
  });
});
