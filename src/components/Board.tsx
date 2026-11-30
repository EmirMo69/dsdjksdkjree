import React, { useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import {
  Board as BoardType,
  CheckerStep,
  CubeState,
  DiceRoll,
  MoveSequence,
  Player,
  TurnPhase,
} from "../types/game";
import { BoardDice } from "./BoardDice";
import { playHitSound, playMoveSound, playUndoSound } from "../utils/sound";
import { computePlayableNextSteps } from "../utils/legalStepMatcher";

interface FlyingItem {
  batchId: number;
  fromX: number;
  fromY: number;
  toX: number;
  toY: number;
  player: Player;
  relTo: number;
  key: string;
}

const FlyingChecker: React.FC<{ item: FlyingItem }> = ({ item }) => {
  const elRef = useRef<HTMLDivElement | null>(null);

  useLayoutEffect(() => {
    const el = elRef.current;
    if (!el) return;
    const anim = el.animate(
      [
        { transform: `translate3d(${item.fromX - 22}px, ${item.fromY - 22}px, 0) scale(1.06)` },
        { transform: `translate3d(${item.toX - 22}px, ${item.toY - 22}px, 0) scale(1)` },
      ],
      { duration: 165, easing: "cubic-bezier(0.2, 0.9, 0.3, 1)", fill: "forwards" }
    );
    return () => anim.cancel();
    // Run strictly once on mount so parent re-renders never restart mid-flight animation.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  return (
    <div
      ref={elRef}
      className={`checker flying-checker ${
        item.player === "White" ? "checker-white" : "checker-black"
      }`}
    />
  );
};

interface BoardProps {
  board: BoardType;
  turn: Player;
  phase: TurnPhase;
  dice: DiceRoll | null;
  cube: CubeState;
  canDouble: boolean;
  beaverAllowed: boolean;
  pipWhite: number;
  pipBlack: number;
  legalMoves: MoveSequence[];
  bestArrowSteps?: CheckerStep[] | null;
  externalPendingSteps?: CheckerStep[];
  initialPendingSteps?: CheckerStep[];
  initialDiceSwapped?: boolean;
  interactiveTurn?: boolean;
  lastGameWinner?: [Player, string, number] | null;
  score?: [number, number];
  targetScore?: number;
  vsComputer?: boolean;
  onPlayMove: (steps: CheckerStep[]) => Promise<boolean> | boolean | void;
  onPendingStateChange?: (steps: CheckerStep[], swapped: boolean) => void;
  onChangeDice: (d1: number, d2: number) => void;
  onRollDice: () => void;
  onOfferDouble: () => void;
  onRespondDouble: (take: boolean, isBeaver: boolean) => void;
  onStartNextGame?: () => void;
  onNewMatch?: () => void;
}

function relToCanonical(player: Player, relPt: number): number {
  if (player === "White") return relPt - 1;
  return 24 - relPt;
}

function canonicalToRel(player: Player, idx: number): number {
  if (player === "White") return idx + 1;
  return 24 - idx;
}

function relativeAt(board: BoardType, player: Player, relPt: number): number {
  const idx = relToCanonical(player, relPt);
  const val = board.points[idx];
  return player === "White" ? val : -val;
}

function applyStepsPreview(board: BoardType, turn: Player, steps: CheckerStep[]): BoardType {
  if (steps.length === 0) return board;
  const next: BoardType = {
    points: [...board.points],
    bar: [...board.bar] as [number, number],
    off: [...board.off] as [number, number],
  };
  const pIdx = turn === "White" ? 0 : 1;
  const oppIdx = 1 - pIdx;
  const sign = turn === "White" ? 1 : -1;

  for (const st of steps) {
    if (st.from === 25) {
      if (next.bar[pIdx] > 0) next.bar[pIdx] -= 1;
    } else {
      const idx = relToCanonical(turn, st.from);
      next.points[idx] -= sign;
    }

    if (st.to === 0) {
      next.off[pIdx] += 1;
    } else {
      const idx = relToCanonical(turn, st.to);
      if (st.hit) {
        next.points[idx] = sign;
        next.bar[oppIdx] += 1;
      } else {
        next.points[idx] += sign;
      }
    }
  }
  return next;
}

function getRemainingSteps(fullSteps: CheckerStep[], played: CheckerStep[]): CheckerStep[] | null {
  const pool = [...fullSteps];
  for (const p of played) {
    const idx = pool.findIndex((s) => s.from === p.from && s.to === p.to);
    if (idx === -1) return null;
    pool.splice(idx, 1);
  }
  return pool;
}

function getPointPercentXY(player: Player, relPt: number): { x: number; y: number } {
  if (relPt === 25) {
    return { x: 47, y: player === "White" ? 70 : 30 };
  }
  if (relPt === 0) {
    return { x: 96, y: player === "White" ? 78 : 22 };
  }
  const cIdx = relToCanonical(player, relPt);
  const isTop = cIdx >= 12;
  const col = isTop ? cIdx - 12 : 11 - cIdx;
  const x = col < 6 ? 4 + col * 6.8 : 50 + (col - 6) * 6.8;
  const y = isTop ? 14 : 86;
  return { x, y };
}

function getPointArrowXY(player: Player, relPt: number, isEnd: boolean): { x: number; y: number } {
  if (relPt === 25) {
    return { x: 464, y: player === "White" ? 210 : 430 };
  }
  if (relPt === 0) {
    return { x: 964, y: player === "White" ? 500 : 140 };
  }
  const cIdx = relToCanonical(player, relPt);
  const isTop = cIdx >= 12;
  const col = isTop ? cIdx - 12 : 11 - cIdx;
  const x = col < 6 ? 38 + col * 68 : 494 + (col - 6) * 68;
  const y = isTop ? (isEnd ? 155 : 95) : isEnd ? 485 : 545;
  return { x, y };
}

function stepMatchesDie(st: CheckerStep, die: number): boolean {
  if (st.to > 0) {
    return st.from - st.to === die;
  }
  return st.from <= die;
}

export const Board: React.FC<BoardProps> = ({
  board,
  turn,
  phase,
  dice,
  cube,
  canDouble,
  beaverAllowed,
  pipWhite,
  pipBlack,
  legalMoves,
  bestArrowSteps,
  externalPendingSteps,
  initialPendingSteps,
  initialDiceSwapped = false,
  interactiveTurn = true,
  lastGameWinner,
  score,
  targetScore = 0,
  vsComputer = true,
  onPlayMove,
  onPendingStateChange,
  onChangeDice,
  onRollDice,
  onOfferDouble,
  onRespondDouble,
  onStartNextGame,
  onNewMatch,
}) => {
  const [pendingSteps, setPendingSteps] = useState<CheckerStep[]>([]);
  const [swapped, setSwapped] = useState(false);
  const prevExtLenRef = React.useRef(0);
  const animCounterRef = React.useRef(1);
  const boardFrameRef = React.useRef<HTMLDivElement>(null);
  const dragSessionRef = React.useRef<{
    fromPt: number;
    pointerId: number;
    startX: number;
    startY: number;
    movedFar: boolean;
  } | null>(null);
  const [flyingList, setFlyingList] = useState<FlyingItem[]>([]);

  const canInteract = phase === "NeedMove" && interactiveTurn;
  const activePendingSteps = interactiveTurn ? pendingSteps : (externalPendingSteps ?? []);

  const boardKey = useMemo(
    () =>
      `${turn}-${phase}-${dice?.d1 ?? 0}-${dice?.d2 ?? 0}-${board.points.join(",")}-${board.bar.join(",")}-${board.off.join(",")}-${legalMoves.length}`,
    [turn, phase, dice, board, legalMoves.length]
  );

  useEffect(() => {
    let restored: CheckerStep[] = [];
    if (interactiveTurn && initialPendingSteps && initialPendingSteps.length > 0) {
      const check = computePlayableNextSteps(board, turn, dice, initialPendingSteps, legalMoves);
      if (check.isMoveComplete || check.playableSteps.length > 0) {
        restored = initialPendingSteps;
      }
    }
    setPendingSteps(restored);
    setSwapped(interactiveTurn ? initialDiceSwapped : false);
    setFlyingList([]);
    dragSessionRef.current = null;
    prevExtLenRef.current = 0;
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [boardKey, interactiveTurn]);

  useEffect(() => {
    if (!canInteract) {
      dragSessionRef.current = null;
    }
  }, [canInteract, pendingSteps]);

  useEffect(() => {
    const handleWindowPointerMove = (e: PointerEvent) => {
      const s = dragSessionRef.current;
      if (!s || s.pointerId !== e.pointerId) return;
      if (!s.movedFar && Math.hypot(e.clientX - s.startX, e.clientY - s.startY) > 6) {
        s.movedFar = true;
      }
    };
    const handleWindowPointerEnd = (e: PointerEvent) => {
      const s = dragSessionRef.current;
      if (s && s.pointerId === e.pointerId) {
        dragSessionRef.current = null;
      }
    };
    const handleWindowBlur = () => {
      dragSessionRef.current = null;
    };

    window.addEventListener("pointermove", handleWindowPointerMove);
    window.addEventListener("pointerup", handleWindowPointerEnd);
    window.addEventListener("pointercancel", handleWindowPointerEnd);
    window.addEventListener("blur", handleWindowBlur);
    return () => {
      dragSessionRef.current = null;
      window.removeEventListener("pointermove", handleWindowPointerMove);
      window.removeEventListener("pointerup", handleWindowPointerEnd);
      window.removeEventListener("pointercancel", handleWindowPointerEnd);
      window.removeEventListener("blur", handleWindowBlur);
    };
  }, []);

  useEffect(() => {
    if (interactiveTurn) return;
    const ext = externalPendingSteps ?? [];
    if (ext.length > prevExtLenRef.current) {
      const latest = ext[ext.length - 1];
      triggerStepAnimation(latest);
    }
    prevExtLenRef.current = ext.length;
  }, [interactiveTurn, externalPendingSteps]);

  const diceOrder: [number, number] = useMemo(() => {
    if (!dice) return [1, 1];
    return swapped ? [dice.d2, dice.d1] : [dice.d1, dice.d2];
  }, [dice, swapped]);

  const previewBoard = useMemo(
    () => applyStepsPreview(board, turn, activePendingSteps),
    [board, turn, activePendingSteps]
  );

  const { playableSteps: rawPlayableSteps, remainingDice, isMoveComplete } = useMemo(
    () => computePlayableNextSteps(board, turn, dice, activePendingSteps, legalMoves),
    [board, turn, dice, activePendingSteps, legalMoves]
  );

  const matchedCompleteMove = useMemo(
    () => (isMoveComplete && activePendingSteps.length > 0 ? { steps: activePendingSteps } : null),
    [isMoveComplete, activePendingSteps]
  );

  const playableRemainingSteps = useMemo(
    () => (canInteract && !matchedCompleteMove ? rawPlayableSteps : []),
    [canInteract, matchedCompleteMove, rawPlayableSteps]
  );

  const logMoveDiag = (reason: string, fromPt: number | null, toPt: number | null) => {
    const payload = {
      reason,
      turn,
      phase,
      fromPt,
      toPt,
      dice,
      remainingDice,
      legalMovesCount: legalMoves.length,
      pendingSteps,
      dragSession: dragSessionRef.current,
      canInteract,
      interactiveTurn,
    };
    (window as unknown as Record<string, unknown>).__BG_LAST_DIAG__ = payload;
    try {
      if (
        (window as unknown as Record<string, unknown>).__BG_DEBUG__ === true ||
        window.localStorage?.getItem("bg_debug") === "1"
      ) {
        console.debug("[BG-DIAG]", payload);
      }
    } catch {
      // Ignore storage access errors in restricted webviews
    }
  };

  const availableSources = useMemo(() => {
    const s = new Set<number>();
    for (const st of playableRemainingSteps) {
      s.add(st.from);
    }
    return s;
  }, [playableRemainingSteps]);

  const usedFlags: [boolean, boolean] = useMemo(() => {
    if (!dice || activePendingSteps.length === 0) return [false, false];
    if (dice.d1 === dice.d2) {
      return [activePendingSteps.length >= 2, activePendingSteps.length >= 4];
    }
    const [leftDie, rightDie] = diceOrder;
    let leftUsed = false;
    let rightUsed = false;
    for (const st of activePendingSteps) {
      if (!leftUsed && stepMatchesDie(st, leftDie)) {
        leftUsed = true;
      } else if (!rightUsed && stepMatchesDie(st, rightDie)) {
        rightUsed = true;
      } else if (!leftUsed) {
        leftUsed = true;
      } else {
        rightUsed = true;
      }
    }
    return [leftUsed, rightUsed];
  }, [dice, diceOrder, activePendingSteps]);

  const dieStates: [number, number] = useMemo(() => {
    if (!dice) return [0, 0];
    if (dice.d1 === dice.d2) {
      const count = activePendingSteps.length;
      const leftState = count >= 2 ? 1 : count === 1 ? 0.5 : 0;
      const rightState = count >= 4 ? 1 : count === 3 ? 0.5 : 0;
      return [leftState, rightState];
    }
    return [usedFlags[0] ? 1 : 0, usedFlags[1] ? 1 : 0];
  }, [dice, activePendingSteps.length, usedFlags]);

  const triggerStepAnimation = (st: CheckerStep) => {
    const frameEl = boardFrameRef.current;
    const width = frameEl ? frameEl.clientWidth : 800;
    const height = frameEl ? frameEl.clientHeight : 540;
    const p1 = getPointPercentXY(turn, st.from);
    const p2 = getPointPercentXY(turn, st.to);
    const batchId = animCounterRef.current++;

    const items: FlyingItem[] = [
      {
        batchId,
        fromX: (p1.x / 100) * width,
        fromY: (p1.y / 100) * height,
        toX: (p2.x / 100) * width,
        toY: (p2.y / 100) * height,
        player: turn,
        relTo: st.to,
        key: `${batchId}-main`,
      },
    ];

    if (st.hit && st.to > 0) {
      const opp: Player = turn === "White" ? "Black" : "White";
      const oppFromRel = 25 - st.to;
      const hitStart = getPointPercentXY(opp, oppFromRel);
      const hitBar = getPointPercentXY(opp, 25);
      items.push({
        batchId,
        fromX: (hitStart.x / 100) * width,
        fromY: (hitStart.y / 100) * height,
        toX: (hitBar.x / 100) * width,
        toY: (hitBar.y / 100) * height,
        player: opp,
        relTo: 25,
        key: `${batchId}-hit`,
      });
      setTimeout(() => playHitSound(), 140);
    } else {
      setTimeout(() => playMoveSound(st.to === 0), 140);
    }

    setFlyingList((cur) => [...cur, ...items]);
    setTimeout(() => {
      setFlyingList((cur) => cur.filter((item) => item.batchId !== batchId));
    }, 175);
  };

  // 1-click auto-move from `relFrom` prioritizing the active left die first, then right die
  const playOneClickFrom = (relFrom: number) => {
    if (!canInteract || matchedCompleteMove || !dice) return;
    const candidates = playableRemainingSteps.filter((st) => st.from === relFrom);
    if (candidates.length === 0) return;

    const [leftDie, rightDie] = diceOrder;
    const [leftUsed, rightUsed] = usedFlags;

    let chosen: CheckerStep | undefined;
    if (dice.d1 === dice.d2) {
      chosen = candidates[0];
    } else {
      if (!leftUsed) {
        chosen = candidates.find((st) => stepMatchesDie(st, leftDie));
      }
      if (!chosen && !rightUsed) {
        chosen = candidates.find((st) => stepMatchesDie(st, rightDie));
      }
      if (!chosen) {
        chosen = candidates[0];
      }
    }

    if (chosen) {
      applyChosenStep(chosen);
    }
  };

  const applyChosenStep = (chosen: CheckerStep) => {
    // Ensure hit flag reflects previewBoard accurately
    const hitNow = chosen.to > 0 && relativeAt(previewBoard, turn, chosen.to) === -1;
    const stepToApply: CheckerStep = { ...chosen, hit: hitNow };
    const nextSteps = [...pendingSteps, stepToApply];
    const nextPreview = applyStepsPreview(board, turn, nextSteps);
    const pIdx = turn === "White" ? 0 : 1;

    triggerStepAnimation(stepToApply);

    // If this step bears off the 15th checker, win immediately without requiring a dice click!
    if (nextPreview.off[pIdx] === 15) {
      const winCheck = computePlayableNextSteps(board, turn, dice, nextSteps, legalMoves);
      if (winCheck.isMoveComplete) {
        setPendingSteps(nextSteps);
        setTimeout(async () => {
          const ok = await onPlayMove(nextSteps);
          if (ok !== false) {
            setPendingSteps([]);
            onPendingStateChange?.([], false);
          }
        }, 240);
        return;
      }
    }

    setPendingSteps(nextSteps);
    onPendingStateChange?.(nextSteps, swapped);
  };

  const handlePointPointerDown = (canonicalIdx: number, e: React.PointerEvent) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    if (!canInteract || matchedCompleteMove) {
      dragSessionRef.current = null;
      return;
    }
    const relPt = canonicalToRel(turn, canonicalIdx);
    if (availableSources.has(relPt)) {
      dragSessionRef.current = {
        fromPt: relPt,
        pointerId: e.pointerId,
        startX: e.clientX,
        startY: e.clientY,
        movedFar: false,
      };
    } else {
      dragSessionRef.current = null;
    }
  };

  const handlePointPointerUp = (canonicalIdx: number, e: React.PointerEvent) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    const session = dragSessionRef.current;
    if (!session || session.pointerId !== e.pointerId) return;
    dragSessionRef.current = null;

    if (!canInteract || matchedCompleteMove) return;
    const relTo = canonicalToRel(turn, canonicalIdx);
    if (relTo === session.fromPt) {
      if (!session.movedFar) {
        playOneClickFrom(session.fromPt);
      }
      return;
    }
    const exact = playableRemainingSteps.find((st) => st.from === session.fromPt && st.to === relTo);
    if (exact) {
      applyChosenStep(exact);
    } else {
      logMoveDiag("point_drop_not_in_playable_steps", session.fromPt, relTo);
    }
  };

  const handleBarPointerDown = (e: React.PointerEvent) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    if (!canInteract || matchedCompleteMove) {
      dragSessionRef.current = null;
      return;
    }
    if (availableSources.has(25)) {
      dragSessionRef.current = {
        fromPt: 25,
        pointerId: e.pointerId,
        startX: e.clientX,
        startY: e.clientY,
        movedFar: false,
      };
    } else {
      dragSessionRef.current = null;
    }
  };

  const handleBarPointerUp = (e: React.PointerEvent) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    const session = dragSessionRef.current;
    if (!session || session.pointerId !== e.pointerId) return;
    dragSessionRef.current = null;

    if (!canInteract || session.fromPt !== 25 || matchedCompleteMove) return;
    if (!session.movedFar) {
      playOneClickFrom(25);
    }
  };

  const handleBearOffPointerUp = (e: React.PointerEvent) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    const session = dragSessionRef.current;
    if (!session || session.pointerId !== e.pointerId) return;
    dragSessionRef.current = null;

    if (!canInteract || matchedCompleteMove) return;
    const exact = playableRemainingSteps.find((st) => st.from === session.fromPt && st.to === 0);
    if (exact) {
      applyChosenStep(exact);
    }
  };

  const handleUndoStep = () => {
    if (pendingSteps.length === 0) return;
    playUndoSound();
    setPendingSteps((prev) => {
      const next = prev.slice(0, -1);
      onPendingStateChange?.(next, swapped);
      return next;
    });
  };

  const handleConfirmPendingMove = async () => {
    if (!matchedCompleteMove) return;
    const ok = await onPlayMove(matchedCompleteMove.steps);
    if (ok !== false) {
      setPendingSteps([]);
      onPendingStateChange?.([], false);
    } else {
      logMoveDiag("confirm_move_rejected_or_paused", null, null);
    }
  };

  const topLeft = [12, 13, 14, 15, 16, 17];
  const topRight = [18, 19, 20, 21, 22, 23];
  const bottomLeft = [11, 10, 9, 8, 7, 6];
  const bottomRight = [5, 4, 3, 2, 1, 0];

  const renderPoint = (idx: number, isTop: boolean) => {
    const val = previewBoard.points[idx];
    const rawCount = Math.abs(val);
    const owner: Player | null = val > 0 ? "White" : val < 0 ? "Black" : null;
    const relPt = canonicalToRel(turn, idx);
    const ownerRelPt = owner ? canonicalToRel(owner, idx) : 0;
    const inFlightLanding = owner
      ? flyingList.filter((f) => f.player === owner && f.relTo === ownerRelPt).length
      : 0;
    const count = Math.max(0, rawCount - inFlightLanding);
    const isSource = canInteract && availableSources.has(relPt);
    const isDark = idx % 2 === 0;

    return (
      <div
        key={idx}
        data-testid={`point-${idx}`}
        onPointerDown={(e) => handlePointPointerDown(idx, e)}
        onPointerUp={(e) => handlePointPointerUp(idx, e)}
        className={`point ${isTop ? "point-top" : "point-bottom"} ${
          isDark ? "point-dark" : "point-light"
        } ${isSource ? "point-source" : ""}`}
        title={`Point ${idx + 1}`}
      >
        <svg className="point-triangle" viewBox="0 0 100 220" preserveAspectRatio="none" aria-hidden="true">
          {isTop ? (
            <polygon points="4,0 96,0 50,210" className={isDark ? "tri-dark" : "tri-light"} />
          ) : (
            <polygon points="4,220 96,220 50,10" className={isDark ? "tri-dark" : "tri-light"} />
          )}
        </svg>
        <div className={`checkers-stack ${isTop ? "stack-top" : "stack-bottom"}`}>
          {Array.from({ length: Math.min(count, 5) }).map((_, i) => (
            <div
              key={i}
              className={`checker ${owner === "White" ? "checker-white" : "checker-black"}`}
            >
              {i === 4 && count > 5 ? count : ""}
            </div>
          ))}
        </div>
      </div>
    );
  };

  const cubeDisplay = cube.value === 1 ? 64 : cube.value;

  return (
    <div className="board-wrapper">
      <div className="point-numbers-strip">
        <div className="point-numbers-half">
          {topLeft.map((i) => (
            <span key={i}>{i + 1}</span>
          ))}
        </div>
        <div className="point-numbers-spacer" />
        <div className="point-numbers-half">
          {topRight.map((i) => (
            <span key={i}>{i + 1}</span>
          ))}
        </div>
        <div className="point-numbers-tray" />
      </div>

      <div
        className="board-frame"
        ref={boardFrameRef}
        onLostPointerCapture={() => {
          dragSessionRef.current = null;
        }}
      >
        <div className="board-half">
          <div className="board-row">{topLeft.map((i) => renderPoint(i, true))}</div>
          <div className="board-row">{bottomLeft.map((i) => renderPoint(i, false))}</div>
        </div>

        <div
          data-testid="bar"
          className={`board-bar ${canInteract && availableSources.has(25) ? "point-source" : ""}`}
          onPointerDown={(e) => handleBarPointerDown(e)}
          onPointerUp={(e) => handleBarPointerUp(e)}
          title="Bar"
        >
          <div className="bar-pip">{pipBlack}</div>
          <div className="bar-checkers-top">
            {previewBoard.bar[1] > 0 && <div className="checker checker-black">{previewBoard.bar[1]}</div>}
          </div>
          <div
            className={`cube-badge ${
              cube.owner === "Black" ? "cube-top" : cube.owner === "White" ? "cube-bottom" : ""
            }`}
            title={`Doubling Cube: ${cube.value}${cube.owner ? ` (${cube.owner})` : " (Centered)"}`}
          >
            {cubeDisplay}
          </div>
          <div className="bar-checkers-bottom">
            {previewBoard.bar[0] > 0 && <div className="checker checker-white">{previewBoard.bar[0]}</div>}
          </div>
          <div className="bar-pip">{pipWhite}</div>
        </div>

        <div className="board-half">
          <div className="board-row">{topRight.map((i) => renderPoint(i, true))}</div>
          <div className="board-row">{bottomRight.map((i) => renderPoint(i, false))}</div>
        </div>

        <div
          data-testid="bearoff-tray"
          className="bearoff-tray"
          onPointerUp={(e) => handleBearOffPointerUp(e)}
          title="Bear Off Tray"
        >
          <div className="tray-half tray-half-top">
            <div className="tray-chips-stack tray-chips-top">
              {Array.from({ length: Math.min(previewBoard.off[1], 15) }).map((_, i) => (
                <div key={i} className="bearoff-chip bearoff-chip-black" />
              ))}
            </div>
            <span className="tray-count">{previewBoard.off[1]}</span>
          </div>
          <div className="tray-half tray-half-bottom">
            <span className="tray-count">{previewBoard.off[0]}</span>
            <div className="tray-chips-stack tray-chips-bottom">
              {Array.from({ length: Math.min(previewBoard.off[0], 15) }).map((_, i) => (
                <div key={i} className="bearoff-chip bearoff-chip-white" />
              ))}
            </div>
          </div>
        </div>

        {flyingList.map((flying) => (
          <FlyingChecker key={flying.key} item={flying} />
        ))}

        {bestArrowSteps && bestArrowSteps.length > 0 && (
          <svg className="board-arrows-svg" viewBox="0 0 1000 640" preserveAspectRatio="none" aria-hidden="true">
            <defs>
              <marker id="hh-arrow" markerWidth="8" markerHeight="8" refX="6" refY="4" orient="auto">
                <path d="M0,0 L8,4 L0,8 Z" fill="rgba(210, 158, 120, 0.85)" />
              </marker>
            </defs>
            {bestArrowSteps.map((st, idx) => {
              const p1 = getPointArrowXY(turn, st.from, false);
              const p2 = getPointArrowXY(turn, st.to, true);
              const mx = (p1.x + p2.x) / 2;
              const my = (p1.y + p2.y) / 2 + (p1.y < 320 ? 36 : -36);
              return (
                <path
                  key={idx}
                  d={`M ${p1.x} ${p1.y} Q ${mx} ${my} ${p2.x} ${p2.y}`}
                  fill="none"
                  stroke="rgba(210, 158, 120, 0.72)"
                  strokeWidth="6"
                  strokeLinecap="round"
                  markerEnd="url(#hh-arrow)"
                />
              );
            })}
          </svg>
        )}

        {phase === "OpeningRoll" && (
          <>
            {dice && dice.d1 === dice.d2 && (
              <div className="board-center-btn center-left">
                <span className="status-pill pill-warn" data-testid="opening-tie-banner">
                  Tie ({dice.d1} vs {dice.d2}) — Roll again
                </span>
              </div>
            )}
            <div className="board-center-btn center-right">
              <button
                type="button"
                className="btn-board-action btn-board-primary"
                onClick={onRollDice}
                data-testid="btn-roll-opening"
              >
                {dice && dice.d1 === dice.d2 ? "Roll Again" : "Roll Opening"}
              </button>
            </div>
          </>
        )}

        {phase === "NeedRollOrDouble" && interactiveTurn && (
          <>
            {canDouble && (
              <div className="board-center-btn center-left">
                <button type="button" className="btn-board-action" onClick={onOfferDouble}>
                  Double
                </button>
              </div>
            )}
            <div className="board-center-btn center-right">
              <button type="button" className="btn-board-action btn-board-primary" onClick={onRollDice}>
                Roll
              </button>
            </div>
          </>
        )}

        {phase === "CubeOffered" && interactiveTurn && (
          <div className="board-center-btn center-right cube-response-group">
            <button
              type="button"
              className="btn-board-action btn-board-primary"
              onClick={() => onRespondDouble(true, false)}
            >
              Take
            </button>
            <button
              type="button"
              className="btn-board-action btn-board-danger"
              onClick={() => onRespondDouble(false, false)}
            >
              Pass
            </button>
            {beaverAllowed && (
              <button
                type="button"
                className="btn-board-action"
                onClick={() => onRespondDouble(true, true)}
              >
                Beaver
              </button>
            )}
          </div>
        )}

        {phase === "NeedMove" && interactiveTurn && pendingSteps.length > 0 && (
          <div className={`board-center-btn ${turn === "White" ? "center-left" : "center-right"}`}>
            <button type="button" className="btn-board-action" onClick={handleUndoStep}>
              Undo
            </button>
          </div>
        )}

        {(phase === "GameOver" || phase === "MatchOver") && lastGameWinner && (
          <div className="board-gameover-overlay">
            <div className="gameover-card">
              <div className="gameover-eyebrow">
                {phase === "MatchOver" ? "MATCH COMPLETE" : "GAME OVER"}
              </div>
              <h2
                className={`gameover-title ${
                  lastGameWinner[0] === "White" ? "gameover-win" : "gameover-lose"
                }`}
              >
                {lastGameWinner[0] === "White"
                  ? "You (White) Won!"
                  : vsComputer
                  ? "Computer (Black) Won!"
                  : "Black Won!"}
              </h2>
              <div className="gameover-detail">
                {lastGameWinner[1]} • +{lastGameWinner[2]}{" "}
                {lastGameWinner[2] === 1 ? "pt" : "pts"}
              </div>
              {score && (
                <div className="gameover-score">
                  Score: White {score[0]} – {score[1]} Black
                  {targetScore > 0 ? ` (to ${targetScore})` : ""}
                </div>
              )}
              {phase === "GameOver" && onStartNextGame && (
                <button type="button" className="btn-board-action" onClick={onStartNextGame}>
                  Start Next Game
                </button>
              )}
              {phase === "MatchOver" && onNewMatch && (
                <button type="button" className="btn-board-action" onClick={onNewMatch}>
                  New Match
                </button>
              )}
            </div>
          </div>
        )}

        <BoardDice
          dice={dice}
          turn={turn}
          diceOrder={diceOrder}
          dieStates={dieStates}
          canSwap={canInteract && !matchedCompleteMove}
          canEdit={canInteract && pendingSteps.length === 0}
          canConfirm={canInteract && matchedCompleteMove !== null}
          onSwapDice={() =>
            setSwapped((s) => {
              const next = !s;
              onPendingStateChange?.(pendingSteps, next);
              return next;
            })
          }
          onChangeDice={onChangeDice}
          onConfirmMove={handleConfirmPendingMove}
        />
      </div>

      <div className="point-numbers-strip">
        <div className="point-numbers-half">
          {bottomLeft.map((i) => (
            <span key={i}>{i + 1}</span>
          ))}
        </div>
        <div className="point-numbers-spacer" />
        <div className="point-numbers-half">
          {bottomRight.map((i) => (
            <span key={i}>{i + 1}</span>
          ))}
        </div>
        <div className="point-numbers-tray" />
      </div>
    </div>
  );
};
