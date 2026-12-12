import { describe, expect, it } from "vitest";
import { shouldAnalyzeTutorChecker, shouldAnalyzeTutorCube } from "../tutorScope";

describe("Tutor help scope", () => {
  it("can limit Tutor to cube decisions without grading checker moves", () => {
    expect(shouldAnalyzeTutorChecker("tutor", "cube")).toBe(false);
    expect(shouldAnalyzeTutorCube("tutor", "cube")).toBe(true);
  });

  it("can limit Tutor to checker moves without starting cube analysis", () => {
    expect(shouldAnalyzeTutorChecker("tutor", "checker")).toBe(true);
    expect(shouldAnalyzeTutorCube("tutor", "checker")).toBe(false);
  });

  it("keeps cube coaching available in both Hints and Tutor modes unless explicitly limited to checker moves", () => {
    expect(shouldAnalyzeTutorChecker("tutor", "all")).toBe(true);
    expect(shouldAnalyzeTutorCube("tutor", "all")).toBe(true);
    expect(shouldAnalyzeTutorCube("hints", "all")).toBe(true);
    expect(shouldAnalyzeTutorCube("hints", "cube")).toBe(true);
    expect(shouldAnalyzeTutorCube("hints", "checker")).toBe(false);
    expect(shouldAnalyzeTutorChecker("hands_off", "all")).toBe(false);
  });
});
