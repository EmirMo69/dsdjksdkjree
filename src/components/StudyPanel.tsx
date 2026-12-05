import React, { useEffect, useMemo, useState } from "react";
import { Board } from "./Board";
import { MatchSnapshot } from "../types/game";
import {
  addStudyPosition,
  appendStudyNode,
  createStudy,
  deleteStudyPosition,
  deleteStudyBranch,
  getStudyChildren,
  getStudyPath,
  loadStudies,
  parseStudy,
  renameStudyPosition,
  saveStudies,
  StudyDocument,
  StudyNode,
  updateStudyNodeNote,
} from "../engine/study";

interface StudyPanelProps {
  currentOgid: string | null;
  currentDice: [number, number] | null;
  previewSnapshot: MatchSnapshot | null;
  onPreviewOgid: (ogid: string) => void | Promise<void>;
  onClose: () => void;
}

function TreeRows({
  study,
  nodeId,
  selectedNodeId,
  onSelect,
  depth = 0,
}: {
  study: StudyDocument;
  nodeId: string;
  selectedNodeId: string;
  onSelect: (node: StudyNode) => void;
  depth?: number;
}) {
  const node = study.nodes[nodeId];
  if (!node) return null;
  return (
    <>
      <button
        type="button"
        className={selectedNodeId === nodeId ? "study-tree-node study-tree-node-selected" : "study-tree-node"}
        style={{ marginInlineStart: depth * 18 }}
        onClick={() => onSelect(node)}
      >
        <span>{node.kind === "root" ? "◎" : node.kind === "move" ? "↳" : node.kind === "roll" ? "🎲" : "✎"}</span>
        <span>{node.notation || "Position"}</span>
        {node.dice && <small>{node.dice[0]}–{node.dice[1]}</small>}
      </button>
      {getStudyChildren(study, nodeId).map((child) => (
        <TreeRows
          key={child.id}
          study={study}
          nodeId={child.id}
          selectedNodeId={selectedNodeId}
          onSelect={onSelect}
          depth={depth + 1}
        />
      ))}
    </>
  );
}

