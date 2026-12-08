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

export type CubeDecisionMetadata = Pick<CubeOfferAdvice, "decision_match_id" | "decision_game_number" | "decision_turn_index" | "decision_player" | "position_key">;

export function isCubeDecisionActionRecorded(
  current: MatchState | null | undefined,
  advice: CubeDecisionMetadata,
): boolean {
  const matchId = advice.decision_match_id;
  const gameNumber = advice.decision_game_number;
  const turnIndex = advice.decision_turn_index;
  const player = advice.decision_player;
  if (!current || !matchId || current.id !== matchId ||
      gameNumber == null || turnIndex == null ||
      !player || current.game_number !== gameNumber) return false;
  return current.move_history.some((record) =>
    record.game_number === gameNumber &&
    record.turn_index === turnIndex + 1 &&
    record.player === player &&
    (record.action_type === "double_offer" || record.action_type === "no_double")
  );
}

export function isCubeOfferAdviceRelevant(
  current: MatchState | null | undefined,
  advice: CubeDecisionMetadata,
): boolean {
  if (!current || !advice.decision_match_id || current.id !== advice.decision_match_id ||
      advice.decision_game_number == null || advice.decision_turn_index == null ||
      !advice.decision_player || !advice.position_key ||
      current.game_number !== advice.decision_game_number) return false;

  const sameLiveDecision =
    current.turn_index === advice.decision_turn_index &&
    current.turn === advice.decision_player &&
    current.phase === "NeedRollOrDouble" &&
    getCubeDecisionPositionKey(current) === advice.position_key;
  return sameLiveDecision || isCubeDecisionActionRecorded(current, advice);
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

  // Match Play decisions must be graded in normalized EMG, never in MWC.
  // If HedgeHog omits any normalized component, keep the MWC display values
  // but do not manufacture an error grade from a different unit.
  const hasGradeInputs = state.mode !== "MatchPlay" || hasNormalized;
  const noDoubleGrade = hasGradeInputs ? (hasNormalized ? noDoubleNorm : noDouble) : null;
  const doubleTakeGrade = hasGradeInputs ? (hasNormalized ? doubleTakeNorm : doubleTake) : null;
  const doublePassGrade = hasGradeInputs ? (hasNormalized ? doublePassNorm : doublePass) : null;
  const bestDoubleGrade = doubleTakeGrade !== null && doublePassGrade !== null
    ? Math.min(doubleTakeGrade, doublePassGrade)
    : null;
  const bestGrade = decision.shouldDouble ? bestDoubleGrade : noDoubleGrade;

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
      ? (decision.shouldDouble ? 0 : Math.max(0, bestGrade - bestDoubleGrade))
      : null,
    equity_loss_if_no_double: bestGrade !== null && noDoubleGrade !== null
      ? (decision.shouldDouble ? Math.max(0, bestGrade - noDoubleGrade) : 0)
      : null,
    primary_unit: state.mode === "MatchPlay" ? "MWC" : "EMG",
    grade_unit: "EMG",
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
