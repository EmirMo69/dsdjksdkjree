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


/** Resolve the player's rendered bar-checker lane in board-frame coordinates. */
export function getBarCheckerCenter(
  barRect: Pick<DOMRect, "left" | "top" | "width" | "height">,
  frameRect: Pick<DOMRect, "left" | "top">,
  player: "White" | "Black",
): { x: number; y: number } {
  return {
    x: barRect.left - frameRect.left + barRect.width / 2,
    y: barRect.top - frameRect.top + barRect.height * (player === "White" ? 0.72 : 0.28),
  };
}


/** Resolve a bear-off tray landing lane in board-frame coordinates. */
export function getBearOffTrayCheckerCenter(
  trayRect: Pick<DOMRect, "left" | "top" | "width" | "height">,
  frameRect: Pick<DOMRect, "left" | "top">,
  player: "White" | "Black",
): { x: number; y: number } {
  return {
    x: trayRect.left - frameRect.left + trayRect.width / 2,
    y: trayRect.top - frameRect.top + trayRect.height * (player === "White" ? 0.78 : 0.22),
  };
}
