import { describe, expect, it } from "vitest";
import {
  appendTranscribeTurn,
  createTranscribeDocument,
  loadTranscribeDocuments,
  parseTranscribeDocument,
  removeLastTranscribeTurn,
  saveTranscribeDocuments,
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

  it("supports undo and validates imported documents", () => {
    const doc = appendTranscribeTurn(createTranscribeDocument("Match"), input, 30);
    expect(removeLastTranscribeTurn(doc).turns).toHaveLength(0);
    expect(parseTranscribeDocument(JSON.stringify(doc))).toEqual(doc);
    expect(() => parseTranscribeDocument("{broken")).toThrow();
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
