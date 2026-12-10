import { describe, expect, it } from "vitest";
import { computePlayableNextSteps, getUsedDiceFlags, tryApplyStep } from "./legalStepMatcher";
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

  it("rejects invalid dice before deriving playable steps or used-die flags", () => {
    for (const invalid of [
      { d1: 0, d2: 2 },
      { d1: 7, d2: 2 },
      { d1: 1.5, d2: 2 },
    ] as unknown as DiceRoll[]) {
      const result = computePlayableNextSteps(board, "White", invalid, [], legalMoves);
      expect(result).toEqual({
        playableSteps: [],
        remainingDice: [],
        isMoveComplete: false,
      });
      expect(
        getUsedDiceFlags(
          board,
          "White",
          invalid,
          [invalid.d1, invalid.d2] as [number, number],
          [hitMove],
          legalMoves,
        ),
      ).toEqual([false, false]);
    }
  });

  it("rejects a pending step whose hit flag disagrees with the board", () => {
    const staleStep: CheckerStep = { ...hitMove, hit: false };
    const result = computePlayableNextSteps(board, "White", dice, [staleStep], legalMoves);

    expect(result.isMoveComplete).toBe(false);
    expect(result.playableSteps).toEqual([]);
  });

  it("marks the higher die as consumed for a forced single-step bear-off after swapping dice", () => {
    const roll: DiceRoll = { d1: 3, d2: 6 };
    const forcedStep: CheckerStep = { from: 3, to: 0, hit: false };
    const forcedBoard: Board = {
      points: Array.from({ length: 24 }, (_, index) => index === 2 ? 1 : index === 23 ? -1 : 0),
      bar: [0, 0],
      off: [14, 14],
    };
    const finalBoard: Board = {
      points: Array.from({ length: 24 }, (_, index) => index === 23 ? -1 : 0),
      bar: [0, 0],
      off: [15, 14],
    };
    const legal: MoveSequence[] = [
      { steps: [forcedStep], resulting_board: finalBoard },
    ];

    expect(getUsedDiceFlags(forcedBoard, "White", roll, [3, 6], [forcedStep], legal))
      .toEqual([false, true]);
    expect(getUsedDiceFlags(forcedBoard, "White", roll, [6, 3], [forcedStep], legal))
      .toEqual([true, false]);
  });

  it("marks the actual low die for a lower-point bear-off when a higher checker blocks overshoot", () => {
    const start: Board = {
      points: Array.from({ length: 24 }, (_, index) => index === 3 || index === 0 ? 1 : index === 23 ? -1 : 0),
      bar: [0, 0],
      off: [13, 14],
    };
    const first: CheckerStep = { from: 1, to: 0, hit: false };
    const second: CheckerStep = { from: 4, to: 0, hit: false };
    const finalBoard: Board = {
      points: Array.from({ length: 24 }, (_, index) => index === 23 ? -1 : 0),
      bar: [0, 0],
      off: [15, 14],
    };
    const legal: MoveSequence[] = [{ steps: [first, second], resulting_board: finalBoard }];

    expect(getUsedDiceFlags(start, "White", { d1: 4, d2: 1 }, [4, 1], [first], legal))
      .toEqual([false, true]);
  });

  it("accepts a pending hit when its hit flag matches the board", () => {
    const result = computePlayableNextSteps(board, "White", dice, [hitMove], legalMoves);
    expect(result.isMoveComplete).toBe(true);
  });
});


describe("tryApplyStep input parity with Rust", () => {
  const validBoard: Board = {
    points: Array.from({ length: 24 }, (_, index) =>
      index === 7 ? 1 : index === 6 ? -1 : 0
    ),
    bar: [0, 0],
    off: [14, 14],
  };

  it("rejects invalid dice and source points before board arithmetic", () => {
    for (const die of [0, 7, 1.5, Number.NaN]) {
      expect(tryApplyStep(validBoard, "White", 8, die)).toBeNull();
    }
    for (const from of [0, 26, 1.5, Number.NaN]) {
      expect(tryApplyStep(validBoard, "White", from, 1)).toBeNull();
    }
  });

  it("rejects checker steps after either player has already won", () => {
    const terminal = {
      points: Array.from({ length: 24 }, (_, index) => index === 23 ? -1 : 0),
      bar: [0, 0] as [number, number],
      off: [15, 14] as [number, number],
    };
    expect(tryApplyStep(terminal, "Black", 1, 1)).toBeNull();
  });

  it("rejects impossible positions where both players have borne off all checkers", () => {
    const invalid = { ...validBoard, off: [15, 15] as [number, number] };
    expect(tryApplyStep(invalid, "White", 8, 1)).toBeNull();
  });

  it("rejects malformed boards just like the Rust move generator", () => {
    const invalid = { ...validBoard, off: [13, 14] as [number, number] };
    expect(tryApplyStep(invalid, "White", 8, 1)).toBeNull();
  });

  it("backtracks die assignment when the first staged bear-off can use either die", () => {
    const start: Board = {
      points: Array.from({ length: 24 }, (_, index) =>
        index < 3 ? 1 : index === 23 ? -15 : 0
      ),
      bar: [0, 0],
      off: [12, 0],
    };
    const first: CheckerStep = { from: 1, to: 0, hit: false };
    const second: CheckerStep = { from: 2, to: 0, hit: false };
    const finalBoard: Board = {
      points: Array.from({ length: 24 }, (_, index) => index === 23 ? -15 : 0),
      bar: [0, 0],
      off: [15, 0],
    };
    const legal: MoveSequence[] = [{ steps: [first, second], resulting_board: finalBoard }];
    const roll: DiceRoll = { d1: 1, d2: 2 };

    expect(computePlayableNextSteps(start, "White", roll, [], legal).playableSteps)
      .toContainEqual(first);
    const afterFirst = computePlayableNextSteps(start, "White", roll, [first], legal);
    expect(afterFirst.playableSteps).toContainEqual(second);
    expect(getUsedDiceFlags(start, "White", roll, [1, 2], [first], legal))
      .toEqual([false, true]);
  });

});
