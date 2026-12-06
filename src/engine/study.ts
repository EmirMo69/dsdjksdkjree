export type StudyNodeKind = "root" | "move" | "roll" | "note";

export interface StudyNode {
  id: string;
  parentId: string | null;
  kind: StudyNodeKind;
  positionId: string;
  ogid: string;
  notation: string;
  dice: [number, number] | null;
  note: string;
  createdAt: number;
}

export interface StudyPosition {
  id: string;
  name: string;
  rootNodeId: string;
}

export interface StudyDocument {
  version: 1;
  id: string;
  name: string;
  createdAt: number;
  updatedAt: number;
  positions: StudyPosition[];
  nodes: Record<string, StudyNode>;
}

export function createStudy(name: string, rootOgid: string, now = Date.now()): StudyDocument {
  const id = createStudyId(now, rootOgid);
  const positionId = `${id}:position:1`;
  const rootNodeId = `${id}:node:1`;
  const root: StudyNode = {
    id: rootNodeId,
    parentId: null,
    kind: "root",
    positionId,
    ogid: rootOgid,
    notation: "Starting position",
    dice: null,
    note: "",
    createdAt: now,
  };
  return {
    version: 1,
    id,
    name: name.trim() || "مطالعهٔ جدید",
    createdAt: now,
    updatedAt: now,
    positions: [{ id: positionId, name: "Position 1", rootNodeId }],
    nodes: { [rootNodeId]: root },
  };
}

function createStudyId(now: number, seed: string): string {
  let hash = 2166136261;
  for (let i = 0; i < seed.length; i++) {
    hash ^= seed.charCodeAt(i);
    hash = Math.imul(hash, 16777619);
  }
  return `study-${now.toString(36)}-${(hash >>> 0).toString(36)}`;
}

export function addStudyPosition(
  study: StudyDocument,
  name: string,
  ogid: string,
  now = Date.now(),
): StudyDocument {
  if (!ogid.trim()) throw new Error("A starting position needs a valid OGID.");
  const number = study.positions.length + 1;
  const positionId = `${study.id}:position:${number}:${now.toString(36)}`;
  const rootNodeId = `${study.id}:root:${number}:${now.toString(36)}`;
  const root: StudyNode = {
    id: rootNodeId,
    parentId: null,
    kind: "root",
    positionId,
    ogid,
    notation: "Starting position",
    dice: null,
    note: "",
    createdAt: now,
  };
  return {
    ...study,
    updatedAt: now,
    positions: [...study.positions, { id: positionId, name: name.trim() || `Position ${number}`, rootNodeId }],
    nodes: { ...study.nodes, [rootNodeId]: root },
  };
}

export function renameStudyPosition(
  study: StudyDocument,
  positionId: string,
  name: string,
  now = Date.now(),
): StudyDocument {
  if (!study.positions.some((position) => position.id === positionId)) {
    throw new Error("Study position does not exist.");
  }
  return {
    ...study,
    updatedAt: now,
    positions: study.positions.map((position) =>
      position.id === positionId ? { ...position, name: name.trim() || position.name } : position
    ),
  };
}

export function deleteStudyPosition(
  study: StudyDocument,
  positionId: string,
  now = Date.now(),
): StudyDocument {
  if (study.positions.length <= 1) throw new Error("A study must keep at least one starting position.");
  if (!study.positions.some((position) => position.id === positionId)) return study;
  const nodes = Object.fromEntries(
    Object.entries(study.nodes).filter(([, node]) => node.positionId !== positionId)
  );
  return {
    ...study,
    updatedAt: now,
    positions: study.positions.filter((position) => position.id !== positionId),
    nodes,
  };
}

export interface StudyStorage {
  getItem(key: string): string | null;
  setItem(key: string, value: string): void;
}

export const STUDY_STORAGE_KEY = "bg_studies_v1";

