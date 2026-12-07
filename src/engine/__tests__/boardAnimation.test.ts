import { describe, expect, it } from "vitest";
import {
  DEFAULT_CHECKER_ANIMATION_DURATION_MS,
  getSourceCheckerSlot,
  getBarCheckerCenter,
  getBearOffTrayCheckerCenter,
  clampCheckerAnimationDuration,
  parseCheckerAnimationDuration,
} from "../boardAnimation";

describe("checker animation source slot", () => {
  it("starts from the center-side checker, clamped to the five rendered slots", () => {
    expect(getSourceCheckerSlot(0)).toBe(0);
    expect(getSourceCheckerSlot(1)).toBe(0);
    expect(getSourceCheckerSlot(3)).toBe(2);
    expect(getSourceCheckerSlot(5)).toBe(4);
    expect(getSourceCheckerSlot(15)).toBe(4);
  });
});

describe("bar checker animation geometry", () => {
  it("uses the actual bar rectangle and the correct player lane", () => {
    const bar = { left: 420, top: 100, width: 60, height: 540 } as DOMRect;
    const frame = { left: 100, top: 40 } as DOMRect;
    expect(getBarCheckerCenter(bar, frame, "White")).toEqual({ x: 350, y: 448.8 });
    expect(getBarCheckerCenter(bar, frame, "Black")).toEqual({ x: 350, y: 211.20000000000002 });
  });
});

describe("bear-off tray animation geometry", () => {
  it("uses the actual tray rectangle and the correct player lane", () => {
    const tray = { left: 900, top: 100, width: 68, height: 540 } as DOMRect;
    const frame = { left: 100, top: 40 } as DOMRect;
    expect(getBearOffTrayCheckerCenter(tray, frame, "White")).toEqual({ x: 834, y: 481.2 });
    expect(getBearOffTrayCheckerCenter(tray, frame, "Black")).toEqual({ x: 834, y: 178.8 });
  });
});

describe("checker animation duration", () => {
  it("uses the responsive baseline when no saved preference exists", () => {
    expect(DEFAULT_CHECKER_ANIMATION_DURATION_MS).toBe(145);
    expect(parseCheckerAnimationDuration(null)).toBe(145);
  });

  it("restores only finite saved values within the supported range", () => {
    expect(parseCheckerAnimationDuration("420")).toBe(420);
    expect(parseCheckerAnimationDuration("not-a-number")).toBe(145);
    expect(parseCheckerAnimationDuration("40")).toBe(145);
    expect(parseCheckerAnimationDuration("900")).toBe(145);
  });

  it("clamps and snaps interactive values to the slider range", () => {
    expect(clampCheckerAnimationDuration(40)).toBe(80);
    expect(clampCheckerAnimationDuration(619)).toBe(600);
    expect(clampCheckerAnimationDuration(333)).toBe(335);
    expect(clampCheckerAnimationDuration(Number.NaN)).toBe(145);
  });
});
