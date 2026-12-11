export type TutorModeForScheduling = "hands_off" | "hints" | "tutor";

export interface TutorMoveStep { from: number; to: number; hit: boolean; }
export interface TutorLegalMove { steps: TutorMoveStep[]; }

export function isCompleteLegalMove(steps: readonly TutorMoveStep[], legalMoves: readonly TutorLegalMove[]): boolean {
  if (steps.length === 0) return false;
  return legalMoves.some((candidate) =>
    candidate.steps.length === steps.length &&
    candidate.steps.every((step, index) =>
      step.from === steps[index].from &&
      step.to === steps[index].to &&
      Boolean(step.hit) === Boolean(steps[index].hit)
    )
  );
}

export function shouldDeferHintsUntilAiIdle(
  aiRunning: boolean,
  isAiThinking: boolean,
): boolean {
  // A mode toggle must not release a worker that is already executing an AI task.
  return aiRunning || isAiThinking;
}

export type DeferredHintsOutcome = "discard" | "unavailable" | "warn" | "ready_to_confirm";

export function getDeferredHintsOutcome(
  mode: TutorModeForScheduling,
  isPositionCurrent: boolean,
  classification: string | null | undefined,
): DeferredHintsOutcome {
  if (mode !== "hints" || !isPositionCurrent) return "discard";
  if (classification == null) return "unavailable";
  return classification === "Inaccuracy" || classification === "Mistake" || classification === "Blunder"
    ? "warn"
    : "ready_to_confirm";
}

export function shouldCancelHintsForUserMove(
  tutorMode: TutorModeForScheduling,
  isTutorAnalyzing: boolean,
  pendingStepCount: number,
  hasPendingHint = false,
): boolean {
  return tutorMode === "hints" && (isTutorAnalyzing || hasPendingHint) && pendingStepCount > 0;
}
