import { describe, expect, it } from "vitest";
import type { CubeState, TurnRecord } from "../../types/game";
import { getReplayCube, getReplayCubeAtHistory, getReplayPhase, getReplayResignationOffer, getReplayResignationPhase, getReplayScoreAtHistory, getReplayTurn } from "../replayState";

const initialCube: CubeState = { value: 1, owner: null, offered_by: null };

function record(
  action_type: string,
  player: "White" | "Black",
  cube: CubeState,
  resignation_level?: "Single" | "Gammon" | "Backgammon" | "Match",
): TurnRecord {
  return {
    game_number: 1,
    turn_index: 1,
    player,
    action_type,
    resignation_level,
    dice: null,
    steps: [],
    cube_context_before: {
      mode: "MoneyGame",
      target_score: 0,
      score: [0, 0],
      is_crawford: false,
      jacoby: false,
      beaver: true,
      cube,
    },
    board_after: {
      points: Array(24).fill(0),
      bar: [0, 0],
      off: [0, 0],
    },
  };
}

describe("getReplayCube", () => {
  it("reconstructs the accepted double cube", () => {
    expect(getReplayCube(record("double_take", "Black", { ...initialCube, offered_by: "White" }), initialCube)).toEqual({
      value: 2,
      owner: "Black",
      offered_by: null,
    });
  });

  it("reconstructs a pending beaver offer at four times the cube value", () => {
    expect(getReplayCube(record("beaver_offer", "Black", { ...initialCube, offered_by: "White" }), initialCube)).toEqual({
      value: 4,
      owner: "Black",
      offered_by: "Black",
    });
  });

  it("clears the pending beaver after it is accepted without changing ownership", () => {
    const pending = { value: 4, owner: "Black" as const, offered_by: "Black" as const };
    expect(getReplayCube(record("beaver_take", "White", pending), initialCube)).toEqual({
      value: 4,
      owner: "Black",
      offered_by: null,
    });
  });

  it("uses the supplied fallback for legacy records without cube context", () => {
    const legacy = { ...record("move", "White", initialCube), cube_context_before: undefined };
    expect(getReplayCube(legacy, initialCube)).toEqual(initialCube);
  });

  it("applies legacy cube actions to the previous historical cube", () => {
    const legacyTake = {
      ...record("double_take", "Black", initialCube),
      cube_context_before: undefined,
    };
    expect(getReplayCube(legacyTake, { ...initialCube, offered_by: "White" })).toEqual({
      value: 2,
      owner: "Black",
      offered_by: null,
    });
  });
});


describe("historical resignation replay", () => {
  it("reconstructs the pending offer after the offer event and before its response", () => {
    const offer = { ...record("resignation_offer", "White", initialCube, "Gammon"), dice: { d1: 3, d2: 5 } };
    const pending = {
      offered_by: "White" as const,
      level: "Gammon" as const,
      resume_phase: "NeedMove" as const,
    };
    expect(getReplayResignationOffer(offer, true)).toBeNull();
    expect(getReplayResignationPhase(offer, true)).toBe("NeedMove");
    expect(getReplayResignationOffer(offer, false)).toEqual(pending);
    expect(getReplayResignationPhase(offer, false)).toBe("ResignationOffered");

    const response = { ...record("resignation_reject", "Black", initialCube, "Gammon"), dice: { d1: 3, d2: 5 } };
    expect(getReplayResignationOffer(response, true)).toEqual(pending);
    expect(getReplayResignationPhase(response, true)).toBe("ResignationOffered");
    expect(getReplayResignationOffer(response, false)).toBeNull();
    expect(getReplayResignationPhase(response, false)).toBe("NeedMove");
    expect(getReplayTurn(response)).toBe("White");
  });

  it("ends the replayed match after a whole-match resignation is accepted", () => {
    const response = record("match_resignation_accept", "Black", initialCube, "Match");
    expect(getReplayResignationPhase(response, true)).toBe("ResignationOffered");
    expect(getReplayResignationPhase(response, false)).toBe("MatchOver");
  });
});


