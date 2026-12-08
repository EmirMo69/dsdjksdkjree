import React from "react";
import { afterEach, beforeAll, describe, expect, it, vi } from "vitest";
import { act, cleanup, fireEvent, render, screen } from "@testing-library/react";
import { Board, getGreedyBearOffStep, getVisibleCheckerCount } from "../Board";
import type { Board as BoardType, CheckerStep, MoveSequence } from "../../types/game";
import "../../styles/app.css";

vi.mock("../../utils/sound", () => ({
  playHitSound: vi.fn(),
  playMoveSound: vi.fn(),
  playUndoSound: vi.fn(),
  playLiftSound: vi.fn(),
  playDiceSound: vi.fn(),
  playBlockedSound: vi.fn(),
  playCubeOfferSound: vi.fn(),
  playCubeTakeSound: vi.fn(),
  playCubeDropSound: vi.fn(),
  playTurnStartSound: vi.fn(),
  playGameEndSound: vi.fn(),
}));

beforeAll(() => {
  if (!window.PointerEvent) {
    class TestPointerEvent extends MouseEvent {
      pointerId: number;
      pointerType: string;
      isPrimary: boolean;
      constructor(type: string, init: PointerEventInit = {}) {
        super(type, init);
        this.pointerId = init.pointerId ?? 1;
        this.pointerType = init.pointerType ?? "mouse";
        this.isPrimary = init.isPrimary ?? true;
      }
    }
    Object.defineProperty(window, "PointerEvent", { configurable: true, value: TestPointerEvent });
  }
  if (!Element.prototype.animate) {
    Element.prototype.animate = vi.fn(() => ({ cancel: vi.fn() }) as unknown as Animation);
  }
});

afterEach(() => {
  cleanup();
  vi.useRealTimers();
});

function emptyBoard(): BoardType {
  return {
    points: Array(24).fill(0),
    bar: [0, 0],
    off: [0, 0],
  };
}

function standardBoard(): BoardType {
  const b = emptyBoard();
  b.points[23] = 2;
  b.points[12] = 5;
  b.points[7] = 3;
  b.points[5] = 5;
  b.points[0] = -2;
  b.points[11] = -5;
  b.points[16] = -3;
  b.points[18] = -5;
  return b;
}

function applyStepsToBoard(board: BoardType, steps: CheckerStep[]): BoardType {
  const next: BoardType = {
    points: [...board.points],
    bar: [board.bar[0], board.bar[1]],
    off: [board.off[0], board.off[1]],
  };
  for (const st of steps) {
    if (st.from === 25) {
      next.bar[0] -= 1;
    } else {
      next.points[st.from - 1] -= 1;
    }
    if (st.to === 0) {
      next.off[0] += 1;
    } else if (st.hit) {
      next.points[st.to - 1] = 1;
      next.bar[1] += 1;
    } else {
      next.points[st.to - 1] += 1;
    }
  }
  return next;
}

function makeSeq(steps: CheckerStep[], baseBoard = standardBoard()): MoveSequence {
  return { steps, resulting_board: applyStepsToBoard(baseBoard, steps) };
}

function renderBoard(overrides: Partial<React.ComponentProps<typeof Board>> = {}) {
  const onPlayMove = vi.fn();
  const onPendingStateChange = vi.fn();
  const onRollDice = vi.fn();
  const onOfferDouble = vi.fn();
  const onRespondDouble = vi.fn();
  const onOfferRaccoon = vi.fn();

  const props: React.ComponentProps<typeof Board> = {
    board: standardBoard(),
    turn: "White",
    phase: "NeedMove",
    dice: { d1: 3, d2: 1 },
    cube: { value: 1, owner: null, offered_by: null },
    canDouble: false,
    canTakeDouble: true,
    beaverAllowed: false,
    pipWhite: 167,
    pipBlack: 167,
    legalMoves: [],
    interactiveTurn: true,
    onPlayMove,
    onPendingStateChange,
    onRollDice,
    onOfferDouble,
    onRespondDouble,
    onOfferRaccoon,
    ...overrides,
  };

  const utils = render(<Board {...props} />);
  return { ...utils, props, onPlayMove, onPendingStateChange, onRollDice, onOfferDouble, onRespondDouble, onOfferRaccoon };
}

describe("HedgeHog-style greedy bear-off selection", () => {
  it("chooses the highest legal source point when the tray is clicked", () => {
    const steps: CheckerStep[] = [
      { from: 2, to: 0, hit: false },
      { from: 6, to: 0, hit: false },
      { from: 4, to: 0, hit: false },
      { from: 5, to: 3, hit: false },
    ];
    expect(getGreedyBearOffStep(steps)).toEqual({ from: 6, to: 0, hit: false });
  });

  it("returns no move when no legal bear-off step exists", () => {
    expect(getGreedyBearOffStep([{ from: 6, to: 4, hit: false }])).toBeUndefined();
  });
});

