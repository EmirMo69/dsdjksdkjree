import { describe, expect, it } from "vitest";
import {
  answerPracticeCard,
  countDuePracticeCards,
  createPracticeCard,
  getPracticeQueue,
  getPracticeErrorLabel,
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

describe("Persian practice feedback", () => {
  it("translates engine error classes into clear beginner-facing labels", () => {
    expect(getPracticeErrorLabel("Inaccuracy")).toBe("کم‌دقت");
    expect(getPracticeErrorLabel("Mistake")).toBe("اشتباه");
    expect(getPracticeErrorLabel("Blunder")).toBe("اشتباه فاحش");
  });
});