export const StudyPanel: React.FC<StudyPanelProps> = ({
  currentOgid,
  currentDice,
  previewSnapshot,
  onPreviewOgid,
  onClose,
}) => {
  const [studies, setStudies] = useState<StudyDocument[]>(() => loadStudies(window.localStorage));
  const [selectedStudyId, setSelectedStudyId] = useState<string | null>(null);
  const [selectedNodeId, setSelectedNodeId] = useState<string | null>(null);
  const [studyName, setStudyName] = useState("");
  const [nodeLabel, setNodeLabel] = useState("");
  const [nodeNote, setNodeNote] = useState("");
  const [studyError, setStudyError] = useState<string | null>(null);
  const selectedStudy = studies.find((study) => study.id === selectedStudyId) ?? null;
  const selectedNode = selectedStudy && selectedNodeId ? selectedStudy.nodes[selectedNodeId] ?? null : null;
  const selectedPath = useMemo(
    () => selectedStudy && selectedNode ? getStudyPath(selectedStudy, selectedNode.id) : [],
    [selectedStudy, selectedNode],
  );

  useEffect(() => {
    saveStudies(window.localStorage, studies);
  }, [studies]);

  const updateStudy = (updated: StudyDocument) => {
    setStudies((current) => current.map((study) => study.id === updated.id ? updated : study));
  };

  const createFromCurrent = () => {
    if (!currentOgid) return;
    const study = createStudy(studyName, currentOgid);
    setStudies((current) => [...current, study]);
    setSelectedStudyId(study.id);
    setSelectedNodeId(study.positions[0].rootNodeId);
    setStudyName("");
  };

  const captureBranch = () => {
    if (!selectedStudy || !selectedNode || !currentOgid) return;
    const next = appendStudyNode(selectedStudy, selectedNode.id, {
      kind: currentDice ? "move" : "note",
      positionId: selectedNode.positionId,
      ogid: currentOgid,
      notation: nodeLabel.trim() || (currentDice ? "Current move position" : "Position note"),
      dice: currentDice,
      note: "",
    });
    updateStudy(next);
    const child = Object.values(next.nodes).find((node) => node.parentId === selectedNode.id && node.ogid === currentOgid);
    if (child) setSelectedNodeId(child.id);
    setNodeLabel("");
  };

  const saveNote = () => {
    if (!selectedStudy || !selectedNode) return;
    updateStudy(updateStudyNodeNote(selectedStudy, selectedNode.id, nodeNote));
  };

  const deleteSelectedBranch = () => {
    if (!selectedStudy || !selectedNode || selectedNode.parentId === null) return;
    if (!window.confirm("این شاخه و تمام ادامه‌های آن حذف شود؟")) return;
    const parentId = selectedNode.parentId;
    updateStudy(deleteStudyBranch(selectedStudy, selectedNode.id));
    setSelectedNodeId(parentId);
  };

  const addRootPosition = () => {
    if (!selectedStudy || !currentOgid) return;
    const next = addStudyPosition(selectedStudy, nodeLabel.trim() || `Position ${selectedStudy.positions.length + 1}`, currentOgid);
    updateStudy(next);
    setSelectedNodeId(next.positions[next.positions.length - 1].rootNodeId);
    setNodeLabel("");
  };

  const renameRootPosition = () => {
    if (!selectedStudy || !selectedNode || selectedNode.parentId !== null || !nodeLabel.trim()) return;
    const position = selectedStudy.positions.find((item) => item.rootNodeId === selectedNode.id);
    if (!position) return;
    updateStudy(renameStudyPosition(selectedStudy, position.id, nodeLabel));
    setNodeLabel("");
  };

  const removeRootPosition = () => {
    if (!selectedStudy || !selectedNode || selectedNode.parentId !== null || selectedStudy.positions.length <= 1) return;
    const position = selectedStudy.positions.find((item) => item.rootNodeId === selectedNode.id);
    if (!position || !window.confirm("این موقعیت آغازین و تمام شاخه‌های آن حذف شود؟")) return;
    const next = deleteStudyPosition(selectedStudy, position.id);
    updateStudy(next);
    setSelectedNodeId(next.positions[0].rootNodeId);
  };

  const importStudyFile = async (event: React.ChangeEvent<HTMLInputElement>) => {
    const file = event.target.files?.[0];
    if (!file) return;
    try {
      const imported = parseStudy(await file.text());
      setStudies((current) => current.some((study) => study.id === imported.id)
        ? current.map((study) => study.id === imported.id ? imported : study)
        : [...current, imported]);
      setSelectedStudyId(imported.id);
      setSelectedNodeId(imported.positions[0]?.rootNodeId ?? null);
      setStudyError(null);
    } catch (error) {
      setStudyError(`فایل مطالعه معتبر نیست: ${String(error)}`);
    } finally {
      event.target.value = "";
    }
  };

  const deleteSelectedStudy = () => {
    if (!selectedStudy || !window.confirm("تمام این مطالعه و شاخه‌های آن حذف شود؟")) return;
    setStudies((current) => current.filter((study) => study.id !== selectedStudy.id));
    setSelectedStudyId(null);
    setSelectedNodeId(null);
  };

  const exportStudy = () => {
    if (!selectedStudy) return;
    const blob = new Blob([JSON.stringify(selectedStudy, null, 2)], { type: "application/json" });
    const url = URL.createObjectURL(blob);
    const anchor = document.createElement("a");
    anchor.href = url;
    anchor.download = `${selectedStudy.name.replace(/[^\w\u0600-\u06FF-]+/g, "-")}.study.json`;
    anchor.click();
    URL.revokeObjectURL(url);
  };

  return (
    <div className="settings-backdrop" role="dialog" aria-modal="true" aria-label="Study" dir="rtl">
      <section className="settings-modal panel study-practice-modal study-modal">
        <div className="settings-modal-header">
          <div><h2>Study · مطالعهٔ موقعیت</h2><small>درخت شاخه‌ها و یادداشت‌ها به‌صورت آفلاین؛ برای ثبت شاخه، ابتدا موقعیت را روی تخته بررسی و سپس ثبت کن.</small></div>
          <button type="button" className="btn-small" onClick={onClose}>بستن</button>
        </div>

        <div className="study-create-row">
          <input value={studyName} onChange={(event) => setStudyName(event.target.value)} placeholder="نام مطالعهٔ جدید" />
          <button type="button" className="btn-primary" disabled={!currentOgid} onClick={createFromCurrent}>ساخت از موقعیت فعلی</button>
        </div>

        <div className="study-layout">
          <aside className="study-list">
            <strong>مطالعه‌های ذخیره‌شده</strong>
            {studies.length === 0 && <p className="muted">هنوز مطالعه‌ای نساخته‌ای.</p>}
            {studies.map((study) => (
              <button
                type="button"
                key={study.id}
                className={selectedStudyId === study.id ? "study-list-item study-list-item-active" : "study-list-item"}
                onClick={() => {
                  setSelectedStudyId(study.id);
                  setSelectedNodeId(study.positions[0]?.rootNodeId ?? null);
                  setNodeNote("");
                }}
              >
                <span>{study.name}</span><small>{Object.keys(study.nodes).length} گره</small>
              </button>
            ))}
          </aside>

          <div className="study-tree-area">
            {!selectedStudy ? <p className="muted">برای شروع، موقعیت فعلی تخته را به یک مطالعهٔ جدید اضافه کن.</p> : (
              <>
                <div className="study-toolbar">
                  <button type="button" className="btn-small" disabled={!currentOgid} onClick={addRootPosition}>افزودن موقعیت آغازین</button>
                  <button type="button" className="btn-small" onClick={exportStudy}>خروجی JSON</button>
                  <label className="btn-small study-import-label">
                    ورود JSON
                    <input type="file" accept=".json,application/json" onChange={importStudyFile} />
                  </label>
                  <button type="button" className="btn-small btn-danger" onClick={deleteSelectedStudy}>حذف مطالعه</button>
                </div>
                {studyError && <div className="alert alert-error">{studyError}</div>}
                <div className="study-tree">
                  {selectedStudy.positions.map((position) => (
                    <div key={position.id} className="study-root-group">
                      <strong>{position.name}</strong>
                      <TreeRows
                        study={selectedStudy}
                        nodeId={position.rootNodeId}
                        selectedNodeId={selectedNodeId ?? ""}
                        onSelect={(node) => { setSelectedNodeId(node.id); setNodeNote(node.note); }}
                      />
                    </div>
                  ))}
                </div>
                {selectedNode && (
                  <div className="study-node-editor">
                    <div className="muted-inline">مسیر انتخاب‌شده: {selectedPath.map((node) => node.notation).join(" ← ")}</div>
                    <label className="settings-field">
                      <span>یادداشت این گره</span>
                      <textarea rows={2} value={nodeNote} onChange={(event) => setNodeNote(event.target.value)} />
                    </label>
                    <div className="study-toolbar">
                      {selectedNode.parentId === null && (
                        <button type="button" className="btn-small" disabled={!nodeLabel.trim()} onClick={renameRootPosition}>تغییر نام موقعیت</button>
                      )}
                      <button type="button" className="btn-small" onClick={saveNote}>ذخیره یادداشت</button>
                      <button type="button" className="btn-small" disabled={!currentOgid} onClick={captureBranch}>ثبت موقعیت فعلی به‌عنوان شاخه</button>
                      <button type="button" className="btn-small" onClick={() => void onPreviewOgid(selectedNode.ogid)}>نمایش روی تختهٔ مطالعه</button>
                      {selectedNode.parentId !== null && <button type="button" className="btn-small btn-danger" onClick={deleteSelectedBranch}>حذف شاخه</button>}
                      {selectedNode.parentId === null && selectedStudy.positions.length > 1 && <button type="button" className="btn-small btn-danger" onClick={removeRootPosition}>حذف موقعیت آغازین</button>}
                    </div>
                    <label className="settings-field">
                      <span>نام شاخهٔ بعدی</span>
                      <input value={nodeLabel} onChange={(event) => setNodeLabel(event.target.value)} placeholder="مثلاً 24/18 یا بررسی جایگزین" />
                    </label>
                  </div>
                )}
              </>
            )}
          </div>
        </div>

        {previewSnapshot && (
          <section className="study-preview-board" aria-label="تختهٔ مستقل مطالعه">
            <h3>تختهٔ مطالعه — مستقل از مسابقهٔ زنده</h3>
            <Board
              matchId={`study-preview-${previewSnapshot.ogid}`}
              board={previewSnapshot.state.board}
              turn={previewSnapshot.state.turn}
              phase={previewSnapshot.state.phase}
              dice={previewSnapshot.state.dice}
              cube={previewSnapshot.state.cube}
              canDouble={previewSnapshot.can_double}
              beaverAllowed={false}
              pipWhite={previewSnapshot.pip_white}
              pipBlack={previewSnapshot.pip_black}
              legalMoves={previewSnapshot.legal_moves}
              interactiveTurn={false}
              score={previewSnapshot.state.score}
              targetScore={previewSnapshot.state.target_score}
              vsComputer={false}
              onPlayMove={() => false}
              onRollDice={() => undefined}
              onOfferDouble={() => undefined}
              onRespondDouble={() => undefined}
              onRespondBeaver={() => undefined}
            />
          </section>
        )}
      </section>
    </div>
  );
};

