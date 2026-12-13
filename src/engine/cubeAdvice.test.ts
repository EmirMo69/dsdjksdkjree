import { describe, expect, it } from "vitest";
import { buildHedgeHogShouldTakeContext, isCubeDecisionActionRecorded, isCubeOfferAdviceRelevant, isPendingOpponentCubeOffer, isUsableHedgeHogTakeAdvice } from "./cubeAdvice";
import type { CubeDecisionMetadata } from "./cubeAdvice";
import type { MatchSnapshot, MatchState } from "../types/game";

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

describe("pending opponent cube offer detection", () => {
  it("requests a response analysis for an opponent offer in every supported play mode", () => {
    const match = pendingDouble("Black");
    expect(isPendingOpponentCubeOffer(match, false)).toBe(true);
    const money = { ...match, mode: "MoneyGame" as const, target_score: 0 };
    expect(isPendingOpponentCubeOffer(money, false)).toBe(true);
    const freePlay = { ...match, mode: "FreePlay" as const, target_score: 0 };
    expect(isPendingOpponentCubeOffer(freePlay, false)).toBe(true);
  });

  it("does not analyze our own offer, resolved offers, or replay positions", () => {
    expect(isPendingOpponentCubeOffer(pendingDouble("White"), false)).toBe(false);
    expect(isPendingOpponentCubeOffer(pendingDouble("White"), false, "Black")).toBe(true);
    const resolved = pendingDouble("Black");
    resolved.phase = "NeedRollOrDouble";
    expect(isPendingOpponentCubeOffer(resolved, false)).toBe(false);
    expect(isPendingOpponentCubeOffer(pendingDouble("Black"), true)).toBe(false);
  });
});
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

function pendingDoubleSnapshot(): MatchSnapshot {
  const state = pendingDouble("Black");
  return {
    state,
    xgid: "XGID:test",
    ogid: "11jjjjjhhhccccc:ooddddd88866666:N1O::W:D:0:0:7:5",
    pip_white: 100,
    pip_black: 100,
    can_double: false,
    legal_moves: [],
  };
}

describe("HedgeHog shouldTake response validation", () => {
  it("keeps a valid Take/Pass verdict when optional metrics are omitted", () => {
    expect(isUsableHedgeHogTakeAdvice({ shouldTake: true, cubeDisabled: false })).toBe(true);
    expect(isUsableHedgeHogTakeAdvice({ shouldTake: false, cubeDisabled: false })).toBe(true);
  });

  it("rejects unavailable or incomplete cube decisions", () => {
    expect(isUsableHedgeHogTakeAdvice({ shouldTake: true, cubeDisabled: true })).toBe(false);
    expect(isUsableHedgeHogTakeAdvice({ cubeDisabled: false })).toBe(false);
  });
});

describe("HedgeHog shouldTake pre-double context", () => {
  it("normalizes a centered pending offer to the responder's pre-double OGID", () => {
    const snapshot = pendingDoubleSnapshot();
    expect(buildHedgeHogShouldTakeContext(snapshot)).toEqual({
      ogid: "11jjjjjhhhccccc:ooddddd88866666:N1N::W:C:0:0:7:5",
      cubeValue: 2,
      cubeOwner: "center",
      matchLength: 7,
      myScore: 0,
      oppScore: 0,
      isCrawford: false,
    });
  });

  it("derives the responder from the cube offer even if the stored turn is stale", () => {
    const snapshot = pendingDoubleSnapshot();
    snapshot.state.turn = "White";
    expect(buildHedgeHogShouldTakeContext(snapshot)).toEqual({
      ogid: "11jjjjjhhhccccc:ooddddd88866666:N1N::W:C:0:0:7:5",
      cubeValue: 2,
      cubeOwner: "center",
      matchLength: 7,
      myScore: 0,
      oppScore: 0,
      isCrawford: false,
    });
  });

  it("maps Free Play cube responses to HedgeHog money-game units", () => {
    const snapshot = pendingDoubleSnapshot();
    snapshot.state.mode = "FreePlay";
    snapshot.state.target_score = 0;
    snapshot.ogid = "11jjjjjhhhccccc:ooddddd88866666:N1O::W:D:0:0:0:5";

    expect(buildHedgeHogShouldTakeContext(snapshot)).toEqual({
      ogid: "11jjjjjhhhccccc:ooddddd88866666:N1N::W:C:0:0:0:5",
      cubeValue: 2,
      cubeOwner: "center",
      matchLength: 0,
      myScore: 0,
      oppScore: 0,
      isCrawford: false,
    });
  });

  it("maps a pre-double cube owned by the offerer to opponent from the taker's view", () => {
    const snapshot = pendingDoubleSnapshot();
    snapshot.state.cube = { value: 4, owner: "White", offered_by: "White" };
    snapshot.state.score = [2, 3];
    snapshot.ogid = "11jjjjjhhhccccc:ooddddd88866666:W2O::W:D:2:3:7:5";

    expect(buildHedgeHogShouldTakeContext(snapshot)).toEqual({
      ogid: "11jjjjjhhhccccc:ooddddd88866666:W2N::W:C:2:3:7:5",
      cubeValue: 4,
      cubeOwner: "opponent",
      matchLength: 7,
      myScore: 3,
      oppScore: 2,
      isCrawford: false,
    });
  });

  it("does not claim Take/Pass advice for Money Game Beaver rules the API cannot model", () => {
    const snapshot = pendingDoubleSnapshot();
    snapshot.state.mode = "MoneyGame";
    snapshot.state.target_score = 0;
    snapshot.state.beaver = true;
    snapshot.state.cube = { value: 1, owner: "White", offered_by: "White" };
    snapshot.ogid = "11jjjjjhhhccccc:ooddddd88866666:W0O::W:D:0:0:0:5";
    expect(() => buildHedgeHogShouldTakeContext(snapshot)).toThrow(/does not model Beaver/);
  });

  it("uses money-game units and rejects an OGID that does not match the live offer", () => {
    const snapshot = pendingDoubleSnapshot();
    snapshot.state.mode = "MoneyGame";
    snapshot.state.target_score = 0;
    snapshot.state.cube = { value: 1, owner: "White", offered_by: "White" };
    snapshot.ogid = "11jjjjjhhhccccc:ooddddd88866666:W0O::W:D:0:0:0:5";

    expect(buildHedgeHogShouldTakeContext(snapshot)).toEqual({
      ogid: "11jjjjjhhhccccc:ooddddd88866666:W0N::W:C:0:0:0:5",
      cubeValue: 1,
      cubeOwner: "opponent",
      matchLength: 0,
      myScore: 0,
      oppScore: 0,
      isCrawford: false,
    });

    snapshot.ogid = snapshot.ogid.replace("W0O", "N0O");
    expect(() => buildHedgeHogShouldTakeContext(snapshot)).toThrow(/does not match/);
  });
});
