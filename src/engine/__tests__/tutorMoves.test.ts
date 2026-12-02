import { describe, expect, it } from "vitest";
import { topTutorCandidates } from "../tutorMoves";

describe("topTutorCandidates", () => {
  it("keeps only the five highest-ranked candidates without changing their order", () => {
    const candidates = Array.from({ length: 8 }, (_, rank) => ({ rank, equity: 1 - rank / 10 }));
    expect(topTutorCandidates(candidates)).toEqual(candidates.slice(0, 5));
  });

  it("keeps all candidates when fewer than five are available", () => {
    const candidates = [{ rank: 1 }, { rank: 2 }, { rank: 3 }];
    expect(topTutorCandidates(candidates)).toEqual(candidates);
  });

  it("returns an empty list for a zero or negative limit", () => {
    const candidates = [{ rank: 1 }];
    expect(topTutorCandidates(candidates, 0)).toEqual([]);
    expect(topTutorCandidates(candidates, -2)).toEqual([]);
  });
});
