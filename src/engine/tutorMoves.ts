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
  return [...candidates]
    .sort((a, b) => {
      if (ranking === "mwc") {
        const mwcOrder = (b.mwc ?? -Infinity) - (a.mwc ?? -Infinity);
        if (mwcOrder !== 0) return mwcOrder;

        const aCubelessMwc = a.cubeless_mwc ?? a.mwc ?? -Infinity;
        const bCubelessMwc = b.cubeless_mwc ?? b.mwc ?? -Infinity;
        const cubelessMwcOrder = bCubelessMwc - aCubelessMwc;
        if (cubelessMwcOrder !== 0) return cubelessMwcOrder;
      } else {
        const equityOrder = b.equity_nply - a.equity_nply;
        if (equityOrder !== 0) return equityOrder;

        const aCubeless = a.cubeless_equity ?? a.equity_nply;
        const bCubeless = b.cubeless_equity ?? b.equity_nply;
        const cubelessOrder = bCubeless - aCubeless;
        if (cubelessOrder !== 0) return cubelessOrder;
      }

      return (b.checkers_off ?? 0) - (a.checkers_off ?? 0);
    })
    .slice(0, Math.max(0, Math.trunc(limit)));
}
