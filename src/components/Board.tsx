import React, { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import {
  Board as BoardType,
  CheckerStep,
  CubeState,
  DiceRoll,
  MoveSequence,
  Player,
  ResignationOffer,
  TurnPhase,
} from "../types/game";
import { BoardDice } from "./BoardDice";
import { playHitSound, playMoveSound, playUndoSound } from "../utils/sound";
import { computePlayableNextSteps, getUsedDiceFlags, tryApplyStep } from "../utils/legalStepMatcher";
import { getCheckerRadius, getVisibleBestMoveArrowSteps } from "../utils/boardPerformance";
import { getAutoPlayStepWaitMs } from "../engine/autoPlay";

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
  canDouble: boolean;
  beaverAllowed: boolean;
  pipWhite: number;
  pipBlack: number;
  legalMoves: MoveSequence[];
  bestArrowSteps?: CheckerStep[] | null;
  showFullRoute?: boolean;
  externalPendingSteps?: CheckerStep[];
  initialPendingSteps?: CheckerStep[];
  initialDiceSwapped?: boolean;
  checkerAnimationDurationMs?: number;
  boardTheme?: "slate" | "burrow" | "warren" | "bristle" | "hedgerow";
  showPipCounts?: boolean;
  pipCountMode?: "show" | "hover" | "hide";
  showPointNumbers?: boolean;
  interactiveTurn?: boolean;
  lastGameWinner?: [Player, string, number] | null;
  score?: [number, number];
  targetScore?: number;
  vsComputer?: boolean;
  undoTrigger?: number;
  clearPendingTrigger?: number;
  onPlayMove: (steps: CheckerStep[]) => Promise<boolean> | boolean | void;
  onPendingStateChange?: (steps: CheckerStep[], swapped: boolean) => void;
  onRollDice: () => void;
  onOfferDouble: () => void;
  onRespondDouble: (take: boolean, isBeaver: boolean) => void;
  onRespondBeaver: (take: boolean) => void;
  resignationOffer?: ResignationOffer | null;
  onRespondResignation?: (accept: boolean) => void;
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

function stepMatchesDie(board: BoardType, player: Player, st: CheckerStep, die: number): boolean {
  const applied = tryApplyStep(board, player, st.from, die);
  return Boolean(applied && applied.step.to === st.to && applied.step.hit === st.hit);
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
  canDouble,
  beaverAllowed,
  pipWhite,
  pipBlack,
  legalMoves,
  bestArrowSteps,
  showFullRoute = false,
  externalPendingSteps,
  initialPendingSteps,
  initialDiceSwapped = false,
  checkerAnimationDurationMs = 145,
  boardTheme = "burrow",
  showPipCounts = true,
  pipCountMode = "show",
  showPointNumbers = true,
  interactiveTurn = true,
  lastGameWinner,
  score,
  targetScore = 0,
  vsComputer = true,
  undoTrigger = 0,
  clearPendingTrigger = 0,
  onPlayMove,
  onPendingStateChange,
  onRollDice,
  onOfferDouble,
  onRespondDouble,
  onRespondBeaver,
  resignationOffer,
  onRespondResignation,
  onStartNextGame,
  onNewMatch,
}) => {
  const [pendingSteps, setPendingSteps] = useState<CheckerStep[]>([]);
  const [isConfirmingMove, setIsConfirmingMove] = useState(false);
  const confirmingMoveRef = useRef(false);
  const [swapped, setSwapped] = useState(false);
  const prevExtLenRef = React.useRef(0);
  const animCounterRef = React.useRef(1);
  const boardFrameRef = React.useRef<HTMLDivElement>(null);
  const [flyingList, setFlyingList] = useState<FlyingItem[]>([]);
  const pendingTimersRef = useRef<Set<ReturnType<typeof setTimeout>>>(new Set());
  const autoCommitTimerRef = useRef<ReturnType<typeof setTimeout> | null>(null);
  const dragSessionRef = useRef<{
    fromPt: number;
    pointerId: number;
    startX: number;
    startY: number;
    movedFar: boolean;
  } | null>(null);
  const suppressClickUntilRef = useRef(0);

  const scheduleBoardTimeout = (callback: () => void, delayMs: number) => {
    // Pair window.setTimeout with window.clearTimeout so jsdom/WebView
    // and browser timer handles are always cancelled by the same scheduler.
    const timer = window.setTimeout(() => {
      pendingTimersRef.current.delete(timer);
      callback();
    }, delayMs);
    pendingTimersRef.current.add(timer);
    return timer;
  };

  const cancelPendingAutoCommit = useCallback(() => {
    const timer = autoCommitTimerRef.current;
    if (timer !== null) {
      window.clearTimeout(timer);
      pendingTimersRef.current.delete(timer);
      autoCommitTimerRef.current = null;
    }
  }, []);

  // Run timer cancellation in the layout cleanup so pending board timers
  // are gone synchronously before the unmounted board can leave stale work.
  useLayoutEffect(() => () => {
    for (const timer of pendingTimersRef.current) window.clearTimeout(timer);
    pendingTimersRef.current.clear();
    if (autoCommitTimerRef.current !== null) {
      window.clearTimeout(autoCommitTimerRef.current);
      autoCommitTimerRef.current = null;
    }
  }, []);
  const [arrowLayout, setArrowLayout] = useState<{
    key: string;
    w: number;
    h: number;
    items: { x1: number; y1: number; x2: number; y2: number; r: number }[];
  } | null>(null);

  const canInteract = phase === "NeedMove" && interactiveTurn;
  const swapDiceOrder = useCallback(() => {
    dragSessionRef.current = null;
    setSwapped((current) => {
      const next = !current;
      onPendingStateChange?.(pendingSteps, next);
      return next;
    });
  }, [onPendingStateChange, pendingSteps]);
  const activePendingSteps = interactiveTurn ? pendingSteps : (externalPendingSteps ?? []);

  const boardKey = useMemo(
    () =>
      `${matchId}-${turn}-${phase}-${dice?.d1 ?? 0}-${dice?.d2 ?? 0}-${board.points.join(",")}-${board.bar.join(",")}-${board.off.join(",")}-${legalMoves.length}`,
    [matchId, turn, phase, dice, board, legalMoves.length]
  );

  useEffect(() => {
    cancelPendingAutoCommit();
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
    prevExtLenRef.current = 0;
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [boardKey, interactiveTurn, cancelPendingAutoCommit]);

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
  const remainingBestArrowSteps = useMemo(
    () => getVisibleBestMoveArrowSteps(bestArrowSteps, activePendingSteps, canInteract, showFullRoute),
    [bestArrowSteps, activePendingSteps, canInteract, showFullRoute]
  );
  // Tutor warnings and manually requested warning hints describe the original
  // position, not the staged (possibly incorrect) preview position.
  const arrowPreviewBoard = showFullRoute ? board : previewBoard;

  const arrowLayoutKey = useMemo(
    () => JSON.stringify([
      remainingBestArrowSteps.map((step) => [step.from, step.to, Boolean(step.hit)]),
      arrowPreviewBoard.points,
      arrowPreviewBoard.bar,
      arrowPreviewBoard.off,
      turn,
    ]),
    [remainingBestArrowSteps, arrowPreviewBoard, turn]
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

  const usedFlags: [boolean, boolean] = useMemo(
    () => getUsedDiceFlags(board, turn, dice, diceOrder, activePendingSteps, legalMoves),
    [board, turn, dice, diceOrder, activePendingSteps, legalMoves],
  );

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
    const getCheckerCenter = (relPt: number, player: Player, slot: number): { x: number; y: number } | null => {
      if (!frameEl) return null;
      const frameRect = frameEl.getBoundingClientRect();
      const originX = frameRect.left + frameEl.clientLeft;
      const originY = frameRect.top + frameEl.clientTop;

      if (relPt === 25) {
        const region = frameEl.querySelector<HTMLElement>(
          player === "White" ? ".bar-checkers-bottom" : ".bar-checkers-top"
        );
        if (!region) return null;
        const rect = (region.querySelector<HTMLElement>(".checker") ?? region).getBoundingClientRect();
        return { x: rect.left - originX + rect.width / 2, y: rect.top - originY + rect.height / 2 };
      }

      if (relPt === 0) {
        const half = frameEl.querySelector<HTMLElement>(
          player === "White" ? ".tray-half-bottom" : ".tray-half-top"
        );
        if (!half) return null;
        const rect = half.getBoundingClientRect();
        return { x: rect.left - originX + rect.width / 2, y: rect.top - originY + rect.height / 2 };
      }

      if (relPt < 1 || relPt > 24) return null;
      const canonicalIdx = relToCanonical(player, relPt);
      const point = frameEl.querySelector<HTMLElement>(`[data-testid="point-${canonicalIdx}"]`);
      if (!point) return null;
      const pointRect = point.getBoundingClientRect();
      const checker = point.querySelector<HTMLElement>(".checkers-stack .checker");
      const checkerRect = checker?.getBoundingClientRect();
      const checkerHeight = checkerRect?.height || 44;
      const isTop = canonicalIdx >= 12;
      return {
        x: pointRect.left - originX + pointRect.width / 2,
        y: isTop
          ? pointRect.top - originY + checkerHeight / 2 + slot * checkerHeight
          : pointRect.bottom - originY - checkerHeight / 2 - slot * checkerHeight,
      };
    };
    const sourceCenter = getCheckerCenter(st.from, turn, 0);
    const destinationCount = st.to > 0 && !st.hit
      ? Math.max(0, relativeAt(previewBoard, turn, st.to))
      : 0;
    const destinationCenter = getCheckerCenter(st.to, turn, Math.min(destinationCount, 4));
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
      const measuredHitStart = getCheckerCenter(oppFromRel, opp, 0);
      const measuredHitBar = getCheckerCenter(25, opp, 0);
      const hitStart = measuredHitStart ?? getPointPercentXY(opp, oppFromRel);
      const hitBar = measuredHitBar ?? getPointPercentXY(opp, 25);
      items.push({
        batchId,
        fromX: measuredHitStart?.x ?? (hitStart.x / 100) * width,
        fromY: measuredHitStart?.y ?? (hitStart.y / 100) * height,
        toX: measuredHitBar?.x ?? (hitBar.x / 100) * width,
        toY: measuredHitBar?.y ?? (hitBar.y / 100) * height,
        player: opp,
        relTo: 25,
        key: `${batchId}-hit`,
      });
      scheduleBoardTimeout(() => playHitSound(), 125);
    } else {
      scheduleBoardTimeout(() => playMoveSound(st.to === 0), 125);
    }

    setFlyingList((cur) => [...cur, ...items]);
    scheduleBoardTimeout(() => {
      setFlyingList((cur) => cur.filter((item) => item.batchId !== batchId));
    }, checkerAnimationDurationMs + 20);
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
        chosen = candidates.find((st) => stepMatchesDie(previewBoard, turn, st, leftDie));
      }
      if (!chosen && !rightUsed) {
        chosen = candidates.find((st) => stepMatchesDie(previewBoard, turn, st, rightDie));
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

    const completion = computePlayableNextSteps(board, turn, dice, nextSteps, legalMoves);
    const diceCapacity = dice ? (dice.d1 === dice.d2 ? 4 : 2) : 0;
    const maximumLegalSteps = legalMoves[0]?.steps.length ?? 0;
    const gameWon = nextPreview.off[pIdx] === 15;
    // HedgeHog advances automatically after a forced partial roll (one or more
    // dice cannot be used). A full roll still waits for the player's confirmation.
    const forcedTurnEnd =
      completion.isMoveComplete &&
      !gameWon &&
      diceCapacity > 0 &&
      maximumLegalSteps < diceCapacity;

    if (completion.isMoveComplete && (gameWon || forcedTurnEnd)) {
      setPendingSteps(nextSteps);
      // Persist the completed staged sequence before the delayed commit. Tutor/Hints
      // may pause or reject that commit, in which case the user must be able to resume it.
      onPendingStateChange?.(nextSteps, swapped);
      autoCommitTimerRef.current = scheduleBoardTimeout(() => {
        autoCommitTimerRef.current = null;
        if (confirmingMoveRef.current) return;
        confirmingMoveRef.current = true;
        setIsConfirmingMove(true);
        void (async () => {
          try {
            const ok = await onPlayMove(nextSteps);
            if (ok !== false) {
              setPendingSteps([]);
              onPendingStateChange?.([], false);
            }
          } finally {
            confirmingMoveRef.current = false;
            setIsConfirmingMove(false);
          }
        })();
      }, getAutoPlayStepWaitMs(0, checkerAnimationDurationMs));
      return;
    }

    setPendingSteps(nextSteps);
    onPendingStateChange?.(nextSteps, swapped);
  };

  const choosePreferredStep = (candidates: CheckerStep[]): CheckerStep | undefined => {
    if (candidates.length === 0) return undefined;
    if (dice?.d1 === dice?.d2) return candidates[0];
    const [leftDie, rightDie] = diceOrder;
    if (!usedFlags[0]) {
      const left = candidates.find((step) => stepMatchesDie(previewBoard, turn, step, leftDie));
      if (left) return left;
    }
    if (!usedFlags[1]) {
      const right = candidates.find((step) => stepMatchesDie(previewBoard, turn, step, rightDie));
      if (right) return right;
    }
    return candidates[0];
  };

  const handlePointClick = (canonicalIdx: number) => {
    if (!canInteract || matchedCompleteMove) return;
    const relPt = canonicalToRel(turn, canonicalIdx);
    if (availableSources.has(relPt)) {
      playOneClickFrom(relPt);
      return;
    }
    // HedgeHog also accepts a click on the destination point, not only on
    // the source checker. Resolve it through the same authoritative legal
    // next-step set used by click-to-move and drag-and-drop.
    const destinationSteps = playableRemainingSteps.filter((step) => step.to === relPt);
    const chosen = choosePreferredStep(destinationSteps);
    if (chosen) applyChosenStep(chosen);
    else logMoveDiag("point_click_not_available_source_or_destination", relPt, null);
  };

  const handleBoardFrameClick = (event: React.MouseEvent<HTMLDivElement>) => {
    if (Date.now() < suppressClickUntilRef.current) {
      event.preventDefault();
      event.stopPropagation();
      suppressClickUntilRef.current = 0;
      return;
    }
    const target = event.target;
    if (!(target instanceof Element)) return;
    const point = target.closest<HTMLElement>('[data-testid^="point-"]');
    if (!point) return;
    boardFrameRef.current?.focus({ preventScroll: true });
    const canonicalIdx = Number(point.dataset.testid?.slice("point-".length));
    if (Number.isInteger(canonicalIdx) && canonicalIdx >= 0 && canonicalIdx < 24) {
      handlePointClick(canonicalIdx);
    }
  };

  const handleBoardPointerDown = (event: React.PointerEvent<HTMLDivElement>) => {
    if (event.pointerType === "mouse" && event.button !== 0) return;
    if (!canInteract || matchedCompleteMove) {
      dragSessionRef.current = null;
      return;
    }
    const target = event.target;
    if (!(target instanceof Element)) return;
    const point = target.closest<HTMLElement>('[data-testid^="point-"]');
    const bar = target.closest<HTMLElement>('[data-testid="bar"]');
    const tray = target.closest<HTMLElement>('[data-testid="bearoff-tray"]');
    if (point || bar || tray) event.currentTarget.focus({ preventScroll: true });
    let fromPt: number | null = null;
    if (point) {
      const canonicalIdx = Number(point.dataset.testid?.slice("point-".length));
      if (Number.isInteger(canonicalIdx) && canonicalIdx >= 0 && canonicalIdx < 24) {
        fromPt = canonicalToRel(turn, canonicalIdx);
      }
    } else if (bar) {
      fromPt = 25;
    }
    if (fromPt !== null && availableSources.has(fromPt)) {
      dragSessionRef.current = {
        fromPt,
        pointerId: event.pointerId,
        startX: event.clientX,
        startY: event.clientY,
        movedFar: false,
      };
    } else {
      dragSessionRef.current = null;
    }
  };

  const handleBarClick = () => {
    if (Date.now() < suppressClickUntilRef.current) {
      suppressClickUntilRef.current = 0;
      return;
    }
    if (!canInteract || matchedCompleteMove) return;
    boardFrameRef.current?.focus({ preventScroll: true });
    if (availableSources.has(25)) {
      playOneClickFrom(25);
    }
  };

  const handleBearOffClick = () => {
    if (Date.now() < suppressClickUntilRef.current) {
      suppressClickUntilRef.current = 0;
      return;
    }
    if (!canInteract || matchedCompleteMove) return;
    boardFrameRef.current?.focus({ preventScroll: true });
    const chosen = choosePreferredStep(playableRemainingSteps.filter((step) => step.to === 0));
    if (chosen) applyChosenStep(chosen);
  };

  const dragContextRef = useRef({
    canInteract,
    matchedCompleteMove,
    playableRemainingSteps,
    turn,
    applyChosenStep,
  });
  dragContextRef.current = {
    canInteract,
    matchedCompleteMove,
    playableRemainingSteps,
    turn,
    applyChosenStep,
  };

  useEffect(() => {
    const handlePointerMove = (event: PointerEvent) => {
      const session = dragSessionRef.current;
      if (!session || session.pointerId !== event.pointerId) return;
      if (!session.movedFar && Math.hypot(event.clientX - session.startX, event.clientY - session.startY) > 10) {
        session.movedFar = true;
      }
    };
    const handlePointerUp = (event: PointerEvent) => {
      const session = dragSessionRef.current;
      if (!session || session.pointerId !== event.pointerId) return;
      dragSessionRef.current = null;
      if (!session.movedFar) return;

      // Touch pointers may be implicitly captured by the source checker, so
      // pointerup.target can still be the source. Prefer a hit-tested destination
      // only when the event target is the original source or is not a board point.
      const eventTarget = event.target instanceof Element ? event.target : null;
      const frame = boardFrameRef.current;
      const context = dragContextRef.current;
      const hitTarget = document.elementFromPoint?.(event.clientX, event.clientY) ?? null;
      const getDropPoint = (element: Element | null): number | null => {
        if (!element || !frame?.contains(element)) return null;
        const point = element.closest<HTMLElement>('[data-testid^="point-"]');
        if (point) {
          const canonicalIdx = Number(point.dataset.testid?.slice("point-".length));
          return Number.isInteger(canonicalIdx) && canonicalIdx >= 0 && canonicalIdx < 24
            ? canonicalToRel(context.turn, canonicalIdx)
            : null;
        }
        if (element.closest('[data-testid="bearoff-tray"]')) return 0;
        if (element.closest('[data-testid="bar"]')) return 25;
        return null;
      };
      const eventTargetPoint = getDropPoint(eventTarget);
      const hitTargetPoint = getDropPoint(hitTarget);
      const target = hitTargetPoint !== null &&
        (eventTargetPoint === null || eventTargetPoint === session.fromPt)
        ? hitTarget
        : eventTarget;
      const insideBoard = Boolean(target && frame?.contains(target));
      // With implicit touch capture, a release outside may still dispatch
      // click at the original source element; suppress that synthetic click too.
      const clickMayTargetBoard = insideBoard || Boolean(eventTarget && frame?.contains(eventTarget));
      if (clickMayTargetBoard) suppressClickUntilRef.current = Date.now() + 350;
      if (!insideBoard || !target || !context.canInteract || context.matchedCompleteMove) return;

      const point = target.closest<HTMLElement>('[data-testid^="point-"]');
      const tray = target.closest<HTMLElement>('[data-testid="bearoff-tray"]');
      const bar = target.closest<HTMLElement>('[data-testid="bar"]');
      let toPt: number | null = null;
      if (point) {
        const canonicalIdx = Number(point.dataset.testid?.slice("point-".length));
        if (Number.isInteger(canonicalIdx) && canonicalIdx >= 0 && canonicalIdx < 24) {
          toPt = canonicalToRel(context.turn, canonicalIdx);
        }
      } else if (tray) {
        toPt = 0;
      } else if (bar) {
        toPt = 25;
      }
      if (toPt === null || toPt === session.fromPt) return;
      const chosen = context.playableRemainingSteps.find((step) => step.from === session.fromPt && step.to === toPt);
      if (chosen) context.applyChosenStep(chosen);
    };
    const handlePointerCancel = (event: PointerEvent) => {
      if (dragSessionRef.current?.pointerId === event.pointerId) dragSessionRef.current = null;
    };
    const handleWindowBlur = () => {
      dragSessionRef.current = null;
    };
    const suppressSyntheticClickAfterDrag = (event: MouseEvent) => {
      if (Date.now() < suppressClickUntilRef.current) {
        suppressClickUntilRef.current = 0;
        event.preventDefault();
        event.stopPropagation();
      }
    };

    window.addEventListener("pointermove", handlePointerMove);
    window.addEventListener("pointerup", handlePointerUp);
    window.addEventListener("pointercancel", handlePointerCancel);
    window.addEventListener("blur", handleWindowBlur);
    window.addEventListener("click", suppressSyntheticClickAfterDrag, true);
    return () => {
      window.removeEventListener("pointermove", handlePointerMove);
      window.removeEventListener("pointerup", handlePointerUp);
      window.removeEventListener("pointercancel", handlePointerCancel);
      window.removeEventListener("blur", handleWindowBlur);
      window.removeEventListener("click", suppressSyntheticClickAfterDrag, true);
    };
  }, []);

  useEffect(() => {
    dragSessionRef.current = null;
  }, [boardKey, canInteract, pendingSteps]);

  const handleUndoStep = () => {
    dragSessionRef.current = null;
    if (confirmingMoveRef.current || pendingSteps.length === 0) return;
    cancelPendingAutoCommit();
    playUndoSound();
    const next = pendingSteps.slice(0, -1);
    setPendingSteps(next);
    onPendingStateChange?.(next, swapped);
  };

  // XG2 behavior: right-click anywhere on the board cancels the whole
  // unfinished turn; with no checker steps pending it switches the active die.
  const handleBoardContextMenu = (event: React.MouseEvent<HTMLDivElement>) => {
    event.preventDefault();
    dragSessionRef.current = null;
    if (!canInteract || !dice || confirmingMoveRef.current) return;
    if (pendingSteps.length > 0) {
      cancelPendingAutoCommit();
      playUndoSound();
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

  // Tutor's "Undo & rethink" cancels the entire staged turn, not just its
  // final checker step. Clear transient animation/auto-commit work first.
  useEffect(() => {
    if (clearPendingTrigger > 0 && pendingSteps.length > 0) {
      dragSessionRef.current = null;
      cancelPendingAutoCommit();
      for (const timer of pendingTimersRef.current) window.clearTimeout(timer);
      pendingTimersRef.current.clear();
      autoCommitTimerRef.current = null;
      playUndoSound();
      setPendingSteps([]);
      onPendingStateChange?.([], swapped);
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [clearPendingTrigger]);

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
    // Match the ghost checker to the rendered checker at the current board size.
    const checkerRect = getCachedRect(".checker");
    const checkerRadius = getCheckerRadius(checkerRect?.width);

    const simCount = new Map<number, number>();
    for (let rel = 1; rel <= 24; rel++) {
      // Count opponent checkers too: when a recommended step hits a blot, the
      // ghost sits on the slot above the blot (as in the reference UI) instead
      // of overlapping it.
      simCount.set(rel, Math.abs(relativeAt(arrowPreviewBoard, turn, rel)));
    }
    const pIdx = turn === "White" ? 0 : 1;
    simCount.set(25, arrowPreviewBoard.bar[pIdx]);
    simCount.set(0, arrowPreviewBoard.off[pIdx]);

    const getCenterForSlot = (relPt: number, slotIdx: number): { x: number; y: number } => {
      const clampedSlot = Math.min(Math.max(slotIdx, 0), 4);
      if (relPt === 25) {
        // Start/end exactly on the rendered bar checker: its vertical position
        // depends on the cube badge and pip rows, so a fixed fraction of the bar
        // height missed the checker.
        const sideClass = turn === "White" ? ".bar-checkers-bottom" : ".bar-checkers-top";
        const barChecker =
          getCachedRect(`[data-testid="bar"] ${sideClass} .checker`) ??
          getCachedRect(`[data-testid="bar"] ${sideClass}`);
        if (barChecker && barChecker.width > 0 && barChecker.height > 0) {
          return {
            x: barChecker.left - fRect.left + barChecker.width / 2,
            y: barChecker.top - fRect.top + barChecker.height / 2,
          };
        }
        const r = getCachedRect('[data-testid="bar"]');
        if (r) {
          return {
            x: r.left - fRect.left + r.width / 2,
            y: r.top - fRect.top + (turn === "White" ? r.height * 0.72 : r.height * 0.28),
          };
        }
      }
      if (relPt === 0) {
        const r = getCachedRect('[data-testid="bearoff-tray"]');
        if (r) {
          return {
            x: r.left - fRect.left + r.width / 2,
            y: r.top - fRect.top + (turn === "White" ? r.height * 0.78 : r.height * 0.22),
          };
        }
      }
      const cIdx = relToCanonical(turn, relPt);
      const r = getCachedRect(`[data-testid="point-${cIdx}"]`);
      if (!r) {
        const pct = getPointPercentXY(turn, relPt);
        return { x: (pct.x / 100) * fRect.width, y: (pct.y / 100) * fRect.height };
      }
      const isTop = cIdx >= 12;
      // Real stacks use gap: 0, so the distance between neighbouring checker
      // centres is exactly one rendered checker height. A smaller step made the
      // ghost overlap the checker below it.
      const stepY = checkerRect?.height && checkerRect.height > 0 ? checkerRect.height : checkerRadius * 2;
      const x = r.left - fRect.left + r.width / 2;
      const y = isTop
        ? r.top - fRect.top + checkerRadius + clampedSlot * stepY
        : r.bottom - fRect.top - checkerRadius - clampedSlot * stepY;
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
      return { x1: p1.x, y1: p1.y, x2: p2.x, y2: p2.y, r: checkerRadius };
    });

    setArrowLayout({ key: arrowLayoutKey, w: fRect.width, h: fRect.height, items });
  }, [remainingBestArrowSteps, arrowPreviewBoard, turn, arrowLayoutKey]);

  const handleConfirmPendingMove = useCallback(async () => {
    dragSessionRef.current = null;
    if (!matchedCompleteMove || confirmingMoveRef.current) return;
    cancelPendingAutoCommit();
    confirmingMoveRef.current = true;
    setIsConfirmingMove(true);
    try {
      const ok = await onPlayMove(matchedCompleteMove.steps);
      if (ok !== false) {
        setPendingSteps([]);
        onPendingStateChange?.([], false);
      } else {
        logMoveDiag("confirm_move_rejected_or_paused", null, null);
      }
    } finally {
      confirmingMoveRef.current = false;
      setIsConfirmingMove(false);
    }
  }, [matchedCompleteMove, onPlayMove, onPendingStateChange, logMoveDiag, cancelPendingAutoCommit]);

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

  const cubeDisplay = cube.value === 1 ? 64 : cube.value;

  return (
    <div className={`board-wrapper board-theme-${boardTheme} ${pipCountMode === "hover" ? "pip-count-hover" : ""}`} dir="ltr" style={{ direction: "ltr" }}>
      {showPointNumbers && <div className="point-numbers-strip">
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
      </div>}

      <div
        className="board-frame"
        dir="ltr"
        style={{ direction: "ltr", touchAction: "none" }}
        ref={boardFrameRef}
        onPointerDown={handleBoardPointerDown}
        onLostPointerCapture={(event) => {
          const session = dragSessionRef.current;
          if (session?.pointerId === event.pointerId) {
            if (session.movedFar) suppressClickUntilRef.current = Date.now() + 350;
            dragSessionRef.current = null;
          }
        }}
        tabIndex={0}
        aria-label="Backgammon board. Press Space to roll or confirm a complete move; right-click to switch dice or cancel the current move."
        onContextMenu={handleBoardContextMenu}
        onClick={handleBoardFrameClick}
        onKeyDown={(event) => {
          if (event.code !== "Space" || event.repeat) return;
          const target = event.target;
          if (target instanceof HTMLElement && target.closest("button, input, textarea, select, [contenteditable='true']")) return;
          if (!interactiveTurn || !canInteract) return;
          event.preventDefault();
          // HedgeHog uses Space to confirm a complete checker play. Dice order
          // is changed explicitly with right-click / the dice control, never by
          // stealing the confirmation shortcut.
          if (matchedCompleteMove) void handleConfirmPendingMove();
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
          {(phase === "CubeOffered" || phase === "BeaverOffered") && cube.offered_by && (
            <div
              className={`cube-offer-arrow ${cube.offered_by === "Black" ? "to-bottom" : "to-top"}`}
              data-testid="cube-offer-arrow"
              aria-hidden="true"
            >
              <span className="cube-offer-shaft" />
              <span className="cube-offer-head" />
              {phase === "CubeOffered" && <span className="cube-offer-value">{cube.value * 2}</span>}
            </div>
          )}
          <div className="bar-side bar-side-top">
            {showPipCounts && <div className="bar-pip">{pipBlack}</div>}
            {cube.owner === "Black" && (
              <div className={`cube-badge cube-owned${(phase === "CubeOffered" || phase === "BeaverOffered") && cube.offered_by === "Black" ? " cube-offering" : ""}`} title={`Doubling Cube: ${cube.value} (Black)`}>
                {cubeDisplay}
              </div>
            )}
            <div className="bar-checkers-top">
              {getVisibleCheckerCount(previewBoard.bar[1], inFlightLandingCounts.get("Black")?.get(25) ?? 0) > 0 && (
                <div className="checker checker-black">
                  {getVisibleCheckerCount(previewBoard.bar[1], inFlightLandingCounts.get("Black")?.get(25) ?? 0)}
                </div>
              )}
            </div>
          </div>
          {!cube.owner && (
            <div className="cube-badge cube-centered" title={`Doubling Cube: ${cube.value} (Centered)`}>
              {cubeDisplay}
            </div>
          )}
          <div className="bar-side bar-side-bottom">
            <div className="bar-checkers-bottom">
              {getVisibleCheckerCount(previewBoard.bar[0], inFlightLandingCounts.get("White")?.get(25) ?? 0) > 0 && (
                <div className="checker checker-white">
                  {getVisibleCheckerCount(previewBoard.bar[0], inFlightLandingCounts.get("White")?.get(25) ?? 0)}
                </div>
              )}
            </div>
            {cube.owner === "White" && (
              <div className="cube-badge cube-owned" title={`Doubling Cube: ${cube.value} (White)`}>
                {cubeDisplay}
              </div>
            )}
            {showPipCounts && <div className="bar-pip">{pipWhite}</div>}
          </div>
        </div>

        <div className="board-half">
          <div className="board-row">{topRight.map((i) => renderPoint(i, true))}</div>
          <div className="board-row">{bottomRight.map((i) => renderPoint(i, false))}</div>
        </div>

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
              // Long moves are drawn straight and tapering, like the reference; short hops keep a gentle curve.
              const dx = it.x2 - it.x1;
              const dy = it.y2 - it.y1;
              const len = Math.hypot(dx, dy) || 1;
              const ux = dx / len;
              const uy = dy / len;
              const nx = -uy;
              const ny = ux;
              const isLong = len > arrowLayout.w * 0.28;
              // The destination is the exact center of the live checker slot.
              // Keep the arrowhead anchored there; do not shift the move endpoint.
              return (
                <g key={idx}>
                  <foreignObject
                    className="board-arrow-ghost-checker"
                    x={it.x2 - it.r}
                    y={it.y2 - it.r}
                    width={it.r * 2}
                    height={it.r * 2}
                  >
                    <div
                      className={`checker ${turn === "White" ? "checker-white" : "checker-black"}`}
                      style={{ width: "100%", height: "100%", opacity: 0.5 }}
                    />
                  </foreignObject>
                  {isLong ? (
                    <>
                      <polygon
                        data-testid="board-arrow-straight"
                        points={`${it.x1 + nx * 1.5},${it.y1 + ny * 1.5} ${it.x2 - ux * 15 + nx * 4.5},${it.y2 - uy * 15 + ny * 4.5} ${it.x2 - ux * 15 - nx * 4.5},${it.y2 - uy * 15 - ny * 4.5} ${it.x1 - nx * 1.5},${it.y1 - ny * 1.5}`}
                        fill="rgba(210, 158, 120, 0.82)"
                      />
                      <polygon
                        points={`${it.x2},${it.y2} ${it.x2 - ux * 16 + nx * 8},${it.y2 - uy * 16 + ny * 8} ${it.x2 - ux * 16 - nx * 8},${it.y2 - uy * 16 - ny * 8}`}
                        fill="rgba(210, 158, 120, 0.9)"
                      />
                    </>
                  ) : (
                  <path
                    d={`M ${it.x1} ${it.y1} Q ${mx} ${my} ${it.x2} ${it.y2}`}
                    fill="none"
                    stroke="rgba(210, 158, 120, 0.82)"
                    strokeWidth="4.5"
                    strokeLinecap="round"
                    markerEnd="url(#hh-arrow)"
                  />
                  )}
                </g>
              );
            })}
          </svg>
        )}

        {phase === "OpeningRoll" && (
          <>
            <div className={`board-center-btn center-right opening-roll-action${dice && dice.d1 === dice.d2 ? " opening-roll-action-tie" : ""}`}>
              <button
                type="button"
                className="btn-board-action btn-board-primary"
                onClick={onRollDice}
                disabled={!interactiveTurn}
                data-testid="btn-roll-opening"
              >
                {dice && dice.d1 === dice.d2 ? "Re-roll Opening" : "Roll Opening"}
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

        {phase === "BeaverOffered" && interactiveTurn && (
          <div className="board-center-btn center-right cube-response-group">
            <button
              type="button"
              className="btn-board-action btn-board-primary"
              onClick={() => onRespondBeaver(true)}
            >
              Take Beaver
            </button>
            <button
              type="button"
              className="btn-board-action btn-board-danger"
              onClick={() => onRespondBeaver(false)}
            >
              Drop Beaver
            </button>
          </div>
        )}

        {phase === "ResignationOffered" && resignationOffer && (
          <div className="board-center-btn center-right cube-response-group" data-testid="resignation-response">
            <span className="status-pill pill-warn">
              {resignationOffer.offered_by} offers {resignationOffer.level === "Match" ? "whole-match" : resignationOffer.level.toLowerCase()} resignation
            </span>
            <span className="status-pill" data-testid="resignation-responder">
              {resignationOffer.offered_by === "White" ? "Black" : "White"} must respond
            </span>
            {interactiveTurn ? (
              <>
                <button
                  type="button"
                  className="btn-board-action btn-board-primary"
                  onClick={() => onRespondResignation?.(true)}
                  data-testid="btn-accept-resignation"
                >
                  Accept
                </button>
                <button
                  type="button"
                  className="btn-board-action btn-board-danger"
                  onClick={() => onRespondResignation?.(false)}
                  data-testid="btn-decline-resignation"
                >
                  Decline
                </button>
              </>
            ) : (
              <span className="status-pill">Waiting for opponent</span>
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
          canSwap={canInteract && !matchedCompleteMove && !isConfirmingMove}
          canConfirm={canInteract && matchedCompleteMove !== null && !isConfirmingMove}
          onSwapDice={swapDiceOrder}
          onConfirmMove={handleConfirmPendingMove}
        />
      </div>

      {showPointNumbers && (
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
      )}
    </div>
  );
};
