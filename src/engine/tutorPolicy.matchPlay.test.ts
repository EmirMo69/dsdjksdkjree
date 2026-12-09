import { describe, expect, it } from "vitest";
import { getTutorAnalysisEngine, isTutorPositionCurrent } from "./tutorPolicy";

describe("Match Play Tutor engine routing", () => {
  it("uses HedgeHog for Match Play even when GNUbg is selected for manual analysis", () => {
    expect(getTutorAnalysisEngine("MatchPlay", "gnubg")).toBe("hedgehog");
    expect(getTutorAnalysisEngine("MatchPlay", "auto")).toBe("hedgehog");
  });

  it("preserves the selected engine outside Match Play", () => {
    expect(getTutorAnalysisEngine("MoneyGame", "gnubg")).toBe("gnubg");
    expect(getTutorAnalysisEngine("FreePlay", "hedgehog")).toBe("hedgehog");
  });
});

describe("Tutor position freshness", () => {
  const position = {
    mode: "MatchPlay",
    turn: "White",
    dice: { d1: 6, d2: 5 },
    board: { points: [1, 0, -1], bar: [0, 0], off: [0, 0] },
  };

  it("accepts only the same OGID and exact source snapshot", () => {
    expect(isTutorPositionCurrent("position-a", position, "position-a", position)).toBe(true);
    expect(isTutorPositionCurrent("position-b", position, "position-a", position)).toBe(false);
    expect(isTutorPositionCurrent("position-a", { ...position, turn: "Black" }, "position-a", position)).toBe(false);
    expect(isTutorPositionCurrent(null, position, "position-a", position)).toBe(false);
  });
});
