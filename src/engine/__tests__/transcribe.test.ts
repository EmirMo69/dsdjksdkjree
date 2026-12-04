import { describe, expect, it } from "vitest";
import {
  appendTranscribeTurn,
  createTranscribeDocument,
  loadTranscribeDocuments,
  loadInitialTranscribeDocuments,
  parseTranscribeDocument,
  removeLastTranscribeTurn,
  updateTranscribeTurn,
  saveTranscribeDocuments,
  trySaveTranscribeDocuments,
  normalizeTranscribeMoveNotation,
} from "../transcribe";

const input = {
  player: "White" as const,
  dice: [6, 1] as [number, number],
  positionBefore: "XGID=sample-position",
  move: "24/18 13/12",
  positionAfter: "",
  note: "recorded from a live match",
};

describe("transcribe records", () => {
  it("normalizes move order when comparing recorded notation with engine candidates", () => {
    expect(normalizeTranscribeMoveNotation("24/18 13/12"))
      .toBe(normalizeTranscribeMoveNotation("13/12   24/18"));
    expect(normalizeTranscribeMoveNotation("bar/24 8/5*"))
      .not.toBe(normalizeTranscribeMoveNotation("bar/24 8/5"));
  });

  it("records real dice and a move without changing a live game state", () => {
    const doc = appendTranscribeTurn(createTranscribeDocument("Match 1", 10), input, 20);
    expect(doc.turns).toHaveLength(1);
    expect(doc.turns[0]).toMatchObject({ player: "White", dice: [6, 1], move: "24/18 13/12" });
  });

  it("rejects invalid dice, missing positions, and empty move notation", () => {
    const doc = createTranscribeDocument("Match");
    expect(() => appendTranscribeTurn(doc, { ...input, dice: [7, 1] })).toThrow();
    expect(() => appendTranscribeTurn(doc, { ...input, positionBefore: " " })).toThrow();
    expect(() => appendTranscribeTurn(doc, { ...input, move: " " })).toThrow();
  });

  it("updates a recorded turn without duplicating it or changing its identity", () => {
    const doc = appendTranscribeTurn(createTranscribeDocument("Match"), input, 30);
    const turnId = doc.turns[0].id;
    const updated = updateTranscribeTurn(doc, turnId, { ...input, move: "24/23 13/7" }, 40);
    expect(updated.turns).toHaveLength(1);
    expect(updated.turns[0].id).toBe(turnId);
    expect(updated.turns[0].move).toBe("24/23 13/7");
    expect(updated.turns[0].createdAt).toBe(30);
  });

  it("supports undo and validates imported documents", () => {
    const doc = appendTranscribeTurn(createTranscribeDocument("Match"), input, 30);
    expect(removeLastTranscribeTurn(doc).turns).toHaveLength(0);
    expect(parseTranscribeDocument(JSON.stringify(doc))).toEqual(doc);
    expect(() => parseTranscribeDocument("{broken")).toThrow();
  });

  it("keeps only the first valid document when storage contains duplicate IDs", () => {
    const first = createTranscribeDocument("First copy", 90);
    const duplicate = { ...first, name: "Duplicate copy", updatedAt: 100 };
    const storage = { getItem: () => JSON.stringify([first, duplicate]), setItem: () => undefined };
    expect(loadTranscribeDocuments(storage)).toEqual([first]);
  });

  it("rejects imported documents with an empty name", () => {
    const doc = { ...createTranscribeDocument("Named match", 100), name: "  " };
    expect(() => parseTranscribeDocument(JSON.stringify(doc))).toThrow();
  });

  it("keeps valid documents when one stored Transcribe record is corrupt", () => {
    const valid = createTranscribeDocument("Valid match", 50);
    const raw = JSON.stringify([
      valid,
      { version: 1, id: "broken", name: "Broken", createdAt: 1, updatedAt: 1, turns: [{ id: "bad" }] },
    ]);
    const storage = { getItem: () => raw, setItem: () => undefined };
    expect(loadTranscribeDocuments(storage)).toEqual([valid]);
  });

  it("reports failed persistence without throwing when storage is unavailable", () => {
    const doc = createTranscribeDocument("Quota match", 60);
    const storage = {
      getItem: () => null,
      setItem: () => { throw new Error("QuotaExceededError"); },
    };
    expect(trySaveTranscribeDocuments(storage, [doc])).toBe(false);
  });

  it("reports successful persistence and writes the serialized documents", () => {
    let written: string | null = null;
    const storage = { getItem: () => null, setItem: (_key: string, value: string) => { written = value; } };
    const doc = createTranscribeDocument("Saved match", 70);
    expect(trySaveTranscribeDocuments(storage, [doc])).toBe(true);
    expect(written).toBe(JSON.stringify([doc]));
  });

  it("starts with an empty Transcribe list when accessing localStorage throws", () => {
    expect(loadInitialTranscribeDocuments(() => {
      throw new Error("SecurityError");
    })).toEqual([]);
  });

  it("loads saved Transcribe documents when storage is available", () => {
    const doc = createTranscribeDocument("Available storage", 80);
    const storage = { getItem: () => JSON.stringify([doc]), setItem: () => undefined };
    expect(loadInitialTranscribeDocuments(() => storage)).toEqual([doc]);
  });

  it("persists documents locally and ignores corrupt storage", () => {
    let raw: string | null = null;
    const storage = { getItem: () => raw, setItem: (_key: string, value: string) => { raw = value; } };
    const doc = createTranscribeDocument("Local match", 50);
    saveTranscribeDocuments(storage, [doc]);
    expect(loadTranscribeDocuments(storage)).toEqual([doc]);
    raw = "invalid";
    expect(loadTranscribeDocuments(storage)).toEqual([]);
  });
});
