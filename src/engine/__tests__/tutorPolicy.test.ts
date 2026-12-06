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

  it("blocks only a Blunder in Tutor", () => {
    expect(getTutorPolicyAction("tutor", "Blunder")).toBe("block_with_warning");
    expect(getTutorPolicyAction("tutor", "Mistake")).toBe("commit");
    expect(getTutorPolicyAction("tutor", "Inaccuracy")).toBe("commit");
    expect(getTutorPolicyAction("tutor", "None")).toBe("commit");
  });

  it("keeps Match Play Tutor usable with an explicit MWC warning instead of applying Equity grades", () => {
    expect(getTutorPolicyAction("tutor", "NotClassified", "افت MWC")).toBe("commit_with_warning");
    expect(getTutorPolicyAction("tutor", "Blunder", "افت MWC")).toBe("commit_with_warning");
  });

  it("still fails closed for unavailable evaluations and unclassified non-MWC scores", () => {
    expect(getTutorPolicyAction("tutor", null)).toBe("block_unclassified");
    expect(getTutorPolicyAction("tutor", "NotClassified")).toBe("block_unclassified");
    expect(getTutorPolicyAction("tutor", "NotClassified", "افت Equity")).toBe("block_unclassified");
  });
});

describe("isTutorEvaluationCurrent", () => {
  it("accepts only the evaluation that owns the next run id", () => {
    expect(isTutorEvaluationCurrent(10, 11)).toBe(true);
    expect(isTutorEvaluationCurrent(10, 10)).toBe(false);
    expect(isTutorEvaluationCurrent(10, 12)).toBe(false);
  });
});
