import { describe, expect, it } from "vitest";
import { CheckerStep } from "../types/game";
import { getCheckerRadius, getRemainingBestMoveSteps, getVisibleBestMoveArrowSteps } from "./boardPerformance";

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

  it("keeps the recommended route when reversing two moves changes which step records the hit", () => {
    const best = [step(8, 5, true), step(6, 5, false)];

    expect(getRemainingBestMoveSteps(best, [step(6, 5, true)])).toEqual([
      step(8, 5, true),
    ]);
  });

  it("handles repeated identical recommendations one at a time", () => {
    const repeated = [step(13, 10), step(13, 10)];

    expect(getRemainingBestMoveSteps(repeated, [step(13, 10)])).toEqual([step(13, 10)]);
  });

  it("shows the complete best route for a Tutor warning after an off-line staged move", () => {
    // Played: 8/3 6/5. Best: 13/8 8/7*.
    const best = [step(13, 8), step(8, 7, true)];
    const played = [step(8, 3), step(6, 5)];

    expect(getRemainingBestMoveSteps(best, played)).toBeNull();
    expect(getVisibleBestMoveArrowSteps(best, played, true, true)).toEqual(best);
  });

  it("keeps ordinary in-progress hints hidden when the staged move leaves the best route", () => {
    const best = [step(13, 8), step(8, 7, true)];
    const played = [step(8, 3), step(6, 5)];

    expect(getVisibleBestMoveArrowSteps(best, played, true, false)).toEqual([]);
  });

  it("shows only the unplayed arrows while the staged move remains on the recommended line", () => {
    const best = [step(13, 8), step(8, 7, true)];

    expect(getVisibleBestMoveArrowSteps(best, [step(13, 8)], true)).toEqual([step(8, 7, true)]);
  });

  it("returns null when no recommendation is available", () => {
    expect(getRemainingBestMoveSteps(null, [])).toBeNull();
    expect(getRemainingBestMoveSteps([], [])).toBeNull();
  });
});


describe("getCheckerRadius", () => {
  it("uses exactly half the rendered checker width at each responsive size", () => {
    const renderedCheckerWidths = [44, 38, 32];

    for (const width of renderedCheckerWidths) {
      expect(getCheckerRadius(width)).toBe(width / 2);
    }
  });

  it("uses the board's default checker radius when no checker can be measured", () => {
    expect(getCheckerRadius(null)).toBe(22);
    expect(getCheckerRadius(undefined)).toBe(22);
    expect(getCheckerRadius(0)).toBe(22);
  });
});
