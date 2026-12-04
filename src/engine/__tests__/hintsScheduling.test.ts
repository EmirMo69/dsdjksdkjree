import { describe, expect, it } from "vitest";
import { shouldDeferHintsUntilAiIdle } from "../hintsScheduling";

describe("Hints and AI scheduling", () => {
  it("waits while the computer owns the engine worker", () => {
    expect(shouldDeferHintsUntilAiIdle(true, true, true)).toBe(true);
    expect(shouldDeferHintsUntilAiIdle(true, false, true)).toBe(true);
    expect(shouldDeferHintsUntilAiIdle(true, true, false)).toBe(true);
  });

  it("does not defer two-player hints or an idle computer turn", () => {
    expect(shouldDeferHintsUntilAiIdle(false, false, false)).toBe(false);
    expect(shouldDeferHintsUntilAiIdle(true, false, false)).toBe(false);
  });
});