describe("Animated checker destination visibility", () => {
  it("keeps a checker hidden at its destination until the flight completes", () => {
    expect(getVisibleCheckerCount(3, 1)).toBe(2);
  });

  it("hides multiple in-flight checkers landing on the same destination", () => {
    expect(getVisibleCheckerCount(4, 2)).toBe(2);
  });

  it("never renders a negative checker count when animation state is ahead", () => {
    expect(getVisibleCheckerCount(0, 1)).toBe(0);
  });

  it("preserves the full destination count after the animation finishes", () => {
    expect(getVisibleCheckerCount(3, 0)).toBe(3);
  });
});

describe("In-flight destination rendering", () => {
  it("keeps a hit checker hidden on the opponent bar until the hit animation lands", () => {
    const b = emptyBoard();
    b.points[5] = 1;
    b.points[2] = -1;
    b.points[0] = -14;
    const hit: CheckerStep = { from: 6, to: 3, hit: true };

    const { container } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 2 },
      legalMoves: [makeSeq([hit], b)],
    });

    fireEvent.click(screen.getByTestId("point-5"));

    const bar = screen.getByTestId("bar");
    expect(bar.querySelectorAll(".bar-checkers-top .checker-black")).toHaveLength(0);
    expect(container.querySelectorAll(".flying-checker")).toHaveLength(2);
  });

  it("keeps the bear-off count and chips unchanged until the checker lands", () => {
    const b = emptyBoard();
    b.points[0] = 1;
    b.points[23] = -15;
    b.off[0] = 14;
    const bearOff: CheckerStep = { from: 1, to: 0, hit: false };

    const { container } = renderBoard({
      board: b,
      dice: { d1: 1, d2: 2 },
      legalMoves: [makeSeq([bearOff], b)],
    });

    fireEvent.click(screen.getByTestId("point-0"));

    const tray = screen.getByTestId("bearoff-tray");
    const whiteCount = tray.querySelector(".tray-half-bottom .tray-count");
    expect(whiteCount?.textContent).toBe("14");
    expect(tray.querySelectorAll(".bearoff-chip-white")).toHaveLength(14);
    expect(container.querySelectorAll(".flying-checker")).toHaveLength(1);
  });
});

