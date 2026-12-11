import type { MatchSnapshot } from "../../types/game";
import { describe, expect, it } from "vitest";
import { getAnalysisPositionKey, isAnalysisPositionCurrent } from "../analysisFreshness";
import { getCubeDecisionPositionKey, isCubeDecisionActionRecorded } from "../cubeAdvice";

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
    const current = makeSnapshot();
    const key = getAnalysisPositionKey(current);
    expect(isAnalysisPositionCurrent(key, current)).toBe(true);
    expect(isAnalysisPositionCurrent(key, makeSnapshot({ xgid: "XGID=position-b" }))).toBe(false);
    expect(isAnalysisPositionCurrent(key, makeSnapshot({ ogid: "OGID=position-b" }))).toBe(false);
    expect(getCubeDecisionPositionKey(current.state)).not.toBe(
      getCubeDecisionPositionKey({ ...current.state, crawford_used: true }),
    );
    expect(getCubeDecisionPositionKey(current.state)).not.toBe(
      getCubeDecisionPositionKey({ ...current.state, cube: { ...current.state.cube, offered_by: "White" } }),
    );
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


describe("cube decision advice freshness", () => {
  function pendingDoubleState(): MatchSnapshot["state"] {
    const base = makeSnapshot().state;
    return {
      ...base,
      turn: "Black",
      turn_index: 2,
      phase: "CubeOffered" as const,
      // A pending Double records the offer but does not change the cube value
      // or owner until the responder chooses Take.
      cube: { value: 1, owner: null, offered_by: "White" as const },
      move_history: [{
        game_number: 1,
        turn_index: 2,
        player: "White" as const,
        action_type: "double_offer" as const,
        dice: null,
        steps: [],
        board_before: base.board,
        cube_context_before: {
          mode: base.mode,
          target_score: base.target_score,
          score: [...base.score] as [number, number],
          is_crawford: base.is_crawford,
          jacoby: base.jacoby,
          beaver: base.beaver,
          cube: { value: 1, owner: null, offered_by: null },
        },
        board_after: base.board,
      }],
    };
  }

  const advice = {
    decision_match_id: "match-1",
    decision_game_number: 1,
    decision_turn_index: 1,
    decision_player: "White" as const,
    position_key: "position-key",
  };

  it("keeps advice only while its exact cube action is the latest history entry", () => {
    const current = pendingDoubleState();
    expect(isCubeDecisionActionRecorded(current, advice)).toBe(true);
    const replaced = {
      ...current,
      move_history: [{
        ...current.move_history[0],
        action_type: "resignation_declined" as const,
      }],
    };
    expect(isCubeDecisionActionRecorded(replaced, advice)).toBe(false);
  });
});
