import { afterEach, describe, expect, it, vi } from "vitest";
import {
  DEFAULT_AI_STEP_DELAY_MS,
  INSTANT_AI_STEP_DELAY_MS,
  canHumanInteractWithBoard,
  canUseManualGameplayShortcut,
  clampAutoPlayDelay,
  createCancellableSleep,
  getAutoPlayStepWaitMs,
  getAutoPlayTiming,
  shouldAutoPlayStartAnotherGame,
} from "../autoPlay";

afterEach(() => {
  vi.useRealTimers();
});

describe("Cancellable AI pacing", () => {
  it("releases a pending AI wait immediately when the turn is cancelled", async () => {
    vi.useFakeTimers();
    const pacing = createCancellableSleep();
    let resolved = false;
    const pending = pacing.sleep(1200).then(() => { resolved = true; });

    expect(vi.getTimerCount()).toBe(1);
    pacing.cancel();
    await pending;

    expect(resolved).toBe(true);
    expect(vi.getTimerCount()).toBe(0);
  });

  it("completes normally after the requested delay", async () => {
    vi.useFakeTimers();
    const pacing = createCancellableSleep();
    let resolved = false;
    const pending = pacing.sleep(250).then(() => { resolved = true; });

    await vi.advanceTimersByTimeAsync(250);
    await pending;
    expect(resolved).toBe(true);
    expect(vi.getTimerCount()).toBe(0);
  });
});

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

describe("Manual gameplay keyboard shortcuts", () => {
  it("blocks roll and undo shortcuts during auto-play", () => {
    expect(canUseManualGameplayShortcut(true)).toBe(false);
  });

  it("keeps manual gameplay shortcuts available outside auto-play", () => {
    expect(canUseManualGameplayShortcut(false)).toBe(true);
  });
});

describe("Manual board input ownership", () => {
  it("allows only the human-controlled seat in versus-computer mode", () => {
    expect(canHumanInteractWithBoard(true, false, "NeedMove", "White")).toBe(true);
    expect(canHumanInteractWithBoard(true, false, "NeedMove", "Black")).toBe(false);
    expect(canHumanInteractWithBoard(true, false, "OpeningRoll", "Black")).toBe(true);
  });

  it("allows both seats in human-versus-human mode", () => {
    expect(canHumanInteractWithBoard(false, false, "NeedMove", "White")).toBe(true);
    expect(canHumanInteractWithBoard(false, false, "NeedMove", "Black")).toBe(true);
  });

  it("disables manual input for both seats and the opening roll during auto-play", () => {
    expect(canHumanInteractWithBoard(true, true, "NeedMove", "White")).toBe(false);
    expect(canHumanInteractWithBoard(true, true, "NeedMove", "Black")).toBe(false);
    expect(canHumanInteractWithBoard(false, true, "OpeningRoll", "White")).toBe(false);
  });
});

describe("Auto-play match scope", () => {
  it("continues after a game only when whole-match scope is selected", () => {
    expect(shouldAutoPlayStartAnotherGame("GameOver", "whole_match")).toBe(true);
    expect(shouldAutoPlayStartAnotherGame("GameOver", "one_game")).toBe(false);
    expect(shouldAutoPlayStartAnotherGame("MatchOver", "whole_match")).toBe(false);
  });
});
