import type { MatchSnapshot } from "../../types/game";
import { describe, expect, it } from "vitest";
import { getAnalysisPositionKey, isAnalysisPositionCurrent } from "../analysisFreshness";

function makeSnapshot(overrides: Partial<MatchSnapshot> = {}): MatchSnapshot {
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
      beaver: false,
      turn: "White",
      phase: "NeedMove",
      dice: { d1: 3, d2: 1 },
      board: { points: Array(24).fill(0), bar: [0, 0], off: [0, 0] },
      cube: { value: 1, owner: null, offered_by: null },
      game_number: 1,
      turn_index: 1,
      move_history: [],
      last_game_winner: null,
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
    const current = makeSnapshot();
    const key = getAnalysisPositionKey(current);
    expect(isAnalysisPositionCurrent(key, current)).toBe(true);
    expect(isAnalysisPositionCurrent(key, makeSnapshot({ xgid: "XGID=position-b" }))).toBe(false);
    expect(isAnalysisPositionCurrent(key, makeSnapshot({ ogid: "OGID=position-b" }))).toBe(false);
  });

  it("invalidates results when turn, phase, or dice change", () => {
    const current = makeSnapshot();
    const key = getAnalysisPositionKey(current);
    expect(isAnalysisPositionCurrent(key, makeSnapshot({ state: { ...current.state, turn: "Black" } }))).toBe(false);
    expect(isAnalysisPositionCurrent(key, makeSnapshot({ state: { ...current.state, phase: "NeedRollOrDouble" } }))).toBe(false);
    expect(isAnalysisPositionCurrent(key, makeSnapshot({ state: { ...current.state, dice: { d1: 6, d2: 2 } } }))).toBe(false);
  });

  it("rejects missing keys and missing snapshots", () => {
    expect(isAnalysisPositionCurrent(null, makeSnapshot())).toBe(false);
    expect(isAnalysisPositionCurrent("some-key", null)).toBe(false);
  });
});

describe("analysis pending-step freshness", () => {
  const prefix = [{ from: 24, to: 19, hit: false }];

  it("binds a result to the exact pending checker prefix", () => {
    const snapshot = makeSnapshot();
    const key = getAnalysisPositionKey(snapshot, prefix);
    expect(isAnalysisPositionCurrent(key, snapshot, prefix)).toBe(true);
    expect(isAnalysisPositionCurrent(key, snapshot, [])).toBe(false);
    expect(isAnalysisPositionCurrent(key, snapshot, [{ from: 24, to: 19, hit: true }])).toBe(false);
  });
});
