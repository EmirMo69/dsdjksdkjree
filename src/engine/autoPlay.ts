export const DEFAULT_AI_STEP_DELAY_MS = 140;
export const INSTANT_AI_STEP_DELAY_MS = 80;
export const MIN_AI_STEP_DELAY_MS = 80;
export const MAX_AI_STEP_DELAY_MS = 2500;
export const AI_STEP_DELAY_INCREMENT_MS = 20;

export interface AutoPlayTiming {
  roll: number;
  think: number;
  step: number;
  end: number;
  decision: number;
}

export function clampAutoPlayDelay(value: number): number {
  if (!Number.isFinite(value)) return DEFAULT_AI_STEP_DELAY_MS;
  const clamped = Math.min(MAX_AI_STEP_DELAY_MS, Math.max(MIN_AI_STEP_DELAY_MS, value));
  return Math.round(clamped / AI_STEP_DELAY_INCREMENT_MS) * AI_STEP_DELAY_INCREMENT_MS;
}

/** Keep only deliberate checker-by-checker pacing; engine and dice stages add no artificial wait. */
export function getAutoPlayTiming(stepDelayMs: number): AutoPlayTiming {
  const step = clampAutoPlayDelay(stepDelayMs);
  return {
    roll: 0,
    think: 0,
    step,
    end: 0,
    decision: Math.max(150, Math.round(step * 0.6)),
  };
}

export interface CancellableSleep {
  sleep: (durationMs: number) => Promise<void>;
  cancel: () => void;
}

/** A single pending AI pacing delay that can be released immediately on turn cancellation. */
/** A cancellation handle that releases every outstanding AI pacing delay. */
export function createCancellableSleep(): CancellableSleep {
  const pendingCancels = new Set<() => void>();
  return {
    sleep(durationMs: number) {
      return new Promise((resolve) => {
        let cancelPending: () => void;
        const timer = setTimeout(() => {
          pendingCancels.delete(cancelPending);
          resolve();
        }, Math.max(0, durationMs));
        cancelPending = () => {
          clearTimeout(timer);
          pendingCancels.delete(cancelPending);
          resolve();
        };
        pendingCancels.add(cancelPending);
      });
    },
    cancel() {
      for (const cancelPending of [...pendingCancels]) cancelPending();
    },
  };
}

export const CHECKER_ANIMATION_SETTLE_MARGIN_MS = 40;

/** Wait for both the requested AI pace and the current checker animation to settle. */
export function getAutoPlayStepWaitMs(stepDelayMs: number, checkerAnimationDurationMs: number): number {
  const stepDelay = clampAutoPlayDelay(stepDelayMs);
  const animationDuration = Number.isFinite(checkerAnimationDurationMs)
    ? Math.max(0, checkerAnimationDurationMs)
    : 145;
  return Math.max(stepDelay, animationDuration + CHECKER_ANIMATION_SETTLE_MARGIN_MS);
}

export type AutoPlayScope = "one_game" | "whole_match";
export type AutoPlayTerminalPhase = "GameOver" | "MatchOver" | string;

export function shouldAutoPlayStartAnotherGame(
  phase: AutoPlayTerminalPhase,
  scope: AutoPlayScope,
): boolean {
  return phase === "GameOver" && scope === "whole_match";
}


/** Prevent the computer-turn loop from advancing a live game while a modal workspace is active. */
export function shouldRunComputerTurn(
  vsComputer: boolean,
  autoPlay: boolean,
  hasSnapshot: boolean,
  homeScreenOpen: boolean,
  aiAlreadyRunning: boolean,
  resumePromptOpen: boolean,
  replayActive: boolean,
): boolean {
  return (vsComputer || autoPlay) &&
    hasSnapshot &&
    !homeScreenOpen &&
    !aiAlreadyRunning &&
    !resumePromptOpen &&
    !replayActive;
}


/** A stopped Auto-play cycle must not commit an in-flight turn owned only by Auto-play. */
export function shouldCancelComputerTurnOnAutoPlayStop(
  vsComputer: boolean,
  activeDecisionPlayer: "White" | "Black",
): boolean {
  // In versus-computer mode, Black remains the normal computer opponent even
  // after whole-board Auto-play is stopped; White's turn belongs to the user.
  return !vsComputer || activeDecisionPlayer !== "Black";
}


/** Only cancel before handing control to a human when Black's computer-owned turn is active. */
export function shouldCancelComputerTurnBeforeModeSwitch(
  nextVsComputer: boolean,
  autoPlay: boolean,
  activeDecisionPlayer: "White" | "Black",
): boolean {
  return !nextVsComputer && !autoPlay && activeDecisionPlayer === "Black";
}
