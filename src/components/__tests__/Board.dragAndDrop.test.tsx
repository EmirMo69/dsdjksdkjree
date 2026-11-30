import React from "react";
import { afterEach, beforeAll, describe, expect, it, vi } from "vitest";
import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { Board } from "../Board";
import type { Board as BoardType, CheckerStep, MoveSequence } from "../../types/game";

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

afterEach(() => {
  cleanup();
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

function dispatchPointer(
  target: Element | Node | Document | Window,
  type: "pointerdown" | "pointermove" | "pointerup" | "pointercancel" | "lostpointercapture",
  opts: { pointerId?: number; clientX?: number; clientY?: number; button?: number } = {}
) {
  const evt = new window.PointerEvent(type, {
    bubbles: true,
    cancelable: true,
    button: opts.button ?? 0,
    clientX: opts.clientX ?? 0,
    clientY: opts.clientY ?? 0,
    pointerId: opts.pointerId ?? 1,
    pointerType: "mouse",
  });
  fireEvent(target, evt);
}

function renderBoard(overrides: Partial<React.ComponentProps<typeof Board>> = {}) {
  const onPlayMove = vi.fn();
  const onPendingStateChange = vi.fn();
  const onRollDice = vi.fn();
  const onOfferDouble = vi.fn();
  const onRespondDouble = vi.fn();
  const onChangeDice = vi.fn();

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
    onChangeDice,
    onRollDice,
    onOfferDouble,
    onRespondDouble,
    ...overrides,
  };

  const utils = render(<Board {...props} />);
  return { ...utils, onPlayMove, onPendingStateChange, onRollDice, onOfferDouble };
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

describe("Board OpeningRoll UI & Drag-and-Drop Interaction", () => {
  it("shows Roll Opening and hides Double during OpeningRoll, and shows Tie banner on equal dice", () => {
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
        onChangeDice={vi.fn()}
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

  it("executes valid point-to-point drag and consumes the matching die without duplicate click execution", () => {
    const step8to5: CheckerStep = { from: 8, to: 5, hit: false };
    const step6to5: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([step8to5, step6to5])],
    });

    const p8 = screen.getByTestId("point-7"); // White 8-pt -> idx 7
    const p5 = screen.getByTestId("point-4"); // White 5-pt -> idx 4

    dispatchPointer(p8, "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { clientX: 160, clientY: 100 });
    dispatchPointer(p5, "pointerup", { clientX: 160, clientY: 100 });
    fireEvent.click(p5);

    expect(onPendingStateChange).toHaveBeenCalledTimes(1);
    expect(onPendingStateChange).toHaveBeenCalledWith([step8to5], false);
  });

  it("ignores invalid destination drag and leaves board/dice state unchanged", () => {
    const step8to5: CheckerStep = { from: 8, to: 5, hit: false };
    const step6to5: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([step8to5, step6to5])],
    });

    const p8 = screen.getByTestId("point-7");
    const p1 = screen.getByTestId("point-0"); // illegal destination for 8 with 3-1

    dispatchPointer(p8, "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { clientX: 200, clientY: 100 });
    dispatchPointer(p1, "pointerup", { clientX: 200, clientY: 100 });

    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("supports BAR entry by dragging and rejects point-to-BAR drag", () => {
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

    const bar = screen.getByTestId("bar");
    const p20 = screen.getByTestId("point-19"); // White 20-pt -> idx 19

    dispatchPointer(bar, "pointerdown", { clientX: 300, clientY: 200 });
    dispatchPointer(window, "pointermove", { clientX: 360, clientY: 120 });
    dispatchPointer(p20, "pointerup", { clientX: 360, clientY: 120 });

    expect(onPendingStateChange).toHaveBeenCalledTimes(1);
    expect(onPendingStateChange).toHaveBeenCalledWith([barTo20], false);
  });

  it("supports bear-off by dragging to bearoff-tray and hitting a blot", () => {
    const b = emptyBoard();
    b.points[5] = 1; // White 6-pt
    b.off[0] = 14;
    b.points[2] = -1; // Black blot on White 3-pt (idx 2)
    b.points[0] = -14;

    const hit6to3: CheckerStep = { from: 6, to: 3, hit: true };
    const bear3to0: CheckerStep = { from: 3, to: 0, hit: false };
    const { onPendingStateChange, onPlayMove } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 3 },
      legalMoves: [makeSeq([hit6to3, bear3to0], b)],
    });

    const p6 = screen.getByTestId("point-5");
    const p3 = screen.getByTestId("point-2");
    const tray = screen.getByTestId("bearoff-tray");

    // Step 1: drag 6 -> 3 hitting blot
    dispatchPointer(p6, "pointerdown", { clientX: 100, clientY: 300 });
    dispatchPointer(window, "pointermove", { clientX: 180, clientY: 300 });
    dispatchPointer(p3, "pointerup", { clientX: 180, clientY: 300 });
    expect(onPendingStateChange).toHaveBeenCalledWith([hit6to3], false);

    // Step 2: drag 3 -> bearoff tray (completes 15th checker bearoff)
    dispatchPointer(p3, "pointerdown", { clientX: 180, clientY: 300 });
    dispatchPointer(window, "pointermove", { clientX: 400, clientY: 300 });
    dispatchPointer(tray, "pointerup", { clientX: 400, clientY: 300 });
    expect(onPlayMove).not.toHaveBeenCalled(); // fires after 240ms animation settle
  });

  it("cleans up drag state on outside release, pointercancel, and lostpointercapture with no stale source", () => {
    const step8to5: CheckerStep = { from: 8, to: 5, hit: false };
    const step6to5: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([step8to5, step6to5])],
    });

    const p8 = screen.getByTestId("point-7");
    const p5 = screen.getByTestId("point-4");

    // 1) Release outside board on window
    dispatchPointer(p8, "pointerdown", { pointerId: 1, clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { pointerId: 1, clientX: 10, clientY: 10 });
    dispatchPointer(window, "pointerup", { pointerId: 1, clientX: 10, clientY: 10 });
    // Now releasing on p5 without a new pointerdown must NOT move from stale p8!
    dispatchPointer(p5, "pointerup", { pointerId: 1, clientX: 160, clientY: 100 });
    expect(onPendingStateChange).not.toHaveBeenCalled();

    // 2) pointercancel
    dispatchPointer(p8, "pointerdown", { pointerId: 2, clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointercancel", { pointerId: 2, clientX: 120, clientY: 120 });
    dispatchPointer(p5, "pointerup", { pointerId: 2, clientX: 160, clientY: 100 });
    expect(onPendingStateChange).not.toHaveBeenCalled();

    // 3) lostpointercapture
    dispatchPointer(p8, "pointerdown", { pointerId: 3, clientX: 100, clientY: 100 });
    dispatchPointer(p8, "lostpointercapture", { pointerId: 3 });
    dispatchPointer(p5, "pointerup", { pointerId: 3, clientX: 160, clientY: 100 });
    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("supports swapped dice, doubles (4 moves), and undo after partial drag moves", () => {
    const s1: CheckerStep = { from: 13, to: 11, hit: false };
    const s2: CheckerStep = { from: 13, to: 11, hit: false };
    const s3: CheckerStep = { from: 8, to: 6, hit: false };
    const s4: CheckerStep = { from: 8, to: 6, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 2, d2: 2 },
      legalMoves: [makeSeq([s1, s2, s3, s4])],
    });

    const p13 = screen.getByTestId("point-12");
    const p11 = screen.getByTestId("point-10");

    // Drag 13 -> 11 twice (doubles)
    dispatchPointer(p13, "pointerdown", { clientX: 10, clientY: 10 });
    dispatchPointer(window, "pointermove", { clientX: 80, clientY: 10 });
    dispatchPointer(p11, "pointerup", { clientX: 80, clientY: 10 });
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s1], false);

    dispatchPointer(p13, "pointerdown", { clientX: 10, clientY: 10 });
    dispatchPointer(window, "pointermove", { clientX: 80, clientY: 10 });
    dispatchPointer(p11, "pointerup", { clientX: 80, clientY: 10 });
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s1, s2], false);

    // Undo one partial drag step
    fireEvent.click(screen.getByText("Undo"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s1], false);
  });

  it("blocks human drag interaction when interactiveTurn is false (AI animating)", () => {
    const step8to5: CheckerStep = { from: 8, to: 5, hit: false };
    const step6to5: CheckerStep = { from: 6, to: 5, hit: false };
    const { onPendingStateChange } = renderBoard({
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([step8to5, step6to5])],
      interactiveTurn: false,
    });

    const p8 = screen.getByTestId("point-7");
    const p5 = screen.getByTestId("point-4");

    dispatchPointer(p8, "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(window, "pointermove", { clientX: 160, clientY: 100 });
    dispatchPointer(p5, "pointerup", { clientX: 160, clientY: 100 });

    expect(onPendingStateChange).not.toHaveBeenCalled();
  });

  it("allows alternative step paths even when legalMoves deduplicated by resulting_board (root cause regression)", () => {
    const b = emptyBoard();
    b.points[12] = 4; // White 13-pt
    b.points[11] = 1; // White 12-pt
    b.points[5] = 10; // White 6-pt
    b.points[0] = -15;

    // Rust deduplicated [12->9, 13->12] and kept only [13->10, 10->9]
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

    const p12 = screen.getByTestId("point-11");
    const p9 = screen.getByTestId("point-8");
    const p13 = screen.getByTestId("point-12");

    // Drag 12 -> 9 first, then 13 -> 12
    dispatchPointer(p12, "pointerdown", { clientX: 50, clientY: 50 });
    dispatchPointer(window, "pointermove", { clientX: 120, clientY: 50 });
    dispatchPointer(p9, "pointerup", { clientX: 120, clientY: 50 });

    expect(onPendingStateChange).toHaveBeenLastCalledWith(
      [{ from: 12, to: 9, hit: false }],
      false
    );

    dispatchPointer(p13, "pointerdown", { clientX: 20, clientY: 50 });
    dispatchPointer(window, "pointermove", { clientX: 50, clientY: 50 });
    dispatchPointer(p12, "pointerup", { clientX: 50, clientY: 50 });

    expect(onPendingStateChange).toHaveBeenLastCalledWith(
      [
        { from: 12, to: 9, hit: false },
        { from: 13, to: 12, hit: false },
      ],
      false
    );
  });

  it("handles dice swap, backend rejection preserving pending steps, AI->human transition, and resume", async () => {
    const s13to10: CheckerStep = { from: 13, to: 10, hit: false };
    const s8to7: CheckerStep = { from: 8, to: 7, hit: false };
    const s6to5: CheckerStep = { from: 6, to: 5, hit: false };
    const s8to5: CheckerStep = { from: 8, to: 5, hit: false };

    const b = standardBoard();
    const onPlayMove = vi.fn().mockResolvedValue(false); // simulate backend rejection
    const { onPendingStateChange, rerender } = renderBoard({
      board: b,
      dice: { d1: 3, d2: 1 },
      legalMoves: [makeSeq([s13to10, s8to7], b), makeSeq([s8to5, s6to5], b)],
      interactiveTurn: false, // AI turn first
      onPlayMove,
    });

    // Transition AI -> Human turn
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
        legalMoves={[makeSeq([s13to10, s8to7], b), makeSeq([s8to5, s6to5], b)]}
        interactiveTurn={true}
        initialPendingSteps={[s8to7]} // resumed partial step (8->7 using die 1)
        initialDiceSwapped={true}
        onPlayMove={onPlayMove}
        onPendingStateChange={onPendingStateChange}
        onChangeDice={vi.fn()}
        onRollDice={vi.fn()}
        onOfferDouble={vi.fn()}
        onRespondDouble={vi.fn()}
      />
    );

    // Complete resumed move by clicking point 13 (plays 13->10 using remaining die 3)
    const p13 = screen.getByTestId("point-12");
    dispatchPointer(p13, "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(p13, "pointerup", { clientX: 100, clientY: 100 });
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to7, s13to10], true);

    // Confirm move -> backend rejects (returns false) -> Undo must still be available!
    const leftDie = screen.getByLabelText(/Left die value/i);
    fireEvent.click(leftDie);
    await Promise.resolve();
    expect(screen.getByText("Undo")).toBeTruthy();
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

    // 1. Move 8->4, then 8->6
    dispatchPointer(p8, "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(p8, "pointerup", { clientX: 100, clientY: 100 });
    dispatchPointer(p8, "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(p8, "pointerup", { clientX: 100, clientY: 100 });
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4, s8to6], false);

    // 2. Undo 8->6
    fireEvent.click(screen.getByText("Undo"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4], false);

    // 3. Swap dice (4,2 -> 2,4)
    fireEvent.click(screen.getByLabelText("Left die value 4"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4], true);

    // 4. Move 8->6 again
    dispatchPointer(p8, "pointerdown", { clientX: 100, clientY: 100 });
    dispatchPointer(p8, "pointerup", { clientX: 100, clientY: 100 });
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4, s8to6], true);

    // 5. Undo twice back to []
    fireEvent.click(screen.getByText("Undo"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([s8to4], true);
    fireEvent.click(screen.getByText("Undo"));
    expect(onPendingStateChange).toHaveBeenLastCalledWith([], true);
    expect(screen.queryByText("Undo")).toBeNull();
  });
});
