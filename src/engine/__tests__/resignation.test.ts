import { describe, expect, it } from "vitest";
import type { Board } from "../../types/game";
import { getAvailableResignationLevels } from "../resignation";

function position(): Board {
  return {
    points: Array(24).fill(0),
    bar: [0, 0],
    off: [0, 0],
  };
}

describe("available resignation levels", () => {
  it("offers Backgammon only while the winner has borne off no checkers", () => {
    const board = position();
    board.bar[0] = 1;
    const eligible = getAvailableResignationLevels(board, "White", "FreePlay");
    expect(eligible).toEqual(["Single", "Gammon", "Backgammon"]);

    board.off[1] = 1;
    const ineligible = getAvailableResignationLevels(board, "White", "FreePlay");
    expect(ineligible).toEqual(["Single", "Gammon"]);
  });

  it("applies the same home-board and borne-off checks for Black", () => {
    const board = position();
    board.points[5] = -1;
    expect(getAvailableResignationLevels(board, "Black", "FreePlay")).toEqual([
      "Single",
      "Gammon",
      "Backgammon",
    ]);

    board.off[0] = 1;
    expect(getAvailableResignationLevels(board, "Black", "FreePlay")).toEqual(["Single", "Gammon"]);
  });

  it("does not offer gammon or backgammon after the loser has borne off", () => {
    const board = position();
    board.off[0] = 1;
    board.bar[0] = 1;
    expect(getAvailableResignationLevels(board, "White", "FreePlay")).toEqual(["Single"]);
  });

  it("keeps Gammon available after the winner has borne off, but hides Backgammon", () => {
    const whiteLosing = position();
    whiteLosing.bar[0] = 1;
    whiteLosing.off[1] = 1;
    expect(getAvailableResignationLevels(whiteLosing, "White", "FreePlay")).toEqual([
      "Single",
      "Gammon",
    ]);

    const blackLosing = position();
    blackLosing.points[5] = -1;
    blackLosing.off[0] = 2;
    expect(getAvailableResignationLevels(blackLosing, "Black", "FreePlay")).toEqual([
      "Single",
      "Gammon",
    ]);
  });

  it("offers whole-match resignation only in Match Play", () => {
    const board = position();
    expect(getAvailableResignationLevels(board, "White", "MatchPlay")).toEqual([
      "Single",
      "Gammon",
      "Match",
    ]);
    expect(getAvailableResignationLevels(board, "White", "MoneyGame")).toEqual([
      "Single",
      "Gammon",
    ]);
  });
});
