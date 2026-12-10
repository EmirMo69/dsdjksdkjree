import { Board, CheckerStep, DiceRoll, MoveSequence, Player } from "../types/game";

const RELATIVE_POINTS_DESC = Array.from({ length: 24 }, (_, index) => 24 - index);
const legalBoardHashCache = new WeakMap<MoveSequence[], Set<string>>();

function relToCanonical(player: Player, relPt: number): number {
  return player === "White" ? relPt - 1 : 24 - relPt;
}

function relativeAt(board: Board, player: Player, relPt: number): number {
  const val = board.points[relToCanonical(player, relPt)];
  return player === "White" ? val : -val;
}

function cloneBoard(board: Board): Board {
  return {
    points: [...board.points],
    bar: [board.bar[0], board.bar[1]],
    off: [board.off[0], board.off[1]],
  };
}

/** Mirror Rust Board::is_valid before applying a locally staged checker step. */
function isValidBoard(board: Board): boolean {
  if (
    !Array.isArray(board.points) || board.points.length !== 24 ||
    !Array.isArray(board.bar) || board.bar.length !== 2 ||
    !Array.isArray(board.off) || board.off.length !== 2
  ) return false;

  if (![...board.points, ...board.bar, ...board.off].every(
    (count) => Number.isInteger(count) && count >= -15 && count <= 15
  )) return false;
  if (board.bar.some((count) => count < 0) || board.off.some((count) => count < 0)) return false;
  if (board.off[0] === 15 && board.off[1] === 15) return false;

  const white = board.bar[0] + board.off[0] +
    board.points.reduce((total, count) => total + Math.max(0, count), 0);
  const black = board.bar[1] + board.off[1] +
    board.points.reduce((total, count) => total + Math.max(0, -count), 0);
  return white === 15 && black === 15;
}

function setRelativeAt(board: Board, player: Player, relPt: number, val: number): void {
  const idx = relToCanonical(player, relPt);
  board.points[idx] = player === "White" ? val : -val;
}

function canBearOff(board: Board, player: Player): boolean {
  const pIdx = player === "White" ? 0 : 1;
  if (board.bar[pIdx] > 0) return false;
  for (let rel = 7; rel <= 24; rel++) {
    if (relativeAt(board, player, rel) > 0) return false;
  }
  return true;
}

function highestHomePoint(board: Board, player: Player): number {
  for (let rel = 6; rel >= 1; rel--) {
    if (relativeAt(board, player, rel) > 0) return rel;
  }
  return 0;
}

export function boardHash(board: Board): string {
  return `${board.points.join(",")}|${board.bar[0]},${board.bar[1]}|${board.off[0]},${board.off[1]}`;
}

function getLegalBoardHashes(legalMoves: MoveSequence[]): Set<string> {
  const cached = legalBoardHashCache.get(legalMoves);
  if (cached) return cached;
  const hashes = new Set(legalMoves.map((move) => boardHash(move.resulting_board)));
  legalBoardHashCache.set(legalMoves, hashes);
  return hashes;
}

function getAvailableSources(board: Board, player: Player): number[] {
  const playerIndex = player === "White" ? 0 : 1;
  if (board.bar[playerIndex] > 0) return [25];
  return RELATIVE_POINTS_DESC.filter((point) => relativeAt(board, player, point) > 0);
}

export function boardsEqual(a: Board, b: Board): boolean {
  if (a.bar[0] !== b.bar[0] || a.bar[1] !== b.bar[1]) return false;
  if (a.off[0] !== b.off[0] || a.off[1] !== b.off[1]) return false;
  for (let i = 0; i < 24; i++) {
    if (a.points[i] !== b.points[i]) return false;
  }
  return true;
}

