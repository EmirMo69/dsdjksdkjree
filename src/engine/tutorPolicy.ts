export type TutorMode = "hands_off" | "hints" | "tutor";
export type TutorClassification = "None" | "Inaccuracy" | "Mistake" | "Blunder" | "NotClassified" | string;
export type TutorPolicyAction = "commit" | "commit_with_warning" | "block_with_warning" | "block_unclassified";

export function getTutorPolicyAction(
  mode: TutorMode,
  classification: TutorClassification | null | undefined,
  scoreLabel?: string | null,
): TutorPolicyAction {
  if (mode === "hands_off") return "commit";
  // MWC is a valid Match Play metric, but its loss is not classified with
  // money-game Equity thresholds. Keep Tutor active without inventing a grade.
  if (mode === "tutor" && scoreLabel === "افت MWC") return "commit_with_warning";
  if (mode === "hints") {
    return classification === "Inaccuracy" || classification === "Mistake" || classification === "Blunder"
      ? "commit_with_warning"
      : "commit";
  }
  if (!classification || classification === "NotClassified") return "block_unclassified";
  return classification === "Blunder" ? "block_with_warning" : "commit";
}

export function isTutorEvaluationCurrent(startRunId: number, currentRunId: number): boolean {
  return currentRunId === startRunId + 1;
}
