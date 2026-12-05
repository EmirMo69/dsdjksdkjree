import { CheckerStep } from "../types/game";

/**
 * Returns the recommended steps that have not yet been played.
 *
 * Matching is intentionally independent of execution order: two legal dice
 * orders can consume the same recommended checker steps. A move that does not
 * belong to the recommendation invalidates the remaining arrows.
 */
export function getRemainingBestMoveSteps(
  bestMoveSteps: CheckerStep[] | null | undefined,
  playedSteps: CheckerStep[],
): CheckerStep[] | null {
  if (!bestMoveSteps || bestMoveSteps.length === 0) return null;

  const remaining = [...bestMoveSteps];
  for (const played of playedSteps) {
    const matchIndex = remaining.findIndex(
      (candidate) =>
        candidate.from === played.from &&
        candidate.to === played.to &&
        candidate.hit === played.hit,
    );
    if (matchIndex === -1) return null;
    remaining.splice(matchIndex, 1);
  }

  return remaining;
}