export function applyStepSequence(
  board: Board,
  player: Player,
  steps: CheckerStep[]
): Board {
  const next = cloneBoard(board);
  const pIdx = player === "White" ? 0 : 1;
  const oppIdx = 1 - pIdx;
  for (const st of steps) {
    if (st.from === 25) {
      next.bar[pIdx] -= 1;
    } else {
      setRelativeAt(next, player, st.from, relativeAt(next, player, st.from) - 1);
    }
    if (st.to === 0) {
      next.off[pIdx] += 1;
    } else {
      const dst = relativeAt(next, player, st.to);
      if (dst === -1 || st.hit) {
        setRelativeAt(next, player, st.to, 1);
        next.bar[oppIdx] += 1;
      } else {
        setRelativeAt(next, player, st.to, dst + 1);
      }
    }
  }
  return next;
}

export function tryApplyStep(
  board: Board,
  player: Player,
  from: number,
  die: number
): { board: Board; step: CheckerStep } | null {
  if (
    !isValidBoard(board) || board.off[0] === 15 || board.off[1] === 15 ||
    !Number.isInteger(die) || die < 1 || die > 6 ||
    !Number.isInteger(from) || from < 1 || from > 25
  ) return null;

  const pIdx = player === "White" ? 0 : 1;
  const oppIdx = 1 - pIdx;

  if (board.bar[pIdx] > 0 && from !== 25) {
    return null;
  }

  if (from === 25) {
    if (board.bar[pIdx] === 0) return null;
    const target = 25 - die;
    const targetVal = relativeAt(board, player, target);
    if (targetVal <= -2) return null;
    const next = cloneBoard(board);
    next.bar[pIdx] -= 1;
    let hit = false;
    if (targetVal === -1) {
      setRelativeAt(next, player, target, 1);
      next.bar[oppIdx] += 1;
      hit = true;
    } else {
      setRelativeAt(next, player, target, targetVal + 1);
    }
    return { board: next, step: { from: 25, to: target, hit } };
  }

  if (from < 1 || from > 24 || relativeAt(board, player, from) <= 0) {
    return null;
  }

  if (from > die) {
    const target = from - die;
    const targetVal = relativeAt(board, player, target);
    if (targetVal <= -2) return null;
    const next = cloneBoard(board);
    setRelativeAt(next, player, from, relativeAt(next, player, from) - 1);
    let hit = false;
    if (targetVal === -1) {
      setRelativeAt(next, player, target, 1);
      next.bar[oppIdx] += 1;
      hit = true;
    } else {
      setRelativeAt(next, player, target, targetVal + 1);
    }
    return { board: next, step: { from, to: target, hit } };
  }

  if (!canBearOff(board, player)) return null;
  if (from < die && highestHomePoint(board, player) > from) return null;

  const next = cloneBoard(board);
  setRelativeAt(next, player, from, relativeAt(next, player, from) - 1);
  next.off[pIdx] += 1;
  return { board: next, step: { from, to: 0, hit: false } };
}

/**
 * Computes all legal single next steps from `previewBoard` given `pendingSteps`
 * by validating against `dice` and the authoritative `legalMoves` resulting boards
 * from Rust. Handles any valid die/step order even when Rust deduplicates identical
 * resulting boards across different intermediate paths.
 */
function stepMatchesDie(board: Board, player: Player, step: CheckerStep, die: number): boolean {
  const applied = tryApplyStep(board, player, step.from, die);
  return Boolean(applied && applied.step.to === step.to && applied.step.hit === step.hit);
}

