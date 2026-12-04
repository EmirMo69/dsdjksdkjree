import { describe, expect, it } from "vitest";
import { shouldDeferHintsUntilAiIdle } from "../hintsScheduling";

describe("Hints and AI scheduling", () => {
  it("waits while any computer search or animation task is still active", () => {
    expect(shouldDeferHintsUntilAiIdle(true, true)).toBe(true);
    expect(shouldDeferHintsUntilAiIdle(false, true)).toBe(true);
    expect(shouldDeferHintsUntilAiIdle(true, false)).toBe(true);
  });

  it("starts immediately when the engine worker is idle", () => {
    expect(shouldDeferHintsUntilAiIdle(false, false)).toBe(false);
  });
});
