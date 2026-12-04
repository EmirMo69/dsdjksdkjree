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
  input: Omit<StudyNode, "id" | "parentId" | "createdAt">,
  now = Date.now(),
): StudyDocument {
  if (!study.nodes[parentId]) throw new Error("Parent study node does not exist.");
  if (!input.ogid.trim()) throw new Error("A study variation needs a valid OGID.");
  const id = `${study.id}:node:${now.toString(36)}:${Object.keys(study.nodes).length + 1}`;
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
  if (!value || typeof value !== "object") throw new Error("Invalid study document.");
  const study = value as StudyDocument;
  if (
    study.version !== 1 ||
    typeof study.id !== "string" ||
    typeof study.name !== "string" ||
    !Array.isArray(study.positions) ||
    !study.nodes ||
    typeof study.nodes !== "object"
  ) throw new Error("Unsupported or malformed study document.");
  for (const [id, node] of Object.entries(study.nodes)) {
    if (!node || node.id !== id || typeof node.ogid !== "string") {
      throw new Error("Study document contains a malformed node.");
    }
    if (node.parentId !== null && !study.nodes[node.parentId]) {
      throw new Error("Study document contains an orphaned node.");
    }
  }
  return study;
}
