import React from "react";
import { afterEach, beforeAll, describe, expect, it, vi } from "vitest";
import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { Board, getVisibleCheckerCount } from "../Board";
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
  if (!Element.prototype.animate) {
    Element.prototype.animate = vi.fn(() => ({ cancel: vi.fn() }) as unknown as Animation);
  }
  if (typeof window.PointerEvent === "undefined") {
    class PolyfillPointerEvent extends MouseEvent {
      pointerId: number;
      pointerType: string;
      constructor(type: string, params: PointerEventInit = {}) {
        super(type, params);
        this.pointerId = params.pointerId ?? 1;
        this.pointerType = params.pointerType ?? "mouse";
      }
    }
    window.PointerEvent = PolyfillPointerEvent as unknown as typeof PointerEvent;
  }
});

function dispatchPointer(
  target: EventTarget,
  type: "pointerdown" | "pointermove" | "pointerup" | "pointercancel" | "lostpointercapture",
  options: { pointerId?: number; clientX?: number; clientY?: number; button?: number; pointerType?: string } = {}
) {
  target.dispatchEvent(new window.PointerEvent(type, {
    bubbles: true,
    cancelable: true,
    button: options.button ?? 0,
    clientX: options.clientX ?? 0,
    clientY: options.clientY ?? 0,
    pointerId: options.pointerId ?? 1,
    pointerType: options.pointerType ?? "mouse",
  }));
}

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
  const onRespondBeaver = vi.fn();
  const onRespondResignation = vi.fn();

  const props: React.ComponentProps<typeof Board> = {
    board: standardBoard(),
    turn: "White",
    phase: "NeedMove",
    dice: { d1: 3, d2: 1 },
    cube: { value: 1, owner: null, offered_by: null },
    canDouble: false,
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
    onRespondBeaver,
    resignationOffer: null,
    onRespondResignation,
    ...overrides,
  };

  const utils = render(<Board {...props} showPipCounts={overrides.showPipCounts ?? true} showPointNumbers={overrides.showPointNumbers ?? true} />);
  return { ...utils, onPlayMove, onPendingStateChange, onRollDice, onOfferDouble, onRespondBeaver, onRespondResignation };
}

describe("HedgeHog board layout preferences", () => {
  it("keeps the doubling cube in its own bar cell when a checker is on the bar", () => {
    const board = emptyBoard();
    board.bar = [1, 1];
    const { container } = renderBoard({ board, phase: "NeedRollOrDouble" });
    const bar = screen.getByTestId("bar");
    const cube = bar.querySelector(".cube-badge");
    const whiteBarChecker = bar.querySelector(".bar-checkers-bottom .checker");
    const blackBarChecker = bar.querySelector(".bar-checkers-top .checker");

    expect(cube).toBeTruthy();
    expect(whiteBarChecker).toBeTruthy();
    expect(blackBarChecker).toBeTruthy();
    expect(cube?.parentElement).toBe(bar);
    expect(whiteBarChecker?.closest(".bar-side-bottom")).toBeTruthy();
    expect(blackBarChecker?.closest(".bar-side-top")).toBeTruthy();
    expect(cube?.closest(".bar-side")).toBeNull();
    expect(cube?.contains(whiteBarChecker)).toBe(false);
    expect(cube?.contains(blackBarChecker)).toBe(false);
    expect(bar.className).toContain("board-bar");
    expect(container.querySelector(".board-theme-burrow")).toBeTruthy();
  });

  it.each(["White", "Black"] as const)("keeps an owned cube on the %s half without covering that player's bar checker", (owner) => {
    const board = emptyBoard();
    board.bar = [1, 1];
    const { container } = renderBoard({
      board,
      phase: "NeedRollOrDouble",
      cube: { value: 2, owner, offered_by: null },
    });
    const bar = screen.getByTestId("bar");
    const cube = bar.querySelector(".cube-owned");
    const side = bar.querySelector(owner === "White" ? ".bar-side-bottom" : ".bar-side-top");
    const checker = bar.querySelector(owner === "White" ? ".bar-checkers-bottom .checker" : ".bar-checkers-top .checker");

    expect(cube).toBeTruthy();
    expect(cube?.parentElement).toBe(side);
    expect(checker?.parentElement?.parentElement).toBe(side);
    expect(cube?.contains(checker)).toBe(false);
    expect(bar.querySelector(".cube-centered")).toBeNull();
    // In the owner's half, the hit checker must be nearest the center of the
    // board and the owned cube must sit behind it, never in front of it.
    if (owner === "White") {
      expect(Boolean(checker && cube && (checker.compareDocumentPosition(cube) & Node.DOCUMENT_POSITION_FOLLOWING))).toBe(true);
    } else {
      expect(Boolean(checker && cube && (cube.compareDocumentPosition(checker) & Node.DOCUMENT_POSITION_FOLLOWING))).toBe(true);
    }
    expect(container.querySelector(".board-theme-burrow")).toBeTruthy();
  });

  it("honors hidden pip counts and point numbers without removing the board", () => {
    const { container } = renderBoard({ showPipCounts: false, showPointNumbers: false });
    expect(container.querySelector(".point-numbers-strip")).toBeNull();
    expect(container.querySelectorAll(".bar-pip")).toHaveLength(0);
    expect(screen.getByTestId("bar")).toBeTruthy();
    expect(screen.getByTestId("point-0")).toBeTruthy();
  });

  it("applies the selected board theme", () => {
    const { container } = renderBoard({ boardTheme: "slate" });
    expect(container.querySelector(".board-theme-slate")).toBeTruthy();
  });
});

