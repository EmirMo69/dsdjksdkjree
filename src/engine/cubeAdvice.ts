import type { CubeOfferAdvice, CubeResponseAdvice, CubeResponseMatchMwc, MatchState } from "../types/game";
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
    jacoby: state.jacoby,
    beaver: state.beaver,
    is_crawford: state.is_crawford,
    crawford_used: state.crawford_used,
    phase: state.phase,
    cube: { value: state.cube.value, owner: state.cube.owner, offered_by: state.cube.offered_by },
    dice: state.dice,
  });
}

export type CubeDecisionMetadata = Pick<CubeOfferAdvice, "decision_match_id" | "decision_game_number" | "decision_turn_index" | "decision_player" | "position_key">;

function sameBoardPosition(left: MatchState["board"], right: MatchState["board"]): boolean {
  return left.points.length === right.points.length &&
    left.points.every((count, index) => count === right.points[index]) &&
    left.bar[0] === right.bar[0] && left.bar[1] === right.bar[1] &&
    left.off[0] === right.off[0] && left.off[1] === right.off[1];
}

function matchesRecordedCubeContext(
  current: MatchState,
  context: NonNullable<MatchState["move_history"][number]["cube_context_before"]>,
): boolean {
  return context.mode === current.mode &&
    context.target_score === current.target_score &&
    context.score[0] === current.score[0] &&
    context.score[1] === current.score[1] &&
    context.is_crawford === current.is_crawford &&
    context.jacoby === current.jacoby &&
    context.beaver === current.beaver &&
    context.cube.value === current.cube.value &&
    context.cube.owner === current.cube.owner;
}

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
      !player || current.game_number !== gameNumber ||
      current.turn_index !== turnIndex + 1) return false;

  // Only the exact latest action at the analyzed board/cube/match context can
  // keep advice visible. Matching turn numbers alone is unsafe after a loaded,
  // imported, or branched history replaces the live position.
  const action = current.move_history[current.move_history.length - 1];
  if (!action ||
      action.game_number !== gameNumber ||
      action.turn_index !== turnIndex + 1 ||
      action.player !== player ||
      (action.action_type !== "double_offer" && action.action_type !== "no_double") ||
      !sameBoardPosition(action.board_after, current.board) ||
      !action.cube_context_before ||
      !matchesRecordedCubeContext(current, action.cube_context_before)) return false;
  // A Double recommendation is relevant only while that exact offer is
  // awaiting the opponent's response. Once Take/Pass is resolved, hide it.
  if (action.action_type === "double_offer") {
    // offer_double transfers the turn to the responder while the original
    // offer remains pending. Match the backend transition exactly.
    const responder = player === "White" ? "Black" : "White";
    return current.phase === "CubeOffered" &&
      current.turn === responder &&
      current.cube.offered_by === player;
  }

  // A No Double decision remains visible while the same player is playing
  // the resulting roll, then expires as soon as the turn advances.
  return action.action_type === "no_double" &&
    current.phase === "NeedMove" &&
    current.turn === player;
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

export function buildHedgeHogCubeResponseAdvice(
  decision: HedgeHogCubeDecision,
  state: MatchState,
  elapsedMs: number,
  matchMwc: CubeResponseMatchMwc | null,
): CubeResponseAdvice {
  const rawTake = finiteOrNull(decision.doubleTakeEquity);
  const rawPass = finiteOrNull(decision.doublePassEquity);
  const takeFromDoubler = state.mode === "MatchPlay"
    ? finiteOrNull(decision.doubleTakeNormEq)
    : rawTake;
  const passFromDoubler = state.mode === "MatchPlay"
    ? finiteOrNull(decision.doublePassNormEq)
    : rawPass;

  // HedgeHog's getCubeDecision reports its cube branches from the original
  // doubler's perspective. The pending-offer responder sees the exact inverse.
  // Match Play must use normalized EMG for grading, never raw MWC.
  if (takeFromDoubler === null || passFromDoubler === null) {
    throw new Error(state.mode === "MatchPlay"
      ? "HedgeHog did not return normalized EMG for both cube responses."
      : "HedgeHog did not return finite Take/Pass cube equities.");
  }

  const takeEquity = -takeFromDoubler;
  const passEquity = -passFromDoubler;
  const shouldTakeFromEquity = takeEquity >= passEquity;
  if (Math.abs(takeEquity - passEquity) > 1e-5 &&
      shouldTakeFromEquity !== decision.shouldTake) {
    throw new Error("HedgeHog shouldTake disagrees with its cubeful response equities.");
  }

  return {
    recommended_action: decision.shouldTake ? "Take" : "Pass",
    take_equity: takeEquity,
    pass_equity: passEquity,
    beaver_equity: null,
    // Preserve the established Tutor comparison: the displayed loss is the
    // cost of choosing Take when Pass is the better response.
    equity_loss_emg: decision.shouldTake ? 0 : Math.max(0, passEquity - takeEquity),
    match_mwc_before: matchMwc?.before ?? null,
    match_mwc_after_take: null,
    match_mwc_after_pass: matchMwc?.after_pass ?? null,
    match_mwc_status: matchMwc?.status ?? null,
    match_mwc_met: matchMwc?.met ?? null,
    explanation_fa: decision.shouldTake
      ? "طبق ارزیابی cubeful موتور HedgeHog، ارزش ادامهٔ بازی با قبول کیوب (Take) از رد کردن آن بیشتر است."
      : "طبق ارزیابی cubeful موتور HedgeHog، گرفتن امتیاز فعلی و رد کردن پیشنهاد (Pass) از ادامهٔ بازی بهتر است.",
    lookahead_rolls: 2,
    elapsed_ms: Math.max(0, Math.round(elapsedMs)),
    engine_version: "HedgeHog",
  };
}

export function formatCubeEquity(value: number | null | undefined, unit: "MWC" | "EMG"): string {
  if (value == null || !Number.isFinite(value)) return "—";
  return unit === "MWC" ? `${(value * 100).toFixed(1)}٪` : `${value.toFixed(3)} EMG`;
}
