import type { Board, CheckerStep, CubeDecisionContext, DiceRoll, MatchState } from "../types/game";

export type PracticeDecisionKind = "checker" | "cube";
export type PracticeErrorClass = "Inaccuracy" | "Mistake" | "Blunder";

export function getPracticeErrorLabel(errorClass: PracticeErrorClass): string {
  switch (errorClass) {
    case "Inaccuracy": return "کم‌دقت";
    case "Mistake": return "اشتباه";
    case "Blunder": return "اشتباه فاحش";
  }
}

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
  board: Board;
  bestSteps?: CheckerStep[];
  explanationFa?: string;
  dice: DiceRoll | null;
  cubeContext: CubeDecisionContext | null;
  /** Isolated pre-move state for interactive checker practice; absent on legacy/cube cards. */
  positionState?: MatchState;
  dueAt: number;
  box: number;
  attempts: number;
  correctAnswers: number;
  alternatives?: PracticeAlternative[];
  lastAnsweredAt: number | null;
  mastered: boolean;
}

export interface PracticeAlternative {
  action: string;
  equityLoss: number;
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
  positionKey: string,
  kind: PracticeDecisionKind,
  bestAction: string,
): string {
  const hash = (value: string) => {
    let result = 2166136261;
    for (let index = 0; index < value.length; index++) {
      result ^= value.charCodeAt(index);
      result = Math.imul(result, 16777619);
    }
    return (result >>> 0).toString(36);
  };
  return [kind, hash(positionKey), hash(bestAction)].join(":");
}

export function createPracticeCard(input: Omit<
  PracticeCard,
  "id" | "dueAt" | "box" | "attempts" | "correctAnswers" | "lastAnsweredAt" | "mastered"
> & { now?: number }): PracticeCard {
  const { now = Date.now(), ...fields } = input;
  return {
    ...fields,
    id: makePracticeCardId(fields.positionKey, fields.kind, fields.bestAction),
    dueAt: now,
    box: 0,
    attempts: 0,
    correctAnswers: 0,
    lastAnsweredAt: null,
    mastered: false,
  };
}


/** Build a non-revealing, shuffled set of up to five distinct answers.
 * Candidate alternatives are expected in ascending equity-loss order when available.
 * The best and the actual match play are always retained.
 */
export function getPracticeChoices(
  card: PracticeCard,
  random: () => number = Math.random,
): PracticeAlternative[] {
  const byAction = new Map<string, PracticeAlternative>();
  for (const option of card.alternatives ?? []) {
    if (option.action && Number.isFinite(option.equityLoss)) byAction.set(option.action, option);
  }
  byAction.set(card.bestAction, { action: card.bestAction, equityLoss: 0 });
  byAction.set(card.playedAction, { action: card.playedAction, equityLoss: card.equityLoss });

  const candidates = [...byAction.values()].sort((a, b) => a.equityLoss - b.equityLoss);
  if (candidates.length <= 5) {
    // Keep every available candidate when the engine returned five or fewer.
  } else {
    const required = new Set([card.bestAction, card.playedAction]);
    const remaining = candidates.filter((item) => !required.has(item.action));
    const slots = 5 - required.size;
    for (let index = 0; index < slots; index++) {
      const selectedIndex = Math.round(index * (remaining.length - 1) / Math.max(1, slots - 1));
      required.add(remaining[selectedIndex].action);
    }
    const selected = candidates.filter((item) => required.has(item.action));
    candidates.splice(0, candidates.length, ...selected);
  }

  for (let index = candidates.length - 1; index > 0; index--) {
    const sample = Math.min(0.999999999, Math.max(0, random()));
    const swapIndex = Math.floor(sample * (index + 1));
    [candidates[index], candidates[swapIndex]] = [candidates[swapIndex], candidates[index]];
  }
  return candidates;
}

export function answerPracticeCard(
  card: PracticeCard,
  selectedAction: string,
  now = Date.now(),
  threshold = PRACTICE_DEFAULT_THRESHOLD,
): PracticeAnswer {
  const selected = card.alternatives?.find((option) => option.action === selectedAction);
  const correct = selectedAction === card.bestAction ||
    (selected !== undefined && Number.isFinite(selected.equityLoss) && selected.equityLoss <= threshold);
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

export const PRACTICE_STORAGE_KEY = "bg_practice_cards_v1";

export interface PracticeStorage {
  getItem(key: string): string | null;
  setItem(key: string, value: string): void;
}

export function loadPracticeCards(storage: PracticeStorage, key = PRACTICE_STORAGE_KEY): PracticeCard[] {
  try {
    const raw = storage.getItem(key);
    if (!raw) return [];
    const parsed: unknown = JSON.parse(raw);
    if (!Array.isArray(parsed)) return [];
    return parsed.filter((card): card is PracticeCard =>
      Boolean(card) &&
      typeof card.id === "string" &&
      typeof card.bestAction === "string" &&
      typeof card.playedAction === "string" &&
      typeof card.dueAt === "number" &&
      typeof card.box === "number" &&
      typeof card.mastered === "boolean"
    );
  } catch {
    return [];
  }
}

export function savePracticeCards(
  storage: PracticeStorage,
  cards: PracticeCard[],
  key = PRACTICE_STORAGE_KEY,
): void {
  storage.setItem(key, JSON.stringify(cards));
}