describe("historical cube and beaver replay phases", () => {
  it("reconstructs the before and after phases and responder turn for double and take", () => {
    const offer = record("double_offer", "White", initialCube);
    expect(getReplayPhase(offer, true)).toBe("NeedRollOrDouble");
    expect(getReplayPhase(offer, false)).toBe("CubeOffered");
    expect(getReplayTurn(offer, false)).toBe("Black");

    const take = record("double_take", "Black", { ...initialCube, offered_by: "White" });
    expect(getReplayPhase(take, true)).toBe("CubeOffered");
    expect(getReplayPhase(take, false)).toBe("NeedRollOrDouble");
    expect(getReplayTurn(take, true)).toBe("Black");
    expect(getReplayTurn(take, false)).toBe("White");
  });

  it("reconstructs the Beaver response phase and turn", () => {
    const beaver = record("beaver_offer", "Black", { ...initialCube, offered_by: "White" });
    expect(getReplayPhase(beaver, true)).toBe("CubeOffered");
    expect(getReplayPhase(beaver, false)).toBe("BeaverOffered");
    expect(getReplayTurn(beaver, false)).toBe("White");

    const take = record("beaver_take", "White", { value: 4, owner: "Black", offered_by: "Black" });
    expect(getReplayPhase(take, true)).toBe("BeaverOffered");
    expect(getReplayPhase(take, false)).toBe("NeedRollOrDouble");
    expect(getReplayTurn(take, true)).toBe("White");
    expect(getReplayTurn(take, false)).toBe("White");
  });

  it("recognizes a cube pass that ends the match", () => {
    const pass = record("double_pass", "Black", { value: 2, owner: null, offered_by: "White" });
    pass.cube_context_before = {
      ...pass.cube_context_before!,
      mode: "MatchPlay",
      target_score: 5,
      score: [4, 0],
    };
    expect(getReplayPhase(pass, true)).toBe("CubeOffered");
    expect(getReplayPhase(pass, false)).toBe("MatchOver");
  });
});

describe("historical move and forced-pass replay phases", () => {
  it("moves from NeedMove to the next player's roll after a normal move", () => {
    const move = record("move", "White", initialCube);
    expect(getReplayPhase(move, true)).toBe("NeedMove");
    expect(getReplayPhase(move, false)).toBe("NeedRollOrDouble");
    expect(getReplayTurn(move, false)).toBe("Black");
  });

  it("reconstructs the automatic forced-pass transition", () => {
    const pass = { ...record("pass_no_legal_move", "White", initialCube), dice: { d1: 2, d2: 5 } };
    expect(getReplayPhase(pass, true)).toBe("NeedMove");
    expect(getReplayPhase(pass, false)).toBe("NeedRollOrDouble");
    expect(getReplayTurn(pass, false)).toBe("Black");
  });
});


describe("history-only cube reconstruction", () => {
  it("uses prior same-game events for legacy records without cube context", () => {
    const offer = record("double_offer", "White", initialCube);
    const take = {
      ...record("double_take", "Black", { ...initialCube, offered_by: "White" }),
      cube_context_before: undefined,
    };
    const legacyMove = {
      ...record("move", "Black", initialCube),
      cube_context_before: undefined,
    };
    const history = [offer, take, legacyMove];

    expect(getReplayCubeAtHistory(history, 2, true)).toEqual({
      value: 2,
      owner: "Black",
      offered_by: null,
    });
    expect(getReplayCubeAtHistory(history, 2, false)).toEqual({
      value: 2,
      owner: "Black",
      offered_by: null,
    });
  });

  it("resets the replay cube at the start of a new game", () => {
    const priorGame = record("double_take", "Black", { ...initialCube, offered_by: "White" });
    const newGameMove = { ...record("move", "White", initialCube), game_number: 2, cube_context_before: undefined };
    expect(getReplayCubeAtHistory([priorGame, newGameMove], 1, true)).toEqual(initialCube);
  });
});


describe("historical match score reconstruction", () => {
  it("applies a double-pass result to the pre-action match score", () => {
    const pass = record("double_pass", "Black", { value: 2, owner: null, offered_by: "White" });
    pass.cube_context_before = {
      ...pass.cube_context_before!,
      mode: "MatchPlay",
      target_score: 5,
      score: [4, 0],
    };
    expect(getReplayScoreAtHistory([pass], 0, true)).toEqual([4, 0]);
    expect(getReplayScoreAtHistory([pass], 0, false)).toEqual([6, 0]);
  });

  it("sets the match score to the target after a whole-match resignation", () => {
    const response = record("match_resignation_accept", "Black", initialCube, "Match");
    response.cube_context_before = {
      ...response.cube_context_before!,
      mode: "MatchPlay",
      target_score: 7,
      score: [0, 4],
    };
    expect(getReplayScoreAtHistory([response], 0, true)).toEqual([0, 4]);
    expect(getReplayScoreAtHistory([response], 0, false)).toEqual([0, 7]);
  });

  it("carries a prior game's result into legacy records without cube context", () => {
    const pass = record("double_pass", "Black", { value: 2, owner: null, offered_by: "White" });
    pass.cube_context_before = {
      ...pass.cube_context_before!,
      mode: "MatchPlay",
      target_score: 7,
      score: [0, 0],
    };
    const nextGame = {
      ...record("move", "White", initialCube),
      game_number: 2,
      cube_context_before: undefined,
    };
    expect(getReplayScoreAtHistory([pass, nextGame], 1, true)).toEqual([2, 0]);
  });
});
