import { describe, expect, it } from "vitest";
import type { CubeState, TurnRecord } from "../../types/game";
import { getReplayCube, getReplayResignationOffer, getReplayResignationPhase, getReplayTurn } from "../replayState";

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
    expect(getReplayCube(legacy, initialCube)).toBe(initialCube);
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
