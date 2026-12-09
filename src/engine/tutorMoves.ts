/**
 * Match HedgeHog's MOVE_EQUITY_DESC ordering for the active currency.
 * Money/cubeless play uses equity_nply, then cubeless_equity, then checkers_off.
 * Match play uses MET-aware MWC, then cubeless_mwc, then checkers_off.
 * The worker returns generation order; it does not sort candidates for the UI.
 */
type TutorRankableMove = {
  equity_nply: number;
  cubeless_equity?: number;
  checkers_off?: number;
  mwc?: number;
  cubeless_mwc?: number;
};

type TutorRanking = "equity" | "mwc";

export function topTutorCandidates<T extends TutorRankableMove>(
  candidates: readonly T[],
  limit = 5,
  ranking: TutorRanking = "equity"
): T[] {
  const finiteOr = (value: number | undefined, fallback: number) =>
    value !== undefined && Number.isFinite(value) ? value : fallback;

  return [...candidates]
    // Never let a malformed engine score win by falling back to generation order.
    .filter((candidate) => {
      const primary = ranking === "mwc" ? candidate.mwc : candidate.equity_nply;
      return Number.isFinite(primary) &&
        (ranking !== "mwc" || (primary! >= 0 && primary! <= 1));
    })
    .sort((a, b) => {
      if (ranking === "mwc") {
        const mwcOrder = finiteOr(b.mwc, -Infinity) - finiteOr(a.mwc, -Infinity);
        if (mwcOrder !== 0) return mwcOrder;

        const aCubelessMwc = finiteOr(a.cubeless_mwc, finiteOr(a.mwc, -Infinity));
        const bCubelessMwc = finiteOr(b.cubeless_mwc, finiteOr(b.mwc, -Infinity));
        const cubelessMwcOrder = bCubelessMwc - aCubelessMwc;
        if (cubelessMwcOrder !== 0) return cubelessMwcOrder;
      } else {
        const equityOrder = b.equity_nply - a.equity_nply;
        if (equityOrder !== 0) return equityOrder;

        const aCubeless = finiteOr(a.cubeless_equity, a.equity_nply);
        const bCubeless = finiteOr(b.cubeless_equity, b.equity_nply);
        const cubelessOrder = bCubeless - aCubeless;
        if (cubelessOrder !== 0) return cubelessOrder;
      }

      return finiteOr(b.checkers_off, 0) - finiteOr(a.checkers_off, 0);
    })
    .slice(0, Math.max(0, Math.trunc(limit)));
}


/** Formats a normalized MWC loss as percentage points; money Equity stays in EMG. */
export function formatTutorScoreLoss(scoreLabel: string, loss: number): string {
  if (!Number.isFinite(loss) || loss < 0) return "—";
  return scoreLabel === "افت MWC"
    ? `${(loss * 100).toFixed(2).replace(/\.?0+$/, "")} واحد درصد`
    : loss.toFixed(3);
}

/** Maps engine decision classes to the Persian labels used throughout Tutor. */
export function formatTutorErrorClass(errorClass: string): string {
  switch (errorClass) {
    case "None": return "بدون خطا";
    case "Inaccuracy": return "حرکت کم‌دقت";
    case "Mistake": return "اشتباه";
    case "Blunder": return "اشتباه فاحش";
    case "NotClassified": return "ارزیابی‌نشده";
    default: return "نامشخص";
  }
}


import type { CheckerStep, MatchState } from "../types/game";

/**
 * A Tutor result is reusable only for the exact decision context. OGID omits
 * match score and some cube/MET context, so it is not a sufficient cache key.
 */
export function makeTutorMoveKey(
  positionOgid: string,
  steps: readonly CheckerStep[],
  state: MatchState,
): string {
  return JSON.stringify({
    positionOgid,
    steps: steps.map((step) => [step.from, step.to, step.hit]),
    matchId: state.id,
    gameNumber: state.game_number,
    turnIndex: state.turn_index,
    mode: state.mode,
    targetScore: state.target_score,
    score: state.score,
    cube: state.cube,
    isCrawford: state.is_crawford,
    board: state.board,
    turn: state.turn,
    phase: state.phase,
    dice: state.dice,
    jacoby: state.jacoby,
    beaver: state.beaver,
  });
}
