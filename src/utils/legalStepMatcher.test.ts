import { describe, expect, it } from "vitest";
import { computePlayableNextSteps } from "./legalStepMatcher";
import type { Board, CheckerStep, DiceRoll, MoveSequence } from "../types/game";

describe("computePlayableNextSteps", () => {
  const board: Board = {
    points: Array.from({ length: 24 }, (_, index) =>
      index === 7 ? 1 : index === 6 ? -1 : 0
    ),
    bar: [0, 0],
    off: [14, 14],
  };
  const dice: DiceRoll = { d1: 1, d2: 2 };
  const hitMove: CheckerStep = { from: 8, to: 7, hit: true };
  const resultingBoard: Board = {
    points: Array.from({ length: 24 }, (_, index) =>
      index === 6 ? 1 : 0
    ),
    bar: [0, 1],
    off: [14, 14],
  };
  const legalMoves: MoveSequence[] = [
    { steps: [hitMove], resulting_board: resultingBoard },
  ];

  it("rejects a pending step whose hit flag disagrees with the board", () => {
    const staleStep: CheckerStep = { ...hitMove, hit: false };

    const result = computePlayableNextSteps(
      board,
      "White",
      dice,
      [staleStep],
      legalMoves,
    );

    expect(result.isMoveComplete).toBe(false);
    expect(result.playableSteps).toEqual([]);
  });


  it("backtracks ambiguous bear-off die usage before matching the next pending step", () => {
    const initial: Board = {
      points: Array.from({ length: 24 }, (_, index) =>
        index === 2 || index === 1 ? 1 : 0
      ),
      bar: [0, 0],
      off: [13, 15],
    };
    const roll: DiceRoll = { d1: 3, d2: 6 };
    const pending: CheckerStep[] = [
      { from: 3, to: 0, hit: false },
    ];
    const resulting: Board = {
      points: Array.from({ length: 24 }, (_, index) => index === 0 ? 1 : 0),
      bar: [0, 0],
      off: [14, 15],
    };
    const legal: MoveSequence[] = [
      {
        steps: [
          { from: 3, to: 0, hit: false },
          { from: 2, to: 1, hit: false },
        ],
        resulting_board: resulting,
      },
    ];

    const result = computePlayableNextSteps(initial, "White", roll, pending, legal);
    expect(result.playableSteps).toContainEqual({ from: 2, to: 1, hit: false });
    expect(result.isMoveComplete).toBe(false);
  });

  it("accepts a pending hit when its hit flag matches the board", () => {
    const result = computePlayableNextSteps(
      board,
      "White",
      dice,
      [hitMove],
      legalMoves,
    );

    expect(result.isMoveComplete).toBe(true);
  });
});
