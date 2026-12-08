import { describe, expect, it } from "vitest";
import type { MatchState } from "../../types/game";
import type { HedgeHogCubeDecision } from "../hedgehog";
import {
  buildHedgeHogCubeOfferAdvice,
  formatCubeEquity,
  getCubeDecisionPositionKey,
  isCubeDecisionActionRecorded,
  isCubeOfferAdviceRelevant,
} from "../cubeAdvice";

const state = {
  id: "match-1",
  game_number: 2,
  turn_index: 8,
  mode: "MatchPlay",
  turn: "White",
  target_score: 7,
  score: [3, 2],
  board: { points: Array(24).fill(0), bar: { White: 0, Black: 0 }, off: { White: 0, Black: 0 } },
  cube: { value: 1, owner: null, offered_by: null },
  jacoby: false,
  beaver: false,
  is_crawford: false,
  dice: null,
  phase: "NeedRollOrDouble",
  move_history: [],
} as unknown as MatchState;

const decision: HedgeHogCubeDecision = {
  action: "no_double",
  shouldDouble: false,
  shouldTake: true,
  cubeDisabled: false,
  noDoubleEquity: 0.53,
  doubleTakeEquity: 0.48,
  doublePassEquity: 0.62,
  noDoubleNormEq: 0.02,
  doubleTakeNormEq: 0.04,
  doublePassNormEq: -0.08,
};

describe("cube decision advice", () => {
  it("uses MWC as the primary Match Play display and normalized EMG for grading", () => {
    const advice = buildHedgeHogCubeOfferAdvice(decision, state);
    expect(advice.primary_unit).toBe("MWC");
    expect(advice.grade_unit).toBe("EMG");
    expect(advice.recommended_action).toBe("No double");
    expect(advice.equity_loss_if_double).toBeCloseTo(0.10);
    expect(advice.equity_loss_if_no_double).toBe(0);
    expect(formatCubeEquity(0.53, "MWC")).toBe("53.0٪");
  });

  it("does not grade Match Play cube decisions from MWC when normalized EMG is missing", () => {
    const incomplete = {
      ...decision,
      noDoubleNormEq: undefined,
      doubleTakeNormEq: undefined,
      doublePassNormEq: undefined,
    };
    const advice = buildHedgeHogCubeOfferAdvice(incomplete, state);
    expect(advice.primary_unit).toBe("MWC");
    expect(advice.grade_unit).toBe("EMG");
    expect(advice.no_double_equity).toBe(0.53);
    expect(advice.equity_loss_if_double).toBeNull();
    expect(advice.equity_loss_if_no_double).toBeNull();
  });

  it("uses EMG values for Money Game when normalized match fields are absent", () => {
    const moneyState = { ...state, mode: "MoneyGame" } as MatchState;
    const moneyDecision = {
      ...decision,
      noDoubleNormEq: undefined,
      doubleTakeNormEq: undefined,
      doublePassNormEq: undefined,
      noDoubleEquity: -0.10,
      doubleTakeEquity: 0.05,
      doublePassEquity: 0.03,
      shouldDouble: true,
    };
    const advice = buildHedgeHogCubeOfferAdvice(moneyDecision, moneyState);
    expect(advice.primary_unit).toBe("EMG");
    expect(advice.grade_unit).toBe("EMG");
    expect(advice.recommended_action).toBe("Double");
    expect(advice.equity_loss_if_no_double).toBeCloseTo(0.13);
    expect(advice.equity_loss_if_double).toBe(0);
  });

  it("keeps the advice attached to the same decision after a recorded double offer", () => {
    const key = getCubeDecisionPositionKey(state);
    const meta = {
      decision_match_id: state.id,
      decision_game_number: state.game_number,
      decision_turn_index: state.turn_index,
      decision_player: state.turn,
      position_key: key,
    };
    expect(isCubeOfferAdviceRelevant(state, meta)).toBe(true);
    const afterOffer = {
      ...state,
      turn_index: state.turn_index + 1,
      phase: "CubeOffered",
      move_history: [{
        game_number: state.game_number,
        turn_index: state.turn_index + 1,
        player: "White",
        action_type: "double_offer",
      }],
    } as unknown as MatchState;
    expect(isCubeOfferAdviceRelevant(afterOffer, meta)).toBe(true);
    expect(isCubeDecisionActionRecorded(afterOffer, meta)).toBe(true);
    const afterNoDouble = {
      ...state,
      turn_index: state.turn_index + 1,
      phase: "NeedMove",
      dice: { d1: 6, d2: 1 },
      move_history: [{
        game_number: state.game_number,
        turn_index: state.turn_index + 1,
        player: "White",
        action_type: "no_double",
      }],
    } as unknown as MatchState;
    expect(isCubeOfferAdviceRelevant(afterNoDouble, meta)).toBe(true);
    expect(isCubeDecisionActionRecorded(afterNoDouble, meta)).toBe(true);
    const afterRoll = {
      ...state,
      turn_index: state.turn_index + 1,
      phase: "NeedMove",
      dice: { d1: 6, d2: 1 },
    } as unknown as MatchState;
    expect(isCubeOfferAdviceRelevant(afterRoll, meta)).toBe(false);
    const nextGame = {
      ...afterOffer,
      id: "another-match",
      game_number: state.game_number + 1,
    } as unknown as MatchState;
    expect(isCubeOfferAdviceRelevant(nextGame, meta)).toBe(false);
  });
});
