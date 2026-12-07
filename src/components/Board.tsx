import React, { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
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
import { getRemainingBestMoveSteps } from "../utils/boardPerformance";
import { getBarCheckerCenter, getBearOffTrayCheckerCenter, getSourceCheckerSlot } from "../engine/boardAnimation";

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

const FlyingChecker = React.memo(({ item, durationMs }: { item: FlyingItem; durationMs: number }) => {
  const elRef = useRef<HTMLDivElement | null>(null);

  useLayoutEffect(() => {
    const el = elRef.current;
    if (!el) return;
    const anim = el.animate(
      [
        { transform: `translate3d(${item.fromX - 22}px, ${item.fromY - 22}px, 0) scale(1.02)`, offset: 0 },
        { transform: `translate3d(${item.toX - 22}px, ${item.toY - 22}px, 0) scale(1)`, offset: 1 },
      ],
      { duration: durationMs, easing: "cubic-bezier(0.2, 0.9, 0.3, 1)", fill: "forwards" }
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
});

interface BoardPointProps {
  idx: number;
  isTop: boolean;
  owner: Player | null;
  count: number;
  isSource: boolean;
  isDark: boolean;
}

const BoardPoint = React.memo(({ idx, isTop, owner, count, isSource, isDark }: BoardPointProps) => (
  <div
    data-testid={`point-${idx}`}
    className={`point ${isTop ? "point-top" : "point-bottom"} ${isDark ? "point-dark" : "point-light"} ${isSource ? "point-source" : ""}`}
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
));

interface BoardProps {
  matchId?: string;
  board: BoardType;
  turn: Player;
  phase: TurnPhase;
  dice: DiceRoll | null;
  cube: CubeState;
  cubeEnabled?: boolean;
  forcedPass?: boolean;
  canDouble: boolean;
  canTakeDouble?: boolean;
  beaverAllowed: boolean;
  canRaccoon?: boolean;
  pipWhite: number;
  pipBlack: number;
  legalMoves: MoveSequence[];
  bestArrowSteps?: CheckerStep[] | null;
  externalPendingSteps?: CheckerStep[];
  initialPendingSteps?: CheckerStep[];
  initialDiceSwapped?: boolean;
  checkerAnimationDurationMs?: number;
  interactiveTurn?: boolean;
  lastGameWinner?: [Player, string, number] | null;
  score?: [number, number];
  targetScore?: number;
  vsComputer?: boolean;
  undoTrigger?: number;
  onPlayMove: (steps: CheckerStep[]) => Promise<boolean> | boolean | void;
  onPendingStateChange?: (steps: CheckerStep[], swapped: boolean) => void;
  onRollDice: () => void;
  onOfferDouble: () => void;
  onRespondDouble: (take: boolean, isBeaver: boolean) => void;
  onOfferRaccoon?: () => void;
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

function stepMatchesDie(st: CheckerStep, die: number): boolean {
  if (st.to > 0) {
    return st.from - st.to === die;
  }
  return st.from <= die;
}

/**
 * Tray clicks bear off the highest legal checker, following this app's board interaction policy.
 * Legal-step generation remains authoritative for exact/oversize die rules.
 */
export function getGreedyBearOffStep(steps: CheckerStep[]): CheckerStep | undefined {
  return steps.filter((step) => step.to === 0).sort((a, b) => b.from - a.from)[0];
}

/** Hides destination checkers until their flying animation has actually landed. */
export function getVisibleCheckerCount(totalCount: number, inFlightLandingCount: number): number {
  return Math.max(0, totalCount - inFlightLandingCount);
}

export const Board: React.FC<BoardProps> = ({
  matchId = "",
  board,
  turn,
  phase,
  dice,
  cube,
  cubeEnabled = true,
  forcedPass = false,
  canDouble,
  canTakeDouble = true,
  beaverAllowed,
  canRaccoon = false,
  pipWhite,
  pipBlack,
  legalMoves,
  bestArrowSteps,
  externalPendingSteps,
  initialPendingSteps,
  initialDiceSwapped = false,
  checkerAnimationDurationMs = 145,
  interactiveTurn = true,
  lastGameWinner,
  score,
  targetScore = 0,
  vsComputer = true,
  undoTrigger = 0,
  onPlayMove,
  onPendingStateChange,
  onRollDice,
  onOfferDouble,
  onRespondDouble,
  onOfferRaccoon = () => {},
  onStartNextGame,
  onNewMatch,
}) => {
  const [pendingSteps, setPendingSteps] = useState<CheckerStep[]>([]);
  const pendingStepsRef = useRef(pendingSteps);
  pendingStepsRef.current = pendingSteps;
  const [swapped, setSwapped] = useState(false);
  const prevExtLenRef = React.useRef(0);
  const animCounterRef = React.useRef(1);
  const boardFrameRef = React.useRef<HTMLDivElement>(null);
  const [flyingList, setFlyingList] = useState<FlyingItem[]>([]);
  const [isConfirmingMove, setIsConfirmingMove] = useState(false);
  const confirmInFlightRef = useRef(false);
  const autoConfirmScheduledRef = useRef(false);
  const autoConfirmTimerRef = useRef<ReturnType<typeof setTimeout> | null>(null);
  const pendingTimersRef = useRef<Set<ReturnType<typeof setTimeout>>>(new Set());
  const animationTimersRef = useRef<Map<number, Set<ReturnType<typeof setTimeout>>>>(new Map());
  const animationBatchIdsByStepRef = useRef<number[]>([]);
  const dragRef = useRef<{ from: number; x: number; y: number; pointerId: number } | null>(null);
  const suppressClickRef = useRef(false);

  const scheduleBoardTimeout = (callback: () => void, delayMs: number, batchId?: number) => {
    const timer = setTimeout(() => {
      pendingTimersRef.current.delete(timer);
      if (batchId !== undefined) {
        const batchTimers = animationTimersRef.current.get(batchId);
        batchTimers?.delete(timer);
        if (batchTimers?.size === 0) animationTimersRef.current.delete(batchId);
      }
      callback();
    }, delayMs);
    pendingTimersRef.current.add(timer);
    if (batchId !== undefined) {
      const batchTimers = animationTimersRef.current.get(batchId) ?? new Set<ReturnType<typeof setTimeout>>();
      batchTimers.add(timer);
      animationTimersRef.current.set(batchId, batchTimers);
    }
    return timer;
  };

  const cancelAnimationBatch = (batchId: number) => {
    const timers = animationTimersRef.current.get(batchId);
    if (timers) {
      for (const timer of timers) {
        clearTimeout(timer);
        pendingTimersRef.current.delete(timer);
      }
      animationTimersRef.current.delete(batchId);
    }
    setFlyingList((current) => current.filter((item) => item.batchId !== batchId));
  };

  const cancelAllPendingAnimations = () => {
    const batchIds = animationBatchIdsByStepRef.current.splice(0);
    for (const batchId of batchIds) cancelAnimationBatch(batchId);
  };

  const cancelScheduledAutoConfirm = () => {
    if (!autoConfirmScheduledRef.current) return;
    if (autoConfirmTimerRef.current !== null) {
      clearTimeout(autoConfirmTimerRef.current);
      pendingTimersRef.current.delete(autoConfirmTimerRef.current);
      autoConfirmTimerRef.current = null;
    }
    autoConfirmScheduledRef.current = false;
    confirmInFlightRef.current = false;
    setIsConfirmingMove(false);
  };

  const clearBoardTimeouts = useCallback(() => {
    for (const timer of pendingTimersRef.current) clearTimeout(timer);
    pendingTimersRef.current.clear();
    autoConfirmTimerRef.current = null;
    animationTimersRef.current.clear();
    animationBatchIdsByStepRef.current = [];
  }, []);

  useEffect(() => () => clearBoardTimeouts(), [clearBoardTimeouts]);
  const [arrowLayout, setArrowLayout] = useState<{
    key: string;
    w: number;
    h: number;
    items: { x1: number; y1: number; x2: number; y2: number; r: number }[];
  } | null>(null);

  const canInteract = phase === "NeedMove" && interactiveTurn;
  const swapDiceOrder = useCallback(() => setSwapped((current) => {
    const next = !current;
    onPendingStateChange?.(pendingSteps, next);
    return next;
  }), [onPendingStateChange, pendingSteps]);
  const activePendingSteps = interactiveTurn ? pendingSteps : (externalPendingSteps ?? []);

  const boardKey = useMemo(
    () =>
      `${matchId}-${turn}-${phase}-${dice?.d1 ?? 0}-${dice?.d2 ?? 0}-${board.points.join(",")}-${board.bar.join(",")}-${board.off.join(",")}-${legalMoves.length}`,
    [matchId, turn, phase, dice, board, legalMoves.length]
  );
  const boardKeyRef = useRef(boardKey);
  boardKeyRef.current = boardKey;
  const previousBoardKeyRef = useRef(boardKey);

  useEffect(() => {
    // Timers belong to the previous position/turn; never let delayed sounds,
    // animation cleanup, or auto-confirm callbacks leak into a new board state.
    const boardPositionChanged = previousBoardKeyRef.current !== boardKey;
    previousBoardKeyRef.current = boardKey;
    clearBoardTimeouts();
    // A changed position invalidates every old confirmation. An interaction-mode
    // change only cancels a still-scheduled auto-confirm; an already submitted
    // manual confirmation remains valid while the board itself is unchanged.
    if (boardPositionChanged || autoConfirmScheduledRef.current) {
      autoConfirmScheduledRef.current = false;
      confirmInFlightRef.current = false;
      setIsConfirmingMove(false);
    }
    let restored: CheckerStep[] = [];
    if (interactiveTurn && initialPendingSteps && initialPendingSteps.length > 0) {
      const check = computePlayableNextSteps(board, turn, dice, initialPendingSteps, legalMoves);
      if (check.isMoveComplete || check.playableSteps.length > 0) {
        restored = initialPendingSteps;
      }
    }
    setPendingSteps(restored);
    // A turn/position reset invalidates any pointer gesture started on the old board.
    dragRef.current = null;
    suppressClickRef.current = false;
    setSwapped(interactiveTurn ? initialDiceSwapped : false);
    setFlyingList([]);
    prevExtLenRef.current = 0;
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [boardKey, interactiveTurn]);

  useEffect(() => {
    if (interactiveTurn) return;
    const ext = externalPendingSteps ?? [];
    if (ext.length > prevExtLenRef.current) {
      const latest = ext[ext.length - 1];
      triggerStepAnimation(latest, ext.slice(0, -1));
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

  // Build landing counts once per animation update instead of rescanning every
  // flying checker for each of the board's 24 points.
  const inFlightLandingCounts = useMemo(() => {
    const counts = new Map<Player, Map<number, number>>();
    for (const flying of flyingList) {
      let playerCounts = counts.get(flying.player);
      if (!playerCounts) {
        playerCounts = new Map<number, number>();
        counts.set(flying.player, playerCounts);
      }
      playerCounts.set(flying.relTo, (playerCounts.get(flying.relTo) ?? 0) + 1);
    }
    return counts;
  }, [flyingList]);

  // Keep the recommendation visible while the user plays its steps, including
  // a different legal die order. Any step outside the recommended line hides it.
  const remainingBestArrowSteps = useMemo(() => {
    if (!bestArrowSteps?.length) return [];
    if (!canInteract || activePendingSteps.length === 0) return bestArrowSteps;
    return getRemainingBestMoveSteps(bestArrowSteps, activePendingSteps) ?? [];
  }, [bestArrowSteps, canInteract, activePendingSteps]);

  const arrowLayoutKey = useMemo(
    () => JSON.stringify([
      remainingBestArrowSteps.map((step) => [step.from, step.to, Boolean(step.hit)]),
      previewBoard.points,
      previewBoard.bar,
      previewBoard.off,
      turn,
    ]),
    [remainingBestArrowSteps, previewBoard, turn]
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

  const logMoveDiag = useCallback((reason: string, fromPt: number | null, toPt: number | null) => {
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
  }, [turn, phase, dice, remainingDice, legalMoves.length, pendingSteps, canInteract, interactiveTurn]);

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

    // When the whole turn can use only one die, the higher die is mandatory.
    // A bear-off from the highest occupied home point may match both dice
    // (overshoot with either), so the step itself cannot identify which die
    // was consumed. Keep the visual die state aligned with the engine rule,
    // even when a custom/imported roll is stored low-die first.
    if (
      activePendingSteps.length === 1 &&
      legalMoves.length > 0 &&
      legalMoves.every((move) => move.steps.length === 1)
    ) {
      const highDie = Math.max(dice.d1, dice.d2);
      if (stepMatchesDie(activePendingSteps[0], highDie)) {
        return leftDie === highDie ? [true, false] : [false, true];
      }
    }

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
  }, [dice, diceOrder, activePendingSteps, legalMoves]);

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

  const triggerStepAnimation = (st: CheckerStep, priorSteps?: CheckerStep[]) => {
    const frameEl = boardFrameRef.current;
    const width = frameEl ? frameEl.clientWidth : 800;
    const height = frameEl ? frameEl.clientHeight : 540;
    const getCheckerCenter = (relPt: number, player: Player, slot: number): { x: number; y: number } | null => {
      if (relPt < 1 || relPt > 24) return null;
      const canonicalIdx = relToCanonical(player, relPt);
      const point = frameEl?.querySelector<HTMLElement>(`[data-testid="point-${canonicalIdx}"]`);
      if (!frameEl || !point) return null;
      const pointRect = point.getBoundingClientRect();
      const checker = point.querySelector<HTMLElement>(".checkers-stack .checker");
      const checkerRect = checker?.getBoundingClientRect();
      const checkerHeight = 44;
      const isTop = canonicalIdx >= 12;
      const frameTop = frameEl.getBoundingClientRect().top;
      const firstCheckerCenterY = checkerRect
        ? checkerRect.top - frameTop + checkerRect.height / 2
        : isTop
          ? pointRect.top - frameTop + checkerHeight / 2
          : pointRect.bottom - frameTop - checkerHeight / 2;
      return {
        x: pointRect.left - frameEl.getBoundingClientRect().left + pointRect.width / 2,
        y: firstCheckerCenterY + (isTop ? 1 : -1) * slot * checkerHeight,
      };
    };
    // AI steps arrive through externalPendingSteps after they have already
    // entered previewBoard. Rebuild the board immediately before this step so
    // both source and destination slots use the exact pre-step position.
    const animationBoard = priorSteps
      ? applyStepsPreview(board, turn, priorSteps)
      : previewBoard;
    const sourceCheckerCount = st.from > 0 && st.from <= 24
      ? Math.max(0, relativeAt(animationBoard, turn, st.from))
      : 0;
    const getBarCenter = (player: Player): { x: number; y: number } | null => {
      if (!frameEl) return null;
      const lane = frameEl.querySelector<HTMLElement>(
        player === "White" ? ".bar-checkers-bottom" : ".bar-checkers-top"
      );
      if (!lane) return null;
      return getBarCheckerCenter(lane.getBoundingClientRect(), frameEl.getBoundingClientRect());
    };
    const sourceCenter = st.from === 25
      ? getBarCenter(turn)
      : getCheckerCenter(st.from, turn, getSourceCheckerSlot(sourceCheckerCount));
    const destinationCount = st.to > 0 && !st.hit
      ? Math.max(0, relativeAt(animationBoard, turn, st.to))
      : 0;
    const destinationCenter = st.to === 0
      ? (() => {
          if (!frameEl) return null;
          const stack = frameEl.querySelector<HTMLElement>(
            turn === "White"
              ? ".tray-half-bottom .tray-chips-stack"
              : ".tray-half-top .tray-chips-stack"
          );
          if (!stack) return null;
          const playerIndex = turn === "White" ? 0 : 1;
          const visibleOffCount = getVisibleCheckerCount(
            animationBoard.off[playerIndex],
            inFlightLandingCounts.get(turn)?.get(0) ?? 0
          );
          return getBearOffTrayCheckerCenter(
            stack.getBoundingClientRect(),
            frameEl.getBoundingClientRect(),
            turn,
            visibleOffCount,
            priorSteps !== undefined
          );
        })()
      : getCheckerCenter(st.to, turn, Math.min(destinationCount, 4));
    const p1 = sourceCenter ?? getPointPercentXY(turn, st.from);
    const p2 = destinationCenter ?? getPointPercentXY(turn, st.to);
    const batchId = animCounterRef.current++;

    const items: FlyingItem[] = [
      {
        batchId,
        fromX: sourceCenter?.x ?? (p1.x / 100) * width,
        fromY: sourceCenter?.y ?? (p1.y / 100) * height,
        toX: destinationCenter?.x ?? (p2.x / 100) * width,
        toY: destinationCenter?.y ?? (p2.y / 100) * height,
        player: turn,
        relTo: st.to,
        key: `${batchId}-main`,
      },
    ];

    if (st.hit && st.to > 0) {
      const opp: Player = turn === "White" ? "Black" : "White";
      const oppFromRel = 25 - st.to;
      // The blot is the only checker on this point. Animate it from its
      // actual rendered slot instead of the point's generic percentage center.
      const hitCheckerCenter = getCheckerCenter(oppFromRel, opp, 0);
      const hitStart = hitCheckerCenter ?? getPointPercentXY(opp, oppFromRel);
      const hitBar = getPointPercentXY(opp, 25);
      const hitBarCenter = getBarCenter(opp);
      items.push({
        batchId,
        fromX: hitCheckerCenter?.x ?? (hitStart.x / 100) * width,
        fromY: hitCheckerCenter?.y ?? (hitStart.y / 100) * height,
        toX: hitBarCenter?.x ?? (hitBar.x / 100) * width,
        toY: hitBarCenter?.y ?? (hitBar.y / 100) * height,
        player: opp,
        relTo: 25,
        key: `${batchId}-hit`,
      });
      scheduleBoardTimeout(() => playHitSound(), 125, batchId);
    } else {
      scheduleBoardTimeout(() => playMoveSound(st.to === 0), 125, batchId);
    }

    setFlyingList((cur) => [...cur, ...items]);
    scheduleBoardTimeout(() => {
      setFlyingList((cur) => cur.filter((item) => item.batchId !== batchId));
    }, checkerAnimationDurationMs + 20, batchId);
    return batchId;
  };

  // 1-click auto-move from `relFrom` prioritizing the active left die first, then right die
  const playOneClickFrom = (relFrom: number, relTo?: number) => {
    if (!canInteract || matchedCompleteMove || !dice) return;
    const candidates = playableRemainingSteps.filter((st) => st.from === relFrom && (relTo === undefined || st.to === relTo));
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

    const animationBatchId = triggerStepAnimation(stepToApply);
    animationBatchIdsByStepRef.current.push(animationBatchId);

    // If this step bears off the 15th checker, win immediately without requiring a dice click!
    if (nextPreview.off[pIdx] === 15) {
      const winCheck = computePlayableNextSteps(board, turn, dice, nextSteps, legalMoves);
      if (winCheck.isMoveComplete) {
        setPendingSteps(nextSteps);
        onPendingStateChange?.(nextSteps, swapped);
        // Persist the completed pending turn before the delayed auto-commit so
        // autosave/recovery cannot lose the final bear-off during its animation.
        // Lock confirmation immediately; the final checker is still animating.
        const autoConfirmBoardKey = boardKey;
        autoConfirmScheduledRef.current = true;
        confirmInFlightRef.current = true;
        setIsConfirmingMove(true);
        autoConfirmTimerRef.current = scheduleBoardTimeout(() => {
          autoConfirmTimerRef.current = null;
          autoConfirmScheduledRef.current = false;
          void (async () => {
            try {
              const ok = await onPlayMove(nextSteps);
              if (ok !== false) {
                if (boardKeyRef.current === autoConfirmBoardKey || pendingStepsRef.current.length === 0) {
                  setPendingSteps([]);
                  onPendingStateChange?.([], false);
                }
              } else {
                // A Tutor block or backend rejection leaves this move pending.
                if (boardKeyRef.current === autoConfirmBoardKey) {
                  onPendingStateChange?.(nextSteps, swapped);
                }
              }
            } finally {
              if (boardKeyRef.current === autoConfirmBoardKey) {
                confirmInFlightRef.current = false;
                setIsConfirmingMove(false);
              }
            }
          })();
        }, checkerAnimationDurationMs + 40);
        return;
      }
    }

    setPendingSteps(nextSteps);
    onPendingStateChange?.(nextSteps, swapped);
  };

  const handlePointClick = (canonicalIdx: number) => {
    if (suppressClickRef.current) {
      suppressClickRef.current = false;
      return;
    }
    if (!canInteract || matchedCompleteMove) return;
    const relPt = canonicalToRel(turn, canonicalIdx);
    if (availableSources.has(relPt)) {
      playOneClickFrom(relPt);
      return;
    }
    const destinationMoves = playableRemainingSteps.filter((step) => step.to === relPt);
    if (destinationMoves.length > 0) {
      const [leftDie, rightDie] = diceOrder;
      const [leftUsed, rightUsed] = usedFlags;
      const chosen =
        (leftUsed ? undefined : destinationMoves.find((step) => stepMatchesDie(step, leftDie))) ??
        (rightUsed ? undefined : destinationMoves.find((step) => stepMatchesDie(step, rightDie))) ??
        destinationMoves[0];
      playOneClickFrom(chosen.from, relPt);
      return;
    }
    logMoveDiag("point_click_not_available_source_or_destination", relPt, null);
  };

  const handlePointerDown = (event: React.PointerEvent<HTMLDivElement>) => {
    if (!canInteract || matchedCompleteMove || event.button !== 0) return;
    // A previous drag may have ended outside the board without a pointer-up.
    // Start every new primary-pointer gesture from a clean drag state.
    dragRef.current = null;
    suppressClickRef.current = false;
    // Keep keyboard follow-up controls (Space to confirm) available after a board move.
    event.currentTarget.focus();
    const target = event.target;
    if (!(target instanceof Element)) return;
    const point = target.closest<HTMLElement>('[data-testid^="point-"]');
    const bar = target.closest<HTMLElement>('[data-testid="bar"]');
    let from: number | null = null;
    if (point) {
      const idx = Number(point.dataset.testid?.slice("point-".length));
      if (Number.isInteger(idx) && idx >= 0 && idx < 24) from = canonicalToRel(turn, idx);
    } else if (bar) {
      from = 25;
    }
    if (from !== null && availableSources.has(from)) {
      dragRef.current = { from, x: event.clientX, y: event.clientY, pointerId: event.pointerId };
    }
  };

  const handlePointerCancel = (event: React.PointerEvent<HTMLDivElement>) => {
    // Ignore cancellation from a different finger/pen than the active drag.
    if (dragRef.current?.pointerId !== event.pointerId) return;
    dragRef.current = null;
    suppressClickRef.current = false;
  };

  const handlePointerUp = (event: React.PointerEvent<HTMLDivElement>) => {
    const drag = dragRef.current;
    if (!drag || drag.pointerId !== event.pointerId) return;
    dragRef.current = null;
    if (!canInteract || matchedCompleteMove) return;
    const moved = Math.hypot(event.clientX - drag.x, event.clientY - drag.y) >= 5;
    if (!moved) return;
    // A real drag must never fall through to the click-to-move handler,
    // even when its destination is invalid or is the original source point.
    suppressClickRef.current = true;
    scheduleBoardTimeout(() => { suppressClickRef.current = false; }, 350);
    const target = event.target;
    if (!(target instanceof Element)) return;
    const tray = target.closest<HTMLElement>('[data-testid="bearoff-tray"]');
    const point = target.closest<HTMLElement>('[data-testid^="point-"]');
    let destination: number | null = tray ? 0 : null;
    if (point) {
      const idx = Number(point.dataset.testid?.slice("point-".length));
      if (Number.isInteger(idx) && idx >= 0 && idx < 24) destination = canonicalToRel(turn, idx);
    }
    if (destination === null || destination === drag.from) return;
    const candidates = playableRemainingSteps.filter((step) => step.from === drag.from && step.to === destination);
    if (candidates.length === 0) return;
    playOneClickFrom(drag.from, destination);
  };

  const handleBoardFrameClick = (event: React.MouseEvent<HTMLDivElement>) => {
    const target = event.target;
    if (!(target instanceof Element)) return;
    const point = target.closest<HTMLElement>('[data-testid^="point-"]');
    if (!point) return;
    const canonicalIdx = Number(point.dataset.testid?.slice("point-".length));
    if (Number.isInteger(canonicalIdx) && canonicalIdx >= 0 && canonicalIdx < 24) {
      handlePointClick(canonicalIdx);
    }
  };

  const handleBarClick = () => {
    if (suppressClickRef.current) {
      suppressClickRef.current = false;
      return;
    }
    if (!canInteract || matchedCompleteMove) return;
    if (availableSources.has(25)) {
      playOneClickFrom(25);
    }
  };

  const handleBearOffClick = () => {
    if (suppressClickRef.current) {
      suppressClickRef.current = false;
      return;
    }
    if (!canInteract || matchedCompleteMove) return;
    const greedy = getGreedyBearOffStep(playableRemainingSteps);
    if (greedy) {
      applyChosenStep(greedy);
    }
  };

  const handleUndoStep = () => {
    if (pendingSteps.length === 0 || (confirmInFlightRef.current && !autoConfirmScheduledRef.current)) return;
    cancelScheduledAutoConfirm();
    playUndoSound();
    const animationBatchId = animationBatchIdsByStepRef.current.pop();
    if (animationBatchId !== undefined) cancelAnimationBatch(animationBatchId);
    const next = pendingSteps.slice(0, -1);
    setPendingSteps(next);
    onPendingStateChange?.(next, swapped);
  };

  // XG2 behavior: right-click anywhere on the board cancels the whole
  // unfinished turn; with no checker steps pending it switches the active die.
  const handleBoardContextMenu = (event: React.MouseEvent<HTMLDivElement>) => {
    event.preventDefault();
    if (!canInteract || !dice || (confirmInFlightRef.current && !autoConfirmScheduledRef.current)) return;
    if (pendingSteps.length > 0) {
      cancelScheduledAutoConfirm();
      playUndoSound();
      cancelAllPendingAnimations();
      setPendingSteps([]);
      onPendingStateChange?.([], swapped);
      return;
    }
    swapDiceOrder();
  };

  useEffect(() => {
    if (undoTrigger > 0 && canInteract && pendingSteps.length > 0) {
      handleUndoStep();
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [undoTrigger]);

  useLayoutEffect(() => {
    const frame = boardFrameRef.current;
    if (!frame || remainingBestArrowSteps.length === 0) {
      setArrowLayout(null);
      return;
    }
    const fRect = frame.getBoundingClientRect();
    if (fRect.width === 0 || fRect.height === 0) {
      setArrowLayout(null);
      return;
    }

    // Cache geometry for this layout pass so repeated arrow endpoints do not
    // trigger duplicate selector lookups and layout reads.
    const rectCache = new Map<string, DOMRect>();
    const getCachedRect = (selector: string): DOMRect | null => {
      const cached = rectCache.get(selector);
      if (cached) return cached;
      const element = frame.querySelector<HTMLElement>(selector);
      if (!element) return null;
      const rect = element.getBoundingClientRect();
      rectCache.set(selector, rect);
      return rect;
    };

    const simCount = new Map<number, number>();
    for (let rel = 1; rel <= 24; rel++) {
      simCount.set(rel, Math.max(0, relativeAt(previewBoard, turn, rel)));
    }
    const pIdx = turn === "White" ? 0 : 1;
    simCount.set(25, previewBoard.bar[pIdx]);
    simCount.set(0, previewBoard.off[pIdx]);

    const getCenterForSlot = (relPt: number, slotIdx: number): { x: number; y: number } => {
      const clampedSlot = Math.min(Math.max(slotIdx, 0), 4);
      if (relPt === 25) {
        const laneSelector = turn === "White" ? ".bar-checkers-bottom" : ".bar-checkers-top";
        const laneRect = getCachedRect(laneSelector);
        if (laneRect) return getBarCheckerCenter(laneRect, fRect);
      }
      if (relPt === 0) {
        const playerIndex = turn === "White" ? 0 : 1;
        const stackSelector = turn === "White"
          ? ".tray-half-bottom .tray-chips-stack"
          : ".tray-half-top .tray-chips-stack";
        const stackRect = getCachedRect(stackSelector);
        if (stackRect) {
          const existingOff = previewBoard.off[playerIndex];
          return getBearOffTrayCheckerCenter(
            stackRect,
            fRect,
            turn,
            existingOff,
            false,
            Math.max(0, slotIdx - existingOff)
          );
        }
      }
      const cIdx = relToCanonical(turn, relPt);
      const r = getCachedRect(`[data-testid="point-${cIdx}"]`);
      if (!r) {
        const pct = getPointPercentXY(turn, relPt);
        return { x: (pct.x / 100) * fRect.width, y: (pct.y / 100) * fRect.height };
      }
      const isTop = cIdx >= 12;
      const checkerRect = getCachedRect(
        `[data-testid="point-${cIdx}"] .checkers-stack .checker`
      );
      // Use the untransformed CSS layout size; getBoundingClientRect includes hover scaling.
      const checkerSize = 44;
      const x = r.left - fRect.left + r.width / 2;
      const firstCheckerCenterY = checkerRect
        ? checkerRect.top - fRect.top + checkerSize / 2
        : isTop
          ? r.top - fRect.top + checkerSize / 2
          : r.bottom - fRect.top - checkerSize / 2;
      const y = firstCheckerCenterY + (isTop ? 1 : -1) * clampedSlot * checkerSize;
      return { x, y };
    };

    const items = remainingBestArrowSteps.map((st) => {
      const curFrom = simCount.get(st.from) ?? 1;
      const fromSlot = Math.max(0, curFrom - 1);
      simCount.set(st.from, Math.max(0, curFrom - 1));

      const curTo = simCount.get(st.to) ?? 0;
      const toSlot = curTo;
      simCount.set(st.to, curTo + 1);

      const p1 = getCenterForSlot(st.from, fromSlot);
      const p2 = getCenterForSlot(st.to, toSlot);
      return { x1: p1.x, y1: p1.y, x2: p2.x, y2: p2.y, r: 20 };
    });

    setArrowLayout({ key: arrowLayoutKey, w: fRect.width, h: fRect.height, items });
  }, [remainingBestArrowSteps, previewBoard, turn, arrowLayoutKey]);

  const handleConfirmPendingMove = useCallback(async () => {
    if (!matchedCompleteMove || confirmInFlightRef.current) return;
     const confirmationBoardKey = boardKey;
    confirmInFlightRef.current = true;
    setIsConfirmingMove(true);
    try {
      const ok = await onPlayMove(matchedCompleteMove.steps);
      if (ok !== false) {
        if (boardKeyRef.current === confirmationBoardKey || pendingStepsRef.current.length === 0) {
          setPendingSteps([]);
          onPendingStateChange?.([], false);
        }
      } else {
        // Keep autosave/recovery aligned with the still-visible completed move.
        if (boardKeyRef.current === confirmationBoardKey) {
          onPendingStateChange?.(matchedCompleteMove.steps, swapped);
        }
        logMoveDiag("confirm_move_rejected_or_paused", null, null);
      }
    } finally {
      if (boardKeyRef.current === confirmationBoardKey) {
        confirmInFlightRef.current = false;
        setIsConfirmingMove(false);
      }
    }
  }, [matchedCompleteMove, onPlayMove, onPendingStateChange, logMoveDiag, boardKey]);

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
      ? inFlightLandingCounts.get(owner)?.get(ownerRelPt) ?? 0
      : 0;
    const count = getVisibleCheckerCount(rawCount, inFlightLanding);
    const isSource = canInteract && availableSources.has(relPt);
    const isDark = idx % 2 === 0;

    return (
      <BoardPoint
        key={idx}
        idx={idx}
        isTop={isTop}
        owner={owner}
        count={count}
        isSource={isSource}
        isDark={isDark}
      />
    );
  };

  const cubeDisplay = phase === "CubeOffered" ? cube.value * 2 : cube.value === 1 ? 64 : cube.value;

  return (
    <div className="board-wrapper" dir="ltr" style={{ direction: "ltr" }}>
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
        dir="ltr"
        style={{ direction: "ltr" }}
        ref={boardFrameRef}
        tabIndex={0}
        aria-label="Backgammon board. Click a checker or its destination to move, or drag a checker; press Space to roll or confirm a completed move."
        onContextMenu={handleBoardContextMenu}
        onPointerDown={handlePointerDown}
        onPointerUp={handlePointerUp}
        onPointerCancel={handlePointerCancel}
        onClick={handleBoardFrameClick}
        onKeyDown={(event) => {
          if (event.code !== "Space" || event.repeat) return;
          const target = event.target;
          if (target instanceof HTMLElement && target.closest("button, input, textarea, select, [contenteditable='true']")) return;
          if (!interactiveTurn) return;
          if (phase === "NeedRollOrDouble" || phase === "OpeningRoll") {
            event.preventDefault();
            onRollDice();
            return;
          }
          if (phase === "NeedMove" && matchedCompleteMove) {
            event.preventDefault();
            void handleConfirmPendingMove();
          }
        }}
      >
        <div className="board-half">
          <div className="board-row">{topLeft.map((i) => renderPoint(i, true))}</div>
          <div className="board-row">{bottomLeft.map((i) => renderPoint(i, false))}</div>
        </div>

        <div
          data-testid="bar"
          className={`board-bar ${canInteract && availableSources.has(25) ? "point-source" : ""}`}
          onClick={handleBarClick}
          title="Bar"
        >
          <div className="bar-pip">{pipBlack}</div>
          <div className="bar-checkers-top">
            {getVisibleCheckerCount(previewBoard.bar[1], inFlightLandingCounts.get("Black")?.get(25) ?? 0) > 0 && (
              <div className="checker checker-black">
                {getVisibleCheckerCount(previewBoard.bar[1], inFlightLandingCounts.get("Black")?.get(25) ?? 0)}
              </div>
            )}
          </div>
          {cubeEnabled && (
            <button
              type="button"
              className={`cube-badge ${
                cube.owner === "Black" ? "cube-top" : cube.owner === "White" ? "cube-bottom" : ""
              }`}
              disabled={!interactiveTurn || (phase === "CubeOffered" ? !canTakeDouble : !(phase === "NeedRollOrDouble" && canDouble))}
              onClick={() => {
                if (!interactiveTurn) return;
                if (phase === "NeedRollOrDouble" && canDouble) onOfferDouble();
                else if (phase === "CubeOffered") onRespondDouble(true, false);
              }}
              onContextMenu={(event) => {
                event.preventDefault();
                event.stopPropagation();
                if (!interactiveTurn) return;
                if (phase === "CubeOffered") onRespondDouble(false, false);
              }}
              title={phase === "CubeOffered" ? (canTakeDouble ? "Left-click to take; right-click to pass" : "Take exceeds the cube limit; use Pass") : "Click to offer a double"}
              aria-label={phase === "CubeOffered" ? (canTakeDouble ? "Doubling cube: take or right-click to pass" : "Doubling cube: take unavailable; pass") : "Doubling cube"}
            >
              {cubeDisplay}
            </button>
          )}
          <div className="bar-checkers-bottom">
            {getVisibleCheckerCount(previewBoard.bar[0], inFlightLandingCounts.get("White")?.get(25) ?? 0) > 0 && (
              <div className="checker checker-white">
                {getVisibleCheckerCount(previewBoard.bar[0], inFlightLandingCounts.get("White")?.get(25) ?? 0)}
              </div>
            )}
          </div>
          <div className="bar-pip">{pipWhite}</div>
        </div>

        <div className="board-half">
          <div className="board-row">{topRight.map((i) => renderPoint(i, true))}</div>
          <div className="board-row">{bottomRight.map((i) => renderPoint(i, false))}</div>
        </div>

        {forcedPass && phase === "NeedRollOrDouble" && (
          <div className="forced-pass-banner" role="status" aria-live="polite">
            <strong>Forced</strong>
            <span>No legal move — turn passed</span>
          </div>
        )}

        <div
          data-testid="bearoff-tray"
          className="bearoff-tray"
          onClick={handleBearOffClick}
          title="Bear Off Tray"
        >
          <div className="tray-half tray-half-top">
            <div className="tray-chips-stack tray-chips-top">
              {Array.from({ length: Math.min(getVisibleCheckerCount(previewBoard.off[1], inFlightLandingCounts.get("Black")?.get(0) ?? 0), 15) }).map((_, i) => (
                <div key={i} className="bearoff-chip bearoff-chip-black" />
              ))}
            </div>
            <span className="tray-count">{getVisibleCheckerCount(previewBoard.off[1], inFlightLandingCounts.get("Black")?.get(0) ?? 0)}</span>
          </div>
          <div className="tray-half tray-half-bottom">
            <span className="tray-count">{getVisibleCheckerCount(previewBoard.off[0], inFlightLandingCounts.get("White")?.get(0) ?? 0)}</span>
            <div className="tray-chips-stack tray-chips-bottom">
              {Array.from({ length: Math.min(getVisibleCheckerCount(previewBoard.off[0], inFlightLandingCounts.get("White")?.get(0) ?? 0), 15) }).map((_, i) => (
                <div key={i} className="bearoff-chip bearoff-chip-white" />
              ))}
            </div>
          </div>
        </div>

        {flyingList.map((flying) => (
          <FlyingChecker key={flying.key} item={flying} durationMs={checkerAnimationDurationMs} />
        ))}

        {arrowLayout?.key === arrowLayoutKey && arrowLayout.items.length > 0 && (
          <svg
            className="board-arrows-svg"
            viewBox={`0 0 ${arrowLayout.w} ${arrowLayout.h}`}
            preserveAspectRatio="none"
            aria-hidden="true"
          >
            <defs>
              <marker id="hh-arrow" markerWidth="7" markerHeight="7" refX="5.5" refY="3.5" orient="auto">
                <path d="M0,0 L7,3.5 L0,7 Z" fill="rgba(210, 158, 120, 0.9)" />
              </marker>
            </defs>
            {arrowLayout.items.map((it, idx) => {
              const mx = (it.x1 + it.x2) / 2;
              const my = (it.y1 + it.y2) / 2 + (it.y1 < arrowLayout.h / 2 ? 28 : -28);
              // The destination is the exact center of the live checker slot.
              // Keep the arrowhead anchored there; do not shift the move endpoint.
              return (
                <g key={idx}>
                  <path
                    d={`M ${it.x1} ${it.y1} Q ${mx} ${my} ${it.x2} ${it.y2}`}
                    fill="none"
                    stroke="rgba(210, 158, 120, 0.82)"
                    strokeWidth="4.5"
                    strokeLinecap="round"
                    markerEnd="url(#hh-arrow)"
                  />
                </g>
              );
            })}
          </svg>
        )}

        {phase === "OpeningRoll" && (
          <>
            {dice && dice.d1 === dice.d2 ? (
              <div className="opening-tie-banner">
                <span className="status-pill pill-warn" data-testid="opening-tie-banner">
                  Tie ({dice.d1} vs {dice.d2}) — Re-rolling...
                </span>
              </div>
            ) : (
              <div className="board-center-btn center-right">
                <button
                  type="button"
                  className="btn-board-action btn-board-primary"
                  onClick={onRollDice}
                  data-testid="btn-roll-opening"
                >
                  Roll Opening
                </button>
              </div>
            )}
          </>
        )}

        {phase === "NeedRollOrDouble" && interactiveTurn && (
          <>
            {(canDouble || canRaccoon) && (
              <div className="board-center-btn center-left cube-response-group">
                {canDouble && (
                  <button type="button" className="btn-board-action" onClick={onOfferDouble}>
                    Double
                  </button>
                )}
                {canRaccoon && (
                  <button type="button" className="btn-board-action" onClick={onOfferRaccoon}>
                    Raccoon (8x)
                  </button>
                )}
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
              disabled={!canTakeDouble}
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
          phase={phase}
          diceOrder={diceOrder}
          dieStates={dieStates}
          canSwap={canInteract && !matchedCompleteMove}
          canConfirm={canInteract && matchedCompleteMove !== null && !isConfirmingMove}
          onSwapDice={swapDiceOrder}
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
