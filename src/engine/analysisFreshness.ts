import type { CheckerStep, MatchSnapshot } from "../types/game";

/** Identifies the exact live position and unfinished checker prefix a manual analysis belongs to. */
export function getAnalysisPositionKey(
  snapshot: MatchSnapshot | null | undefined,
  pendingSteps: readonly CheckerStep[] = [],
): string | null {
  if (!snapshot) return null;
  const { state } = snapshot;
  return JSON.stringify([
    snapshot.xgid,
    snapshot.ogid ?? null,
    state.turn,
    state.phase,
    state.dice ? [state.dice.d1, state.dice.d2] : null,
    pendingSteps.map(({ from, to, hit }) => [from, to, hit]),
  ]);
}

export function isAnalysisPositionCurrent(
  expectedKey: string | null,
  snapshot: MatchSnapshot | null | undefined,
  pendingSteps: readonly CheckerStep[] = [],
): boolean {
  return expectedKey !== null && expectedKey === getAnalysisPositionKey(snapshot, pendingSteps);
}
