import type { CubeState, TurnRecord } from "../types/game";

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
