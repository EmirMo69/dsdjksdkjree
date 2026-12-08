export type TutorMode = "hands_off" | "hints" | "tutor";
export type TutorClassification = "None" | "Inaccuracy" | "Mistake" | "Blunder" | "NotClassified" | string;
export type TutorPolicyAction = "commit" | "commit_with_warning";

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
  // Tutor grades the move after it has been committed. A blunder is a warning,
  // never a reason to block the natural game flow or discard a legal move.
  if (!classification || classification === "NotClassified") return "commit";
  return classification === "Blunder" ? "commit_with_warning" : "commit";
}

export function isTutorEvaluationCurrent(startRunId: number, currentRunId: number): boolean {
  return currentRunId === startRunId + 1;
}

/** Match Play Tutor grading must use MET-aware HedgeHog MWC, never GNUbg money-game Equity. */
export function getTutorAnalysisEngine(
  mode: "MatchPlay" | "MoneyGame" | "FreePlay",
  preferredEngine: "auto" | "gnubg" | "heuristic" | "hedgehog",
): "auto" | "gnubg" | "heuristic" | "hedgehog" {
  return mode === "MatchPlay" ? "hedgehog" : preferredEngine;
}

/** Reject Tutor results if the live board or its canonical position changed during analysis. */
export function isTutorPositionCurrent(
  currentOgid: string | null | undefined,
  currentState: unknown,
  expectedOgid: string,
  expectedState: unknown,
): boolean {
  return Boolean(currentOgid) &&
    currentOgid === expectedOgid &&
    JSON.stringify(currentState) === JSON.stringify(expectedState);
}
