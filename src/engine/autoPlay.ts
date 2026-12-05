export const DEFAULT_AI_STEP_DELAY_MS = 400;
export const INSTANT_AI_STEP_DELAY_MS = 250;

export interface AutoPlayTiming {
  roll: number;
  think: number;
  step: number;
  end: number;
  decision: number;
}

export function clampAutoPlayDelay(value: number): number {
  if (!Number.isFinite(value)) return DEFAULT_AI_STEP_DELAY_MS;
  return Math.min(2500, Math.max(250, Math.round(value / 100) * 100));
}

/** Delay budget for the automatic player's visible actions, in milliseconds. */
export function getAutoPlayTiming(stepDelayMs: number): AutoPlayTiming {
  const step = clampAutoPlayDelay(stepDelayMs);
  return {
    roll: Math.max(150, Math.round(step * 0.65)),
    think: Math.max(200, Math.round(step * 0.8)),
    step,
    end: Math.max(120, Math.round(step * 0.5)),
    decision: Math.max(250, Math.round(step * 0.6)),
  };
}

export type AutoPlayScope = "one_game" | "whole_match";
export type AutoPlayTerminalPhase = "GameOver" | "MatchOver" | string;

export function shouldAutoPlayStartAnotherGame(
  phase: AutoPlayTerminalPhase,
  scope: AutoPlayScope,
): boolean {
  return phase === "GameOver" && scope === "whole_match";
}
