export interface TranscribeTurn {
  id: string;
  player: "White" | "Black";
  dice: [number, number];
  positionBefore: string;
  move: string;
  positionAfter: string;
  note: string;
  createdAt: number;
}

export interface TranscribeDocument {
  version: 1;
  id: string;
  name: string;
  createdAt: number;
  updatedAt: number;
  turns: TranscribeTurn[];
}

export interface TranscribeStorage {
  getItem(key: string): string | null;
  setItem(key: string, value: string): void;
}

export const TRANSCRIBE_STORAGE_KEY = "bg_transcribe_v1";

export function createTranscribeDocument(name: string, now = Date.now()): TranscribeDocument {
  return {
    version: 1,
    id: `transcribe-${now.toString(36)}`,
    name: name.trim() || "ثبت بازی جدید",
    createdAt: now,
    updatedAt: now,
    turns: [],
  };
}

export function appendTranscribeTurn(
  document: TranscribeDocument,
  input: Omit<TranscribeTurn, "id" | "createdAt">,
  now = Date.now(),
): TranscribeDocument {
  if (input.dice.length !== 2 || !input.dice.every((die) => Number.isInteger(die) && die >= 1 && die <= 6)) {
    throw new Error("هر دو تاس باید عددی بین ۱ تا ۶ باشند.");
  }
  if (!input.positionBefore.trim()) throw new Error("شناسهٔ موقعیت قبل از حرکت (OGID) الزامی است.");
  if (!input.move.trim()) throw new Error("شرح حرکت یا Notation را وارد کنید.");
  const id = `${document.id}:turn:${now.toString(36)}:${document.turns.length + 1}`;
  const turn: TranscribeTurn = {
    ...input,
    dice: [input.dice[0], input.dice[1]],
    positionBefore: input.positionBefore.trim(),
    move: input.move.trim(),
    positionAfter: input.positionAfter.trim(),
    note: input.note.trim(),
    id,
    createdAt: now,
  };
  return { ...document, updatedAt: now, turns: [...document.turns, turn] };
}

export function removeLastTranscribeTurn(document: TranscribeDocument, now = Date.now()): TranscribeDocument {
  if (!document.turns.length) return document;
  return { ...document, updatedAt: now, turns: document.turns.slice(0, -1) };
}

export function parseTranscribeDocument(raw: string): TranscribeDocument {
  const value: unknown = JSON.parse(raw);
  if (!value || typeof value !== "object" || Array.isArray(value)) throw new Error("فایل Transcribe معتبر نیست.");
  const doc = value as Partial<TranscribeDocument>;
  if (
    doc.version !== 1 || typeof doc.id !== "string" || !doc.id.trim() ||
    typeof doc.name !== "string" || !doc.name.trim() || !Number.isFinite(doc.createdAt) ||
    !Number.isFinite(doc.updatedAt) || !Array.isArray(doc.turns)
  ) throw new Error("ساختار فایل Transcribe پشتیبانی نمی‌شود.");
  const ids = new Set<string>();
  for (const turn of doc.turns) {
    if (
      !turn || typeof turn !== "object" || typeof turn.id !== "string" || !turn.id.trim() ||
      ids.has(turn.id) || !["White", "Black"].includes(turn.player) ||
      !Array.isArray(turn.dice) || turn.dice.length !== 2 ||
      !turn.dice.every((die) => Number.isInteger(die) && die >= 1 && die <= 6) ||
      typeof turn.positionBefore !== "string" || !turn.positionBefore.trim() ||
      typeof turn.move !== "string" || !turn.move.trim() ||
      typeof turn.positionAfter !== "string" || typeof turn.note !== "string" ||
      !Number.isFinite(turn.createdAt)
    ) throw new Error("یکی از نوبت‌های ثبت‌شده ناقص یا نامعتبر است.");
    ids.add(turn.id);
  }
  return doc as TranscribeDocument;
}

export function loadTranscribeDocuments(storage: TranscribeStorage, key = TRANSCRIBE_STORAGE_KEY): TranscribeDocument[] {
  try {
    const raw = storage.getItem(key);
    if (!raw) return [];
    const parsed: unknown = JSON.parse(raw);
    if (!Array.isArray(parsed)) return [];
    // A single damaged imported/local record must not hide every other
    // valid transcription stored beside it. Keep valid documents and skip
    // only the record that fails schema validation.
    const seenIds = new Set<string>();
    return parsed.flatMap((item) => {
      try {
        const document = parseTranscribeDocument(JSON.stringify(item));
        // Duplicate document IDs make active-document selection and updates
        // ambiguous. Keep the first valid copy and ignore later duplicates.
        if (seenIds.has(document.id)) return [];
        seenIds.add(document.id);
        return [document];
      } catch {
        return [];
      }
    });
  } catch {
    return [];
  }
}

/** Safely obtains browser storage as well as reading it; the localStorage
 * property getter itself can throw in restricted browser contexts. */
export function loadInitialTranscribeDocuments(
  getStorage: () => TranscribeStorage,
  key = TRANSCRIBE_STORAGE_KEY,
): TranscribeDocument[] {
  try {
    return loadTranscribeDocuments(getStorage(), key);
  } catch {
    return [];
  }
}

export function saveTranscribeDocuments(
  storage: TranscribeStorage,
  documents: TranscribeDocument[],
  key = TRANSCRIBE_STORAGE_KEY,
): void {
  storage.setItem(key, JSON.stringify(documents));
}

/** Returns false when browser storage is unavailable or its quota is exhausted. */
export function trySaveTranscribeDocuments(
  storage: TranscribeStorage,
  documents: TranscribeDocument[],
  key = TRANSCRIBE_STORAGE_KEY,
): boolean {
  try {
    saveTranscribeDocuments(storage, documents, key);
    return true;
  } catch {
    return false;
  }
}

export function updateTranscribeTurn(
  document: TranscribeDocument,
  turnId: string,
  input: Omit<TranscribeTurn, "id" | "createdAt">,
  now = Date.now(),
): TranscribeDocument {
  const existing = document.turns.find((turn) => turn.id === turnId);
  if (!existing) throw new Error("نوبت موردنظر برای ویرایش پیدا نشد.");
  // Reuse the same input validation as a newly appended turn.
  const validated = appendTranscribeTurn({ ...document, turns: [] }, input, now).turns[0];
  return {
    ...document,
    updatedAt: now,
    turns: document.turns.map((turn) => turn.id === turnId
      ? { ...validated, id: turn.id, createdAt: turn.createdAt }
      : turn),
  };
}

export function normalizeTranscribeMoveNotation(notation: string): string {
  return notation
    .trim()
    .toLocaleLowerCase()
    .split(/\s+/)
    .filter(Boolean)
    .sort()
    .join(" ");
}
