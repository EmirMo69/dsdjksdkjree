import type { MatchSnapshot } from "../types/game";

/**
 * Identifies the exact live position an analysis belongs to.
 * XGID captures the board/cube/dice state; the explicit turn fields also
 * protect against phase or player changes that can affect move interpretation.
 */
export function getAnalysisPositionKey(snapshot: MatchSnapshot | null | undefined): string | null {
  if (!snapshot) return null;
  const { state } = snapshot;
  return JSON.stringify([
    snapshot.xgid,
    snapshot.ogid ?? null,
    state.turn,
    state.phase,
    state.dice ? [state.dice.d1, state.dice.d2] : null,
  ]);
}

export function isAnalysisPositionCurrent(
  expectedKey: string | null,
  snapshot: MatchSnapshot | null | undefined,
): boolean {
  return expectedKey !== null && expectedKey === getAnalysisPositionKey(snapshot);
}