export function loadStudies(storage: StudyStorage, key = STUDY_STORAGE_KEY): StudyDocument[] {
  try {
    const raw = storage.getItem(key);
    if (!raw) return [];
    const parsed: unknown = JSON.parse(raw);
    if (!Array.isArray(parsed)) return [];
    return parsed.map((item) => parseStudy(JSON.stringify(item)));
  } catch {
    return [];
  }
}

export function saveStudies(
  storage: StudyStorage,
  studies: StudyDocument[],
  key = STUDY_STORAGE_KEY,
): void {
  storage.setItem(key, JSON.stringify(studies));
}

export function appendStudyNode(
  study: StudyDocument,
  parentId: string,
  input: Omit<StudyNode, "id" | "parentId" | "createdAt" | "kind"> & {
    kind: Exclude<StudyNodeKind, "root">;
  },
  now = Date.now(),
): StudyDocument {
  const parent = study.nodes[parentId];
  if (!parent) throw new Error("Parent study node does not exist.");
  if ((input.kind as StudyNodeKind) === "root") throw new Error("A root node must be created as a starting position.");
  if (input.positionId !== parent.positionId) {
    throw new Error("A study variation must belong to its parent starting position.");
  }
  if (typeof input.ogid !== "string" || !input.ogid.trim()) {
    throw new Error("A study variation needs a valid OGID.");
  }
  if (
    !(input.dice === null || (
      Array.isArray(input.dice) && input.dice.length === 2 &&
      input.dice.every((die) => Number.isInteger(die) && die >= 1 && die <= 6)
    ))
  ) {
    throw new Error("Study node dice must be null or two integers from 1 to 6.");
  }

  // Deleting an earlier branch can make the node count repeat. Probe for an
  // unused ID so a same-millisecond edit can never overwrite a surviving node.
  let sequence = Object.keys(study.nodes).length + 1;
  let id = `${study.id}:node:${now.toString(36)}:${sequence}`;
  while (study.nodes[id]) {
    sequence += 1;
    id = `${study.id}:node:${now.toString(36)}:${sequence}`;
  }
  const node: StudyNode = { ...input, id, parentId, createdAt: now };
  return {
    ...study,
    updatedAt: now,
    nodes: { ...study.nodes, [id]: node },
  };
}

export function updateStudyNodeNote(
  study: StudyDocument,
  nodeId: string,
  note: string,
  now = Date.now(),
): StudyDocument {
  const node = study.nodes[nodeId];
  if (!node) throw new Error("Study node does not exist.");
  return {
    ...study,
    updatedAt: now,
    nodes: { ...study.nodes, [nodeId]: { ...node, note, createdAt: node.createdAt } },
  };
}

export function deleteStudyBranch(
  study: StudyDocument,
  nodeId: string,
  now = Date.now(),
): StudyDocument {
  const target = study.nodes[nodeId];
  if (!target) return study;
  if (target.parentId === null) throw new Error("A starting position cannot be deleted as a branch.");
  const remove = new Set<string>([nodeId]);
  let changed = true;
  while (changed) {
    changed = false;
    for (const node of Object.values(study.nodes)) {
      if (node.parentId && remove.has(node.parentId) && !remove.has(node.id)) {
        remove.add(node.id);
        changed = true;
      }
    }
  }
  const nodes = Object.fromEntries(Object.entries(study.nodes).filter(([id]) => !remove.has(id)));
  return { ...study, updatedAt: now, nodes };
}

export function getStudyChildren(study: StudyDocument, parentId: string): StudyNode[] {
  return Object.values(study.nodes)
    .filter((node) => node.parentId === parentId)
    .sort((a, b) => a.createdAt - b.createdAt || a.id.localeCompare(b.id));
}

export function getStudyPath(study: StudyDocument, nodeId: string): StudyNode[] {
  const path: StudyNode[] = [];
  const seen = new Set<string>();
  let current: StudyNode | undefined = study.nodes[nodeId];
  while (current) {
    if (seen.has(current.id)) throw new Error("Study tree contains a cycle.");
    seen.add(current.id);
    path.unshift(current);
    current = current.parentId ? study.nodes[current.parentId] : undefined;
  }
  return path;
}

