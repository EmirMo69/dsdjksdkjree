import { describe, expect, it } from "vitest";
import { isCubeDecisionActionRecorded, isCubeOfferAdviceRelevant } from "./cubeAdvice";
import type { CubeDecisionMetadata } from "./cubeAdvice";
import type { MatchState } from "../types/game";

const metadata: CubeDecisionMetadata = {
  decision_match_id: "match-1",
  decision_game_number: 1,
  decision_turn_index: 4,
  decision_player: "White",
  position_key: "captured-position",
};

function pendingDouble(turn: "White" | "Black"): MatchState {
  return {
    id: "match-1",
    mode: "MatchPlay",
    target_score: 7,
    score: [0, 0],
    is_crawford: false,
    crawford_used: false,
    jacoby: false,
    beaver: false,
    turn,
    phase: "CubeOffered",
    dice: null,
    board: { points: Array(24).fill(0), bar: [0, 0], off: [0, 0] },
    cube: { value: 2, owner: null, offered_by: "White" },
    game_number: 1,
    turn_index: 5,
    move_history: [{
      game_number: 1,
      turn_index: 5,
      player: "White",
      action_type: "double_offer",
      dice: null,
      steps: [],
      board_before: { points: Array(24).fill(0), bar: [0, 0], off: [0, 0] },
      cube_context_before: {
        mode: "MatchPlay",
        target_score: 7,
        score: [0, 0],
        is_crawford: false,
        jacoby: false,
        beaver: false,
        cube: { value: 2, owner: null, offered_by: null },
      },
      board_after: { points: Array(24).fill(0), bar: [0, 0], off: [0, 0] },
    }],
    last_game_winner: null,
    resignation_offer: null,
  };
}

describe("cube decision freshness", () => {
  it("hides recorded cube advice when the board or cube context was replaced", () => {
    const changedBoard = pendingDouble("Black");
    changedBoard.board.points[0] = 1;
    expect(isCubeDecisionActionRecorded(changedBoard, metadata)).toBe(false);
    expect(isCubeOfferAdviceRelevant(changedBoard, metadata)).toBe(false);

    const changedScore = pendingDouble("Black");
    changedScore.score[0] = 1;
    expect(isCubeDecisionActionRecorded(changedScore, metadata)).toBe(false);

    const changedCube = pendingDouble("Black");
    changedCube.cube.value = 4;
    expect(isCubeDecisionActionRecorded(changedCube, metadata)).toBe(false);
  });

  it("keeps No Double advice only for the exact rolled position", () => {
    const rolled = pendingDouble("Black");
    rolled.turn = "White";
    rolled.phase = "NeedMove";
    rolled.dice = { d1: 6, d2: 3 };
    rolled.cube = { value: 1, owner: null, offered_by: null };
    rolled.move_history[0] = {
      ...rolled.move_history[0],
      action_type: "no_double",
      cube_context_before: {
        ...rolled.move_history[0].cube_context_before!,
        cube: { value: 1, owner: null, offered_by: null },
      },
    };
    expect(isCubeDecisionActionRecorded(rolled, metadata)).toBe(true);
    expect(isCubeOfferAdviceRelevant(rolled, metadata)).toBe(true);

    rolled.board.off[0] = 1;
    expect(isCubeDecisionActionRecorded(rolled, metadata)).toBe(false);
  });

  it("keeps a recorded Double relevant only while the responder owns the turn", () => {
    const pending = pendingDouble("Black");
    expect(isCubeDecisionActionRecorded(pending, metadata)).toBe(true);
    expect(isCubeOfferAdviceRelevant(pending, metadata)).toBe(true);

    const wrongTurn = pendingDouble("White");
    expect(isCubeDecisionActionRecorded(wrongTurn, metadata)).toBe(false);
    expect(isCubeOfferAdviceRelevant(wrongTurn, metadata)).toBe(false);
  });
});
