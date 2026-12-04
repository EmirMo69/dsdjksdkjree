import { describe, expect, it } from "vitest";
import {
  appendStudyNode,
  createStudy,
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
    const deleted = deleteStudyBranch(sibling, firstNode.id, 600);
    expect(deleted.nodes[firstNode.id]).toBeUndefined();
    expect(deleted.nodes[getStudyChildren(sibling, root)[0].id]).toBeDefined();
    expect(getStudyChildren(deleted, root)).toHaveLength(1);
  });

  it("round-trips JSON and rejects orphaned nodes", () => {
    const study = createStudy("Study", "root", 100);
    expect(parseStudy(serializeStudy(study))).toEqual(study);
    const invalid = { ...study, nodes: { ...study.nodes, orphan: { ...study.nodes[study.positions[0].rootNodeId], id: "orphan", parentId: "missing" } } };
    expect(() => parseStudy(JSON.stringify(invalid))).toThrow(/orphaned/i);
  });
});
