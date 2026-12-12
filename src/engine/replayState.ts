import type { CubeState, Player, ResignationOffer, TurnPhase, TurnRecord } from "../types/game";

/**
 * Reconstructs the cube after a recorded action for board replay.
 * TurnRecord stores the pre-action cube context, while the board shown in
 * replay is the post-action board.
 */
export function getReplayCube(record: TurnRecord | null | undefined, fallback: CubeState): CubeState {
  if (!record) return fallback;

  // New records carry the exact pre-action cube. Legacy records do not, so
  // replay must apply their action to the previous historical cube, not the
  // current live match cube.
  const before = record.cube_context_before?.cube ?? fallback;
  const cube: CubeState = { ...before };
  switch (record.action_type) {
    case "double_offer":
      cube.offered_by = record.player;
      break;
    case "double_take":
      cube.value *= 2;
      cube.owner = record.player;
      cube.offered_by = null;
      break;
    case "beaver_offer":
      cube.value *= 4;
      cube.owner = record.player;
      cube.offered_by = record.player;
      break;
    case "beaver_take":
      cube.offered_by = null;
      break;
    // Legacy records used a single "beaver" event for an accepted beaver.
    case "beaver":
      cube.value *= 4;
      cube.owner = record.player;
      cube.offered_by = null;
      break;
  }
  return cube;
}


const RESIGNATION_RESPONSE_ACTIONS = new Set([
  "resignation_accept",
  "resignation_reject",
  "match_resignation_accept",
  "match_resignation_reject",
]);

function opponent(player: Player): Player {
  return player === "White" ? "Black" : "White";
}

function resignationResumePhase(record: TurnRecord): TurnPhase {
  return record.dice ? "NeedMove" : "NeedRollOrDouble";
}

interface ReplayGameEndResult {
  winner: Player;
  points: number;
  endsMatch: boolean;
}

function resignationPoints(record: TurnRecord): number {
  const cubeValue = record.cube_context_before?.cube.value ?? 1;
  switch (record.resignation_level) {
    case "Backgammon": return cubeValue * 3;
    case "Gammon": return cubeValue * 2;
    default: return cubeValue;
  }
}

function getReplayGameEndResult(record: TurnRecord): ReplayGameEndResult | null {
  const context = record.cube_context_before;
  switch (record.action_type) {
    case "double_pass":
      return {
        winner: opponent(record.player),
        points: context?.cube.value ?? 1,
        endsMatch: false,
      };
    case "beaver_pass":
      return {
        winner: opponent(record.player),
        points: Math.floor((context?.cube.value ?? 4) / 2),
        endsMatch: false,
      };
    case "resignation_accept":
    case "match_resignation_accept":
      if (record.action_type.startsWith("match_resignation_") || record.resignation_level === "Match") {
        return { winner: record.player, points: 0, endsMatch: true };
      }
      return { winner: record.player, points: resignationPoints(record), endsMatch: false };
    case "move": {
      const winnerIndex = record.player === "White" ? 0 : 1;
      if (record.board_after.off[winnerIndex] !== 15) return null;
      const loser = opponent(record.player);
      const loserIndex = loser === "White" ? 0 : 1;
      let multiplier = 1;
      if (record.board_after.off[loserIndex] === 0) {
        const loserInWinnerHome = record.player === "White"
          ? record.board_after.points.slice(0, 6).some(point => point < 0)
          : record.board_after.points.slice(18, 24).some(point => point > 0);
        multiplier = record.board_after.bar[loserIndex] > 0 || loserInWinnerHome ? 3 : 2;
      }
      if (
        context?.mode === "MoneyGame" &&
        context.jacoby &&
        context.cube.owner === null &&
        context.cube.value === 1
      ) {
        multiplier = 1;
      }
      return { winner: record.player, points: (context?.cube.value ?? 1) * multiplier, endsMatch: false };
    }
    default:
      return null;
  }
}

function gameEndPhase(record: TurnRecord): TurnPhase {
  const result = getReplayGameEndResult(record);
  if (!result) return "GameOver";
  if (result.endsMatch) return "MatchOver";
  const context = record.cube_context_before;
  if (context?.mode === "MatchPlay") {
    const winnerIndex = result.winner === "White" ? 0 : 1;
    if (context.score[winnerIndex] + result.points >= context.target_score) return "MatchOver";
  }
  return "GameOver";
}

