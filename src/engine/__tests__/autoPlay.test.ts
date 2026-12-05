import { describe, expect, it } from "vitest";
import {
  DEFAULT_AI_STEP_DELAY_MS,
  INSTANT_AI_STEP_DELAY_MS,
  clampAutoPlayDelay,
  getAutoPlayStepWaitMs,
  getAutoPlayTiming,
  shouldAutoPlayStartAnotherGame,
} from "../autoPlay";

describe("Auto-play timing", () => {
  it("uses responsive defaults and clamps saved or interactive values", () => {
    expect(DEFAULT_AI_STEP_DELAY_MS).toBe(140);
    expect(INSTANT_AI_STEP_DELAY_MS).toBe(80);
    expect(clampAutoPlayDelay(40)).toBe(80);
    expect(clampAutoPlayDelay(100)).toBe(100);
    expect(clampAutoPlayDelay(1100)).toBe(1100);
    expect(clampAutoPlayDelay(9999)).toBe(2500);
    expect(clampAutoPlayDelay(Number.NaN)).toBe(DEFAULT_AI_STEP_DELAY_MS);
  });

  it("does not add artificial waits before dice, engine thinking, or after the final checker", () => {
    expect(getAutoPlayTiming(DEFAULT_AI_STEP_DELAY_MS)).toEqual({
      roll: 0,
      think: 0,
      step: 140,
      end: 0,
      decision: 150,
    });
  });

  it("keeps checker pacing and decision feedback adjustable", () => {
    const quick = getAutoPlayTiming(140);
    const slow = getAutoPlayTiming(1800);
    expect(slow.step).toBeGreaterThan(quick.step);
    expect(slow.decision).toBeGreaterThan(quick.decision);
  });
});

describe("AI checker animation pacing", () => {
  it("waits for the default checker animation even in instant AI mode", () => {
    expect(getAutoPlayStepWaitMs(80, 145)).toBe(185);
  });

  it("respects a longer user-selected animation duration", () => {
    expect(getAutoPlayStepWaitMs(140, 600)).toBe(640);
  });

  it("preserves a slower requested AI pace when it exceeds animation duration", () => {
    expect(getAutoPlayStepWaitMs(400, 145)).toBe(400);
  });

  it("uses safe defaults for invalid timing values", () => {
    expect(getAutoPlayStepWaitMs(Number.NaN, Number.NaN)).toBe(185);
  });
});

describe("Auto-play match scope", () => {
  it("continues after a game only when whole-match scope is selected", () => {
    expect(shouldAutoPlayStartAnotherGame("GameOver", "whole_match")).toBe(true);
    expect(shouldAutoPlayStartAnotherGame("GameOver", "one_game")).toBe(false);
    expect(shouldAutoPlayStartAnotherGame("MatchOver", "whole_match")).toBe(false);
  });
});
