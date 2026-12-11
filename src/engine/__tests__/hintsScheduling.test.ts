import { describe, expect, it } from "vitest";
import { getDeferredHintsOutcome, isCompleteLegalMove, shouldCancelHintsForUserMove, shouldDeferHintsUntilAiIdle } from "../hintsScheduling";

describe("Hints and AI scheduling", () => {
  it("waits while any computer search or animation task is still active", () => {
    expect(shouldDeferHintsUntilAiIdle(true, true)).toBe(true);
    expect(shouldDeferHintsUntilAiIdle(false, true)).toBe(true);
    expect(shouldDeferHintsUntilAiIdle(true, false)).toBe(true);
  });

  it("starts immediately when the engine worker is idle", () => {
    expect(shouldDeferHintsUntilAiIdle(false, false)).toBe(false);
  });

  it("preempts only an active Hints grade when a real checker step begins", () => {
    expect(shouldCancelHintsForUserMove("hints", true, 1)).toBe(true);
    expect(shouldCancelHintsForUserMove("hints", true, 0)).toBe(false);
    expect(shouldCancelHintsForUserMove("tutor", true, 1)).toBe(false);
    expect(shouldCancelHintsForUserMove("hands_off", true, 1)).toBe(false);
    expect(shouldCancelHintsForUserMove("hints", false, 1)).toBe(false);
    expect(shouldCancelHintsForUserMove("hints", false, 1, true)).toBe(true);
    expect(shouldCancelHintsForUserMove("hints", false, 0, true)).toBe(false);
    expect(shouldCancelHintsForUserMove("tutor", false, 1, true)).toBe(false);
  });
});


describe("completed pending move detection", () => {
  const legal = [
    { steps: [{ from: 13, to: 7, hit: false }, { from: 8, to: 7, hit: true }] },
    { steps: [{ from: 24, to: 23, hit: false }] },
  ];

  it("recognizes only an exact complete legal checker sequence", () => {
    expect(isCompleteLegalMove(legal[0].steps, legal)).toBe(true);
    expect(isCompleteLegalMove(legal[1].steps, legal)).toBe(true);
    expect(isCompleteLegalMove([{ from: 13, to: 7, hit: false }], legal)).toBe(false);
    expect(isCompleteLegalMove([{ from: 13, to: 7, hit: true }, { from: 8, to: 7, hit: true }], legal)).toBe(false);
    expect(isCompleteLegalMove([], legal)).toBe(false);
  });
});


describe("deferred Hints result handling", () => {
  it("discards results after the mode or source position changes", () => {
    expect(getDeferredHintsOutcome("tutor", true, "Mistake")).toBe("discard");
    expect(getDeferredHintsOutcome("hints", false, "Blunder")).toBe("discard");
  });

  it.each(["Inaccuracy", "Mistake", "Blunder"] as const)(
    "shows a pre-commit warning for deferred %s results",
    (classification) => {
      expect(getDeferredHintsOutcome("hints", true, classification)).toBe("warn");
    },
  );

  it("reports unavailable when deferred analysis returns no result", () => {
    expect(getDeferredHintsOutcome("hints", true, null)).toBe("unavailable");
    expect(getDeferredHintsOutcome("hints", true, undefined)).toBe("unavailable");
  });

  it.each(["None", "NotClassified"] as const)(
    "requests confirmation after a completed clean or unclassified analysis (%s)",
    (classification) => {
      expect(getDeferredHintsOutcome("hints", true, classification)).toBe("ready_to_confirm");
    },
  );
});