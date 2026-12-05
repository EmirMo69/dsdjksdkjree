import { describe, expect, it } from "vitest";
import type { MatchSnapshot } from "../../types/game";
import { getAnalysisPositionKey, isAnalysisPositionCurrent } from "../analysisFreshness";

function snapshot(overrides: Partial<MatchSnapshot> = {}): MatchSnapshot {
  return {
    xgid: "XGID=position-a",
    ogid: "OGID=position-a",
    state: {
      id: "match-1",
      mode: "MoneyGame",
      target_score: 0,
      score: [0, 0],
      is_crawford: false,
      crawford_used: false,
      jacoby: false,
      beaver: true,
      turn: "White",
      phase: "NeedMove",
      dice: { d1: 3, d2: 1 },
      board: { points: Array(24).fill(0), bar: [0, 0], off: [0, 0] },
      cube: { value: 1, owner: null, offered_by: null },
      game_number: 1,
      turn_index: 1,
      move_history: [],
      last_game_winner: null,
      resignation_offer: null,
    },
    pip_white: 167,
    pip_black: 167,
    can_double: true,
    legal_moves: [],
    ...overrides,
  };
}

describe("analysis position freshness", () => {
  it("accepts a result only for the exact position it analyzed", () => {
    const current = snapshot();
    const key = getAnalysisPositionKey(current);

    expect(isAnalysisPositionCurrent(key, current)).toBe(true);
    expect(isAnalysisPositionCurrent(key, snapshot({ xgid: "XGID=position-b" }))).toBe(false);
    expect(isAnalysisPositionCurrent(key, snapshot({ ogid: "OGID=position-b" }))).toBe(false);
  });

  it("invalidates results when the side to move, phase, or dice change", () => {
    const current = snapshot();
    const key = getAnalysisPositionKey(current);

    expect(isAnalysisPositionCurrent(key, snapshot({
      state: { ...current.state, turn: "Black" },
    }))).toBe(false);
    expect(isAnalysisPositionCurrent(key, snapshot({
      state: { ...current.state, phase: "NeedRollOrDouble" },
    }))).toBe(false);
    expect(isAnalysisPositionCurrent(key, snapshot({
      state: { ...current.state, dice: { d1: 6, d2: 2 } },
    }))).toBe(false);
  });

  it("rejects missing keys and missing snapshots", () => {
    expect(isAnalysisPositionCurrent(null, snapshot())).toBe(false);
    expect(isAnalysisPositionCurrent("some-key", null)).toBe(false);
  });
});
