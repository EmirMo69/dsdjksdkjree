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
function stepMatchesDie(step: CheckerStep, die: number): boolean {
  return step.to === 0 ? step.from <= die : step.from - step.to === die;
}

/** Maps staged steps to the displayed dice, honoring the higher-die rule when only one die can be played. */
export function getUsedDiceFlags(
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
    pendingSteps.length === 0
  ) return [false, false];
  if (dice.d1 === dice.d2) {
    return [pendingSteps.length >= 2, pendingSteps.length >= 4];
  }

  if (pendingSteps.length === 1 && legalMoves[0]?.steps.length === 1) {
    const pending = pendingSteps[0];
    const forcedSingle = legalMoves.some((move) =>
      move.steps.length === 1 &&
      move.steps[0].from === pending.from &&
      move.steps[0].to === pending.to &&
      move.steps[0].hit === pending.hit
    );
    const [leftDie, rightDie] = diceOrder;
    if (
      forcedSingle &&
      stepMatchesDie(pending, leftDie) &&
      stepMatchesDie(pending, rightDie)
    ) {
      return leftDie > rightDie ? [true, false] : [false, true];
    }
  }

  const [leftDie, rightDie] = diceOrder;
  let leftUsed = false;
  let rightUsed = false;
  for (const step of pendingSteps) {
    if (!leftUsed && stepMatchesDie(step, leftDie)) {
      leftUsed = true;
    } else if (!rightUsed && stepMatchesDie(step, rightDie)) {
      rightUsed = true;
    } else if (!leftUsed) {
      leftUsed = true;
    } else {
      rightUsed = true;
    }
  }
  return [leftUsed, rightUsed];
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
  const available = dice.d1 === dice.d2 ? [dice.d1, dice.d1, dice.d1, dice.d1] : [dice.d1, dice.d2];
  let curBoard = cloneBoard(initialBoard);

  for (const st of pendingSteps) {
    let matchedIdx = -1;
    let nextBoard: Board | null = null;
    for (let i = 0; i < available.length; i++) {
      const res = tryApplyStep(curBoard, player, st.from, available[i]);
      if (res && res.step.to === st.to && res.step.hit === st.hit) {
        matchedIdx = i;
        nextBoard = res.board;
        break;
      }
    }
    if (matchedIdx === -1 || !nextBoard) {
      return { playableSteps: [], remainingDice: available, isMoveComplete: false };
    }
    available.splice(matchedIdx, 1);
    curBoard = nextBoard;
  }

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
