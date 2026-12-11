export type TutorMode = "hands_off" | "hints" | "tutor";
export type TutorClassification = "None" | "Inaccuracy" | "Mistake" | "Blunder" | "NotClassified" | string;
export type TutorPolicyAction = "commit" | "commit_with_warning" | "block_with_warning";
export type TutorHoldFrom = "errors" | "blunders";

export function getTutorPolicyAction(
  mode: TutorMode,
  classification: TutorClassification | null | undefined,
  holdFrom: TutorHoldFrom = "errors",
): TutorPolicyAction {
  if (mode === "hands_off") return "commit";
  if (mode === "hints") {
    return classification === "Inaccuracy" || classification === "Mistake" || classification === "Blunder"
      ? "commit_with_warning"
      : "commit";
  }

  // HedgeHog holds only a classified error. Missing analysis is not evidence
  // that a legal move is bad, so it must never freeze the game.
  if (!classification || classification === "NotClassified" || classification === "None") return "commit";
  if (holdFrom === "blunders") {
    return classification === "Blunder" ? "block_with_warning" : "commit";
  }
  return classification === "Mistake" || classification === "Blunder"
    ? "block_with_warning"
    : "commit";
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

export type DeferredTutorOutcome = "discard" | "warn" | "confirm_again";

/** Deferred Tutor analysis must never silently register a staged move. */
export function getDeferredTutorOutcome(
  stillBeforeCommit: boolean,
  classification: TutorClassification | null | undefined,
  holdFrom: TutorHoldFrom = "errors",
): DeferredTutorOutcome {
  if (!stillBeforeCommit) return "discard";
  return getTutorPolicyAction("tutor", classification, holdFrom) === "block_with_warning"
    ? "warn"
    : "confirm_again";
}


/** Tutor warnings surface the best-move arrows immediately; Hints keeps its explicit toggle. */
export function shouldShowTutorBestMoveArrows(
  mode: TutorMode,
  warningExists: boolean,
  manuallyRequested: boolean,
): boolean {
  return warningExists && (mode === "tutor" || manuallyRequested);
}
