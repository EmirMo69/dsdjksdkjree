import type { Board as BoardState, GameMode, Player, ResignationLevel } from "../types/game";

/** Return only resignation levels that are legal for the current losing position. */
export function getAvailableResignationLevels(
  board: BoardState,
  offerer: Player,
  mode: GameMode,
): ResignationLevel[] {
  const loserIndex = offerer === "White" ? 0 : 1;
  const winnerIndex = 1 - loserIndex;
  // A gammon requires only that the loser has borne off no checkers.
  // The winner's borne-off count matters only for a backgammon.
  const canGammon = board.off[loserIndex] === 0;
  const loserInWinnerHome = offerer === "White"
    ? board.points.slice(18, 24).some((count) => count > 0)
    : board.points.slice(0, 6).some((count) => count < 0);
  const canBackgammon = canGammon
    && board.off[winnerIndex] === 0
    && (board.bar[loserIndex] > 0 || loserInWinnerHome);

  return [
    "Single",
    ...(canGammon ? ["Gammon" as const] : []),
    ...(canBackgammon ? ["Backgammon" as const] : []),
    ...(mode === "MatchPlay" ? ["Match" as const] : []),
  ];
}