/** Rebuild the offer shown at a historical point without consulting live MatchState. */
export function getReplayResignationOffer(
  record: TurnRecord | null | undefined,
  before: boolean,
): ResignationOffer | null {
  if (!record?.resignation_level) return null;
  if (record.action_type === "resignation_offer") {
    return before
      ? null
      : {
          offered_by: record.player,
          level: record.resignation_level,
          resume_phase: resignationResumePhase(record),
        };
  }
  if (RESIGNATION_RESPONSE_ACTIONS.has(record.action_type) && before) {
    return {
      offered_by: opponent(record.player),
      level: record.resignation_level,
      resume_phase: resignationResumePhase(record),
    };
  }
  return null;
}

/** Rebuild the historical phase from the selected event, never from live MatchState. */
export function getReplayPhase(
  record: TurnRecord | null | undefined,
  before: boolean,
): TurnPhase | null {
  if (!record) return null;
  switch (record.action_type) {
    case "double_offer":
      return before ? "NeedRollOrDouble" : "CubeOffered";
    case "double_take":
      return before ? "CubeOffered" : "NeedRollOrDouble";
    case "double_pass":
      return before
        ? "CubeOffered"
        : gameEndPhase(record);
    case "beaver_offer":
      return before ? "CubeOffered" : "BeaverOffered";
    case "beaver_take":
      return before ? "BeaverOffered" : "NeedRollOrDouble";
    case "beaver_pass":
      return before
        ? "BeaverOffered"
        : gameEndPhase(record);
    case "beaver":
      return before ? "CubeOffered" : "NeedRollOrDouble";
    case "no_double":
      return before ? "NeedRollOrDouble" : "NeedMove";
    case "pass_no_legal_move":
      return before ? "NeedMove" : "NeedRollOrDouble";
    case "move":
      if (before) return "NeedMove";
      return getReplayGameEndResult(record) ? gameEndPhase(record) : "NeedRollOrDouble";
    case "resignation_offer":
      return before ? resignationResumePhase(record) : "ResignationOffered";
    case "resignation_accept":
    case "match_resignation_accept":
      return before ? "ResignationOffered" : gameEndPhase(record);
    case "resignation_reject":
    case "match_resignation_reject":
      return before ? "ResignationOffered" : resignationResumePhase(record);
    default:
      return null;
  }
}

/** Backward-compatible name for callers that only need resignation phases. */
export function getReplayResignationPhase(
  record: TurnRecord | null | undefined,
  before: boolean,
): TurnPhase | null {
  return getReplayPhase(record, before);
}

/** Resolve the active player at the selected point in a historical transition. */
export function getReplayTurn(
  record: TurnRecord | null | undefined,
  before = false,
): Player | null {
  if (!record) return null;
  if (RESIGNATION_RESPONSE_ACTIONS.has(record.action_type)) return opponent(record.player);
  if (record.action_type === "double_take") {
    return before ? record.player : opponent(record.player);
  }
  if (record.action_type === "beaver_take") return record.player;
  if (before) return record.player;
  switch (record.action_type) {
    case "double_offer":
    case "beaver_offer":
    case "beaver":
    case "pass_no_legal_move":
      return opponent(record.player);
    case "move": {
      const winnerIndex = record.player === "White" ? 0 : 1;
      return record.board_after.off[winnerIndex] === 15 ? record.player : opponent(record.player);
    }
    default:
      return record.player;
  }
}


/** Rebuild the cube at a history index using only that game's records, never live state. */
export function getReplayCubeAtHistory(
  history: TurnRecord[],
  index: number,
  before = false,
): CubeState {
  const selected = history[index];
  if (!selected) return { value: 1, owner: null, offered_by: null };

  let cube: CubeState = { value: 1, owner: null, offered_by: null };
  for (let cursor = 0; cursor < index; cursor++) {
    const prior = history[cursor];
    if (prior.game_number !== selected.game_number) continue;
    cube = getReplayCube(prior, cube);
  }

  if (before) return selected.cube_context_before?.cube ?? cube;
  return getReplayCube(selected, selected.cube_context_before?.cube ?? cube);
}


/** Reconstruct the match score at a replay index without reading the live score. */
export function getReplayScoreAtHistory(
  history: TurnRecord[],
  index: number,
  before = false,
): [number, number] {
  const selected = history[index];
  if (!selected) return [0, 0];
  let score: [number, number] = [0, 0];

  for (let cursor = 0; cursor <= index; cursor++) {
    const record = history[cursor];
    const context = record.cube_context_before;
    if (context?.mode === "MatchPlay") {
      score = [context.score[0], context.score[1]];
    }
    if (cursor === index && before) return score;

    const result = getReplayGameEndResult(record);
    if (!result || context?.mode !== "MatchPlay") continue;
    const winnerIndex = result.winner === "White" ? 0 : 1;
    score[winnerIndex] = result.endsMatch
      ? context.target_score
      : score[winnerIndex] + result.points;
  }
  return score;
}
