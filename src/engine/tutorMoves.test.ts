import { describe, expect, it } from "vitest";
import type { CheckerStep, MatchState } from "../types/game";
import { makeTutorMoveKey } from "./tutorMoves";

const steps: CheckerStep[] = [{ from: 24, to: 23, hit: false }];

function position(overrides: Partial<MatchState> = {}): MatchState {
  return {
    id: "match-a",
    game_number: 2,
    turn_index: 17,
    mode: "MatchPlay",
    target_score: 7,
    score: [5, 4],
    cube: { value: 2, owner: "White", offered_by: null },
    is_crawford: false,
    board: { points: Array(24).fill(0), bar: [0, 0], off: [0, 0] },
    turn: "White",
    phase: "NeedMove",
    dice: { d1: 3, d2: 5 },
    jacoby: false,
    beaver: false,
    move_history: [],
    ...overrides,
  } as MatchState;
}

describe("makeTutorMoveKey", () => {
  it("reuses a key for the same exact decision context", () => {
    const state = position();
    expect(makeTutorMoveKey("ogid-same", steps, state))
      .toBe(makeTutorMoveKey("ogid-same", steps, { ...state }));
  });

  it("separates otherwise identical positions with different match scores", () => {
    const state = position();
    expect(makeTutorMoveKey("ogid-same", steps, state))
      .not.toBe(makeTutorMoveKey("ogid-same", steps, position({ score: [6, 4] })));
  });

  it("separates cube, match, and game-turn contexts omitted by OGID", () => {
    const state = position();
    const key = makeTutorMoveKey("ogid-same", steps, state);
    expect(makeTutorMoveKey("ogid-same", steps, position({
      cube: { value: 4, owner: "White", offered_by: null },
    }))).not.toBe(key);
    expect(makeTutorMoveKey("ogid-same", steps, position({
      target_score: 5,
    }))).not.toBe(key);
    expect(makeTutorMoveKey("ogid-same", steps, position({
      turn_index: 18,
    }))).not.toBe(key);
  });
});
