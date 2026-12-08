import type { CubeOfferAdvice, MatchState } from "../types/game";
import type { HedgeHogCubeDecision } from "./hedgehog";

export function getCubeDecisionPositionKey(state: MatchState): string {
  return JSON.stringify({
    id: state.id,
    game_number: state.game_number,
    turn_index: state.turn_index,
    mode: state.mode,
    turn: state.turn,
    target_score: state.target_score,
    score: state.score,
    board: state.board,
    cube: { value: state.cube.value, owner: state.cube.owner },
    jacoby: state.jacoby,
    beaver: state.beaver,
    is_crawford: state.is_crawford,
    dice: state.dice,
  });
}

export function isCubeOfferAdviceRelevant(
  current: MatchState | null | undefined,
  advice: Pick<CubeOfferAdvice, "decision_match_id" | "decision_game_number" | "decision_turn_index" | "decision_player" | "position_key">,
): boolean {
  if (!current || !advice.decision_match_id || current.id !== advice.decision_match_id ||
      advice.decision_game_number == null || advice.decision_turn_index == null ||
      !advice.decision_player || !advice.position_key ||
      current.game_number !== advice.decision_game_number) return false;

  const sameLiveDecision =
    current.game_number === advice.decision_game_number &&
    current.turn_index === advice.decision_turn_index &&
    current.turn === advice.decision_player &&
    current.phase === "NeedRollOrDouble" &&
    getCubeDecisionPositionKey(current) === advice.position_key;
  if (sameLiveDecision) return true;

  // Preserve the pre-roll evaluation after the player has actually offered
  // the cube, including while the opponent is deciding Take/Pass.
  return current.move_history.some((record) =>
    record.game_number === advice.decision_game_number &&
    record.turn_index === advice.decision_turn_index + 1 &&
    record.player === advice.decision_player &&
    (record.action_type === "double_offer" || record.action_type === "no_double")
  );
}

function finiteOrNull(value: number | undefined): number | null {
  return typeof value === "number" && Number.isFinite(value) ? value : null;
}

export function buildHedgeHogCubeOfferAdvice(
  decision: HedgeHogCubeDecision,
  state: MatchState,
): CubeOfferAdvice {
  const noDouble = finiteOrNull(decision.noDoubleEquity);
  const doubleTake = finiteOrNull(decision.doubleTakeEquity);
  const doublePass = finiteOrNull(decision.doublePassEquity);
  const noDoubleNorm = finiteOrNull(decision.noDoubleNormEq);
  const doubleTakeNorm = finiteOrNull(decision.doubleTakeNormEq);
  const doublePassNorm = finiteOrNull(decision.doublePassNormEq);
  const hasNormalized = noDoubleNorm !== null && doubleTakeNorm !== null && doublePassNorm !== null;

  const noDoubleGrade = hasNormalized ? noDoubleNorm : noDouble;
  const doubleTakeGrade = hasNormalized ? doubleTakeNorm : doubleTake;
  const doublePassGrade = hasNormalized ? doublePassNorm : doublePass;
  const bestDoubleGrade = doubleTakeGrade !== null && doublePassGrade !== null
    ? Math.min(doubleTakeGrade, doublePassGrade)
    : null;
  const bestGrade = noDoubleGrade !== null && bestDoubleGrade !== null
    ? Math.max(noDoubleGrade, bestDoubleGrade)
    : null;

  return {
    recommended_action: decision.shouldDouble ? "Double" : "No double",
    no_double_equity: noDouble,
    double_take_equity: doubleTake,
    double_pass_equity: doublePass,
    no_double_norm_eq: noDoubleNorm,
    double_take_norm_eq: doubleTakeNorm,
    double_pass_norm_eq: doublePassNorm,
    beaver_take_equity: null,
    beaver_drop_equity: null,
    equity_loss_if_double: bestGrade !== null && bestDoubleGrade !== null
      ? Math.max(0, bestGrade - bestDoubleGrade)
      : null,
    equity_loss_if_no_double: bestGrade !== null && noDoubleGrade !== null
      ? Math.max(0, bestGrade - noDoubleGrade)
      : null,
    primary_unit: state.mode === "MatchPlay" ? "MWC" : "EMG",
    grade_unit: hasNormalized ? "EMG" : state.mode === "MatchPlay" ? "MWC" : "EMG",
    explanation_fa: decision.reason || (decision.shouldDouble
      ? "ارزیابی cubeful موتور HedgeHog نشان می‌دهد Double در این موقعیت بهتر است."
      : "ارزیابی cubeful موتور HedgeHog نشان می‌دهد فعلاً No Double بهتر است."),
    lookahead_rolls: 2,
    elapsed_ms: null,
    engine_version: "HedgeHog",
  };
}

export function formatCubeEquity(value: number | null | undefined, unit: "MWC" | "EMG"): string {
  if (value == null || !Number.isFinite(value)) return "—";
  return unit === "MWC" ? `${(value * 100).toFixed(1)}٪` : `${value.toFixed(3)} EMG`;
}
