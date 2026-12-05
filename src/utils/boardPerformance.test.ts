import { describe, expect, it } from "vitest";
import { CheckerStep } from "../types/game";
import { getRemainingBestMoveSteps } from "./boardPerformance";

const step = (from: number, to: number, hit = false): CheckerStep => ({ from, to, hit });

describe("getRemainingBestMoveSteps", () => {
  it("keeps the unplayed recommendation when the user chooses the other die first", () => {
    const best = [step(13, 10), step(8, 5)];

    expect(getRemainingBestMoveSteps(best, [step(8, 5)])).toEqual([step(13, 10)]);
  });

  it("supports consuming a dependent route step before another recommended step", () => {
    const best = [step(8, 5), step(5, 3)];

    expect(getRemainingBestMoveSteps(best, [step(5, 3)])).toEqual([step(8, 5)]);
  });

  it("removes each matching step once and returns an empty list when all are played", () => {
    const best = [step(13, 10), step(8, 5)];

    expect(getRemainingBestMoveSteps(best, [step(8, 5), step(13, 10)])).toEqual([]);
  });

  it("hides the remaining arrows when the played move leaves the recommended line", () => {
    expect(getRemainingBestMoveSteps([step(13, 10), step(8, 5)], [step(13, 9)])).toBeNull();
  });

  it("requires the same hit outcome so arrows are not retained for a different position", () => {
    expect(getRemainingBestMoveSteps([step(8, 5, true)], [step(8, 5, false)])).toBeNull();
  });

  it("handles repeated identical recommendations one at a time", () => {
    const repeated = [step(13, 10), step(13, 10)];

    expect(getRemainingBestMoveSteps(repeated, [step(13, 10)])).toEqual([step(13, 10)]);
  });

  it("returns null when no recommendation is available", () => {
    expect(getRemainingBestMoveSteps(null, [])).toBeNull();
    expect(getRemainingBestMoveSteps([], [])).toBeNull();
  });
});
