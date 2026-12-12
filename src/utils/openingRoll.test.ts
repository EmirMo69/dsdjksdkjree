import { describe, expect, it } from "vitest";
import { getOpeningRollPlayerDice } from "./openingRoll";

describe("getOpeningRollPlayerDice", () => {
  it("keeps White's die first when White wins the opening roll", () => {
    expect(getOpeningRollPlayerDice("White", { d1: 5, d2: 2 })).toEqual({
      whiteDie: 5,
      blackDie: 2,
    });
  });

  it("reverses the stored high-first dice when Black wins the opening roll", () => {
    expect(getOpeningRollPlayerDice("Black", { d1: 5, d2: 2 })).toEqual({
      whiteDie: 2,
      blackDie: 5,
    });
  });
});
