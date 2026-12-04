import { describe, expect, it } from "vitest";
import {
  answerPracticeCard,
  countDuePracticeCards,
  createPracticeCard,
  getPracticeQueue,
  getPracticeSessionCards,
  mergePracticeCards,
  loadPracticeCards,
  savePracticeCards,
} from "../practice";

const day = 24 * 60 * 60 * 1000;

function card(now = 1_000_000) {
  return createPracticeCard({
    positionKey: "position-a",
    sourceMatchId: "match-a",
    gameNumber: 1,
    turnIndex: 4,
    player: "White",
    kind: "checker",
    bestAction: "24/18 13/11",
    playedAction: "24/23 13/7",
    equityLoss: 0.12,
    errorClass: "Blunder",
    board: { points: Array(24).fill(0), bar: [0, 0], off: [0, 0] },
    dice: { d1: 6, d2: 1 },
    cubeContext: null,
    now,
  });
}

describe("practice cards", () => {
  it("uses a stable identity so one historical decision cannot create duplicate cards", () => {
    const first = card();
    const duplicate = card(2_000_000);
    expect(first.id).toBe(duplicate.id);
    expect(mergePracticeCards([first], [duplicate])).toHaveLength(1);
  });

  it("moves a correct answer through spaced intervals and masters after the fifth box", () => {
    let current = card();
    const now = 5_000_000;
    const intervals = [1, 3, 7, 21, 60];
    intervals.forEach((days, index) => {
      const result = answerPracticeCard(current, current.bestAction, now + index * day);
      expect(result.correct).toBe(true);
      expect(result.nextDueAt).toBe(now + index * day + days * day);
      current = result.card;
    });
    expect(current.mastered).toBe(true);
    expect(current.box).toBe(5);
  });

  it("resets a wrong answer to the first box and schedules it for tomorrow", () => {
    const result = answerPracticeCard({ ...card(), box: 3 }, "wrong", 9_000_000);
    expect(result.correct).toBe(false);
    expect(result.card.box).toBe(0);
    expect(result.card.mastered).toBe(false);
    expect(result.nextDueAt).toBe(9_000_000 + day);
  });

  it("queues only due, unmastered cards and respects the session size", () => {
    const due = card(1_000);
    const later = { ...card(1_000), id: "later", dueAt: 50_000_000 };
    const mastered = { ...card(1_000), id: "mastered", mastered: true };
    expect(getPracticeQueue([due, later, mastered], 2_000, 10).map((item) => item.id)).toEqual([due.id]);
    expect(countDuePracticeCards([due, later, mastered], 2_000)).toBe(1);
  });
});

describe("practice persistence", () => {
  it("round-trips cards locally and ignores corrupt storage", () => {
    let raw: string | null = null;
    const storage = {
      getItem: () => raw,
      setItem: (_key: string, value: string) => { raw = value; },
    };
    const source = card();
    savePracticeCards(storage, [source]);
    expect(loadPracticeCards(storage)).toEqual([source]);
    raw = "{broken";
    expect(loadPracticeCards(storage)).toEqual([]);
  });
});

describe("practice session selection", () => {
  const cards = Array.from({ length: 60 }, (_, index) => ({
    ...card(1_000),
    id: `card-${index}`,
    kind: index % 3 === 0 ? "cube" as const : "checker" as const,
  }));

  it("filters by decision type before applying the selected session size", () => {
    const checkerCards = getPracticeSessionCards(cards, "checker", 5);
    expect(checkerCards).toHaveLength(5);
    expect(checkerCards.every((item) => item.kind === "checker")).toBe(true);
    expect(checkerCards.map((item) => item.id)).toEqual([
      "card-1", "card-2", "card-4", "card-5", "card-7",
    ]);
  });

  it.each([5, 10, 25, 50] as const)("supports a %i-card session without exceeding the cap", (size) => {
    const selected = getPracticeSessionCards(cards, "all", size);
    expect(selected).toHaveLength(size);
    expect(selected[0].id).toBe("card-0");
    expect(selected[selected.length - 1]?.id).toBe(`card-${size - 1}`);
  });

  it("returns fewer cards when the selected category has fewer due cards", () => {
    const selected = getPracticeSessionCards(cards.slice(0, 4), "cube", 50);
    expect(selected).toHaveLength(2);
    expect(selected.every((item) => item.kind === "cube")).toBe(true);
  });
});
