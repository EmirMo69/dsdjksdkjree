import { describe, expect, it } from "vitest";
import { getDeferredTutorOutcome, getTutorPolicyAction, isTutorEvaluationCurrent, shouldShowTutorBestMoveArrows } from "../tutorPolicy";

describe("getTutorPolicyAction", () => {
  it("keeps Hands-off completely advisory-free regardless of evaluation", () => {
    expect(getTutorPolicyAction("hands_off", "Blunder")).toBe("commit");
    expect(getTutorPolicyAction("hands_off", null)).toBe("commit");
  });

  it.each(["Inaccuracy", "Mistake", "Blunder"] as const)(
    "warns before commit in Hints without blocking %s",
    (classification) => {
      expect(getTutorPolicyAction("hints", classification)).toBe("commit_with_warning");
    },
  );

  it.each(["None", "NotClassified", null] as const)(
    "does not warn for an ordinary or unavailable Hints evaluation (%s)",
    (classification) => {
      expect(getTutorPolicyAction("hints", classification)).toBe("commit");
    },
  );

  it("holds mistakes and blunders in Tutor by default, but not inaccuracies", () => {
    expect(getTutorPolicyAction("tutor", "Mistake")).toBe("block_with_warning");
    expect(getTutorPolicyAction("tutor", "Blunder")).toBe("block_with_warning");
    expect(getTutorPolicyAction("tutor", "Inaccuracy")).toBe("commit");
    expect(getTutorPolicyAction("tutor", "None")).toBe("commit");
  });

  it("supports the HedgeHog blunders-only hold threshold", () => {
    expect(getTutorPolicyAction("tutor", "Mistake", "blunders")).toBe("commit");
    expect(getTutorPolicyAction("tutor", "Blunder", "blunders")).toBe("block_with_warning");
  });

  it("never blocks when an evaluation is unavailable or unclassified", () => {
    expect(getTutorPolicyAction("tutor", null)).toBe("commit");
    expect(getTutorPolicyAction("tutor", "NotClassified")).toBe("commit");
  });
});
describe("isTutorEvaluationCurrent", () => {
  it("accepts only the evaluation that owns the next run id", () => {
    expect(isTutorEvaluationCurrent(10, 11)).toBe(true);
    expect(isTutorEvaluationCurrent(10, 10)).toBe(false);
    expect(isTutorEvaluationCurrent(10, 12)).toBe(false);
  });
});

describe("getDeferredTutorOutcome", () => {
  it("discards results when the staged position changed", () => {
    expect(getDeferredTutorOutcome(false, "Blunder")).toBe("discard");
  });

  it("holds classified Mistakes and Blunders for explicit review", () => {
    expect(getDeferredTutorOutcome(true, "Mistake")).toBe("warn");
    expect(getDeferredTutorOutcome(true, "Blunder")).toBe("warn");
  });

  it("requires a second confirmation for clean, unclassified, or unavailable analysis", () => {
    expect(getDeferredTutorOutcome(true, "Inaccuracy")).toBe("confirm_again");
    expect(getDeferredTutorOutcome(true, "None")).toBe("confirm_again");
    expect(getDeferredTutorOutcome(true, "NotClassified")).toBe("confirm_again");
    expect(getDeferredTutorOutcome(true, null)).toBe("confirm_again");
  });

  it("honors the Blunders-only Tutor threshold", () => {
    expect(getDeferredTutorOutcome(true, "Mistake", "blunders")).toBe("confirm_again");
    expect(getDeferredTutorOutcome(true, "Blunder", "blunders")).toBe("warn");
  });
});


describe("getDeferredTutorOutcome", () => {
  it("discards deferred analysis after the live position changes", () => {
    expect(getDeferredTutorOutcome(false, "Blunder")).toBe("discard");
  });

  it("shows a Tutor warning when the selected hold threshold is reached", () => {
    expect(getDeferredTutorOutcome(true, "Mistake", "errors")).toBe("warn");
    expect(getDeferredTutorOutcome(true, "Blunder", "blunders")).toBe("warn");
  });

  it("requires the player to confirm again for a clean, below-threshold, or unavailable result", () => {
    expect(getDeferredTutorOutcome(true, "Inaccuracy", "errors")).toBe("confirm_again");
    expect(getDeferredTutorOutcome(true, "Mistake", "blunders")).toBe("confirm_again");
    expect(getDeferredTutorOutcome(true, null, "errors")).toBe("confirm_again");
  });
});


describe("shouldShowTutorBestMoveArrows", () => {
  it("shows the best-move arrows automatically for a held Tutor warning", () => {
    expect(shouldShowTutorBestMoveArrows("tutor", true, false)).toBe(true);
  });

  it("keeps the explicit Hint toggle in Hints mode", () => {
    expect(shouldShowTutorBestMoveArrows("hints", true, false)).toBe(false);
    expect(shouldShowTutorBestMoveArrows("hints", true, true)).toBe(true);
  });

  it("never shows warning arrows without a current warning", () => {
    expect(shouldShowTutorBestMoveArrows("tutor", false, false)).toBe(false);
  });
});