/** Maps staged steps to the displayed dice using legal intermediate boards. */
export function getUsedDiceFlags(
  initialBoard: Board,
  player: Player,
  dice: DiceRoll | null,
  diceOrder: [number, number],
  pendingSteps: CheckerStep[],
  legalMoves: MoveSequence[],
): [boolean, boolean] {
  if (
    !dice ||
    !Number.isInteger(dice.d1) ||
    !Number.isInteger(dice.d2) ||
    dice.d1 < 1 || dice.d1 > 6 ||
    dice.d2 < 1 || dice.d2 > 6 ||
    pendingSteps.length === 0 ||
    legalMoves.length === 0 ||
    pendingSteps.length > legalMoves[0].steps.length
  ) return [false, false];
  if (dice.d1 === dice.d2) {
    return [pendingSteps.length >= 2, pendingSteps.length >= 4];
  }

  const [leftDie, rightDie] = diceOrder;
  if (pendingSteps.length === 1 && legalMoves[0]?.steps.length === 1) {
    const pending = pendingSteps[0];
    const forcedSingle = legalMoves.some((move) =>
      move.steps.length === 1 &&
      move.steps[0].from === pending.from &&
      move.steps[0].to === pending.to &&
      move.steps[0].hit === pending.hit
    );
    if (
      forcedSingle &&
      stepMatchesDie(initialBoard, player, pending, leftDie) &&
      stepMatchesDie(initialBoard, player, pending, rightDie)
    ) {
      return leftDie > rightDie ? [true, false] : [false, true];
    }
  }

  const legalHashes = getLegalBoardHashes(legalMoves);
  const targetSteps = legalMoves[0].steps.length;
  const canReachMemo = new Map<string, boolean>();
  const canReachLegalBoard = (board: Board, remainingDice: number[], remainingSteps: number): boolean => {
    const hash = boardHash(board);
    if (legalHashes.has(hash)) return true;
    if (remainingSteps <= 0 || remainingDice.length === 0) return false;
    const key = `${hash}|${remainingDice.join(",")}|${remainingSteps}`;
    const cached = canReachMemo.get(key);
    if (cached !== undefined) return cached;

    for (let i = 0; i < remainingDice.length; i++) {
      const die = remainingDice[i];
      const nextDice = [...remainingDice];
      nextDice.splice(i, 1);
      for (const from of getAvailableSources(board, player)) {
        const applied = tryApplyStep(board, player, from, die);
        if (applied && canReachLegalBoard(applied.board, nextDice, remainingSteps - 1)) {
          canReachMemo.set(key, true);
          return true;
        }
      }
    }
    canReachMemo.set(key, false);
    return false;
  };

  const assignPendingDice = (
    stepIndex: number,
    board: Board,
    remaining: { die: number; side: 0 | 1 }[],
    used: [boolean, boolean],
  ): [boolean, boolean] | null => {
    if (stepIndex === pendingSteps.length) {
      const canFinish = canReachLegalBoard(
        board,
        remaining.map((item) => item.die),
        targetSteps - pendingSteps.length,
      );
      return canFinish ? used : null;
    }

    const pending = pendingSteps[stepIndex];
    for (let i = 0; i < remaining.length; i++) {
      const item = remaining[i];
      const applied = tryApplyStep(board, player, pending.from, item.die);
      if (!applied || applied.step.to !== pending.to || applied.step.hit !== pending.hit) continue;
      const nextRemaining = [...remaining];
      nextRemaining.splice(i, 1);
      const nextUsed: [boolean, boolean] = [...used];
      nextUsed[item.side] = true;
      const result = assignPendingDice(stepIndex + 1, applied.board, nextRemaining, nextUsed);
      if (result) return result;
    }
    return null;
  };

  return assignPendingDice(
    0,
    cloneBoard(initialBoard),
    [{ die: leftDie, side: 0 }, { die: rightDie, side: 1 }],
    [false, false],
  ) ?? [false, false];
}

