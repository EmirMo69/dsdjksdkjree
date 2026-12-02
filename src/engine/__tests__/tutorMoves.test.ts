import { describe, expect, it } from "vitest";
import { topTutorCandidates } from "../tutorMoves";

describe("topTutorCandidates", () => {
  it("uses HedgeHog equity, cubeless tie-break, and checkers-off ordering before taking five", () => {
    const candidates = [
      { id: "raw-first", equity_nply: 0.1, cubeless_equity: 0.3, checkers_off: 2 },
      { id: "primary-best", equity_nply: 0.5, cubeless_equity: 0.2, checkers_off: 1 },
      { id: "tie-break-best", equity_nply: 0.5, cubeless_equity: 0.4, checkers_off: 0 },
      { id: "last-tie-break", equity_nply: 0.5, cubeless_equity: 0.4, checkers_off: 3 },
      { id: "lowest", equity_nply: -0.2, cubeless_equity: -0.1, checkers_off: 4 },
      { id: "middle", equity_nply: 0.2, cubeless_equity: 0.1, checkers_off: 0 },
    ];
    const originalOrder = candidates.map((candidate) => candidate.id);

    expect(topTutorCandidates(candidates).map((candidate) => candidate.id)).toEqual([
      "last-tie-break",
      "tie-break-best",
      "primary-best",
      "middle",
      "raw-first",
    ]);
    expect(candidates.map((candidate) => candidate.id)).toEqual(originalOrder);
  });

  it("keeps all candidates when fewer than five are available", () => {
    const candidates = [
      { id: "lower", equity_nply: 0.1 },
      { id: "higher", equity_nply: 0.2 },
      { id: "middle", equity_nply: 0.15 },
    ];
    expect(topTutorCandidates(candidates, 5).map((candidate) => candidate.id)).toEqual([
      "higher",
      "middle",
      "lower",
    ]);
  });

  it("returns an empty list for a zero or negative limit", () => {
    const candidates = [{ equity_nply: 0.1 }];
    expect(topTutorCandidates(candidates, 0)).toEqual([]);
    expect(topTutorCandidates(candidates, -2)).toEqual([]);
  });
});
