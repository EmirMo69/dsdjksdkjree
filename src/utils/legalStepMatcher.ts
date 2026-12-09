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
  if (!dice || legalMoves.length === 0) {
    return { playableSteps: [], remainingDice: [], isMoveComplete: false };
  }

  const targetLen = legalMoves[0].steps.length;
  const initialAvailable = dice.d1 === dice.d2
    ? [dice.d1, dice.d1, dice.d1, dice.d1]
    : [dice.d1, dice.d2];

  // A bear-off overshoot may match either die. Backtrack instead of greedily
  // consuming the first matching die, or a later step can be falsely rejected.
  const matchPending = (
    current: Board,
    remainingDice: number[],
    pendingIndex: number,
  ): { board: Board; remainingDice: number[] } | null => {
    if (pendingIndex >= pendingSteps.length) {
      return { board: current, remainingDice };
    }
    const expected = pendingSteps[pendingIndex];
    const triedDice = new Set<number>();
    for (let i = 0; i < remainingDice.length; i++) {
      const die = remainingDice[i];
      if (triedDice.has(die)) continue;
      triedDice.add(die);
      const applied = tryApplyStep(current, player, expected.from, die);
      if (!applied || applied.step.to !== expected.to || applied.step.hit !== expected.hit) continue;
      const nextDice = [...remainingDice];
      nextDice.splice(i, 1);
      const matched = matchPending(applied.board, nextDice, pendingIndex + 1);
      if (matched) return matched;
    }
    return null;
  };

  const matchedPending = matchPending(cloneBoard(initialBoard), initialAvailable, 0);
  if (!matchedPending) {
    return { playableSteps: [], remainingDice: initialAvailable, isMoveComplete: false };
  }
  let curBoard = matchedPending.board;
  const available = matchedPending.remainingDice;

  const legalHashes = getLegalBoardHashes(legalMoves);
  const curHash = boardHash(curBoard);
  const stepsRemaining = targetLen - pendingSteps.length;

  if (stepsRemaining <= 0) {
    return {
      playableSteps: [],
      remainingDice: available,
      isMoveComplete: pendingSteps.length > 0 && legalHashes.has(curHash),
    };
  }

  const memo = new Map<string, boolean>();
  const canReachLegalBoard = (b: Board, remDice: number[], remSteps: number): boolean => {
    if (remSteps === 0) {
      return legalHashes.has(boardHash(b));
    }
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

  const playableSteps: CheckerStep[] = [];
  const seenStepKey = new Set<string>();
  const triedFirstDice = new Set<number>();
  const sources = getAvailableSources(curBoard, player);

  for (let i = 0; i < available.length; i++) {
    const die = available[i];
    if (triedFirstDice.has(die)) continue;
    triedFirstDice.add(die);

    const nextDice = [...available];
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

  return {
    playableSteps,
    remainingDice: available,
    isMoveComplete: false,
  };
}