export function serializeStudy(study: StudyDocument): string {
  return JSON.stringify(study);
}

export function parseStudy(raw: string): StudyDocument {
  const value: unknown = JSON.parse(raw);
  if (!value || typeof value !== "object" || Array.isArray(value)) {
    throw new Error("Invalid study document.");
  }

  const study = value as Partial<StudyDocument>;
  if (
    study.version !== 1 ||
    typeof study.id !== "string" || !study.id.trim() ||
    typeof study.name !== "string" ||
    !Number.isFinite(study.createdAt) ||
    !Number.isFinite(study.updatedAt) ||
    !Array.isArray(study.positions) ||
    study.positions.length === 0 ||
    !study.nodes || typeof study.nodes !== "object" || Array.isArray(study.nodes)
  ) {
    throw new Error("Unsupported or malformed study document.");
  }

  const positionIds = new Set<string>();
  const rootIds = new Set<string>();
  for (const position of study.positions) {
    if (
      !position || typeof position.id !== "string" || !position.id.trim() ||
      typeof position.name !== "string" ||
      typeof position.rootNodeId !== "string" || !position.rootNodeId.trim() ||
      positionIds.has(position.id)
    ) {
      throw new Error("Study document contains a malformed or duplicate starting position.");
    }
    positionIds.add(position.id);
    rootIds.add(position.rootNodeId);
  }

  const nodes = study.nodes as Record<string, StudyNode>;
  for (const [id, node] of Object.entries(nodes)) {
    if (
      !node || typeof node !== "object" || Array.isArray(node) ||
      node.id !== id ||
      !["root", "move", "roll", "note"].includes(node.kind) ||
      typeof node.positionId !== "string" || !positionIds.has(node.positionId) ||
      typeof node.ogid !== "string" || !node.ogid.trim() ||
      typeof node.notation !== "string" ||
      typeof node.note !== "string" ||
      !Number.isFinite(node.createdAt) ||
      !(node.dice === null || (
        Array.isArray(node.dice) && node.dice.length === 2 &&
        node.dice.every((die) => Number.isInteger(die) && die >= 1 && die <= 6)
      ))
    ) {
      throw new Error("Study document contains a malformed node.");
    }

    if (node.parentId === null) {
      if (node.kind !== "root" || !rootIds.has(id)) {
        throw new Error("Study document contains an unexpected root node.");
      }
    } else {
      const parent = nodes[node.parentId];
      if (!parent || parent.positionId !== node.positionId || node.kind === "root") {
        throw new Error("Study document contains an orphaned or cross-position node.");
      }
    }
  }

  for (const position of study.positions) {
    const root = nodes[position.rootNodeId];
    if (!root || root.parentId !== null || root.kind !== "root" || root.positionId !== position.id) {
      throw new Error("Study document contains a missing or invalid starting position root.");
    }
  }

  // Build child adjacency once so importing a large study stays linear.
  // Every node must be reachable from exactly one declared root.
  const childrenByParent = new Map<string, string[]>();
  for (const node of Object.values(nodes)) {
    if (node.parentId !== null) {
      const siblings = childrenByParent.get(node.parentId) ?? [];
      siblings.push(node.id);
      childrenByParent.set(node.parentId, siblings);
    }
  }
  const visited = new Set<string>();
  for (const rootId of rootIds) {
    const stack = [rootId];
    while (stack.length > 0) {
      const nodeId = stack.pop()!;
      if (visited.has(nodeId)) {
        throw new Error("Study document contains a cycle or duplicate child reference.");
      }
      visited.add(nodeId);
      for (const childId of childrenByParent.get(nodeId) ?? []) stack.push(childId);
    }
  }
  if (visited.size !== Object.keys(nodes).length) {
    throw new Error("Study document contains unreachable nodes or a cycle.");
  }

  return study as StudyDocument;
}
