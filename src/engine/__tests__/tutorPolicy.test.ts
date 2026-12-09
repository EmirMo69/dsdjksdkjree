import { describe, expect, it } from "vitest";
import { getTutorPolicyAction, isTutorEvaluationCurrent } from "../tutorPolicy";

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
