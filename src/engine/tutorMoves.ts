/**
 * Keep the Tutor move list compact. HedgeHog already returns candidates in
 * engine ranking order, so preserve that order and only cap the visible list.
 */
export function topTutorCandidates<T>(candidates: readonly T[], limit = 5): T[] {
  return candidates.slice(0, Math.max(0, Math.trunc(limit)));
}
