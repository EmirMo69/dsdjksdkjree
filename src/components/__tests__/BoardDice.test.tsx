import React from "react";
import { describe, expect, it, vi } from "vitest";
import { fireEvent, render, screen } from "@testing-library/react";
import { BoardDice } from "../BoardDice";

const baseProps = {
  dice: { d1: 3, d2: 1 },
  turn: "White" as const,
  phase: "NeedMove" as const,
  diceOrder: [3, 1] as [number, number],
  dieStates: [1, 0] as [number, number],
  onSwapDice: vi.fn(),
  onConfirmMove: vi.fn(),
};

describe("BoardDice context menu", () => {
  it("swaps dice and stops propagation when swapping is available", () => {
    const onBoardContextMenu = vi.fn();
    const onSwapDice = vi.fn();
    render(
      <div onContextMenu={onBoardContextMenu}>
        <BoardDice {...baseProps} canSwap onSwapDice={onSwapDice} canConfirm={false} />
      </div>,
    );

    fireEvent.contextMenu(screen.getByLabelText("Right die value 1"));

    expect(onSwapDice).toHaveBeenCalledTimes(1);
    expect(onBoardContextMenu).not.toHaveBeenCalled();
  });

  // A completed move cannot swap dice; its right-click must reach Board's whole-turn undo handler.
  it("lets a completed move's context menu bubble to the board undo handler", () => {
    const onBoardContextMenu = vi.fn();
    const onSwapDice = vi.fn();
    render(
      <div onContextMenu={onBoardContextMenu}>
        <BoardDice {...baseProps} canSwap={false} onSwapDice={onSwapDice} canConfirm />
      </div>,
    );

    fireEvent.contextMenu(screen.getByLabelText("Left die value 3"));

    expect(onSwapDice).not.toHaveBeenCalled();
    expect(onBoardContextMenu).toHaveBeenCalledTimes(1);
  });
});
