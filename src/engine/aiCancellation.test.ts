import { describe, expect, it } from "vitest";
import { isCurrentAiCancellation } from "./aiCancellation";

describe("AI cancellation response freshness", () => {
  it("accepts only the latest cancellation response", () => {
    expect(isCurrentAiCancellation(4, 4)).toBe(true);
    expect(isCurrentAiCancellation(3, 4)).toBe(false);
  });
});
