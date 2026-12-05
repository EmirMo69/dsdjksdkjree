import { describe, expect, it } from "vitest";
import {
  DEFAULT_CHECKER_ANIMATION_DURATION_MS,
  clampCheckerAnimationDuration,
  parseCheckerAnimationDuration,
} from "../boardAnimation";

describe("checker animation duration", () => {
  it("uses a learning-friendly default when no preference exists", () => {
    expect(parseCheckerAnimationDuration(null)).toBe(DEFAULT_CHECKER_ANIMATION_DURATION_MS);
  });

  it("restores only finite saved values within the supported range", () => {
    expect(parseCheckerAnimationDuration("420")).toBe(420);
    expect(parseCheckerAnimationDuration("not-a-number")).toBe(DEFAULT_CHECKER_ANIMATION_DURATION_MS);
    expect(parseCheckerAnimationDuration("80")).toBe(DEFAULT_CHECKER_ANIMATION_DURATION_MS);
    expect(parseCheckerAnimationDuration("900")).toBe(DEFAULT_CHECKER_ANIMATION_DURATION_MS);
  });

  it("clamps and snaps interactive values to the slider range", () => {
    expect(clampCheckerAnimationDuration(80)).toBe(120);
    expect(clampCheckerAnimationDuration(619)).toBe(600);
    expect(clampCheckerAnimationDuration(333)).toBe(340);
    expect(clampCheckerAnimationDuration(Number.NaN)).toBe(DEFAULT_CHECKER_ANIMATION_DURATION_MS);
  });
});
