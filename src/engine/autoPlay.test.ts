import { describe, expect, it } from "vitest";
import { shouldRunComputerTurn } from "./autoPlay";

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
