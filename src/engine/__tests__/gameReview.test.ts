import { describe, expect, it } from "vitest";
import { findGameSummaryDecisionIndex, type SummaryHistoryRecord } from "../gameReview";
import type { GameSummary } from "../../types/game";

const history: SummaryHistoryRecord[] = [
  { game_number: 1, turn_index: 4, player: "White" },
  { game_number: 2, turn_index: 4, player: "White" },
  { game_number: 2, turn_index: 5, player: "Black" },
];

const decision = {
  turn_index: 4,
  player: "White" as const,
  is_cube_decision: false,
  is_forced: false,
  best_move: "13/10 8/5",
  best_steps: [],
  played_move: "13/8",
  best_equity: 0.1,
  played_equity: -0.1,
  equity_loss_emg: 0.2,
  error_class: "Mistake" as const,
} satisfies GameSummary["decisions"][number];

describe("game summary replay lookup", () => {
  it("uses game number as well as turn and player to avoid jumping to another game", () => {
    expect(findGameSummaryDecisionIndex(history, 2, decision)).toBe(1);
    expect(findGameSummaryDecisionIndex(history, 1, decision)).toBe(0);
  });

  it("returns -1 when the summarized action is not present in the saved history", () => {
    expect(findGameSummaryDecisionIndex(history, 3, decision)).toBe(-1);
  });
});
