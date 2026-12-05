import { CheckerStep } from "../types/game";

/**
 * Returns the recommended steps that have not yet been played.
 *
 * Matching is intentionally independent of execution order and hit outcome:
 * when two checkers land on the same point, reversing their order can change
 * which step records the hit without changing the recommended route. A move
 * with a different source or destination invalidates the remaining arrows.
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
        candidate.to === played.to,
    );
    if (matchIndex === -1) return null;
    remaining.splice(matchIndex, 1);
  }

  return remaining;
}
