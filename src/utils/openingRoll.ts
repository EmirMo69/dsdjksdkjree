import type { DiceRoll, Player } from "../types/game";

/**
 * A resolved opening roll is stored high-die first for the starter.
 * Restore the original White/Black attribution for UI feedback.
 */
export function getOpeningRollPlayerDice(
  starter: Player,
  dice: DiceRoll
): { whiteDie: number; blackDie: number } {
  return starter === "White"
    ? { whiteDie: dice.d1, blackDie: dice.d2 }
    : { whiteDie: dice.d2, blackDie: dice.d1 };
}
