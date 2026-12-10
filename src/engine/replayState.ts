import type { CubeState, Player, ResignationOffer, TurnPhase, TurnRecord } from "../types/game";

/**
 * Reconstructs the cube after a recorded action for board replay.
 * TurnRecord stores the pre-action cube context, while the board shown in
 * replay is the post-action board.
 */
export function getReplayCube(record: TurnRecord | null | undefined, fallback: CubeState): CubeState {
  const before = record?.cube_context_before?.cube;
  if (!record || !before) return fallback;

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

function resignationResumePhase(record: TurnRecord): TurnPhase {
  return record.dice ? "NeedMove" : "NeedRollOrDouble";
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
      offered_by: record.player === "White" ? "Black" : "White",
      level: record.resignation_level,
      resume_phase: resignationResumePhase(record),
    };
  }
  return null;
}

/** Historical resignation events have phases that cannot be inferred from dice alone. */
export function getReplayResignationPhase(
  record: TurnRecord | null | undefined,
  before: boolean,
): TurnPhase | null {
  if (!record) return null;
  if (record.action_type === "resignation_offer") {
    return before ? resignationResumePhase(record) : "ResignationOffered";
  }
  if (!RESIGNATION_RESPONSE_ACTIONS.has(record.action_type)) return null;
  if (before) return "ResignationOffered";
  if (record.action_type.endsWith("_reject")) return resignationResumePhase(record);
  return record.action_type.startsWith("match_resignation_") || record.resignation_level === "Match"
    ? "MatchOver"
    : "GameOver";
}

/** The offerer remains the turn owner throughout a resignation offer and response. */
export function getReplayTurn(record: TurnRecord | null | undefined): Player | null {
  if (!record) return null;
  if (RESIGNATION_RESPONSE_ACTIONS.has(record.action_type)) {
    return record.player === "White" ? "Black" : "White";
  }
  return record.player;
}
