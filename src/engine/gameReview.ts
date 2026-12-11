import type { GameSummary, Player } from "../types/game";

export interface SummaryHistoryRecord {
  game_number: number;
  turn_index: number;
  player: Player;
}

export function findGameSummaryDecisionIndex(
  history: readonly SummaryHistoryRecord[],
  gameNumber: number,
  decision: GameSummary["decisions"][number],
): number {
  return history.findIndex(
    (record) =>
      record.game_number === gameNumber &&
      record.turn_index === decision.turn_index &&
      record.player === decision.player
  );
}
