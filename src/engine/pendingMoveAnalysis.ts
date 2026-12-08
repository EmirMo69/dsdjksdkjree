import type { CheckerStep, RankedMoveEval } from "../types/game";

/** Apply already rule-validated remaining checker steps to ranked engine candidates. */
export function filterHintMovesByRemainingSteps(
  moves: readonly RankedMoveEval[],
  remainingSteps: readonly (CheckerStep[] | null)[],
): RankedMoveEval[] {
  const matched = moves.flatMap((move, index) => {
    const remaining = remainingSteps[index];
    if (!remaining || remaining.length === 0) return [];
    return [{
      ...move,
      steps: remaining,
      move_notation: remaining.map((step) =>
        `${step.from === 25 ? "bar" : step.from}/${step.to === 0 ? "off" : step.to}${step.hit ? "*" : ""}`
      ).join(" "),
    }];
  });
  if (matched.length === 0) return [];
  const ranked = matched.sort((a, b) => b.engine_equity - a.engine_equity);
  const bestScore = ranked[0].engine_equity;
  return ranked.map((move, index) => ({
    ...move,
    rank: index + 1,
    equity_diff: index === 0 ? null : Math.max(0, bestScore - move.engine_equity),
  }));
}
