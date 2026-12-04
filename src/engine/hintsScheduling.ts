export type TutorModeForScheduling = "hands_off" | "hints" | "tutor";

export function shouldDeferHintsUntilAiIdle(
  aiRunning: boolean,
  isAiThinking: boolean,
): boolean {
  // A mode toggle must not release a worker that is already executing an AI task.
  return aiRunning || isAiThinking;
}

export function shouldCancelHintsForUserMove(
  tutorMode: TutorModeForScheduling,
  isTutorAnalyzing: boolean,
  pendingStepCount: number,
): boolean {
  return tutorMode === "hints" && isTutorAnalyzing && pendingStepCount > 0;
}
