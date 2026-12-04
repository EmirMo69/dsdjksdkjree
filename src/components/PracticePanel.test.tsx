import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { PracticePanel } from "./PracticePanel";
import { answerPracticeCard, type PracticeCard } from "../engine/practice";
import type { MatchSnapshot, MatchState } from "../types/game";

const { invokeMock } = vi.hoisted(() => ({ invokeMock: vi.fn() }));

vi.mock("@tauri-apps/api/core", () => ({ invoke: invokeMock }));
vi.mock("./Board", () => ({
  Board: (props: { matchId?: string; interactiveTurn?: boolean; onPlayMove: (steps: Array<{ from: number; to: number; hit: boolean }>) => Promise<boolean> | boolean }) =>
    props.interactiveTurn
      ? <button type="button" data-testid="practice-board-action" onClick={() => void props.onPlayMove([{ from: 24, to: 18, hit: false }])}>ثبت حرکت روی تخته</button>
      : <div data-testid="static-practice-board" data-match-id={props.matchId} />,
}));

const board = { points: Array(24).fill(0), bar: [0, 0] as [number, number], off: [0, 0] as [number, number] };
const bestSteps = [{ from: 24, to: 18, hit: false }];

function makeCard(): PracticeCard {
  const positionState = {
    id: "original-match",
    mode: "Money",
    target_score: 0,
    score: [0, 0],
    is_crawford: false,
    crawford_used: false,
    jacoby: false,
    beaver: false,
    turn: "White",
    phase: "NeedMove",
    dice: { d1: 6, d2: 1 },
    board,
    cube: { value: 1, owner: null, offered_by: null },
    game_number: 1,
    turn_index: 4,
    move_history: [],
    last_game_winner: null,
    resignation_offer: null,
  } as unknown as MatchState;

  return {
    id: "practice-card-1",
    positionKey: "position-1",
    sourceMatchId: "original-match",
    gameNumber: 1,
    turnIndex: 4,
    player: "White",
    kind: "checker",
    bestAction: "24/18 13/12",
    playedAction: "24/23 13/7",
    equityLoss: 0.18,
    errorClass: "Blunder",
    board,
    bestSteps,
    explanationFa: "حرکت برتر خانهٔ مهمی را حفظ می‌کند.",
    dice: { d1: 6, d2: 1 },
    cubeContext: null,
    positionState,
    dueAt: 0,
    box: 0,
    attempts: 0,
    correctAnswers: 0,
    lastAnsweredAt: null,
    mastered: false,
  };
}

function snapshot(state: MatchState): MatchSnapshot {
  return {
    state,
    xgid: "test-xgid",
    pip_white: 167,
    pip_black: 167,
    can_double: false,
    legal_moves: [],
  };
}

describe("PracticePanel interactive checker practice", () => {
  beforeEach(() => {
    invokeMock.mockReset();
  });

  it("plays on a practice-only board and grades by resulting position", async () => {
    const card = makeCard();
    const startingSnapshot = snapshot(card.positionState!);
    const resultingSnapshot = snapshot({
      ...card.positionState!,
      board: { ...board, points: [1, ...Array(23).fill(0)] },
    });
    invokeMock
      .mockResolvedValueOnce(startingSnapshot)
      .mockResolvedValueOnce(resultingSnapshot)
      .mockResolvedValueOnce(resultingSnapshot);
    const onAnswer = vi.fn((currentCard: PracticeCard, selectedAction: string) =>
      answerPracticeCard(currentCard, selectedAction, 1_798_800_000_000),
    );

    render(<PracticePanel cards={[card]} onAnswer={onAnswer} onReplayPosition={vi.fn()} onClose={vi.fn()} />);

    const action = await screen.findByTestId("practice-board-action");
    expect(screen.queryByTestId("static-practice-board")).toBeNull();
    expect(action).toBeTruthy();

    fireEvent.click(action);

    await waitFor(() => expect(onAnswer).toHaveBeenCalledWith(card, card.bestAction));
    expect(invokeMock.mock.calls.map(([name]) => name)).toEqual([
      "get_practice_snapshot",
      "apply_transcribe_move",
      "apply_transcribe_move",
    ]);
    expect(invokeMock.mock.calls[0][1]).toEqual({ position: card.positionState });
    expect(invokeMock.mock.calls[1][1].positionBefore).toEqual(card.positionState);
    expect(invokeMock.mock.calls[2][1].steps).toEqual(card.bestSteps);
    expect(screen.getByText("انتخاب درست بود")).toBeTruthy();
    expect(screen.getByText("اشتباه فاحش")).toBeTruthy();
  });

  it("falls back to answer choices if an old position cannot be loaded", async () => {
    const card = makeCard();
    invokeMock.mockRejectedValueOnce(new Error("legacy position unavailable"));
    const onAnswer = vi.fn((currentCard: PracticeCard, selectedAction: string) =>
      answerPracticeCard(currentCard, selectedAction, 1_798_800_000_000),
    );

    render(<PracticePanel cards={[card]} onAnswer={onAnswer} onReplayPosition={vi.fn()} onClose={vi.fn()} />);

    expect(await screen.findByRole("alert")).toBeTruthy();
    expect(screen.getByTestId("static-practice-board").getAttribute("data-match-id")).toBe("original-match");
    fireEvent.click(screen.getByRole("button", { name: /24\/18 13\/12/ }));
    expect(onAnswer).toHaveBeenCalledWith(card, card.bestAction);
  });
});
