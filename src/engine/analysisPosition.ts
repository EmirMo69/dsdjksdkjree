import type { MatchSnapshot } from "../types/game";

export function getAnalysisPositionKey(snapshot: MatchSnapshot | null): string | null {
  if (!snapshot) return null;
  const { state } = snapshot;
  const diceKey = state.dice ? `${state.dice.d1}-${state.dice.d2}` : "none";
  return JSON.stringify([
    state.id,
    state.game_number,
    state.turn_index,
    state.turn,
    state.phase,
    snapshot.ogid ?? null,
    snapshot.xgid,
    diceKey,
  ]);
}

export function isAnalysisResultForPosition(
  resultPositionKey: string | null,
  currentPositionKey: string | null
): boolean {
  return resultPositionKey !== null &&
    currentPositionKey !== null &&
    resultPositionKey === currentPositionKey;
}

export function shouldAcceptAnalysisResult(
  requestId: number,
  currentRequestId: number,
  requestedPositionKey: string | null,
  currentPositionKey: string | null
): boolean {
  return requestId === currentRequestId &&
    isAnalysisResultForPosition(requestedPositionKey, currentPositionKey);
}
