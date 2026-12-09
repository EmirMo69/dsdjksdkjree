import { describe, expect, it } from "vitest";
import { shouldCancelComputerTurnOnAutoPlayStop, shouldRunComputerTurn } from "./autoPlay";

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
