import React from "react";
import { afterEach, describe, expect, it } from "vitest";
import { cleanup, render, screen } from "@testing-library/react";
import { BoardDice } from "../BoardDice";

afterEach(() => cleanup());

const baseProps = {
  dice: { d1: 3, d2: 5 },
  phase: "NeedMove" as const,
  diceOrder: [3, 5] as [number, number],
  dieStates: [0, 0] as [number, number],
  canSwap: true,
  canEdit: false,
  canConfirm: false,
  onSwapDice: () => {},
  onChangeDice: () => {},
  onConfirmMove: () => {},
};

describe("player-specific dice colors and placement", () => {
  it("shows White dice on the right with the light style", () => {
    const { container } = render(<BoardDice {...baseProps} turn="White" />);
    const overlay = container.querySelector(".board-dice-overlay");
    expect(overlay?.classList.contains("dice-side-right")).toBe(true);
    expect(screen.getByLabelText("Left die value 3").classList.contains("die-btn-white")).toBe(true);
    expect(screen.getByLabelText("Right die value 5").classList.contains("die-btn-white")).toBe(true);
    expect(screen.getByLabelText("Left die value 3").classList.contains("die-btn-black")).toBe(false);
  });

  it("shows Black dice on the left with the dark style", () => {
    const { container } = render(<BoardDice {...baseProps} turn="Black" />);
    const overlay = container.querySelector(".board-dice-overlay");
    expect(overlay?.classList.contains("dice-side-left")).toBe(true);
    expect(screen.getByLabelText("Left die value 3").classList.contains("die-btn-black")).toBe(true);
    expect(screen.getByLabelText("Right die value 5").classList.contains("die-btn-black")).toBe(true);
    expect(screen.getByLabelText("Left die value 3").classList.contains("die-btn-white")).toBe(false);
  });

  it("keeps opening-roll dice split between Black left and White right", () => {
    render(<BoardDice {...baseProps} turn="White" phase="OpeningRoll" />);
    expect(screen.getByLabelText("Black opening die 5").classList.contains("die-btn-black")).toBe(true);
    expect(screen.getByLabelText("White opening die 3").classList.contains("die-btn-white")).toBe(true);
  });
});
