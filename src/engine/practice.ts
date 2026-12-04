export type PracticeDecisionKind = "checker" | "cube";
export type PracticeErrorClass = "Inaccuracy" | "Mistake" | "Blunder";

export interface PracticeCard {
  id: string;
  positionKey: string;
  sourceMatchId: string;
  gameNumber: number;
  turnIndex: number;
  player: "White" | "Black";
  kind: PracticeDecisionKind;
  bestAction: string;
  playedAction: string;
  equityLoss: number;
  errorClass: PracticeErrorClass;
  dueAt: number;
  box: number;
  attempts: number;
  correctAnswers: number;
  lastAnsweredAt: number | null;
  mastered: boolean;
}

export interface PracticeAnswer {
  card: PracticeCard;
  correct: boolean;
  masteredNow: boolean;
  nextDueAt: number;
}

export const PRACTICE_INTERVAL_DAYS = [1, 3, 7, 21, 60] as const;
export const PRACTICE_DEFAULT_THRESHOLD = 0.02;

export function makePracticeCardId(
  matchId: string,
  gameNumber: number,
  turnIndex: number,
  kind: PracticeDecisionKind,
): string {
  return [matchId, gameNumber, turnIndex, kind].join(":");
}

export function createPracticeCard(input: Omit<
  PracticeCard,
  "id" | "dueAt" | "box" | "attempts" | "correctAnswers" | "lastAnsweredAt" | "mastered"
> & { now?: number }): PracticeCard {
  const { now = Date.now(), ...fields } = input;
  return {
    ...fields,
    id: makePracticeCardId(fields.sourceMatchId, fields.gameNumber, fields.turnIndex, fields.kind),
    dueAt: now,
    box: 0,
    attempts: 0,
    correctAnswers: 0,
    lastAnsweredAt: null,
    mastered: false,
  };
}

export function answerPracticeCard(
  card: PracticeCard,
  selectedAction: string,
  now = Date.now(),
  threshold = PRACTICE_DEFAULT_THRESHOLD,
): PracticeAnswer {
  const correct = selectedAction === card.bestAction;
  const nextBox = correct ? Math.min(PRACTICE_INTERVAL_DAYS.length, card.box + 1) : 0;
  const masteredNow = correct && nextBox === PRACTICE_INTERVAL_DAYS.length;
  const intervalDays = correct ? PRACTICE_INTERVAL_DAYS[nextBox - 1] : PRACTICE_INTERVAL_DAYS[0];
  const nextDueAt = now + intervalDays * 24 * 60 * 60 * 1000;
  const updated: PracticeCard = {
    ...card,
    box: nextBox,
    attempts: card.attempts + 1,
    correctAnswers: card.correctAnswers + (correct ? 1 : 0),
    lastAnsweredAt: now,
    dueAt: nextDueAt,
    mastered: masteredNow,
  };
  return { card: updated, correct, masteredNow, nextDueAt };
}

export function mergePracticeCards(
  existing: PracticeCard[],
  incoming: PracticeCard[],
): PracticeCard[] {
  const byId = new Map(existing.map((card) => [card.id, card]));
  for (const card of incoming) {
    if (!byId.has(card.id)) byId.set(card.id, card);
  }
  return [...byId.values()].sort((a, b) => a.dueAt - b.dueAt);
}

export function getPracticeQueue(
  cards: PracticeCard[],
  now = Date.now(),
  limit = 10,
): PracticeCard[] {
  return cards
    .filter((card) => !card.mastered && card.dueAt <= now)
    .sort((a, b) => a.dueAt - b.dueAt || a.equityLoss - b.equityLoss)
    .slice(0, Math.max(0, limit));
}

export function countDuePracticeCards(cards: PracticeCard[], now = Date.now()): number {
  return cards.filter((card) => !card.mastered && card.dueAt <= now).length;
}
