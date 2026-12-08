import { describe, expect, it } from "vitest";
import type { CheckerStep, RankedMoveEval } from "../../types/game";
import { filterHintMovesByRemainingSteps } from "../pendingMoveAnalysis";

const probabilities = { p0_win: 0.5, p1_win_gammon: 0.1, p2_win_bg: 0, p3_lose_gammon: 0.1, p4_lose_bg: 0 };
function move(steps: CheckerStep[], score: number, rank = 1): RankedMoveEval {
  return {
    rank, move_notation: "full turn", steps, probabilities, equity_kind: "Cubeless",
    engine_equity: score, equity_diff: null, cubeless_equity: score, depth_label: "2-ply",
  };
}

describe("remaining checker-move analysis", () => {
  it("shows only the fourth checker step after three moves of a double five", () => {
    const remaining = [{ from: 6, to: 1, hit: false }];
    const result = filterHintMovesByRemainingSteps([move([{ from: 24, to: 19, hit: false }], 0.4)], [remaining]);
    expect(result).toHaveLength(1);
    expect(result[0].steps).toEqual(remaining);
    expect(result[0].move_notation).toBe("6/1");
  });

  it("formats bar entry and bearing off in the remaining notation", () => {
    const result = filterHintMovesByRemainingSteps(
      [move([{ from: 1, to: 0, hit: true }], 0.1)],
      [[{ from: 1, to: 0, hit: true }]],
    );
    expect(result[0].move_notation).toBe("1/off*");
    const bar = filterHintMovesByRemainingSteps(
      [move([{ from: 25, to: 24, hit: false }], 0.1)],
      [[{ from: 25, to: 24, hit: false }]],
    );
    expect(bar[0].move_notation).toBe("bar/24");
  });

  it("drops candidates with no validated continuation", () => {
    const candidate = move([{ from: 24, to: 19, hit: false }], 0.5);
    expect(filterHintMovesByRemainingSteps([candidate, candidate], [null, []])).toEqual([]);
  });

  it("re-ranks the remaining candidates and recalculates relative equity loss", () => {
    const result = filterHintMovesByRemainingSteps([
      move([{ from: 13, to: 8, hit: false }], 0.3, 8),
      move([{ from: 8, to: 3, hit: false }], 0.5, 9),
    ], [
      [{ from: 13, to: 8, hit: false }],
      [{ from: 8, to: 3, hit: false }],
    ]);
    expect(result.map((candidate) => candidate.rank)).toEqual([1, 2]);
    expect(result[0].equity_diff).toBeNull();
    expect(result[1].equity_diff).toBeCloseTo(0.2);
  });
});
