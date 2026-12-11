import { describe, expect, it } from "vitest";
import { shouldQueuePostMoveTutorAnalysis } from "./tutorScheduling";

describe("shouldQueuePostMoveTutorAnalysis", () => {
  it("queues immediately after a human move when the computer owns the next turn", () => {
    expect(shouldQueuePostMoveTutorAnalysis(true, false, false)).toBe(true);
  });

  it("queues while either AI worker signal is active", () => {
    expect(shouldQueuePostMoveTutorAnalysis(false, true, false)).toBe(true);
    expect(shouldQueuePostMoveTutorAnalysis(false, false, true)).toBe(true);
  });

  it("runs Tutor analysis immediately when the next turn is human and the AI is idle", () => {
    expect(shouldQueuePostMoveTutorAnalysis(false, false, false)).toBe(false);
  });
});
