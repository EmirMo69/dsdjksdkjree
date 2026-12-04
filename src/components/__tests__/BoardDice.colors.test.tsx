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
  canConfirm: false,
  onSwapDice: () => {},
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


  it("never exposes manual dice editing controls on the live board", () => {
    render(<BoardDice {...baseProps} turn="White" />);
    expect(screen.getAllByRole("button")).toHaveLength(2);
    expect(screen.queryByLabelText(/change die|edit die|manual dice/i)).toBeNull();
  });

  it("keeps opening-roll dice split between Black left and White right", () => {
    const { container } = render(<BoardDice {...baseProps} turn="White" phase="OpeningRoll" />);
    const overlays = container.querySelectorAll(".board-dice-overlay");
    expect(overlays).toHaveLength(2);
    expect(overlays[0].classList.contains("dice-side-left")).toBe(true);
    expect(overlays[1].classList.contains("dice-side-right")).toBe(true);
    expect(screen.getByLabelText("Black opening die 5").classList.contains("die-btn-black")).toBe(true);
    expect(screen.getByLabelText("White opening die 3").classList.contains("die-btn-white")).toBe(true);
  });
});
