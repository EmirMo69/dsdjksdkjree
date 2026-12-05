import { describe, expect, it } from "vitest";
import type { MatchSnapshot } from "../../types/game";
import {
  getAnalysisPositionKey,
  isAnalysisResultForPosition,
  shouldAcceptAnalysisResult,
} from "../analysisPosition";

function snapshot(overrides: Partial<MatchSnapshot["state"]> = {}): MatchSnapshot {
  return {
    xgid: "XGID=fixture",
    ogid: "OGID=fixture",
    pip_white: 100,
    pip_black: 100,
    can_double: false,
    legal_moves: [],
    state: {
      id: "match-1",
      mode: "FreePlay",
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
      turn_index: 4,
      move_history: [],
      last_game_winner: null,
      resignation_offer: null,
      ...overrides,
    },
  };
}

describe("manual analysis position identity", () => {
  it("rejects a late result when the turn changes while analysis is running", () => {
    let currentRequestId = 0;
    const requestedSnapshot = snapshot();
    const requestId = ++currentRequestId;
    const requestedPositionKey = getAnalysisPositionKey(requestedSnapshot);

    // The match advances to the opponent's turn before the promise resolves.
    const currentSnapshot = snapshot({ turn: "Black", turn_index: 5 });
    currentRequestId += 1;
    const currentPositionKey = getAnalysisPositionKey(currentSnapshot);

    const lateResultArrives = shouldAcceptAnalysisResult(
      requestId,
      currentRequestId,
      requestedPositionKey,
      currentPositionKey
    );

    expect(lateResultArrives).toBe(false);
    expect(isAnalysisResultForPosition(requestedPositionKey, currentPositionKey)).toBe(false);
  });

  it("rejects results when dice or the OGID changes even if the player is unchanged", () => {
    const originalKey = getAnalysisPositionKey(snapshot());
    const changedDiceKey = getAnalysisPositionKey(snapshot({ dice: { d1: 5, d2: 2 } }));
    const changedOgidKey = getAnalysisPositionKey({
      ...snapshot(),
      ogid: "OGID=another-position",
    });

    expect(isAnalysisResultForPosition(originalKey, changedDiceKey)).toBe(false);
    expect(isAnalysisResultForPosition(originalKey, changedOgidKey)).toBe(false);
  });

  it("accepts a result only for the latest request at the unchanged position", () => {
    const positionKey = getAnalysisPositionKey(snapshot());

    expect(shouldAcceptAnalysisResult(8, 8, positionKey, positionKey)).toBe(true);
    expect(shouldAcceptAnalysisResult(7, 8, positionKey, positionKey)).toBe(false);
  });
});
