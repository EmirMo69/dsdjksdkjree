/**
 * Match HedgeHog's MOVE_EQUITY_DESC ordering:
 * equity_nply descending, then cubeless_equity, then checkers_off.
 * The worker returns generation order; it does not sort candidates for the UI.
 */
type TutorRankableMove = {
  equity_nply: number;
  cubeless_equity?: number;
  checkers_off?: number;
};

export function topTutorCandidates<T extends TutorRankableMove>(
  candidates: readonly T[],
  limit = 5
): T[] {
  return [...candidates]
    .sort((a, b) => {
      const equityOrder = b.equity_nply - a.equity_nply;
      if (equityOrder !== 0) return equityOrder;

      const aCubeless = a.cubeless_equity ?? a.equity_nply;
      const bCubeless = b.cubeless_equity ?? b.equity_nply;
      const cubelessOrder = bCubeless - aCubeless;
      if (cubelessOrder !== 0) return cubelessOrder;

      return (b.checkers_off ?? 0) - (a.checkers_off ?? 0);
    })
    .slice(0, Math.max(0, Math.trunc(limit)));
}