describe("Play pointer drag and destination click", () => {
  it("moves a checker by dragging to a legal point and suppresses the follow-up click", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const source = screen.getByTestId("point-7");
    const destination = screen.getByTestId("point-4");

    dispatchPointer(source, "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { clientX: 150, clientY: 100 });
    dispatchPointer(destination, "pointerup", { clientX: 150, clientY: 100 });
    fireEvent.click(destination);

    expect(onPendingStateChange).toHaveBeenCalledTimes(1);
    expect(onPendingStateChange).toHaveBeenCalledWith([first], false);
  });

  it("suppresses a captured touch click when the finger is released outside the board", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const source = screen.getByTestId("point-7");
    const outside = document.createElement("div");
    document.body.appendChild(outside);
    const original = Object.getOwnPropertyDescriptor(document, "elementFromPoint");
    Object.defineProperty(document, "elementFromPoint", {
      configurable: true,
      value: () => outside,
    });

    try {
      dispatchPointer(source, "pointerdown", { pointerType: "touch", clientX: 100, clientY: 100 });
      dispatchPointer(window, "pointermove", { pointerType: "touch", clientX: 250, clientY: 100 });
      dispatchPointer(source, "pointerup", { pointerType: "touch", clientX: 250, clientY: 100 });
      fireEvent.click(outside);
      fireEvent.click(source);
    } finally {
      if (original) Object.defineProperty(document, "elementFromPoint", original);
      else Reflect.deleteProperty(document, "elementFromPoint");
      outside.remove();
    }

    expect(onPendingStateChange).toHaveBeenCalledWith([first], false);
  });

  it("maps Black drag coordinates to the correct relative points", () => {
    const b = emptyBoard();
    b.points[16] = -1;
    b.points[18] = -1;
    b.points[0] = 1;
    b.off[1] = 13;
    b.off[0] = 14;
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const resulting = {
      points: [...b.points],
      bar: [0, 0] as [number, number],
      off: [...b.off] as [number, number],
    };
    resulting.points[16] = 0;
    resulting.points[18] = 0;
    resulting.points[19] = -2;
    expect(resulting.off).toEqual(b.off);
    const { onPendingStateChange } = renderBoard({
      board: b,
      turn: "Black",
      dice: { d1: 3, d2: 1 },
      legalMoves: [{ steps: [first, second], resulting_board: resulting }],
    });

    dispatchPointer(screen.getByTestId("point-16"), "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { clientX: 150, clientY: 100 });
    dispatchPointer(screen.getByTestId("point-19"), "pointerup", { clientX: 150, clientY: 100 });

    expect(onPendingStateChange).toHaveBeenCalledWith([first], false);
  });

  it("resolves touch drag destination despite implicit pointer capture on the source", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const source = screen.getByTestId("point-7");
    const destination = screen.getByTestId("point-4");
    const original = Object.getOwnPropertyDescriptor(document, "elementFromPoint");
    Object.defineProperty(document, "elementFromPoint", {
      configurable: true,
      value: () => destination,
    });

    try {
      dispatchPointer(source, "pointerdown", { pointerType: "touch", clientX: 100, clientY: 100 });
      dispatchPointer(window, "pointermove", { pointerType: "touch", clientX: 150, clientY: 100 });
      // With implicit touch capture, pointerup is still targeted at the source.
      dispatchPointer(source, "pointerup", { pointerType: "touch", clientX: 150, clientY: 100 });
    } finally {
      if (original) Object.defineProperty(document, "elementFromPoint", original);
      else Reflect.deleteProperty(document, "elementFromPoint");
    }

    expect(onPendingStateChange).toHaveBeenCalledWith([first], false);
  });

  it("uses Space to confirm a complete move instead of swapping dice", async () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPlayMove } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const board = screen.getByLabelText(
      "Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move."
    );

    fireEvent.keyDown(board, { code: "Space", key: " " });
    expect(screen.getByLabelText("Left die value 3")).toBeTruthy();

    fireEvent.click(screen.getByTestId("point-7"));
    expect(document.activeElement).toBe(board);
    fireEvent.keyDown(board, { code: "Space", key: " " });
    expect(onPlayMove).not.toHaveBeenCalled();

    fireEvent.click(screen.getByTestId("point-5"));
    fireEvent.keyDown(board, { code: "Space", key: " " });
    expect(onPlayMove).toHaveBeenCalledTimes(1);
    expect(onPlayMove).toHaveBeenCalledWith([first, second]);
  });

  it("moves by clicking the legal destination point", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });

    fireEvent.click(screen.getByTestId("point-4"));

    expect(onPendingStateChange).toHaveBeenCalledWith([first], false);
  });

  it("restores a valid staged prefix and swapped die orientation", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
      initialPendingSteps: [first],
      initialDiceSwapped: true,
    });

    expect(screen.getByText("Undo")).toBeTruthy();
    expect(screen.getByLabelText("Left die value 1")).toBeTruthy();
    expect(onPendingStateChange).not.toHaveBeenCalled();

    fireEvent.click(screen.getByTestId("point-5"));
    expect(onPendingStateChange).toHaveBeenCalledWith([first, second], true);
  });

  it("supports dragging from the bar to a legal entry point", () => {
    const b = emptyBoard();
    b.bar[0] = 1;
    b.points[5] = 14;
    b.points[0] = -15;
    const enter: CheckerStep = { from: 25, to: 20, hit: false };
    const continueMove: CheckerStep = { from: 6, to: 3, hit: false };
    const { onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 5, d2: 3 },
      legalMoves: [makeSeq([enter, continueMove], b)],
    });

    dispatchPointer(screen.getByTestId("bar"), "pointerdown", { clientX: 300, clientY: 200 });
    dispatchPointer(window, "pointermove", { clientX: 350, clientY: 150 });
    dispatchPointer(screen.getByTestId("point-19"), "pointerup", { clientX: 350, clientY: 150 });

    expect(onPendingStateChange).toHaveBeenCalledWith([enter], false);
  });

  it("drags onto an opponent blot and records the hit flag", () => {
    const b = emptyBoard();
    b.points[5] = 1;
    b.off[0] = 14;
    b.points[2] = -1;
    b.off[1] = 14;
    const hit: CheckerStep = { from: 6, to: 3, hit: true };
    const followUp: CheckerStep = { from: 3, to: 2, hit: false };
    const { onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([hit, followUp], b)],
    });

    dispatchPointer(screen.getByTestId("point-5"), "pointerdown", { clientX: 100, clientY: 300 });
    dispatchPointer(window, "pointermove", { clientX: 180, clientY: 300 });
    dispatchPointer(screen.getByTestId("point-2"), "pointerup", { clientX: 180, clientY: 300 });

    expect(onPendingStateChange).toHaveBeenCalledWith([hit], false);
  });

  it("keeps the board focused after a bear-off tray click for Space confirmation", () => {
    const b = emptyBoard();
    b.points[3] = 1;
    b.points[0] = 1;
    b.points[23] = -1;
    b.off[0] = 13;
    b.off[1] = 14;
    const bearFour: CheckerStep = { from: 4, to: 0, hit: false };
    const bearOne: CheckerStep = { from: 1, to: 0, hit: false };
    renderBoard({
      board: b,
      dice: { d1: 4, d2: 1 },
      legalMoves: [makeSeq([bearFour, bearOne], b)],
    });
    const board = screen.getByLabelText(
      "Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move."
    );

    fireEvent.click(screen.getByTestId("bearoff-tray"));
    expect(document.activeElement).toBe(board);
  });

  it("supports dragging a checker to the bear-off tray", () => {
    const b = emptyBoard();
    b.points[3] = 1;
    b.points[0] = 1;
    b.points[23] = -1;
    b.off[0] = 13;
    b.off[1] = 14;
    const bearFour: CheckerStep = { from: 4, to: 0, hit: false };
    const bearOne: CheckerStep = { from: 1, to: 0, hit: false };
    const { onPendingStateChange } = renderBoard({
      board: b,
      dice: { d1: 4, d2: 1 },
      legalMoves: [makeSeq([bearFour, bearOne], b)],
    });

    dispatchPointer(screen.getByTestId("point-3"), "pointerdown", { clientX: 100, clientY: 300 });
    dispatchPointer(window, "pointermove", { clientX: 400, clientY: 300 });
    dispatchPointer(screen.getByTestId("bearoff-tray"), "pointerup", { clientX: 400, clientY: 300 });

    expect(onPendingStateChange).toHaveBeenCalledWith([bearFour], false);
  });

  it("keeps a small touch movement within the tap tolerance", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const source = screen.getByTestId("point-7");

    dispatchPointer(source, "pointerdown", { pointerType: "touch", clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { pointerType: "touch", clientX: 106, clientY: 103 });
    dispatchPointer(source, "pointerup", { pointerType: "touch", clientX: 106, clientY: 103 });
    fireEvent.click(source);

    expect(onPendingStateChange).toHaveBeenCalledWith([first], false);
  });

  it("cancels an active drag when the user switches dice", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const source = screen.getByTestId("point-7");
    const destination = screen.getByTestId("point-4");
    const board = screen.getByLabelText(
      "Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move."
    );

    dispatchPointer(source, "pointerdown", { clientX: 100, clientY: 100 });
    fireEvent.contextMenu(board);
    dispatchPointer(window, "pointermove", { clientX: 150, clientY: 100 });
    dispatchPointer(destination, "pointerup", { clientX: 150, clientY: 100 });

    expect(onPendingStateChange).toHaveBeenCalledTimes(1);
    expect(onPendingStateChange).toHaveBeenCalledWith([], true);
  });

  it("clears drag state after outside release and pointer cancellation", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const source = screen.getByTestId("point-7");
    const destination = screen.getByTestId("point-4");

    dispatchPointer(source, "pointerdown", { pointerId: 1, clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { pointerId: 1, clientX: 150, clientY: 100 });
    dispatchPointer(window, "pointerup", { pointerId: 1, clientX: 150, clientY: 100 });
    dispatchPointer(destination, "pointerup", { pointerId: 1, clientX: 150, clientY: 100 });

    dispatchPointer(source, "pointerdown", { pointerId: 2, clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { pointerId: 2, clientX: 150, clientY: 100 });
    dispatchPointer(window, "pointercancel", { pointerId: 2, clientX: 150, clientY: 100 });
    dispatchPointer(destination, "pointerup", { pointerId: 2, clientX: 150, clientY: 100 });

    dispatchPointer(source, "pointerdown", { pointerId: 3, clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { pointerId: 3, clientX: 150, clientY: 100 });
    dispatchPointer(source, "lostpointercapture", { pointerId: 3 });
    dispatchPointer(destination, "pointerup", { pointerId: 3, clientX: 150, clientY: 100 });
    fireEvent.click(source);

    dispatchPointer(source, "pointerdown", { pointerId: 4, clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { pointerId: 4, clientX: 150, clientY: 100 });
    window.dispatchEvent(new Event("blur"));
    dispatchPointer(destination, "pointerup", { pointerId: 4, clientX: 150, clientY: 100 });

    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("blocks drag input while the AI owns the turn", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
      interactiveTurn: false,
    });
    dispatchPointer(screen.getByTestId("point-7"), "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { clientX: 150, clientY: 100 });
    dispatchPointer(screen.getByTestId("point-4"), "pointerup", { clientX: 150, clientY: 100 });
    expect(onPendingStateChange).not.toHaveBeenCalled();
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
    b.off[0] = 14; // Keep the fixture a valid 15-checker position.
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

  it("anchors the hit checker flight to the measured opponent point and bar", () => {
    const b = emptyBoard();
    b.points[5] = 1;
    b.points[2] = -1;
    b.points[0] = -14;
    b.off[0] = 14; // Keep the fixture a valid 15-checker position.
    const hit: CheckerStep = { from: 6, to: 3, hit: true };
    const { container } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 2 },
      legalMoves: [makeSeq([hit], b)],
    });

    const frame = container.querySelector(".board-frame") as HTMLDivElement;
    const whiteSource = screen.getByTestId("point-5");
    const sharedPoint = screen.getByTestId("point-2");
    const blackBar = container.querySelector(".bar-checkers-top") as HTMLElement;
    const rect = (left: number, top: number, width: number, height: number) => ({
      left, top, width, height, right: left + width, bottom: top + height,
      x: left, y: top, toJSON: () => ({}),
    });
    vi.spyOn(frame, "getBoundingClientRect").mockReturnValue(rect(100, 200, 800, 540) as DOMRect);
    vi.spyOn(whiteSource, "getBoundingClientRect").mockReturnValue(rect(200, 300, 60, 244) as DOMRect);
    vi.spyOn(sharedPoint, "getBoundingClientRect").mockReturnValue(rect(500, 300, 60, 244) as DOMRect);
    vi.spyOn(blackBar, "getBoundingClientRect").mockReturnValue(rect(450, 200, 40, 540) as DOMRect);
    Object.defineProperty(frame, "clientLeft", { configurable: true, value: 4 });
    Object.defineProperty(frame, "clientTop", { configurable: true, value: 4 });
    const animate = vi.spyOn(Element.prototype, "animate");

    fireEvent.click(whiteSource);

    expect(animate).toHaveBeenCalledTimes(2);
    const hitFrames = animate.mock.calls[1][0] as Keyframe[];
    expect(hitFrames[0].transform).toContain("translate3d(404px, 296px, 0)");
    expect(hitFrames[1].transform).toContain("translate3d(344px, 244px, 0)");
    animate.mockRestore();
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

describe("Board resignation response UI", () => {
  const offer = { offered_by: "White" as const, level: "Single" as const, resume_phase: "NeedRollOrDouble" as const };

  it("shows accept and decline only to the responding player", () => {
    const { onRespondResignation } = renderBoard({
      phase: "ResignationOffered",
      resignationOffer: offer,
      interactiveTurn: true,
    });

    fireEvent.click(screen.getByTestId("btn-accept-resignation"));
    expect(onRespondResignation).toHaveBeenLastCalledWith(true);

    fireEvent.click(screen.getByTestId("btn-decline-resignation"));
    expect(onRespondResignation).toHaveBeenLastCalledWith(false);
  });

  it("does not show response actions to the player who made the resignation offer", () => {
    renderBoard({
      phase: "ResignationOffered",
      resignationOffer: offer,
      interactiveTurn: false,
    });

    expect(screen.queryByTestId("btn-accept-resignation")).toBeNull();
    expect(screen.queryByTestId("btn-decline-resignation")).toBeNull();
    expect(screen.getByTestId("resignation-responder").textContent).toContain("Black must respond");
    expect(screen.getByText("Waiting for opponent")).toBeTruthy();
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

  it("does not swap dice with Space when no complete move is staged", () => {
    const { onPendingStateChange } = renderBoard();
    const board = screen.getByLabelText("Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move.");

    expect(screen.getByLabelText("Left die value 3")).toBeTruthy();
    fireEvent.keyDown(board, { code: "Space", key: " " });

    expect(screen.getByLabelText("Left die value 3")).toBeTruthy();
    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("switches the active die with right-click anywhere when no move is pending", () => {
    const { onPendingStateChange } = renderBoard();
    const board = screen.getByLabelText("Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move.");

    fireEvent.contextMenu(board);
    expect(screen.getByLabelText("Left die value 1")).toBeTruthy();
    expect(onPendingStateChange).toHaveBeenCalledWith([], true);
  });

  it("cancels the entire unfinished move with right-click anywhere", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    const board = screen.getByLabelText("Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move.");

    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.click(screen.getByTestId("point-5"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([first, second], false);

    fireEvent.contextMenu(board);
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
    const board = screen.getByLabelText("Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move.");

    fireEvent.click(screen.getByLabelText("Left die value 3"));
    fireEvent.click(screen.getByTestId("point-7"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([first], true);

    fireEvent.contextMenu(board);
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], true);
    expect(screen.getByLabelText("Left die value 1")).toBeTruthy();
  });

  it("does not swap dice with Space when the board is noninteractive", () => {
    const { onPendingStateChange } = renderBoard({ interactiveTurn: false });
    const board = screen.getByLabelText("Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move.");
    fireEvent.keyDown(board, { code: "Space" });
    expect(screen.getByLabelText("Left die value 3")).toBeTruthy();
    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("shows separate take and drop actions for a pending Beaver offer", () => {
    const { onRespondBeaver } = renderBoard({ phase: "BeaverOffered" });

    fireEvent.click(screen.getByText("Take Beaver"));
    expect(onRespondBeaver).toHaveBeenCalledWith(true);

    fireEvent.click(screen.getByText("Drop Beaver"));
    expect(onRespondBeaver).toHaveBeenCalledWith(false);
  });

  it("keeps the opening reroll action available after a tie and hides Double", () => {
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
        onRespondBeaver={vi.fn()}
      />
    );

    expect(screen.getByTestId("opening-tie-banner").textContent).toContain("Tie (4 vs 4)");
    expect(screen.getByLabelText("Black opening die 4")).toBeTruthy();
    expect(screen.getByLabelText("White opening die 4")).toBeTruthy();
    expect(screen.getByTestId("btn-roll-opening").textContent).toBe("Re-roll Opening");
    fireEvent.click(screen.getByTestId("btn-roll-opening"));
    expect(onRollDice).toHaveBeenCalledTimes(2);
  });

  it("disables the opening reroll button while Auto-play owns the turn", () => {
    const { onRollDice } = renderBoard({
      phase: "OpeningRoll",
      dice: { d1: 4, d2: 4 },
      interactiveTurn: false,
    });
    const reroll = screen.getByTestId("btn-roll-opening") as HTMLButtonElement;
    expect(reroll.disabled).toBe(true);
    fireEvent.click(reroll);
    expect(onRollDice).not.toHaveBeenCalled();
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

  it("clears every board-owned animation and sound timer when the board unmounts", () => {
    vi.useFakeTimers();
    const setTimeoutSpy = vi.spyOn(window, "setTimeout");
    const clearTimeoutSpy = vi.spyOn(window, "clearTimeout");
    const step: CheckerStep = { from: 8, to: 5, hit: false };
    const { unmount } = renderBoard({ legalMoves: [makeSeq([step])] });
    const firstBoardTimer = setTimeoutSpy.mock.results.length;

    fireEvent.click(screen.getByTestId("point-7"));
    const boardTimerHandles = setTimeoutSpy.mock.results
      .slice(firstBoardTimer)
      .filter((_, index) => Number(setTimeoutSpy.mock.calls[firstBoardTimer + index]?.[1]) >= 100)
      .map((result) => result.value);
    // Board-owned sound, checker-animation, and forced-commit delays are all
    // >= 100ms; short React/jsdom scheduler timers are intentionally excluded.
    expect(boardTimerHandles.length).toBeGreaterThanOrEqual(3);

    unmount();
    for (const timer of boardTimerHandles) {
      expect(clearTimeoutSpy).toHaveBeenCalledWith(timer);
    }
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

  it("clears the entire staged turn when clearPendingTrigger increments (Tutor Undo & rethink)", () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const b = standardBoard();
    const { onPendingStateChange, rerender } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second], b)],
      clearPendingTrigger: 0,
    });

    fireEvent.click(screen.getByTestId("point-7"));
    // The second checker is at point 6; clicking the shared destination
    // stages its legal continuation (rather than clicking the first source twice).
    fireEvent.click(screen.getByTestId("point-4"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([first, second], false);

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
        legalMoves={[makeSeq([first, second], b)]}
        interactiveTurn={true}
        clearPendingTrigger={1}
        onPlayMove={vi.fn()}
        onPendingStateChange={onPendingStateChange}
        onRollDice={vi.fn()}
        onOfferDouble={vi.fn()}
        onRespondDouble={vi.fn()}
        onRespondBeaver={vi.fn()}
      />
    );

    expect(onPendingStateChange).toHaveBeenLastCalledWith([], false);
    expect(screen.queryByText("Undo")).toBeNull();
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
        onRespondBeaver={vi.fn()}
      />
    );
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], false);
  });
});


describe("Final checker bear-off staging", () => {
  it("auto-commits a completed move when only one die can be used", async () => {
    vi.useFakeTimers();
    const b = emptyBoard();
    b.points[5] = 1;
    b.points[4] = -2;
    b.points[2] = -2;
    b.off[0] = 14;
    b.off[1] = 11;
    const forcedStep: CheckerStep = { from: 6, to: 4, hit: false };
    const { onPendingStateChange, onPlayMove } = renderBoard({
      board: b,
      dice: { d1: 2, d2: 1 },
      legalMoves: [makeSeq([forcedStep], b)],
    });
    onPlayMove.mockResolvedValue(false);

    fireEvent.click(screen.getByTestId("point-5"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([forcedStep], false);

    await vi.advanceTimersByTimeAsync(200);
    expect(onPlayMove).toHaveBeenCalledWith([forcedStep]);
    expect(screen.getByText("Undo")).toBeTruthy();
  });

  it("auto-commits partially playable doubles after the maximum legal steps", async () => {
    vi.useFakeTimers();
    const b = emptyBoard();
    b.points[5] = 2;
    b.points[1] = -2;
    b.off[0] = 13;
    b.off[1] = 13;
    const step: CheckerStep = { from: 6, to: 4, hit: false };
    const steps = [step, step];
    const { onPlayMove } = renderBoard({
      board: b,
      dice: { d1: 2, d2: 2 },
      legalMoves: [makeSeq(steps, b)],
    });
    onPlayMove.mockResolvedValue(false);

    fireEvent.click(screen.getByTestId("point-5"));
    fireEvent.click(screen.getByTestId("point-5"));
    await vi.advanceTimersByTimeAsync(200);

    expect(onPlayMove).toHaveBeenCalledWith(steps);
    expect(screen.getByText("Undo")).toBeTruthy();
  });

  it("still asks for confirmation when every rolled die can be used", async () => {
    vi.useFakeTimers();
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPlayMove } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });
    onPlayMove.mockResolvedValue(false);

    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.click(screen.getByTestId("point-4"));
    await vi.advanceTimersByTimeAsync(200);
    expect(onPlayMove).not.toHaveBeenCalled();

    fireEvent.click(screen.getByLabelText("Left die value 3"));
    expect(onPlayMove).toHaveBeenCalledTimes(1);
  });

  it("persists the completed final bear-off before the delayed move commit", async () => {
    vi.useFakeTimers();
    const b = emptyBoard();
    b.points[0] = 1;
    b.points[23] = -15;
    b.off[0] = 14;
    const finalBearOff: CheckerStep = { from: 1, to: 0, hit: false };
    const { onPendingStateChange, onPlayMove } = renderBoard({
      board: b,
      dice: { d1: 1, d2: 2 },
      legalMoves: [makeSeq([finalBearOff], b)],
    });
    onPlayMove.mockResolvedValue(false);

    fireEvent.click(screen.getByTestId("point-0"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([finalBearOff], false);

    await vi.advanceTimersByTimeAsync(200);
    expect(onPlayMove).toHaveBeenCalledWith([finalBearOff]);
    expect(screen.getByText("Undo")).toBeTruthy();
  });
});


describe("Move confirmation safety", () => {
  it("submits a completed staged move only once when the dice are clicked repeatedly", async () => {
    const first: CheckerStep = { from: 8, to: 5, hit: false };
    const second: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPlayMove } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([first, second])],
    });

    fireEvent.click(screen.getByTestId("point-7"));
    fireEvent.click(screen.getByTestId("point-5"));
    fireEvent.click(screen.getByLabelText("Left die value 3"));
    fireEvent.click(screen.getByLabelText("Left die value 3"));
    await Promise.resolve();

    expect(onPlayMove).toHaveBeenCalledTimes(1);
  });
});


describe("Delayed final bear-off commit cancellation", () => {
  function stageFinalBearOff() {
    const b = emptyBoard();
    b.points[0] = 1;
    b.points[23] = -15;
    b.off[0] = 14;
    const finalBearOff: CheckerStep = { from: 1, to: 0, hit: false };
    const result = renderBoard({
      board: b,
      dice: { d1: 1, d2: 2 },
      legalMoves: [makeSeq([finalBearOff], b)],
    });
    result.onPlayMove.mockResolvedValue(false);
    fireEvent.click(screen.getByTestId("point-0"));
    return { ...result, finalBearOff };
  }

  it("cancels the delayed commit when the user undoes the final bear-off", async () => {
    vi.useFakeTimers();
    const { onPlayMove, onPendingStateChange } = stageFinalBearOff();

    fireEvent.click(screen.getByText("Undo"));
    await vi.advanceTimersByTimeAsync(200);

    expect(onPlayMove).not.toHaveBeenCalled();
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], false);
  });

  it("cancels the delayed commit when the user manually confirms first", async () => {
    vi.useFakeTimers();
    const { onPlayMove, finalBearOff } = stageFinalBearOff();

    fireEvent.click(screen.getByLabelText("Left die value 1"));
    await vi.advanceTimersByTimeAsync(200);

    expect(onPlayMove).toHaveBeenCalledTimes(1);
    expect(onPlayMove).toHaveBeenCalledWith([finalBearOff]);
  });

  it("cancels the delayed commit when the user cancels the staged turn", async () => {
    vi.useFakeTimers();
    const { onPlayMove, onPendingStateChange } = stageFinalBearOff();
    const board = screen.getByLabelText("Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move.");

    fireEvent.contextMenu(board);
    await vi.advanceTimersByTimeAsync(200);

    expect(onPlayMove).not.toHaveBeenCalled();
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], false);
  });
});
