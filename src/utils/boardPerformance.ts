/**
 * Best-move arrows are reference guidance for the untouched position.
 * Measuring DOM geometry while a player is building a move forces synchronous
 * layout on every checker step and shows stale arrows over the preview.
 */
export function shouldMeasureBestMoveArrows(
  hasBestMoveSteps: boolean,
  canInteract: boolean,
  pendingStepCount: number,
): boolean {
  return hasBestMoveSteps && !(canInteract && pendingStepCount > 0);
}
