import { describe, expect, it } from "vitest";
import { shouldMeasureBestMoveArrows } from "./boardPerformance";

describe("shouldMeasureBestMoveArrows", () => {
  it("measures arrows for a stable position when guidance exists", () => {
    expect(shouldMeasureBestMoveArrows(true, true, 0)).toBe(true);
    expect(shouldMeasureBestMoveArrows(true, false, 0)).toBe(true);
  });

  it("skips synchronous geometry work while the player is assembling a move", () => {
    expect(shouldMeasureBestMoveArrows(true, true, 1)).toBe(false);
    expect(shouldMeasureBestMoveArrows(true, true, 4)).toBe(false);
  });

  it("does not measure when there is no best-move guidance", () => {
    expect(shouldMeasureBestMoveArrows(false, true, 0)).toBe(false);
    expect(shouldMeasureBestMoveArrows(false, false, 0)).toBe(false);
  });

  it("keeps analysis arrows available in non-interactive/replay views", () => {
    expect(shouldMeasureBestMoveArrows(true, false, 3)).toBe(true);
  });
});
