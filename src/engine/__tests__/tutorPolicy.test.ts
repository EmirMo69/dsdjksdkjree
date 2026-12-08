import { describe, expect, it } from "vitest";
import { getTutorPolicyAction, isTutorEvaluationCurrent } from "../tutorPolicy";

describe("getTutorPolicyAction", () => {
  it("keeps Hands-off completely advisory-free regardless of evaluation", () => {
    expect(getTutorPolicyAction("hands_off", "Blunder")).toBe("commit");
    expect(getTutorPolicyAction("hands_off", null)).toBe("commit");
  });

  it.each(["Inaccuracy", "Mistake", "Blunder"] as const)(
    "allows the move to commit in Hints while requesting a warning for %s",
    (classification) => {
      expect(getTutorPolicyAction("hints", classification)).toBe("commit_with_warning");
    },
  );

  it.each(["None", "NotClassified", null] as const)(
    "does not block an ordinary or unavailable Hints evaluation (%s)",
    (classification) => {
      expect(getTutorPolicyAction("hints", classification)).toBe("commit");
    },
  );

  it("commits every legal move in Tutor and warns after a Blunder", () => {
    expect(getTutorPolicyAction("tutor", "Blunder")).toBe("commit_with_warning");
    expect(getTutorPolicyAction("tutor", "Mistake")).toBe("commit");
    expect(getTutorPolicyAction("tutor", "Inaccuracy")).toBe("commit");
    expect(getTutorPolicyAction("tutor", "None")).toBe("commit");
  });

  it("keeps Match Play Tutor usable with an explicit MWC warning instead of applying Equity grades", () => {
    expect(getTutorPolicyAction("tutor", "NotClassified", "افت MWC")).toBe("commit_with_warning");
    expect(getTutorPolicyAction("tutor", "Blunder", "افت MWC")).toBe("commit_with_warning");
  });

  it("does not block a committed move when evaluation is unavailable or unclassified", () => {
    expect(getTutorPolicyAction("tutor", null)).toBe("commit");
    expect(getTutorPolicyAction("tutor", "NotClassified")).toBe("commit");
    expect(getTutorPolicyAction("tutor", "NotClassified", "افت Equity")).toBe("commit");
  });
});

describe("isTutorEvaluationCurrent", () => {
  it("accepts only the evaluation that owns the next run id", () => {
    expect(isTutorEvaluationCurrent(10, 11)).toBe(true);
    expect(isTutorEvaluationCurrent(10, 10)).toBe(false);
    expect(isTutorEvaluationCurrent(10, 12)).toBe(false);
  });
});
