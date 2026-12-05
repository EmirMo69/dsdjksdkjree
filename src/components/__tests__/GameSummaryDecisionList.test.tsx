import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import type { GameSummary } from "../../types/game";
import { GameSummaryDecisionList } from "../GameSummaryDecisionList";

const decisions: GameSummary["decisions"] = [
  {
    turn_index: 8,
    player: "White",
    is_cube_decision: false,
    is_forced: false,
    best_move: "13/10 8/5",
    best_steps: [{ from: 13, to: 10, hit: false }, { from: 8, to: 5, hit: false }],
    played_move: "13/8",
    best_equity: 0.12,
    played_equity: -0.08,
    equity_loss_emg: 0.2,
    error_class: "Mistake",
  },
  {
    turn_index: 9,
    player: "Black",
    is_cube_decision: true,
    is_forced: false,
    best_move: "Take",
    best_steps: null,
    played_move: "Pass",
    best_equity: 0.04,
    played_equity: -0.3,
    equity_loss_emg: 0.34,
    error_class: "Blunder",
  },
];

describe("GameSummaryDecisionList", () => {
  it("opens the matching review callback for checker and cube decisions", () => {
    const onReviewDecision = vi.fn();
    render(<GameSummaryDecisionList decisions={decisions} onReviewDecision={onReviewDecision} />);

    fireEvent.click(screen.getByRole("button", { name: "نمایش موقعیت نوبت 8" }));
    expect(onReviewDecision).toHaveBeenCalledWith(decisions[0]);

    fireEvent.click(screen.getByRole("button", { name: "نمایش موقعیت نوبت 9" }));
    expect(onReviewDecision).toHaveBeenCalledWith(decisions[1]);
  });

  it("labels a best-move replay differently from a cube-decision replay", () => {
    render(<GameSummaryDecisionList decisions={decisions} onReviewDecision={() => {}} />);
    expect(screen.getByText("نمایش موقعیت و حرکت پیشنهادی")).toBeTruthy();
    expect(screen.getByText("نمایش موقعیت تصمیم مکعب")).toBeTruthy();
  });
});