export function computePlayableNextSteps(
  initialBoard: Board,
  player: Player,
  dice: DiceRoll | null,
  pendingSteps: CheckerStep[],
  legalMoves: MoveSequence[]
): {
  playableSteps: CheckerStep[];
  remainingDice: number[];
  isMoveComplete: boolean;
} {
  if (
    !dice ||
    !Number.isInteger(dice.d1) ||
    !Number.isInteger(dice.d2) ||
    dice.d1 < 1 || dice.d1 > 6 ||
    dice.d2 < 1 || dice.d2 > 6 ||
    legalMoves.length === 0
  ) {
    return { playableSteps: [], remainingDice: [], isMoveComplete: false };
  }

  const targetLen = legalMoves[0].steps.length;
  if (pendingSteps.length > targetLen) {
    return { playableSteps: [], remainingDice: [], isMoveComplete: false };
  }
  const available = dice.d1 === dice.d2 ? [dice.d1, dice.d1, dice.d1, dice.d1] : [dice.d1, dice.d2];
  const legalHashes = getLegalBoardHashes(legalMoves);
  const memo = new Map<string, boolean>();

  const canReachLegalBoard = (b: Board, remDice: number[], remSteps: number): boolean => {
    if (remSteps === 0) return legalHashes.has(boardHash(b));
    const key = `${boardHash(b)}|${remDice.join(",")}|${remSteps}`;
    const cached = memo.get(key);
    if (cached !== undefined) return cached;

    const triedDice = new Set<number>();
    const sources = getAvailableSources(b, player);
    for (let i = 0; i < remDice.length; i++) {
      const die = remDice[i];
      if (triedDice.has(die)) continue;
      triedDice.add(die);
      const nextDice = [...remDice];
      nextDice.splice(i, 1);
      for (const from of sources) {
        const applied = tryApplyStep(b, player, from, die);
        if (applied && canReachLegalBoard(applied.board, nextDice, remSteps - 1)) {
          memo.set(key, true);
          return true;
        }
      }
    }
    memo.set(key, false);
    return false;
  };

  // Pending steps are not annotated with a die. Explore every assignment and
  // keep one that still permits completion to a Rust-generated legal board.
  const resolvePending = (
    stepIndex: number,
    current: Board,
    remaining: number[],
  ): { board: Board; remainingDice: number[] } | null => {
    if (stepIndex === pendingSteps.length) {
      return canReachLegalBoard(current, remaining, targetLen - pendingSteps.length)
        ? { board: current, remainingDice: remaining }
        : null;
    }
    const expected = pendingSteps[stepIndex];
    const triedDice = new Set<number>();
    for (let i = 0; i < remaining.length; i++) {
      const die = remaining[i];
      if (triedDice.has(die)) continue;
      triedDice.add(die);
      const applied = tryApplyStep(current, player, expected.from, die);
      if (!applied || applied.step.to !== expected.to || applied.step.hit !== expected.hit) continue;
      const nextDice = [...remaining];
      nextDice.splice(i, 1);
      const resolved = resolvePending(stepIndex + 1, applied.board, nextDice);
      if (resolved) return resolved;
    }
    return null;
  };

  const resolved = resolvePending(0, cloneBoard(initialBoard), available);
  if (!resolved) {
    return { playableSteps: [], remainingDice: available, isMoveComplete: false };
  }
  const { board: curBoard, remainingDice } = resolved;
  const stepsRemaining = targetLen - pendingSteps.length;
  if (stepsRemaining <= 0) {
    return {
      playableSteps: [],
      remainingDice,
      isMoveComplete: legalHashes.has(boardHash(curBoard)),
    };
  }

  const playableSteps: CheckerStep[] = [];
  const seenStepKey = new Set<string>();
  const triedFirstDice = new Set<number>();
  const sources = getAvailableSources(curBoard, player);
  for (let i = 0; i < remainingDice.length; i++) {
    const die = remainingDice[i];
    if (triedFirstDice.has(die)) continue;
    triedFirstDice.add(die);
    const nextDice = [...remainingDice];
    nextDice.splice(i, 1);
    for (const from of sources) {
      const applied = tryApplyStep(curBoard, player, from, die);
      if (!applied) continue;
      const stepKey = `${applied.step.from}->${applied.step.to}`;
      if (seenStepKey.has(stepKey)) continue;
      if (canReachLegalBoard(applied.board, nextDice, stepsRemaining - 1)) {
        seenStepKey.add(stepKey);
        playableSteps.push(applied.step);
      }
    }
  }

  return { playableSteps, remainingDice, isMoveComplete: false };
}
