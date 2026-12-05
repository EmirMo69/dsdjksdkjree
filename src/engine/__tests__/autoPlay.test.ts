import { describe, expect, it } from "vitest";
import { DEFAULT_AI_STEP_DELAY_MS, INSTANT_AI_STEP_DELAY_MS, clampAutoPlayDelay, getAutoPlayTiming, shouldAutoPlayStartAnotherGame } from "../autoPlay";

describe("Auto-play timing", () => {
  it("clamps the requested step delay to a safe learning range", () => {
    expect(DEFAULT_AI_STEP_DELAY_MS).toBe(400);
    expect(INSTANT_AI_STEP_DELAY_MS).toBe(250);
    expect(clampAutoPlayDelay(100)).toBe(250);
    expect(clampAutoPlayDelay(1100)).toBe(1100);
    expect(clampAutoPlayDelay(9999)).toBe(2500);
    expect(clampAutoPlayDelay(Number.NaN)).toBe(DEFAULT_AI_STEP_DELAY_MS);
  });

  it("keeps every visible stage slower when the learner asks for more time", () => {
    const quick = getAutoPlayTiming(400);
    const slow = getAutoPlayTiming(1800);
    expect(slow.roll).toBeGreaterThan(quick.roll);
    expect(slow.think).toBeGreaterThan(quick.think);
    expect(slow.step).toBeGreaterThan(quick.step);
    expect(slow.end).toBeGreaterThan(quick.end);
    expect(slow.decision).toBeGreaterThan(quick.decision);
  });
});

describe("Auto-play match scope", () => {
  it("continues after a game only when whole-match scope is selected", () => {
    expect(shouldAutoPlayStartAnotherGame("GameOver", "whole_match")).toBe(true);
    expect(shouldAutoPlayStartAnotherGame("GameOver", "one_game")).toBe(false);
    expect(shouldAutoPlayStartAnotherGame("MatchOver", "whole_match")).toBe(false);
  });
});