describe("Board OpeningRoll UI & 1-Click Interaction", () => {
  it("does not render a yellow highlight for the last White computer move", () => {
    renderBoard();
    expect(screen.getByTestId("point-7").className).not.toContain("point-last-ai-source");
    expect(screen.getByTestId("point-4").className).not.toContain("point-last-ai-destination");
  });

  it("does not render a yellow highlight for the last Black computer move", () => {
    renderBoard({ turn: "Black" });
    expect(screen.getByTestId("point-16").className).not.toContain("point-last-ai-source");
    expect(screen.getByTestId("point-19").className).not.toContain("point-last-ai-destination");
  });
  it("keeps the board coordinate grid left-to-right inside the Persian RTL layout", () => {
    const { container } = renderBoard();
    const wrapper = container.querySelector(".board-wrapper");
    const frame = container.querySelector(".board-frame");

    expect(wrapper).not.toBeNull();
    expect(frame).not.toBeNull();
    expect(getComputedStyle(wrapper as Element).direction).toBe("ltr");
    expect(getComputedStyle(frame as Element).direction).toBe("ltr");
  });

  it("confirms a completed move with Space when the board is focused", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPlayMove } = renderBoard({ legalMoves: [makeSeq([step])] });
    const board = screen.getByLabelText(/Backgammon board/);

    fireEvent.click(screen.getByTestId("point-7"));
    expect(onPlayMove).not.toHaveBeenCalled();
    fireEvent.keyDown(board, { code: "Space" });
    expect(onPlayMove).toHaveBeenCalledWith([step]);
  });

  it("releases the confirmation lock when a new board arrives before the old request resolves", async () => {
    const oldStep: CheckerStep = { from: 8, to: 5, hit: false };
    const newStep: CheckerStep = { from: 6, to: 5, hit: false };
    let resolveOld!: (value: boolean) => void;
    let resolveNew!: (value: boolean) => void;
    const oldPlay = new Promise<boolean>((resolve) => { resolveOld = resolve; });
    const newPlay = new Promise<boolean>((resolve) => { resolveNew = resolve; });
    const onPlayMove = vi.fn()
      .mockImplementationOnce(() => oldPlay)
      .mockImplementationOnce(() => newPlay);
    const { props, rerender } = renderBoard({
      legalMoves: [makeSeq([oldStep])],
      onPlayMove,
    });
    let board = screen.getByLabelText(/Backgammon board/);
    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.keyDown(board, { code: "Space" });
    expect(onPlayMove).toHaveBeenCalledTimes(1);

    const nextBoard = standardBoard();
    nextBoard.points[1] += 1;
    nextBoard.points[7] -= 1;
    rerender(
      <Board
        {...props}
        board={nextBoard}
        phase="NeedMove"
        dice={{ d1: 1, d2: 2 }}
        legalMoves={[makeSeq([newStep], nextBoard)]}
      />
    );

    board = screen.getByLabelText(/Backgammon board/);
    fireEvent.click(screen.getByTestId("point-5"));
    fireEvent.keyDown(board, { code: "Space" });
    expect(onPlayMove).toHaveBeenCalledTimes(2);

    await act(async () => {
      resolveOld(false);
      resolveNew(false);
      await Promise.all([oldPlay, newPlay]);
    });
  });

  it("disables Take when accepting the cube would exceed its configured limit", () => {
    const { onRespondDouble } = renderBoard({
      phase: "CubeOffered",
      cube: { value: 2, owner: null, offered_by: "White" },
      canTakeDouble: false,
    });

    const take = screen.getByRole("button", { name: "Take" });
    const pass = screen.getByRole("button", { name: "Pass" });
    expect((take as HTMLButtonElement).disabled).toBe(true);
    expect((pass as HTMLButtonElement).disabled).toBe(false);
    fireEvent.click(take);
    expect(onRespondDouble).not.toHaveBeenCalled();
  });

  it("does not restore a completed move after its board position changes during confirmation", async () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    let resolvePlay!: (value: boolean) => void;
    const pendingPlay = new Promise<boolean>((resolve) => { resolvePlay = resolve; });
    const onPlayMove = vi.fn(() => pendingPlay);
    const { props, rerender, onPendingStateChange } = renderBoard({
      legalMoves: [makeSeq([step])],
      onPlayMove,
    });
    const board = screen.getByLabelText(/Backgammon board/);
    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.keyDown(board, { code: "Space" });
    expect(onPlayMove).toHaveBeenCalledTimes(1);
    const pendingChangeCount = onPendingStateChange.mock.calls.length;

    const nextBoard = standardBoard();
    nextBoard.points[1] += 1;
    nextBoard.points[7] -= 1;
    rerender(
      <Board
        {...props}
        board={nextBoard}
        phase="NeedRollOrDouble"
        dice={null}
        legalMoves={[]}
      />
    );

    await act(async () => {
      resolvePlay(false);
      await pendingPlay;
    });

    expect(onPendingStateChange).toHaveBeenCalledTimes(pendingChangeCount);
  });

  it("does not clear a newer board's pending move when an old confirmation succeeds late", async () => {
    const oldStep: CheckerStep = { from: 8, to: 5, hit: false };
    const newStep: CheckerStep = { from: 6, to: 5, hit: false };
    let resolvePlay!: (value: boolean) => void;
    const pendingPlay = new Promise<boolean>((resolve) => { resolvePlay = resolve; });
    const onPlayMove = vi.fn(() => pendingPlay);
    const { props, rerender, onPendingStateChange } = renderBoard({
      legalMoves: [makeSeq([oldStep])],
      onPlayMove,
    });
    const board = screen.getByLabelText(/Backgammon board/);
    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.keyDown(board, { code: "Space" });
    expect(onPlayMove).toHaveBeenCalledTimes(1);

    const nextBoard = standardBoard();
    nextBoard.points[1] += 1;
    nextBoard.points[7] -= 1;
    rerender(
      <Board
        {...props}
        board={nextBoard}
        phase="NeedMove"
        dice={{ d1: 1, d2: 2 }}
        legalMoves={[makeSeq([newStep], nextBoard)]}
      />
    );

    fireEvent.click(screen.getByTestId("point-5"));
    const pendingChangeCount = onPendingStateChange.mock.calls.length;
    expect(onPendingStateChange).toHaveBeenLastCalledWith([newStep], false);

    await act(async () => {
      resolvePlay(true);
      await pendingPlay;
    });

    expect(onPendingStateChange).toHaveBeenCalledTimes(pendingChangeCount);
    expect(screen.getByText("Undo")).toBeTruthy();
  });

  it("submits a completed move only once while the first confirmation is pending", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const onPlayMove = vi.fn(() => new Promise<boolean>(() => {}));
    const { onPendingStateChange } = renderBoard({ legalMoves: [makeSeq([step])], onPlayMove });
    const board = screen.getByLabelText(/Backgammon board/);

    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.keyDown(board, { code: "Space" });
    fireEvent.keyDown(board, { code: "Space" });
    fireEvent.click(screen.getByText("Undo"));
    fireEvent.contextMenu(board);

    expect(onPlayMove).toHaveBeenCalledTimes(1);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([step], false);
    expect((screen.getByLabelText("Left die value 3") as HTMLButtonElement).disabled).toBe(true);
  });

  it("rolls during NeedRollOrDouble with Space when the board is focused", () => {
    const { onRollDice } = renderBoard({ phase: "NeedRollOrDouble", dice: null });
    const board = screen.getByLabelText(/Backgammon board/);
    fireEvent.keyDown(board, { code: "Space" });
    expect(onRollDice).toHaveBeenCalledTimes(1);
  });

  it("switches the active die with right-click anywhere when no move is pending", () => {
    const { onPendingStateChange } = renderBoard();
    const board = screen.getByLabelText(/Backgammon board/);

    fireEvent.contextMenu(board);
    expect(screen.getByLabelText("Left die value 1")).toBeTruthy();
    expect(onPendingStateChange).toHaveBeenCalledWith([], true);
  });

  it("right-clicking a die swaps order without cancelling a pending step", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });

    fireEvent.click(screen.getByTestId("point-7"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([first], false);

    fireEvent.contextMenu(screen.getByLabelText("Right die value 1"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([first], true);
    expect(screen.getByLabelText("Left die value 1")).toBeTruthy();
    expect(screen.getByText("Undo")).toBeTruthy();
  });

  it("right-clicking a die swaps order without triggering the board context action", () => {
    const { onPendingStateChange } = renderBoard();
    fireEvent.contextMenu(screen.getByLabelText("Left die value 3"));
    expect(onPendingStateChange).toHaveBeenCalledWith([], true);
    expect(screen.getByLabelText("Left die value 1")).toBeTruthy();
  });

  it("cancels the entire unfinished move with right-click anywhere", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const board = screen.getByLabelText(/Backgammon board/);

    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.click(screen.getByTestId("point-5"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([first, second], false);

    fireEvent.contextMenu(board);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], false);
    expect(screen.queryByText("Undo")).toBeNull();
  });

  it("right-clicking a die cancels a completed but unconfirmed move", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });

    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.click(screen.getByTestId("point-5"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([first, second], false);

    fireEvent.contextMenu(screen.getByLabelText("Left die value 3"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], false);
    expect(screen.queryByText("Undo")).toBeNull();
  });

  it("preserves the selected die when right-click cancels a partial move", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const board = screen.getByLabelText(/Backgammon board/);

    fireEvent.click(screen.getByLabelText("Left die value 3"));
    fireEvent.click(screen.getByTestId("point-7"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([first], true);

    fireEvent.contextMenu(board);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], true);
    expect(screen.getByLabelText("Left die value 1")).toBeTruthy();
  });

  it("does not swap dice with Space when the board is noninteractive", () => {
    const { onPendingStateChange } = renderBoard({ interactiveTurn: false });
    const board = screen.getByLabelText(/Backgammon board/);
    fireEvent.keyDown(board, { code: "Space" });
    expect(screen.getByLabelText("Left die value 3")).toBeTruthy();
    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("does not show a forced-pass banner while the next player is waiting to roll", () => {
    renderBoard({ forcedPass: true, phase: "NeedRollOrDouble", dice: null });
    expect(screen.queryByText("Forced")).toBeNull();
    expect(screen.queryByText("No legal move — turn passed")).toBeNull();
  });

  it("hides the previous forced-pass banner once the next player has rolled", () => {
    renderBoard({ forcedPass: true, phase: "NeedMove" });
    expect(screen.queryByText("Forced")).toBeNull();
    expect(screen.queryByText("No legal move — turn passed")).toBeNull();
  });

  it("offers a double by clicking the cube and accepts a take/pass response on the cube", () => {
    const { container, onOfferDouble } = renderBoard({ phase: "NeedRollOrDouble", canDouble: true });
    fireEvent.click(container.querySelector(".cube-badge") as Element);
    expect(onOfferDouble).toHaveBeenCalledTimes(1);

    const offered = renderBoard({ phase: "CubeOffered" });
    fireEvent.click(offered.container.querySelector(".cube-badge") as Element);
    expect(offered.onRespondDouble).toHaveBeenCalledWith(true, false);
    fireEvent.contextMenu(offered.container.querySelector(".cube-badge") as Element);
    expect(offered.onRespondDouble).toHaveBeenCalledWith(false, false);
  });

  it("hides the doubling cube during a Crawford game", () => {
    const { container } = renderBoard({ cubeEnabled: false });
    expect(container.querySelector(".cube-badge")).toBeNull();
  });

  it("offers Beaver as an immediate accept and exposes Raccoon after the Beaver", () => {
    const offered = renderBoard({ phase: "CubeOffered", beaverAllowed: true });
    fireEvent.click(screen.getByText("Beaver"));
    expect(offered.onRespondDouble).toHaveBeenCalledWith(true, true);

    cleanup();
    const beavered = renderBoard({ phase: "NeedRollOrDouble", canRaccoon: true });
    fireEvent.click(screen.getByText("Raccoon (8x)"));
    expect(beavered.onOfferRaccoon).toHaveBeenCalledTimes(1);
    expect(screen.queryByText("Take Beaver")).toBeNull();
    expect(screen.queryByText("Drop Beaver")).toBeNull();
  });

  it("shows Roll Opening and hides Double during OpeningRoll, and shows split dice + Tie banner on equal dice", () => {
    const { onRollDice, rerender } = renderBoard({
      phase: "OpeningRoll",
      dice: null,
      canDouble: false,
    });

    expect(screen.getByTestId("btn-roll-opening").textContent).toBe("Roll Opening");
    expect(screen.queryByText("Double")).toBeNull();
    fireEvent.click(screen.getByTestId("btn-roll-opening"));
    expect(onRollDice).toHaveBeenCalledTimes(1);

    rerender(
      <Board
        board={standardBoard()}
        turn="White"
        phase="OpeningRoll"
        dice={{ d1: 4, d2: 4 }}
        cube={{ value: 1, owner: null, offered_by: null }}
        canDouble={false}
        beaverAllowed={false}
        pipWhite={167}
        pipBlack={167}
        legalMoves={[]}
        interactiveTurn={true}
        onPlayMove={vi.fn()}
        onRollDice={onRollDice}
        onOfferDouble={vi.fn()}
        onRespondDouble={vi.fn()}
      />
    );

    expect(screen.getByTestId("opening-tie-banner").textContent).toContain("Tie (4 vs 4)");
    expect(screen.getByLabelText("Black opening die 4")).toBeTruthy();
    expect(screen.getByLabelText("White opening die 4")).toBeTruthy();
    expect(screen.queryByTestId("btn-roll-opening")).toBeNull();
  });

  it("moves both checkers from 8 and 9 to point 3 on 5-6 click-to-move", () => {
    const b = emptyBoard();
    b.points[8] = 2;
    b.points[7] = 2;
    b.points[5] = 11;
    b.points[0] = -15;

    const s8to3: CheckerStep = { from: 8, to: 3, hit: false };
    const s9to3: CheckerStep = { from: 9, to: 3, hit: false };
    const { onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 5, d2: 6 },
      legalMoves: [makeSeq([s8to3, s9to3], b)],
    });

    fireEvent.click(screen.getByTestId("point-7"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to3], false);

    fireEvent.click(screen.getByTestId("point-8"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to3, s9to3], false);
  });

  it("clears pending animation and sound timers when the board unmounts", () => {
    vi.useFakeTimers();
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { unmount } = renderBoard({ legalMoves: [makeSeq([step])] });

    fireEvent.click(screen.getByTestId("point-7"));
    expect(vi.getTimerCount()).toBeGreaterThan(0);

    unmount();
    expect(vi.getTimerCount()).toBe(0);
  });

  it("clears stale animation and sound timers when the board position changes", () => {
    vi.useFakeTimers();
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { rerender, props } = renderBoard({ legalMoves: [makeSeq([step])] });
    fireEvent.click(screen.getByTestId("point-7"));
    expect(vi.getTimerCount()).toBeGreaterThan(0);

    const nextBoard = standardBoard();
    nextBoard.points[1] = 1;
    nextBoard.points[7] -= 1;
    rerender(<Board {...props} board={nextBoard} legalMoves={[]} />);
    expect(vi.getTimerCount()).toBe(0);
    vi.runOnlyPendingTimers();
    expect(vi.getTimerCount()).toBe(0);
  });

  it("delegates clicks from nested point artwork to the board frame handler", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      legalMoves: [makeSeq([step])],
    });
    const triangle = screen.getByTestId("point-7").querySelector(".point-triangle");
    expect(triangle).not.toBeNull();

    fireEvent.click(triangle as Element);
    expect(onPendingStateChange).toHaveBeenCalledWith([step], false);
  });

  it("ignores clicks on points without legal moves", () => {
    const step8to5: CheckerStep = { from: 8, to: 5, hit: false };
    const step6to5: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([step8to5, step6to5])],
    });

    fireEvent.click(screen.getByTestId("point-0"));
    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("keeps the board keyboard-focused after a move so Space can confirm it", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPlayMove } = renderBoard({ legalMoves: [makeSeq([step])] });
    const destination = screen.getByTestId("point-4");
    const board = screen.getByLabelText(/Backgammon board/);
    fireEvent.pointerDown(destination, { button: 0, clientX: 30, clientY: 30 });
    fireEvent.pointerUp(destination, { button: 0, clientX: 30, clientY: 30 });
    fireEvent.click(destination);
    expect(document.activeElement).toBe(board);
    fireEvent.keyDown(board, { code: "Space", key: " " });
    expect(onPlayMove).toHaveBeenCalledWith([step]);
  });

  it("marks the higher die used when a single bear-off can match both dice", () => {
    const b = emptyBoard();
    b.points[2] = 1;
    b.points[23] = -1;
    b.off[0] = 14;
    b.off[1] = 14;
    const step: CheckerStep = { from: 3, to: 0, hit: false };
    renderBoard({
      board: b,
      dice: { d1: 4, d2: 6 },
      legalMoves: [makeSeq([step], b)],
      initialPendingSteps: [step],
    });

    expect(screen.getByLabelText("Left die value 4").className).not.toContain("die-btn-used");
    expect(screen.getByLabelText("Right die value 6").className).toContain("die-btn-used");
  });

  it("supports clicking a legal destination as an alternative to clicking its checker", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({ legalMoves: [makeSeq([step])] });
    fireEvent.click(screen.getByTestId("point-4"));
    expect(onPendingStateChange).toHaveBeenCalledWith([step], false);
  });

  it("ignores pointer-up events from a different touch pointer", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({ legalMoves: [makeSeq([step])] });
    const source = screen.getByTestId("point-7");
    const destination = screen.getByTestId("point-4");
    fireEvent.pointerDown(source, { button: 0, pointerId: 11, clientX: 10, clientY: 10 });
    fireEvent.pointerUp(destination, { button: 0, pointerId: 12, clientX: 40, clientY: 40 });
    expect(onPendingStateChange).not.toHaveBeenCalled();
    fireEvent.pointerUp(destination, { button: 0, pointerId: 11, clientX: 40, clientY: 40 });
    expect(onPendingStateChange).toHaveBeenCalledWith([step], false);
  });

  it("does not reuse a stale drag when a new pointer gesture starts off a checker", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({ legalMoves: [makeSeq([step])] });
    const source = screen.getByTestId("point-7");
    const emptyPoint = screen.getByTestId("point-3");
    const destination = screen.getByTestId("point-4");

    // Mouse pointer IDs are stable across gestures; the first pointer-up was lost off-board.
    fireEvent.pointerDown(source, { button: 0, pointerId: 1, clientX: 10, clientY: 10 });
    fireEvent.pointerDown(emptyPoint, { button: 0, pointerId: 1, clientX: 20, clientY: 20 });
    fireEvent.pointerUp(destination, { button: 0, pointerId: 1, clientX: 40, clientY: 40 });

    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("discards an in-progress drag when the pointer is canceled", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({ legalMoves: [makeSeq([step])] });
    const source = screen.getByTestId("point-7");
    const destination = screen.getByTestId("point-4");
    const board = screen.getByLabelText(/Backgammon board/);
    fireEvent.pointerDown(source, { button: 0, clientX: 10, clientY: 10 });
    fireEvent.pointerCancel(board);
    fireEvent.pointerUp(destination, { button: 0, clientX: 40, clientY: 40 });
    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("suppresses the click after a no-op drag without swallowing the next gesture", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({ legalMoves: [makeSeq([step])] });
    const source = screen.getByTestId("point-7");

    fireEvent.pointerDown(source, { button: 0, clientX: 10, clientY: 10 });
    fireEvent.pointerUp(source, { button: 0, clientX: 20, clientY: 10 });
    fireEvent.click(source);
    expect(onPendingStateChange).not.toHaveBeenCalled();

    // Simulate a drag whose browser click event is omitted, followed by a real click.
    fireEvent.pointerDown(source, { button: 0, clientX: 10, clientY: 10 });
    fireEvent.pointerUp(source, { button: 0, clientX: 20, clientY: 10 });
    fireEvent.pointerDown(source, { button: 0, clientX: 30, clientY: 30 });
    fireEvent.pointerUp(source, { button: 0, clientX: 30, clientY: 30 });
    fireEvent.click(source);

    expect(onPendingStateChange).toHaveBeenCalledWith([step], false);
  });

  it("supports dragging a checker directly to a legal destination", () => {
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({ legalMoves: [makeSeq([step])] });
    fireEvent.pointerDown(screen.getByTestId("point-7"), { button: 0, clientX: 10, clientY: 10 });
    fireEvent.pointerUp(screen.getByTestId("point-4"), { button: 0, clientX: 40, clientY: 40 });
    expect(onPendingStateChange).toHaveBeenCalledWith([step], false);
  });

  it("supports BAR entry by clicking BAR", () => {
    const b = emptyBoard();
    b.bar[0] = 1;
    b.points[5] = 14;
    b.points[0] = -15;

    const barTo20: CheckerStep = { from: 25, to: 20, hit: false };
    const p6to3: CheckerStep = { from: 6, to: 3, hit: false };
    const { onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 5, d2: 3 },
      legalMoves: [makeSeq([barTo20, p6to3], b)],
    });

    fireEvent.click(screen.getByTestId("bar"));
    expect(onPendingStateChange).toHaveBeenCalledTimes(1);
    expect(onPendingStateChange).toHaveBeenCalledWith([barTo20], false);
  });

  it("supports hitting a blot and bearing off via bearoff-tray click", () => {
    const b = emptyBoard();
    b.points[5] = 1;
    b.off[0] = 14;
    b.points[2] = -1;
    b.points[0] = -14;

    const hit6to3: CheckerStep = { from: 6, to: 3, hit: true };
    const bear3to0: CheckerStep = { from: 3, to: 0, hit: false };
    const { onPendingStateChange, onPlayMove } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 3 },
      legalMoves: [makeSeq([hit6to3, bear3to0], b)],
    });

    fireEvent.click(screen.getByTestId("point-5"));
    expect(onPendingStateChange).toHaveBeenCalledWith([hit6to3], false);

    fireEvent.click(screen.getByTestId("bearoff-tray"));
    expect(onPlayMove).not.toHaveBeenCalled();
  });

  it("supports doubles (4 moves) and undo after partial click-based moves", () => {
    const s1: CheckerStep = { from: 13, to: 11, hit: false };
    const s2: CheckerStep = { from: 13, to: 11, hit: false };
    const s3: CheckerStep = { from: 8, to: 6, hit: false };
    const s4: CheckerStep = { from: 8, to: 6, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 2, d2: 2 },
      legalMoves: [makeSeq([s1, s2, s3, s4])],
    });

    const p13 = screen.getByTestId("point-12");
    fireEvent.click(p13);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s1], false);

    fireEvent.click(p13);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s1, s2], false);

    fireEvent.click(screen.getByText("Undo"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s1], false);
  });

  it("allows alternative step paths even when legalMoves deduplicated by resulting_board", () => {
    const b = emptyBoard();
    b.points[12] = 4;
    b.points[11] = 1;
    b.points[5] = 10;
    b.points[0] = -15;

    const dedupSeq = makeSeq(
      [
        { from: 13, to: 10, hit: false },
        { from: 10, to: 9, hit: false },
      ],
      b
    );

    const onPlayMove = vi.fn().mockResolvedValue(true);
    const { onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 1 },
      legalMoves: [dedupSeq],
      onPlayMove,
    });

    fireEvent.click(screen.getByTestId("point-11"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith(
      [{ from: 12, to: 9, hit: false }],
      false
    );

    fireEvent.click(screen.getByTestId("point-12"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith(
      [
        { from: 12, to: 9, hit: false },
        { from: 13, to: 12, hit: false },
      ],
      false
    );
  });

  it("cancels the latest checker flight and pending move sound when undoing", () => {
    vi.useFakeTimers();
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { container } = renderBoard({ legalMoves: [makeSeq([step])] });

    fireEvent.click(screen.getByTestId("point-7"));
    expect(container.querySelectorAll(".flying-checker")).toHaveLength(1);
    expect(vi.getTimerCount()).toBe(2);

    fireEvent.click(screen.getByText("Undo"));
    expect(container.querySelectorAll(".flying-checker")).toHaveLength(0);
    expect(vi.getTimerCount()).toBe(0);
  });

  it("cancels the delayed final bear-off commit when the player presses Undo", () => {
    vi.useFakeTimers();
    const b = emptyBoard();
    b.points[0] = 1;
    b.points[23] = -15;
    b.off[0] = 14;
    const finalBearOff: CheckerStep = { from: 1, to: 0, hit: false };
    const { onPlayMove, onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 1, d2: 2 },
      legalMoves: [makeSeq([finalBearOff], b)],
    });

    fireEvent.click(screen.getByTestId("point-0"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([finalBearOff], false);
    expect(vi.getTimerCount()).toBe(3);
    fireEvent.click(screen.getByText("Undo"));
    expect(vi.getTimerCount()).toBe(0);

    vi.advanceTimersByTime(1000);
    expect(onPlayMove).not.toHaveBeenCalled();
  });

  it("keeps the final bear-off pending in autosave when automatic commit is rejected", async () => {
    vi.useFakeTimers();
    const b = emptyBoard();
    b.points[0] = 1;
    b.points[23] = -15;
    b.off[0] = 14;
    const finalBearOff: CheckerStep = { from: 1, to: 0, hit: false };
    const onPlayMove = vi.fn().mockResolvedValue(false);
    const { onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 1, d2: 2 },
      legalMoves: [makeSeq([finalBearOff], b)],
      onPlayMove,
    });

    fireEvent.click(screen.getByTestId("point-0"));
    expect(onPendingStateChange).toHaveBeenCalledTimes(1);
    await act(async () => {
      vi.advanceTimersByTime(1000);
      await Promise.resolve();
    });

    expect(onPlayMove).toHaveBeenCalledWith([finalBearOff]);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([finalBearOff], false);
    expect(onPendingStateChange).toHaveBeenCalledTimes(2);
  });

  it("cancels every pending checker flight and sound when right-click reverts the turn", () => {
    vi.useFakeTimers();
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 8, to: 7, hit: false };
    const { container } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const source = screen.getByTestId("point-7");
    const board = screen.getByLabelText(/Backgammon board/);

    fireEvent.click(source);
    fireEvent.click(source);
    expect(container.querySelectorAll(".flying-checker")).toHaveLength(2);
    expect(vi.getTimerCount()).toBe(4);

    fireEvent.contextMenu(board);
    expect(container.querySelectorAll(".flying-checker")).toHaveLength(0);
    expect(vi.getTimerCount()).toBe(0);
  });

  it("handles repeated Undo -> dice swap -> move -> Undo -> Undo cleanly back to empty pendingSteps", () => {
    const s8to4: CheckerStep = { from: 8, to: 4, hit: false };
    const s8to6: CheckerStep = { from: 8, to: 6, hit: false };
    const b = standardBoard();
    const { onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 4, d2: 2 },
      legalMoves: [makeSeq([s8to4, s8to6], b)],
    });

    const p8 = screen.getByTestId("point-7");

    fireEvent.click(p8);
    fireEvent.click(p8);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4, s8to6], false);

    fireEvent.click(screen.getByText("Undo"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4], false);

    fireEvent.click(screen.getByLabelText("Left die value 4"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4], true);

    fireEvent.click(p8);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4, s8to6], true);

    fireEvent.click(screen.getByText("Undo"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4], true);
    fireEvent.click(screen.getByText("Undo"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], true);
    expect(screen.queryByText("Undo")).toBeNull();
  });

  it("blocks human click interaction when interactiveTurn is false (AI animating)", () => {
    const step8to5: CheckerStep = { from: 8, to: 5, hit: false };
    const step6to5: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([step8to5, step6to5])],
      interactiveTurn: false,
    });

    fireEvent.click(screen.getByTestId("point-7"));
    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("triggers Undo when undoTrigger increments (keyboard shortcut Z)", () => {
    const s8to5: CheckerStep = { from: 8, to: 5, hit: false };
    const s6to5: CheckerStep = { from: 6, to: 5, hit: false };
    const b = standardBoard();
    const { onPendingStateChange, rerender } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([s8to5, s6to5], b)],
      undoTrigger: 0,
    });

    fireEvent.click(screen.getByTestId("point-7"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to5], false);

    rerender(
      <Board
        board={b}
        turn="White"
        phase="NeedMove"
        dice={{ d1: 3, d2: 1 }}
        cube={{ value: 1, owner: null, offered_by: null }}
        canDouble={false}
        beaverAllowed={false}
        pipWhite={167}
        pipBlack={167}
        legalMoves={[makeSeq([s8to5, s6to5], b)]}
        interactiveTurn={true}
        undoTrigger={1}
        onPlayMove={vi.fn()}
        onPendingStateChange={onPendingStateChange}
        onRollDice={vi.fn()}
        onOfferDouble={vi.fn()}
        onRespondDouble={vi.fn()}
      />
    );
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], false);
  });
});
