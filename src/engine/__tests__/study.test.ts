import { describe, expect, it } from "vitest";
import {
  addStudyPosition,
  appendStudyNode,
  createStudy,
  deleteStudyPosition,
  loadStudies,
  saveStudies,
  deleteStudyBranch,
  getStudyChildren,
  getStudyPath,
  parseStudy,
  serializeStudy,
  updateStudyNodeNote,
} from "../study";

describe("offline study tree", () => {
  it("creates a named study with one root position", () => {
    const study = createStudy("Opening ideas", "OGID:root", 100);
    expect(study.name).toBe("Opening ideas");
    expect(study.positions).toHaveLength(1);
    expect(study.nodes[study.positions[0].rootNodeId].kind).toBe("root");
  });

  it("keeps sibling variations independent and returns the selected path", () => {
    const study = createStudy("Study", "root", 100);
    const root = study.positions[0].rootNodeId;
    const left = appendStudyNode(study, root, {
      kind: "move", positionId: study.positions[0].id, ogid: "left", notation: "24/18", dice: [6, 1], note: "",
    }, 200);
    const leftNode = getStudyChildren(left, root)[0];
    const branched = appendStudyNode(left, root, {
      kind: "move", positionId: study.positions[0].id, ogid: "right", notation: "13/7", dice: [6, 1], note: "",
    }, 300);
    expect(getStudyChildren(branched, root)).toHaveLength(2);
    expect(getStudyPath(branched, leftNode.id).map((node) => node.ogid)).toEqual(["root", "left"]);
  });

  it("rejects malformed child nodes before they can corrupt a saved study", () => {
    const study = createStudy("Study", "root", 100);
    const rootId = study.positions[0].rootNodeId;
    const second = addStudyPosition(study, "Second", "second-root", 150);

    expect(() => appendStudyNode(second, rootId, {
      kind: "move", positionId: second.positions[1].id, ogid: "wrong-position",
      notation: "24/18", dice: [6, 1], note: "",
    }, 200)).toThrow(/parent starting position/i);

    expect(() => appendStudyNode(study, rootId, {
      kind: "move", positionId: study.positions[0].id, ogid: "bad-dice",
      notation: "24/18", dice: [6, 7] as [number, number], note: "",
    }, 200)).toThrow(/dice/i);

    expect(() => appendStudyNode(study, rootId, {
      kind: "root", positionId: study.positions[0].id, ogid: "nested-root",
      notation: "invalid root", dice: null, note: "",
    } as never, 200)).toThrow(/root node/i);
  });

  it("never overwrites a surviving node when timestamps and node counts repeat", () => {
    const study = createStudy("Study", "root", 100);
    const rootId = study.positions[0].rootNodeId;
    const first = appendStudyNode(study, rootId, {
      kind: "move", positionId: study.positions[0].id, ogid: "first",
      notation: "24/18", dice: [6, 1], note: "",
    }, 200);
    const second = appendStudyNode(first, rootId, {
      kind: "move", positionId: study.positions[0].id, ogid: "second",
      notation: "13/7", dice: [6, 1], note: "",
    }, 200);
    const firstId = getStudyChildren(second, rootId).find((node) => node.ogid === "first")!.id;
    const secondId = getStudyChildren(second, rootId).find((node) => node.ogid === "second")!.id;
    const withoutFirst = deleteStudyBranch(second, firstId, 250);
    const third = appendStudyNode(withoutFirst, rootId, {
      kind: "move", positionId: study.positions[0].id, ogid: "third",
      notation: "8/5", dice: [3, 3], note: "",
    }, 200);

    expect(third.nodes[secondId].ogid).toBe("second");
    expect(getStudyChildren(third, rootId).map((node) => node.ogid)).toEqual(["second", "third"]);
  });

  it("updates notes and deletes a whole child branch without touching siblings", () => {
    const study = createStudy("Study", "root", 100);
    const root = study.positions[0].rootNodeId;
    const first = appendStudyNode(study, root, {
      kind: "move", positionId: study.positions[0].id, ogid: "first", notation: "24/18", dice: [6, 1], note: "",
    }, 200);
    const firstNode = getStudyChildren(first, root)[0];
    const second = appendStudyNode(first, firstNode.id, {
      kind: "roll", positionId: study.positions[0].id, ogid: "second", notation: "6-3", dice: [6, 3], note: "",
    }, 300);
    const noted = updateStudyNodeNote(second, firstNode.id, "Keep the anchor", 400);
    expect(noted.nodes[firstNode.id].note).toBe("Keep the anchor");
    const sibling = appendStudyNode(noted, root, {
      kind: "move", positionId: study.positions[0].id, ogid: "sibling", notation: "13/7", dice: [6, 1], note: "",
    }, 500);
    const siblingNode = getStudyChildren(sibling, root).find((node) => node.ogid === "sibling");
    expect(siblingNode).toBeDefined();
    const deleted = deleteStudyBranch(sibling, firstNode.id, 600);
    expect(deleted.nodes[firstNode.id]).toBeUndefined();
    expect(siblingNode && deleted.nodes[siblingNode.id]).toBeDefined();
    expect(getStudyChildren(deleted, root)).toHaveLength(1);
  });

  it("adds and removes named starting positions independently", () => {
    const study = createStudy("Study", "root", 100);
    const second = addStudyPosition(study, "Race", "race-ogid", 200);
    expect(second.positions).toHaveLength(2);
    expect(second.positions[1].name).toBe("Race");
    const reduced = deleteStudyPosition(second, second.positions[1].id, 300);
    expect(reduced.positions).toHaveLength(1);
    expect(Object.values(reduced.nodes).some((node) => node.ogid === "race-ogid")).toBe(false);
  });

  it("persists a collection of studies locally and tolerates corrupt storage", () => {
    let raw: string | null = null;
    const storage = {
      getItem: () => raw,
      setItem: (_key: string, value: string) => { raw = value; },
    };
    const source = createStudy("Offline", "root", 100);
    saveStudies(storage, [source]);
    expect(loadStudies(storage)).toEqual([source]);
    raw = "bad-json";
    expect(loadStudies(storage)).toEqual([]);
  });

  it("round-trips JSON and rejects orphaned nodes", () => {
    const study = createStudy("Study", "root", 100);
    expect(parseStudy(serializeStudy(study))).toEqual(study);
    const invalid = { ...study, nodes: { ...study.nodes, orphan: { ...study.nodes[study.positions[0].rootNodeId], id: "orphan", parentId: "missing" } } };
    expect(() => parseStudy(JSON.stringify(invalid))).toThrow(/orphaned/i);
  });

  it("rejects imported studies with missing or mismatched position roots", () => {
    const study = createStudy("Study", "root", 100);
    const missingRoot = structuredClone(study);
    missingRoot.positions[0].rootNodeId = "missing";
    expect(() => parseStudy(serializeStudy(missingRoot))).toThrow(/root/i);

    const second = addStudyPosition(study, "Second", "second-root", 200);
    const wrongRoot = structuredClone(second);
    wrongRoot.positions[1].rootNodeId = study.positions[0].rootNodeId;
    expect(() => parseStudy(serializeStudy(wrongRoot))).toThrow(/root/i);
  });

  it("rejects imported nodes attached to a different starting position", () => {
    const study = createStudy("Study", "root", 100);
    const childStudy = appendStudyNode(study, study.positions[0].rootNodeId, {
      kind: "move", positionId: study.positions[0].id, ogid: "child", notation: "24/18", dice: [6, 1], note: "",
    }, 200);
    const child = getStudyChildren(childStudy, study.positions[0].rootNodeId)[0];
    const second = addStudyPosition(childStudy, "Second", "second-root", 300);
    const invalid = structuredClone(second);
    invalid.nodes[child.id].positionId = second.positions[1].id;
    expect(() => parseStudy(serializeStudy(invalid))).toThrow(/cross-position/i);
  });

  it("rejects cyclic and unreachable imported branches", () => {
    const study = createStudy("Study", "root", 100);
    const rootId = study.positions[0].rootNodeId;
    const first = appendStudyNode(study, rootId, {
      kind: "move", positionId: study.positions[0].id, ogid: "first", notation: "24/18", dice: [6, 1], note: "",
    }, 200);
    const firstNode = getStudyChildren(first, rootId)[0];
    const second = appendStudyNode(first, firstNode.id, {
      kind: "move", positionId: study.positions[0].id, ogid: "second", notation: "13/7", dice: [6, 1], note: "",
    }, 300);
    const secondNode = getStudyChildren(second, firstNode.id)[0];
    const cyclic = structuredClone(second);
    cyclic.nodes[firstNode.id].parentId = secondNode.id;
    expect(() => parseStudy(serializeStudy(cyclic))).toThrow(/unreachable|cycle/i);
  });
});
