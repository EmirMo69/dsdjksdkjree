import React, { useEffect, useMemo, useRef, useState } from "react";
import { Board } from "./Board";
import { StudyPositionEditor } from "./StudyPositionEditor";
import { CheckerStep, HintAnalysisResult, MatchSnapshot, MatchState, MoveDecisionEvaluation } from "../types/game";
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

interface StudyEditorSnapshot {
  studies: StudyDocument[];
  selectedStudyId: string | null;
  selectedNodeId: string | null;
}

interface StudyPanelProps {
  currentOgid: string | null;
  currentDice: [number, number] | null;
  analysisModelId: "fox" | "aureus";
  previewSnapshot: MatchSnapshot | null;
  onPreviewOgid: (ogid: string) => void | Promise<void>;
  onPreviewState: (position: MatchState) => Promise<MatchSnapshot>;
  onAnalyzePosition: (position: MatchState) => Promise<HintAnalysisResult>;
  onEvaluateMove: (position: MatchState, steps: CheckerStep[]) => Promise<MoveDecisionEvaluation>;
  onAppendStudyMove: (position: MatchState, steps: CheckerStep[]) => Promise<string>;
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
  analysisModelId,
  previewSnapshot,
  onPreviewOgid,
  onPreviewState,
  onAnalyzePosition,
  onEvaluateMove,
  onAppendStudyMove,
  onClose,
}) => {
  const [studies, setStudies] = useState<StudyDocument[]>(() => loadStudies(window.localStorage));
  const [selectedStudyId, setSelectedStudyId] = useState<string | null>(null);
  const [selectedNodeId, setSelectedNodeId] = useState<string | null>(null);
  const [studyName, setStudyName] = useState("");
  const [nodeLabel, setNodeLabel] = useState("");
  const [nodeNote, setNodeNote] = useState("");
  const [studyError, setStudyError] = useState<string | null>(null);
  const [undoStack, setUndoStack] = useState<StudyEditorSnapshot[]>([]);
  const [redoStack, setRedoStack] = useState<StudyEditorSnapshot[]>([]);
  const [editingPosition, setEditingPosition] = useState(false);
  const [studyAnalysis, setStudyAnalysis] = useState<HintAnalysisResult | null>(null);
  const [studyMoveDecision, setStudyMoveDecision] = useState<MoveDecisionEvaluation | null>(null);
  const [decisionBusy, setDecisionBusy] = useState(false);
  const [analysisBusy, setAnalysisBusy] = useState(false);
  const [analysisError, setAnalysisError] = useState<string | null>(null);
  const [bestMoveQuiz, setBestMoveQuiz] = useState<{
    bestOgid: string;
    engineModel: "fox" | "aureus";
    bestSteps: CheckerStep[];
    pendingSteps: CheckerStep[];
    result: { correct: boolean; playedOgid: string; decision: MoveDecisionEvaluation } | null;
    attempt: number;
  } | null>(null);
  const selectedStudy = studies.find((study) => study.id === selectedStudyId) ?? null;
  const selectedNode = selectedStudy && selectedNodeId ? selectedStudy.nodes[selectedNodeId] ?? null : null;
  const selectionVersionRef = useRef(0);
  const invalidatePendingStudyRequests = () => {
    selectionVersionRef.current += 1;
    setBestMoveQuiz(null);
    setAnalysisBusy(false);
    setDecisionBusy(false);
    setAnalysisError(null);
    setEditingPosition(false);
  };
  const selectedPath = useMemo(
    () => selectedStudy && selectedNode ? getStudyPath(selectedStudy, selectedNode.id) : [],
    [selectedStudy, selectedNode],
  );

  useEffect(() => {
    saveStudies(window.localStorage, studies);
  }, [studies]);

  // A quiz must be graded with the same HedgeHog model that produced its reference move.
  useEffect(() => {
    selectionVersionRef.current += 1;
    setBestMoveQuiz(null);
    setStudyAnalysis(null);
    setStudyMoveDecision(null);
    setAnalysisBusy(false);
    setDecisionBusy(false);
  }, [analysisModelId]);

  const currentEditorSnapshot = (): StudyEditorSnapshot => ({
    studies,
    selectedStudyId,
    selectedNodeId,
  });

  const previewSnapshotNode = (snapshot: StudyEditorSnapshot) => {
    const study = snapshot.studies.find((item) => item.id === snapshot.selectedStudyId);
    const node = study && snapshot.selectedNodeId ? study.nodes[snapshot.selectedNodeId] : null;
    if (node) void onPreviewOgid(node.ogid);
    else if (currentOgid) void onPreviewOgid(currentOgid);
  };

  const commitEditorSnapshot = (next: StudyEditorSnapshot) => {
    const previous = currentEditorSnapshot();
    if (JSON.stringify(previous) === JSON.stringify(next)) return;
    invalidatePendingStudyRequests();
    setUndoStack((stack) => [...stack, previous].slice(-50));
    setRedoStack([]);
    setStudies(next.studies);
    setSelectedStudyId(next.selectedStudyId);
    setSelectedNodeId(next.selectedNodeId);
    setStudyAnalysis(null);
    setStudyMoveDecision(null);
    previewSnapshotNode(next);
  };

  const restoreEditorSnapshot = (snapshot: StudyEditorSnapshot) => {
    invalidatePendingStudyRequests();
    setStudies(snapshot.studies);
    setSelectedStudyId(snapshot.selectedStudyId);
    setSelectedNodeId(snapshot.selectedNodeId);
    setStudyAnalysis(null);
    setStudyMoveDecision(null);
    setEditingPosition(false);
    setAnalysisError(null);
    previewSnapshotNode(snapshot);
  };

  const undoStudyChange = () => {
    const previous = undoStack[undoStack.length - 1];
    if (!previous) return;
    setRedoStack((stack) => [...stack, currentEditorSnapshot()].slice(-50));
    setUndoStack((stack) => stack.slice(0, -1));
    restoreEditorSnapshot(previous);
  };

  const redoStudyChange = () => {
    const next = redoStack[redoStack.length - 1];
    if (!next) return;
    setUndoStack((stack) => [...stack, currentEditorSnapshot()].slice(-50));
    setRedoStack((stack) => stack.slice(0, -1));
    restoreEditorSnapshot(next);
  };

  const updateStudy = (updated: StudyDocument, nextSelectedNodeId: string | null = selectedNodeId) => {
    commitEditorSnapshot({
      studies: studies.map((study) => study.id === updated.id ? updated : study),
      selectedStudyId,
      selectedNodeId: nextSelectedNodeId,
    });
  };

  const createFromCurrent = () => {
    if (!currentOgid) return;
    const study = createStudy(studyName, currentOgid);
    commitEditorSnapshot({
      studies: [...studies, study],
      selectedStudyId: study.id,
      selectedNodeId: study.positions[0].rootNodeId,
    });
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
    const child = Object.values(next.nodes).find((node) => node.parentId === selectedNode.id && node.ogid === currentOgid);
    updateStudy(next, child?.id ?? selectedNode.id);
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
    updateStudy(deleteStudyBranch(selectedStudy, selectedNode.id), parentId);
  };

  const addRootPosition = () => {
    if (!selectedStudy || !currentOgid) return;
    const next = addStudyPosition(selectedStudy, nodeLabel.trim() || `Position ${selectedStudy.positions.length + 1}`, currentOgid);
    updateStudy(next, next.positions[next.positions.length - 1].rootNodeId);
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
    const requestVersion = selectionVersionRef.current;
    try {
      const imported = parseStudy(await file.text());
      if (selectionVersionRef.current !== requestVersion) return;
      const nextStudies = studies.some((study) => study.id === imported.id)
        ? studies.map((study) => study.id === imported.id ? imported : study)
        : [...studies, imported];
      commitEditorSnapshot({
        studies: nextStudies,
        selectedStudyId: imported.id,
        selectedNodeId: imported.positions[0]?.rootNodeId ?? null,
      });
      setStudyError(null);
    } catch (error) {
      setStudyError(`فایل مطالعه معتبر نیست: ${String(error)}`);
    } finally {
      event.target.value = "";
    }
  };

  const analyzeSelectedStudyPosition = async () => {
    if (!previewSnapshot || previewSnapshot.state.phase !== "NeedMove") return;
    const requestVersion = selectionVersionRef.current;
    const requestStudyId = selectedStudyId;
    const requestNodeId = selectedNodeId;
    const requestOgid = previewSnapshot.ogid;
    setAnalysisBusy(true);
    setAnalysisError(null);
    setStudyAnalysis(null);
    setStudyMoveDecision(null);
    setBestMoveQuiz(null);
    try {
      const result = await onAnalyzePosition(previewSnapshot.state);
      if (selectionVersionRef.current === requestVersion && selectedStudyId === requestStudyId && selectedNodeId === requestNodeId && previewSnapshot?.ogid === requestOgid) setStudyAnalysis(result);
    } catch (error) {
      if (selectionVersionRef.current === requestVersion) setAnalysisError(String(error));
    } finally {
      if (selectionVersionRef.current === requestVersion) setAnalysisBusy(false);
    }
  };

  const startBestMoveQuiz = async () => {
    if (!previewSnapshot || !studyAnalysis?.moves[0]?.steps?.length) return;
    const requestVersion = selectionVersionRef.current;
    const requestOgid = previewSnapshot.ogid;
    const bestSteps = studyAnalysis.moves[0].steps;
    setAnalysisError(null);
    setDecisionBusy(true);
    try {
      const bestOgid = await onAppendStudyMove(previewSnapshot.state, bestSteps);
      if (selectionVersionRef.current !== requestVersion || previewSnapshot?.ogid !== requestOgid) return;
      setBestMoveQuiz({ bestOgid, engineModel: analysisModelId, bestSteps, pendingSteps: [], result: null, attempt: 0 });
    } catch (error) {
      if (selectionVersionRef.current === requestVersion) setAnalysisError(`ساخت پاسخ مرجع کوییز ناموفق بود: ${String(error)}`);
    } finally {
      if (selectionVersionRef.current === requestVersion) setDecisionBusy(false);
    }
  };

  const submitBestMoveQuiz = async (steps: CheckerStep[]) => {
    if (!previewSnapshot || !bestMoveQuiz || bestMoveQuiz.result || decisionBusy || steps.length === 0) return false;
    if (bestMoveQuiz.engineModel !== analysisModelId) {
      setBestMoveQuiz(null);
      setStudyAnalysis(null);
      setAnalysisError("مدل HedgeHog تغییر کرده است؛ برای امتیازدهی معتبر، موقعیت را دوباره تحلیل و کوییز را از نو شروع کنید.");
      return false;
    }
    const requestVersion = selectionVersionRef.current;
    const requestOgid = previewSnapshot.ogid;
    const expectedOgid = bestMoveQuiz.bestOgid;
    setDecisionBusy(true);
    setAnalysisError(null);
    try {
      // The exact resulting OGID determines correctness; HedgeHog separately supplies
      // the best-vs-played score and Persian explanation for the same source position.
      const [playedOgid, decision] = await Promise.all([
        onAppendStudyMove(previewSnapshot.state, steps),
        onEvaluateMove(previewSnapshot.state, steps),
      ]);
      if (selectionVersionRef.current !== requestVersion || previewSnapshot?.ogid !== requestOgid) return false;
      setBestMoveQuiz((current) => current && current.bestOgid === expectedOgid
        ? { ...current, pendingSteps: steps, result: { correct: playedOgid === expectedOgid, playedOgid, decision } }
        : current);
    } catch (error) {
      if (selectionVersionRef.current === requestVersion) setAnalysisError(`ارزیابی پاسخ ناموفق بود: ${String(error)}`);
    } finally {
      if (selectionVersionRef.current === requestVersion) setDecisionBusy(false);
    }
    return false;
  };

  const evaluateSelectedStudyMove = async (steps: CheckerStep[]) => {
    if (!previewSnapshot) return;
    const requestVersion = selectionVersionRef.current;
    const requestStudyId = selectedStudyId;
    const requestNodeId = selectedNodeId;
    const requestOgid = previewSnapshot.ogid;
    setDecisionBusy(true);
    setAnalysisError(null);
    setStudyMoveDecision(null);
    try {
      const result = await onEvaluateMove(previewSnapshot.state, steps);
      if (selectionVersionRef.current === requestVersion && selectedStudyId === requestStudyId && selectedNodeId === requestNodeId && previewSnapshot?.ogid === requestOgid) setStudyMoveDecision(result);
    } catch (error) {
      if (selectionVersionRef.current === requestVersion) setAnalysisError(String(error));
    } finally {
      if (selectionVersionRef.current === requestVersion) setDecisionBusy(false);
    }
  };

  const saveAnalyzedMoveAsBranch = async (move: HintAnalysisResult["moves"][number]) => {
    if (!selectedStudy || !selectedNode || !previewSnapshot || !move.steps?.length) return;
    const requestVersion = selectionVersionRef.current;
    const requestStudyId = selectedStudy.id;
    const requestNodeId = selectedNode.id;
    const requestOgid = previewSnapshot.ogid;
    try {
      const ogid = await onAppendStudyMove(previewSnapshot.state, move.steps);
      if (selectionVersionRef.current !== requestVersion || selectedStudyId !== requestStudyId || selectedNodeId !== requestNodeId || previewSnapshot?.ogid !== requestOgid) return;
      const dice = previewSnapshot.state.dice;
      const next = appendStudyNode(selectedStudy, selectedNode.id, {
        kind: "move",
        positionId: selectedNode.positionId,
        ogid,
        notation: move.move_notation,
        dice: dice ? [dice.d1, dice.d2] : null,
        note: "حرکت پیشنهادی موتور در تحلیل فضای مطالعه",
      });
      const child = Object.values(next.nodes).find((node) => node.parentId === selectedNode.id && node.ogid === ogid);
      updateStudy(next, child?.id ?? selectedNode.id);
      setStudyAnalysis(null);
    } catch (error) {
      if (selectionVersionRef.current === requestVersion) setAnalysisError(String(error));
    }
  };

  const deleteSelectedStudy = () => {
    if (!selectedStudy || !window.confirm("تمام این مطالعه و شاخه‌های آن حذف شود؟")) return;
    commitEditorSnapshot({
      studies: studies.filter((study) => study.id !== selectedStudy.id),
      selectedStudyId: null,
      selectedNodeId: null,
    });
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
          <div><h2>Study · مطالعهٔ موقعیت</h2><small>درخت شاخه‌ها و یادداشت‌ها به‌صورت آفلاین؛ برای ثبت شاخه، ابتدا موقعیت را روی تخته بررسی و سپس ثبت کن. برای سنجش کیفیت حرکت، از «ارزیابی این حرکت» استفاده کن.</small></div>
          <button type="button" className="btn-small" onClick={onClose}>بستن</button>
        </div>

        <div className="study-create-row">
          <input value={studyName} onChange={(event) => setStudyName(event.target.value)} placeholder="نام مطالعهٔ جدید" />
          <button type="button" className="btn-primary" disabled={!currentOgid} onClick={createFromCurrent}>ساخت از موقعیت فعلی</button>
          <div className="study-history-actions">
            <button type="button" className="btn-small" aria-label="واگرد تغییر مطالعه" disabled={undoStack.length === 0} onClick={undoStudyChange}>واگرد</button>
            <button type="button" className="btn-small" aria-label="ازنو تغییر مطالعه" disabled={redoStack.length === 0} onClick={redoStudyChange}>ازنو</button>
          </div>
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
                  invalidatePendingStudyRequests();
                  setSelectedStudyId(study.id);
                  const rootNode = study.positions[0] ? study.nodes[study.positions[0].rootNodeId] : null;
                  setSelectedNodeId(rootNode?.id ?? null);
                  setNodeNote(rootNode?.note ?? "");
                  setStudyAnalysis(null);
                  setStudyMoveDecision(null);
                  if (rootNode) void onPreviewOgid(rootNode.ogid);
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
                        onSelect={(node) => { invalidatePendingStudyRequests(); setSelectedNodeId(node.id); setNodeNote(node.note); setStudyAnalysis(null); setStudyMoveDecision(null); void onPreviewOgid(node.ogid); }}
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
                      <button type="button" className="btn-small" onClick={() => { invalidatePendingStudyRequests(); void onPreviewOgid(selectedNode.ogid); }}>نمایش روی تختهٔ مطالعه</button>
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

        {previewSnapshot && selectedStudy && selectedNode && previewSnapshot.ogid === selectedNode.ogid && previewSnapshot.state.phase === "NeedMove" && (
          <section className="study-analysis-panel" aria-label="تحلیل و پیشنهاد مربی در مطالعه">
            <div className="study-toolbar">
              <strong>تحلیل و پیشنهاد مربی</strong>
              <button type="button" className="btn-primary" disabled={analysisBusy} onClick={() => void analyzeSelectedStudyPosition()}>{analysisBusy ? "در حال تحلیل…" : "تحلیل این موقعیت"}</button>
            </div>
            <small className="muted-inline">تحلیل روی موقعیت جداگانهٔ مطالعه اجرا می‌شود؛ هیچ حرکتی در مسابقهٔ زنده ثبت نمی‌شود. ارزیابی خطا با پوشش کامل حرکت‌های قانونی انجام می‌شود؛ در Match Play مقایسه با MWC معتبر است.</small>
            {analysisError && <div className="alert alert-error">{analysisError}</div>}
            {studyAnalysis && (
              <>
                <div className="muted-inline">موتور: {studyAnalysis.engine_id} · عمق: {studyAnalysis.native_ply_label} · زمان: {studyAnalysis.elapsed_ms} ms</div>
                {studyMoveDecision && (
                  <div className="study-move-decision" role="status">
                    <strong>نتیجهٔ ارزیابی حرکت</strong>
                    <div>حرکت شما: {studyMoveDecision.played_move} · حرکت برتر: {studyMoveDecision.best_move}</div>
                    <div>افت {studyMoveDecision.score_label}: {studyMoveDecision.equity_loss.toFixed(4)} · {studyMoveDecision.error_class}</div>
                    <small>{studyMoveDecision.explanation_fa}</small>
                    <small>موتور: {studyMoveDecision.engine_id} · عمق: {studyMoveDecision.depth_label}</small>
                  </div>
                )}
                {(studyAnalysis.moves[0]?.steps?.length ?? 0) > 0 && (
                  <div className="study-quiz-actions">
                    {!bestMoveQuiz ? (
                      <button type="button" className="btn-primary" disabled={decisionBusy} onClick={() => void startBestMoveQuiz()}>
                        {decisionBusy ? "در حال آماده‌سازی…" : "شروع کوییز حرکت بهتر"}
                      </button>
                    ) : (
                      <div className="study-move-decision" role="status">
                        <strong>کوییز حرکت بهتر</strong>
                        {!bestMoveQuiz.result ? (
                          <small>با همین تاس‌ها حرکت خودت را روی تخته انجام بده. پاسخ تا پایان حرکت ثبت نمی‌شود و بازی اصلی و تاریخچه را تغییر نمی‌دهد.</small>
                        ) : (
                          <>
                            <div>{bestMoveQuiz.result.correct ? "آفرین؛ موقعیت نهایی شما با نتیجهٔ حرکت برتر یکسان است." : "این حرکت قانونی بود، اما موقعیت نهایی با نتیجهٔ حرکت برتر تفاوت دارد."}</div>
                            <div>حرکت شما: <strong>{bestMoveQuiz.result.decision.played_move}</strong></div>
                            <div>حرکت برتر: <strong>{bestMoveQuiz.result.decision.best_move}</strong></div>
                            <div>
                              {bestMoveQuiz.result.decision.score_label}:{" "}
                              <strong>
                                {bestMoveQuiz.result.decision.score_label === "افت MWC"
                                  ? `${(bestMoveQuiz.result.decision.equity_loss * 100).toFixed(2)} واحد درصد`
                                  : bestMoveQuiz.result.decision.equity_loss.toFixed(3)}
                              </strong>
                              {bestMoveQuiz.result.decision.score_label === "افت Equity" ? " EMG" : ""}
                            </div>
                            <small>موتور: {bestMoveQuiz.result.decision.engine_id} · عمق: {bestMoveQuiz.result.decision.depth_label}</small>
                            <small>{bestMoveQuiz.result.decision.explanation_fa}</small>
                            <small>مقایسهٔ درستی پاسخ بر اساس OGID موقعیت نهایی انجام شد؛ امتیازدهی با معیار معتبر موتور برای نوع بازی صورت گرفت.</small>
                            <button type="button" className="btn-small" onClick={() => setBestMoveQuiz((current) => current ? { ...current, pendingSteps: [], result: null, attempt: current.attempt + 1 } : null)}>تلاش دوباره</button>
                          </>
                        )}
                      </div>
                    )}
                  </div>
                )}
                <div className="study-analysis-moves">
                  {studyAnalysis.moves.slice(0, 5).map((move, index) => (
                    <div className="study-analysis-move" key={move.rank}>
                      <span>{index === 0 ? "پیشنهاد برتر" : "گزینهٔ " + (index + 1)} · {move.move_notation}</span>
                      <strong>{move.equity_kind === "MWC" ? `${move.engine_equity.toFixed(2)}٪ MWC` : move.equity_kind === "Heuristic" ? "بدون Equity معتبر" : `${move.engine_equity.toFixed(3)} EMG`}</strong>
                      <div className="study-analysis-actions">
                        <button type="button" className="btn-small" aria-label={`ارزیابی حرکت ${move.move_notation} در برابر بهترین حرکت`} title="ارزیابی با Equity یا MWC معتبر و پوشش کامل حرکت‌های قانونی انجام می‌شود" disabled={!move.steps?.length || decisionBusy || move.equity_kind === "Heuristic"} onClick={() => move.steps && void evaluateSelectedStudyMove(move.steps)}>{decisionBusy ? "در حال ارزیابی…" : move.equity_kind === "Heuristic" ? "نیازمند Equity معتبر" : "ارزیابی این حرکت"}</button>
                        <button type="button" className="btn-small" disabled={!move.steps?.length} onClick={() => void saveAnalyzedMoveAsBranch(move)}>ثبت به‌عنوان شاخه</button>
                      </div>
                    </div>
                  ))}
                </div>
              </>
            )}
          </section>
        )}
        {previewSnapshot && selectedStudy && editingPosition && (
          <StudyPositionEditor
            initialState={previewSnapshot.state}
            onCancel={() => setEditingPosition(false)}
            onPreview={onPreviewState}
            onSave={(validated) => {
              if (!validated.ogid) { setStudyError("شناسهٔ OGID موقعیت معتبر نیست."); return; }
              const next = addStudyPosition(selectedStudy, nodeLabel.trim() || "موقعیت ویرایش‌شده", validated.ogid);
              updateStudy(next, next.positions[next.positions.length - 1].rootNodeId);
              setNodeLabel("");
              setStudyAnalysis(null);
              setStudyMoveDecision(null);
              setEditingPosition(false);
            }}
          />
        )}
        {previewSnapshot && selectedStudy && !editingPosition && (
          <div className="study-toolbar">
            <button type="button" className="btn-small" onClick={() => { setStudyAnalysis(null); setStudyMoveDecision(null); setEditingPosition(true); }}>ویرایش و ساخت موقعیت آموزشی</button>
          </div>
        )}
        {previewSnapshot && (
          <section className="study-preview-board" aria-label="تختهٔ مستقل مطالعه">
            <h3>تختهٔ مطالعه — مستقل از مسابقهٔ زنده</h3>
            <Board
              matchId={`study-preview-${previewSnapshot.ogid}-quiz-${bestMoveQuiz?.attempt ?? 0}`}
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
              interactiveTurn={Boolean(bestMoveQuiz && !bestMoveQuiz.result && !decisionBusy)}
              bestArrowSteps={bestMoveQuiz?.result ? bestMoveQuiz.bestSteps : null}
              externalPendingSteps={bestMoveQuiz?.result ? bestMoveQuiz.pendingSteps : []}
              onPendingStateChange={(steps) => setBestMoveQuiz((current) => current && !current.result ? { ...current, pendingSteps: steps } : current)}
              score={previewSnapshot.state.score}
              targetScore={previewSnapshot.state.target_score}
              vsComputer={false}
              onPlayMove={(steps) => bestMoveQuiz ? submitBestMoveQuiz(steps) : false}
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

