import { describe, expect, it, vi } from "vitest";
import { createCancellableSleep, shouldAutoPlayStartAnotherGame, shouldCancelComputerTurnBeforeModeSwitch, shouldCancelComputerTurnOnAutoPlayStop, shouldRunComputerTurn } from "./autoPlay";

describe("shouldRunComputerTurn", () => {
  const activeGame = [true, false, true, false, false, false, false] as const;

  it("allows the computer to act during an active game", () => {
    expect(shouldRunComputerTurn(...activeGame)).toBe(true);
  });

  it("pauses computer turns while Home is open", () => {
    expect(shouldRunComputerTurn(true, false, true, true, false, false, false)).toBe(false);
  });

  it("keeps the existing guards for missing snapshots, active workers, resume prompts and replay", () => {
    expect(shouldRunComputerTurn(false, false, true, false, false, false, false)).toBe(false);
    expect(shouldRunComputerTurn(true, false, false, false, false, false, false)).toBe(false);
    expect(shouldRunComputerTurn(true, false, true, false, true, false, false)).toBe(false);
    expect(shouldRunComputerTurn(true, false, true, false, false, true, false)).toBe(false);
    expect(shouldRunComputerTurn(true, false, true, false, false, false, true)).toBe(false);
  });

  it("allows explicit Auto-play even when versus-computer mode is off", () => {
    expect(shouldRunComputerTurn(false, true, true, false, false, false, false)).toBe(true);
  });

  it("does not start a replacement AI cycle while an AI cycle cancellation is pending", () => {
    expect(shouldRunComputerTurn(false, true, true, false, false, false, false, true)).toBe(false);
  });
});


describe("shouldCancelComputerTurnOnAutoPlayStop", () => {
  it("cancels a turn owned by Auto-play in two-player mode", () => {
    expect(shouldCancelComputerTurnOnAutoPlayStop(false, "White")).toBe(true);
    expect(shouldCancelComputerTurnOnAutoPlayStop(false, "Black")).toBe(true);
  });

  it("preserves the normal Black computer-opponent turn when Auto-play stops", () => {
    expect(shouldCancelComputerTurnOnAutoPlayStop(true, "Black")).toBe(false);
    expect(shouldCancelComputerTurnOnAutoPlayStop(true, "White")).toBe(true);
  });
});


describe("shouldCancelComputerTurnBeforeModeSwitch", () => {
  it("cancels the computer-owned Black turn before handing it to a human", () => {
    expect(shouldCancelComputerTurnBeforeModeSwitch(false, false, "Black")).toBe(true);
  });

  it("does not cancel a human White turn or a turn while whole-board Auto-play remains active", () => {
    expect(shouldCancelComputerTurnBeforeModeSwitch(false, false, "White")).toBe(false);
    expect(shouldCancelComputerTurnBeforeModeSwitch(false, true, "Black")).toBe(false);
  });

  it("does not cancel when enabling the computer opponent", () => {
    expect(shouldCancelComputerTurnBeforeModeSwitch(true, false, "Black")).toBe(false);
  });
});


describe("Auto-play lifecycle boundaries", () => {
  it("starts another game only for whole-match Auto-play after GameOver", () => {
    expect(shouldAutoPlayStartAnotherGame("GameOver", "whole_match")).toBe(true);
    expect(shouldAutoPlayStartAnotherGame("GameOver", "one_game")).toBe(false);
    expect(shouldAutoPlayStartAnotherGame("MatchOver", "whole_match")).toBe(false);
  });

  it("releases every pending pacing wait immediately when the run is cancelled", async () => {
    vi.useFakeTimers();
    try {
      const pacing = createCancellableSleep();
      let firstFinished = false;
      let secondFinished = false;
      const first = pacing.sleep(2_000).then(() => { firstFinished = true; });
      const second = pacing.sleep(5_000).then(() => { secondFinished = true; });

      pacing.cancel();
      await Promise.all([first, second]);

      expect(firstFinished).toBe(true);
      expect(secondFinished).toBe(true);
      expect(vi.getTimerCount()).toBe(0);
    } finally {
      vi.useRealTimers();
    }
  });

  it("does not leave a cancelled pacing wait pending when cancellation is repeated", async () => {
    vi.useFakeTimers();
    try {
      const pacing = createCancellableSleep();
      const pending = pacing.sleep(1_000);
      pacing.cancel();
      pacing.cancel();
      await expect(pending).resolves.toBeUndefined();
      expect(vi.getTimerCount()).toBe(0);
    } finally {
      vi.useRealTimers();
    }
  });
});
