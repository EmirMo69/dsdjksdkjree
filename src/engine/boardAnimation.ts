export const DEFAULT_CHECKER_ANIMATION_DURATION_MS = 145;
export const MIN_CHECKER_ANIMATION_DURATION_MS = 80;
export const MAX_CHECKER_ANIMATION_DURATION_MS = 600;
export const CHECKER_ANIMATION_DURATION_STEP_MS = 5;

export function parseCheckerAnimationDuration(saved: string | null): number {
  if (saved === null) return DEFAULT_CHECKER_ANIMATION_DURATION_MS;
  const value = Number(saved);
  if (!Number.isFinite(value) || value < MIN_CHECKER_ANIMATION_DURATION_MS || value > MAX_CHECKER_ANIMATION_DURATION_MS) {
    return DEFAULT_CHECKER_ANIMATION_DURATION_MS;
  }
  return Math.round(value / CHECKER_ANIMATION_DURATION_STEP_MS) * CHECKER_ANIMATION_DURATION_STEP_MS;
}

export function clampCheckerAnimationDuration(value: number): number {
  if (!Number.isFinite(value)) return DEFAULT_CHECKER_ANIMATION_DURATION_MS;
  const clamped = Math.min(MAX_CHECKER_ANIMATION_DURATION_MS, Math.max(MIN_CHECKER_ANIMATION_DURATION_MS, value));
  return Math.round(clamped / CHECKER_ANIMATION_DURATION_STEP_MS) * CHECKER_ANIMATION_DURATION_STEP_MS;
}

/** The moving checker is the center-side (last visible) checker in its stack. */
export function getSourceCheckerSlot(checkerCount: number): number {
  return Math.min(4, Math.max(0, Math.floor(checkerCount) - 1));
}


/** Resolve the actual checker lane, including cube-owner-dependent flex layout. */
export function getBarCheckerCenter(
  laneRect: Pick<DOMRect, "left" | "top" | "width" | "height">,
  frameRect: Pick<DOMRect, "left" | "top">,
): { x: number; y: number } {
  return {
    x: laneRect.left - frameRect.left + laneRect.width / 2,
    y: laneRect.top - frameRect.top + laneRect.height / 2,
  };
}


/** Resolve the next chip slot from the rendered tray stack in board-frame coordinates. */
export function getBearOffTrayCheckerCenter(
  stackRect: Pick<DOMRect, "left" | "top" | "width" | "height">,
  frameRect: Pick<DOMRect, "left" | "top">,
  player: "White" | "Black",
  existingCount: number,
  landingAlreadyRendered = false,
  additionalChips = 0,
): { x: number; y: number } {
  const hasExistingChips = existingCount > 0;
  const stackBottom = stackRect.top + stackRect.height;
  const extraOffset = Math.max(0, additionalChips) * 12;
  const y = landingAlreadyRendered
    ? (player === "White" ? stackRect.top + 5 : stackBottom - 5)
    : player === "White"
      ? (hasExistingChips ? stackRect.top - 7 : stackBottom - 5) - extraOffset
      : (hasExistingChips ? stackBottom + 7 : stackRect.top + 5) + extraOffset;
  return {
    x: stackRect.left - frameRect.left + stackRect.width / 2,
    y: y - frameRect.top,
  };
}
