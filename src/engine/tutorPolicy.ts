export type TutorMode = "hands_off" | "hints" | "tutor";
export type TutorClassification = "None" | "Inaccuracy" | "Mistake" | "Blunder" | "NotClassified" | string;
export type TutorPolicyAction = "commit" | "commit_with_warning" | "block_with_warning" | "block_unclassified";

export function getTutorPolicyAction(
  mode: TutorMode,
  classification: TutorClassification | null | undefined,
): TutorPolicyAction {
  if (mode === "hands_off") return "commit";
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
