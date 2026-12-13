import { CheckerStep } from "../types/game";

/** Radius matching the currently rendered checker diameter. */
export function getCheckerRadius(checkerWidth: number | null | undefined): number {
  return typeof checkerWidth === "number" && Number.isFinite(checkerWidth) && checkerWidth > 0
    ? checkerWidth / 2
    : 22;
}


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


/**
 * Returns only the still-valid recommendation arrows for the current staged turn.
 * Ordinary in-progress hints show only the remaining matching steps. Tutor warnings
 * and manually requested warning hints can opt into the complete recommended route.
 */
export function getVisibleBestMoveArrowSteps(
  bestMoveSteps: CheckerStep[] | null | undefined,
  playedSteps: CheckerStep[],
  canInteract: boolean,
  showFullRoute = false,
): CheckerStep[] {
  if (!bestMoveSteps?.length) return [];
  if (showFullRoute) return bestMoveSteps;
  if (!canInteract || playedSteps.length === 0) return bestMoveSteps;
  return getRemainingBestMoveSteps(bestMoveSteps, playedSteps) ?? [];
}
