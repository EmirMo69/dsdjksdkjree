export type TutorHelpFor = "all" | "checker" | "cube";

export type TutorScopeMode = "hands_off" | "hints" | "tutor";

export function shouldAnalyzeTutorChecker(mode: TutorScopeMode, helpFor: TutorHelpFor): boolean {
  return mode !== "hands_off" && !(mode === "tutor" && helpFor === "cube");
}

export function shouldAnalyzeTutorCube(mode: TutorScopeMode, helpFor: TutorHelpFor): boolean {
  return mode !== "hands_off" && helpFor !== "checker";
}
