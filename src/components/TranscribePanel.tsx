import React, { useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Board as BoardComponent } from "./Board";
import { CheckerStep, HintAnalysisResult, MatchSnapshot } from "../types/game";
import {
  appendTranscribeTurn,
  createTranscribeDocument,
  loadInitialTranscribeDocuments,
  parseTranscribeDocument,
  removeLastTranscribeTurn,
  trySaveTranscribeDocuments,
  updateTranscribeTurn,
  normalizeTranscribeMoveNotation,
  TranscribeDocument,
} from "../engine/transcribe";

interface TranscribePanelProps {
  currentOgid: string | null;
  currentPlayer: "White" | "Black";
  onClose: () => void;
}

export const TranscribePanel: React.FC<TranscribePanelProps> = ({ currentOgid, currentPlayer, onClose }) => {
  const [documents, setDocuments] = useState<TranscribeDocument[]>(() => loadInitialTranscribeDocuments(() => window.localStorage));
  const [activeId, setActiveId] = useState<string | null>(null);
  const [name, setName] = useState("");
  const [player, setPlayer] = useState<"White" | "Black">(currentPlayer);
  const [die1, setDie1] = useState("6");
  const [die2, setDie2] = useState("1");
  const [positionBefore, setPositionBefore] = useState(currentOgid ?? "");
  const [move, setMove] = useState("");
  const [positionAfter, setPositionAfter] = useState("");
  const [note, setNote] = useState("");
  const [error, setError] = useState<string | null>(null);
  const [editingTurnId, setEditingTurnId] = useState<string | null>(null);
  const [analyzingTurnId, setAnalyzingTurnId] = useState<string | null>(null);
  const [analysis, setAnalysis] = useState<{ turnId: string; playedMove: string; result: HintAnalysisResult } | null>(null);
  const [isValidatingMove, setIsValidatingMove] = useState(false);
  const [boardSnapshot, setBoardSnapshot] = useState<MatchSnapshot | null>(null);
  const [isLoadingBoard, setIsLoadingBoard] = useState(false);
  const [isReplayReadOnly, setIsReplayReadOnly] = useState(false);
  const boardLoadIdRef = useRef(0);
  const analysisIdRef = useRef(0);
  const validationIdRef = useRef(0);
  const active = documents.find((doc) => doc.id === activeId) ?? null;

  useEffect(() => {
    const saved = trySaveTranscribeDocuments(window.localStorage, documents);
    if (!saved) {
      // Keep the in-memory session usable when browser storage is unavailable.
      setError("ذخیره‌سازی ثبت بازی انجام نشد؛ فضای ذخیره‌سازی مرورگر پر است یا در دسترس نیست. اطلاعات فعلی تا زمان بسته‌شدن پنجره در حافظه باقی می‌ماند.");
    } else {
      setError((current) => current?.startsWith("ذخیره‌سازی ثبت بازی انجام نشد؛") ? null : current);
    }
  }, [documents]);
  useEffect(() => () => {
    boardLoadIdRef.current += 1;
    analysisIdRef.current += 1;
    validationIdRef.current += 1;
  }, []);
  const updateActive = (next: TranscribeDocument) => setDocuments((all) => all.map((doc) => doc.id === next.id ? next : doc));
  const invalidateMoveValidation = () => {
    validationIdRef.current += 1;
    setIsValidatingMove(false);
    setPositionAfter("");
  };
  const analyzedTurn = active && analysis ? active.turns.find((turn) => turn.id === analysis.turnId) ?? null : null;
  const playedCandidate = analysis
    ? analysis.result.moves.find((candidate) =>
        normalizeTranscribeMoveNotation(candidate.move_notation) === normalizeTranscribeMoveNotation(analysis.playedMove)
      ) ?? null
    : null;
  const bestCandidate = analysis?.result.moves[0] ?? null;

  const create = () => {
    const doc = createTranscribeDocument(name);
    setDocuments((all) => [...all, doc]);
    setActiveId(doc.id);
    invalidateMoveValidation();
    boardLoadIdRef.current += 1;
    analysisIdRef.current += 1;
    setAnalysis(null);
    setAnalyzingTurnId(null);
    setBoardSnapshot(null);
    setIsLoadingBoard(false);
    setIsReplayReadOnly(false);
    setName("");
    setError(null);
  };

  const addTurn = () => {
    if (!active) return;
    invalidateMoveValidation();
    try {
      const input = {
        player,
        dice: [Number(die1), Number(die2)] as [number, number],
        positionBefore,
        move,
        positionAfter,
        note,
      };
      const next = editingTurnId
        ? updateTranscribeTurn(active, editingTurnId, input)
        : appendTranscribeTurn(active, input);
      updateActive(next);
      if (editingTurnId) {
        analysisIdRef.current += 1;
        setAnalysis(null);
        setAnalyzingTurnId(null);
      }
      setPositionBefore(positionAfter.trim());
      setPositionAfter("");
      setMove("");
      setNote("");
      setEditingTurnId(null);
      if (!editingTurnId) setPlayer(player === "White" ? "Black" : "White");
      setError(null);
    } catch (reason) { setError(String(reason)); }
  };

  const exportActive = () => {
    if (!active) return;
    const blob = new Blob([JSON.stringify(active, null, 2)], { type: "application/json" });
    const url = URL.createObjectURL(blob);
    const anchor = document.createElement("a");
    anchor.href = url;
    anchor.download = `${active.name.replace(/[^\w\u0600-\u06FF-]+/g, "-")}.transcribe.json`;
    anchor.click();
    URL.revokeObjectURL(url);
  };

  const importFile = async (event: React.ChangeEvent<HTMLInputElement>) => {
    const file = event.target.files?.[0];
    if (!file) return;
    try {
      const imported = parseTranscribeDocument(await file.text());
      setDocuments((all) => all.some((doc) => doc.id === imported.id)
        ? all.map((doc) => doc.id === imported.id ? imported : doc)
        : [...all, imported]);
      setActiveId(imported.id);
      invalidateMoveValidation();
      boardLoadIdRef.current += 1;
      analysisIdRef.current += 1;
      setAnalysis(null);
      setAnalyzingTurnId(null);
      setBoardSnapshot(null);
      setIsLoadingBoard(false);
      setIsReplayReadOnly(false);
      setError(null);
    } catch (reason) { setError(String(reason)); }
    finally { event.target.value = ""; }
  };

  const loadTranscribeBoard = async () => {
    invalidateMoveValidation();
    const requestId = ++boardLoadIdRef.current;
    analysisIdRef.current += 1;
    setAnalysis(null);
    setAnalyzingTurnId(null);
    setIsLoadingBoard(true);
    setIsReplayReadOnly(false);
    setBoardSnapshot(null);
    setError(null);
    try {
      const loaded = await invoke<MatchSnapshot>("get_transcribe_snapshot", {
        ogid: positionBefore,
        d1: Number(die1),
        d2: Number(die2),
      });
      if (requestId !== boardLoadIdRef.current) return;
      setBoardSnapshot(loaded);
      setPositionBefore(loaded.ogid ?? positionBefore);
      setPlayer(loaded.state.turn);
    } catch (reason) {
      if (requestId === boardLoadIdRef.current) {
        setError(`بارگذاری موقعیت برای ثبت بازی انجام نشد: ${String(reason)}`);
      }
    } finally {
      if (requestId === boardLoadIdRef.current) setIsLoadingBoard(false);
    }
  };

  const showTurnOnBoard = async (
    turn: TranscribeDocument["turns"][number],
    readOnly = true,
    preserveValidationResult = false,
  ) => {
    if (preserveValidationResult) {
      validationIdRef.current += 1;
      setIsValidatingMove(false);
    } else {
      invalidateMoveValidation();
    }
    const requestId = ++boardLoadIdRef.current;
    analysisIdRef.current += 1;
    setAnalysis(null);
    setAnalyzingTurnId(null);
    setIsLoadingBoard(true);
    setIsReplayReadOnly(readOnly);
    setBoardSnapshot(null);
    setError(null);
    setPlayer(turn.player);
    setDie1(String(turn.dice[0]));
    setDie2(String(turn.dice[1]));
    setPositionBefore(turn.positionBefore);
    try {
      const loaded = await invoke<MatchSnapshot>("get_transcribe_snapshot", {
        ogid: turn.positionBefore,
        d1: turn.dice[0],
        d2: turn.dice[1],
      });
      if (requestId !== boardLoadIdRef.current) return;
      setBoardSnapshot(loaded);
      setPlayer(loaded.state.turn);
    } catch (reason) {
      if (requestId === boardLoadIdRef.current) {
        setError(`نمایش نوبت روی تخته انجام نشد: ${String(reason)}`);
      }
    } finally {
      if (requestId === boardLoadIdRef.current) setIsLoadingBoard(false);
    }
  };

  const handleTranscribeBoardMove = async (steps: CheckerStep[]): Promise<boolean> => {
    if (!active || !boardSnapshot?.state.dice) return false;
    invalidateMoveValidation();
    const before = boardSnapshot;
    const dice = before.state.dice;
    if (!dice) return false;
    const beforeOgid = before.ogid ?? positionBefore;
    if (!beforeOgid.trim()) {
      setError("شناسهٔ OGID موقعیت فعلی در دسترس نیست.");
      return false;
    }
    const notation = steps.length
      ? steps.map((step) => `${step.from === 25 ? "bar" : step.from}/${step.to === 0 ? "off" : step.to}${step.hit ? "*" : ""}`).join(" ")
      : "Pass";
    try {
      const after = await invoke<MatchSnapshot>("apply_transcribe_move", {
        positionBefore: before.state,
        steps,
      });
      const recordedTurn = {
        player: before.state.turn,
        dice: [dice.d1, dice.d2] as [number, number],
        positionBefore: beforeOgid,
        move: notation,
        positionAfter: after.ogid ?? "",
        note: editingTurnId
          ? active.turns.find((turn) => turn.id === editingTurnId)?.note ?? ""
          : "",
      };
      const next = editingTurnId
        ? updateTranscribeTurn(active, editingTurnId, recordedTurn)
        : appendTranscribeTurn(active, recordedTurn);
      updateActive(next);
      setEditingTurnId(null);
      analysisIdRef.current += 1;
      setAnalysis(null);
      setAnalyzingTurnId(null);
      setBoardSnapshot(after);
      setPositionBefore(after.ogid ?? "");
      setPositionAfter("");
      setMove("");
      setPlayer(after.state.turn);
      setError(null);
      return true;
    } catch (reason) {
      setError(`ثبت حرکت روی تخته انجام نشد: ${String(reason)}`);
      return false;
    }
  };

  const validateMove = async () => {
    const requestId = ++validationIdRef.current;
    const request = {
      ogid: positionBefore,
      d1: Number(die1),
      d2: Number(die2),
      notation: move,
    };
    setIsValidatingMove(true);
    setError(null);
    setPositionAfter("");
    try {
      const nextOgid = await invoke<string>("validate_transcribe_move", request);
      if (requestId === validationIdRef.current) setPositionAfter(nextOgid);
    } catch (reason) {
      if (requestId === validationIdRef.current) {
        setError(`حرکت قابل ثبت نیست: ${String(reason)}`);
      }
    } finally {
      if (requestId === validationIdRef.current) setIsValidatingMove(false);
    }
  };

  const analyzeTurn = async (turnId: string, ogid: string, dice: [number, number], playedMove: string) => {
    const requestId = ++analysisIdRef.current;
    setAnalysis(null);
    setAnalyzingTurnId(turnId);
    setError(null);
    try {
      const result = await invoke<HintAnalysisResult>("analyze_transcribe_position", {
        ogid,
        d1: dice[0],
        d2: dice[1],
        lookaheadRolls: 0,
      });
      if (requestId === analysisIdRef.current) setAnalysis({ turnId, playedMove, result });
    } catch (reason) {
      if (requestId === analysisIdRef.current) {
        setError(`تحلیل این موقعیت انجام نشد: ${String(reason)}`);
      }
    } finally {
      if (requestId === analysisIdRef.current) setAnalyzingTurnId(null);
    }
  };

  const removeActive = () => {
    if (!active || !window.confirm("این ثبت بازی حذف شود؟")) return;
    setDocuments((all) => all.filter((doc) => doc.id !== active.id));
    setActiveId(null);
    invalidateMoveValidation();
    boardLoadIdRef.current += 1;
    analysisIdRef.current += 1;
    setAnalysis(null);
    setAnalyzingTurnId(null);
    setBoardSnapshot(null);
    setIsLoadingBoard(false);
  };

  return (
    <div className="settings-backdrop" role="dialog" aria-modal="true" aria-label="Transcribe" dir="rtl"
      onMouseDown={(event) => { if (event.target === event.currentTarget) onClose(); }}>
      <section className="settings-modal panel" style={{ width: "min(1100px, 96vw)", maxHeight: "92vh", overflow: "auto" }}>
        <div className="settings-modal-header">
          <div><h2>Transcribe · ثبت و بازبینی بازی</h2><p className="muted">ثبت مستقل تاس‌ها و حرکات بازی واقعی؛ بدون تغییر وضعیت یا تاس‌های مسابقهٔ جاری</p></div>
          <button type="button" onClick={onClose}>بستن</button>
        </div>
        <div className="transcribe-layout">
          <aside className="panel" style={{ padding: 12 }}>
            <strong>بازی‌های ثبت‌شده</strong>
            <div style={{ display: "flex", gap: 6, marginTop: 10 }}>
              <input value={name} onChange={(e) => setName(e.target.value)} placeholder="نام بازی" aria-label="نام بازی" />
              <button type="button" className="btn-primary" onClick={create}>جدید</button>
            </div>
            <label className="btn-small study-import-label" style={{ display: "inline-flex", marginTop: 10 }}>
              ورود فایل
              <input type="file" accept=".json,.transcribe.json,application/json" onChange={importFile} />
            </label>
            <div style={{ display: "grid", gap: 6, marginTop: 12 }}>
              {documents.map((doc) => (
                <button key={doc.id} type="button" className={activeId === doc.id ? "study-list-item study-list-item-active" : "study-list-item"} onClick={() => {
                  setActiveId(doc.id);
                  invalidateMoveValidation();
                  boardLoadIdRef.current += 1;
                  analysisIdRef.current += 1;
                  setAnalysis(null);
                  setAnalyzingTurnId(null);
                  setBoardSnapshot(null);
                  setIsLoadingBoard(false);
                  setIsReplayReadOnly(false);
                }}>
                  <span>{doc.name}</span><small>{doc.turns.length} نوبت</small>
                </button>
              ))}
              {!documents.length && <p className="muted">هنوز بازی‌ای ثبت نشده است.</p>}
            </div>
          </aside>
          <div style={{ minWidth: 0 }}>
            {!active ? <p className="muted">یک ثبت جدید بسازید یا فایل قبلی را وارد کنید.</p> : (
              <>
                <div className="study-toolbar">
                  <strong>{active.name} · {active.turns.length} نوبت</strong>
                  <button type="button" className="btn-small" onClick={exportActive}>خروجی JSON</button>
                  <button type="button" className="btn-small btn-danger" onClick={removeActive}>حذف بازی</button>
                </div>
                <div className="panel" style={{ padding: 12, marginTop: 12 }}>
                  <strong>ثبت بازی روی تخته</strong>
                  <p className="muted">موقعیت و تاس واقعی را وارد کنید؛ سپس حرکت را مستقیماً روی تخته انجام دهید. این تخته از بازی زنده جداست.</p>
                  <div style={{ display: "grid", gridTemplateColumns: "repeat(auto-fit,minmax(110px,1fr))", gap: 8, marginTop: 10 }}>
                    <label className="settings-field"><span>بازیکن</span><select value={player} onChange={(e) => setPlayer(e.target.value as "White" | "Black")}><option value="White">سفید</option><option value="Black">مشکی</option></select></label>
                    <label className="settings-field"><span>تاس اول</span><select value={die1} onChange={(e) => { invalidateMoveValidation(); setDie1(e.target.value); }}>{[1,2,3,4,5,6].map((n) => <option key={n}>{n}</option>)}</select></label>
                    <label className="settings-field"><span>تاس دوم</span><select value={die2} onChange={(e) => { invalidateMoveValidation(); setDie2(e.target.value); }}>{[1,2,3,4,5,6].map((n) => <option key={n}>{n}</option>)}</select></label>
                  </div>
                  <label className="settings-field"><span>موقعیت (OGID)</span><input value={positionBefore} onChange={(e) => { invalidateMoveValidation(); setPositionBefore(e.target.value); }} placeholder="OGID موقعیت آغازین یا نوبت فعلی" /></label>

                  <div className="study-toolbar">
                    <button type="button" className="btn-primary" disabled={isLoadingBoard || !positionBefore.trim()} onClick={() => void loadTranscribeBoard()}>{isLoadingBoard ? "در حال بارگذاری…" : boardSnapshot?.state.phase === "NeedMove" ? "بارگذاری دوبارهٔ موقعیت" : "ثبت تاس و نمایش تخته"}</button>
                  </div>
                  {boardSnapshot && isReplayReadOnly && (
                    <p className="muted">بازپخش نوبت ثبت‌شده؛ این تخته فقط برای مشاهده است و تغییری در سند ثبت نمی‌کند.</p>
                  )}
                  {boardSnapshot && (
                    <div className="transcribe-board-wrap">
                      <BoardComponent
                        matchId={boardSnapshot.state.id}
                        board={boardSnapshot.state.board}
                        turn={boardSnapshot.state.turn}
                        phase={boardSnapshot.state.phase}
                        dice={boardSnapshot.state.dice}
                        cube={boardSnapshot.state.cube}
                        canDouble={false}
                        beaverAllowed={false}
                        pipWhite={boardSnapshot.pip_white}
                        pipBlack={boardSnapshot.pip_black}
                        legalMoves={boardSnapshot.legal_moves}
                        interactiveTurn={boardSnapshot.state.phase === "NeedMove" && !isReplayReadOnly}
                        score={boardSnapshot.state.score}
                        targetScore={boardSnapshot.state.target_score}
                        vsComputer={false}
                        onPlayMove={handleTranscribeBoardMove}
                        onRollDice={() => {}}
                        onOfferDouble={() => {}}
                        onRespondDouble={() => {}}
                        onRespondBeaver={() => {}}
                      />
                    </div>
                  )}
                  {boardSnapshot && boardSnapshot.state.phase === "NeedRollOrDouble" && (
                    <div className="alert alert-warn" style={{ marginTop: 10 }}>
                      حرکت قبلی ثبت شد. تاس‌های نوبت بعد را وارد کنید تا تخته برای بازیکن بعدی آماده شود.
                      <p className="muted">تاس‌های نوبت بعد را در فیلدهای بالا وارد و «ثبت تاس و نمایش تخته» را انتخاب کنید.</p>
                    </div>
                  )}
                  {boardSnapshot && boardSnapshot.state.phase === "GameOver" && <div className="alert alert-warn">این بازی به پایان رسید. برای ثبت بازی بعدی، موقعیت آغازین جدید را بارگذاری کنید.</div>}
                  <div className="divider" />
                  <strong>ثبت دستی نوبت (در صورت نیاز)</strong>
                  <label className="settings-field"><span>حرکت ثبت‌شده (Notation)</span><input value={move} onChange={(e) => { invalidateMoveValidation(); setMove(e.target.value); }} placeholder="مثلاً 24/18 13/12" /></label>
                  <label className="settings-field"><span>موقعیت بعد از حرکت (اختیاری)</span><input value={positionAfter} onChange={(e) => { invalidateMoveValidation(); setPositionAfter(e.target.value); }} placeholder="OGID موقعیت بعد از حرکت" /></label>
                  <label className="settings-field"><span>یادداشت</span><textarea rows={2} value={note} onChange={(e) => setNote(e.target.value)} placeholder="توضیح یا اصلاح ثبت" /></label>
                  {error && <div className="alert alert-error">{error}</div>}
                  <div className="study-toolbar">
                    <button type="button" className="btn-small" disabled={isValidatingMove || !positionBefore.trim() || !move.trim()} onClick={() => void validateMove()}>{isValidatingMove ? "در حال بررسی…" : "بررسی حرکت و محاسبهٔ موقعیت بعدی"}</button>
                    <button type="button" className="btn-primary" onClick={addTurn}>{editingTurnId ? "ذخیرهٔ ویرایش" : "ثبت نوبت"}</button>
                    {editingTurnId && <button type="button" className="btn-small" onClick={() => setEditingTurnId(null)}>لغو ویرایش</button>}
                    <button type="button" className="btn-small" disabled={!active.turns.length} onClick={() => updateActive(removeLastTranscribeTurn(active))}>برگشت یک نوبت</button>
                    <button type="button" className="btn-small" onClick={() => { invalidateMoveValidation(); setPositionBefore(currentOgid ?? positionBefore); setPlayer(currentPlayer); }}>گرفتن موقعیت فعلی تخته</button>
                  </div>
                  <p className="muted">تاس‌های این فرم فقط دادهٔ ثبت بازی هستند و هیچ فرمانی برای دست‌کاری تاس‌های بازی زنده اجرا نمی‌کنند.</p>
                </div>
                <div className="study-tree" style={{ marginTop: 12 }}>
                  {active.turns.map((turn, index) => (
                    <div key={turn.id} className="study-tree-node transcribe-turn-row">
                      <strong>{index + 1}.</strong>
                      <span>{turn.player === "White" ? "سفید" : "مشکی"} · 🎲 {turn.dice[0]}–{turn.dice[1]} · {turn.move}<small style={{ display: "block", overflowWrap: "anywhere" }}>{turn.positionBefore}{turn.note ? ` · ${turn.note}` : ""}</small></span>
                      <div className="transcribe-turn-actions">
                        <button type="button" className="btn-small" disabled={isLoadingBoard} onClick={() => void showTurnOnBoard(turn)}>نمایش روی تخته</button>
                        <button type="button" className="btn-small" disabled={isLoadingBoard} onClick={() => { invalidateMoveValidation(); analysisIdRef.current += 1; setAnalysis(null); setAnalyzingTurnId(null); setEditingTurnId(turn.id); setPlayer(turn.player); setDie1(String(turn.dice[0])); setDie2(String(turn.dice[1])); setPositionBefore(turn.positionBefore); setMove(turn.move); setPositionAfter(turn.positionAfter); setNote(turn.note); void showTurnOnBoard(turn, false, true); }}>ویرایش</button>
                        <button type="button" className="btn-small" disabled={analyzingTurnId !== null} onClick={() => void analyzeTurn(turn.id, turn.positionBefore, turn.dice, turn.move)}>{analyzingTurnId === turn.id ? "در حال تحلیل…" : "تحلیل موقعیت"}</button>
                        <button type="button" className="btn-small btn-danger" onClick={() => updateActive({ ...active, updatedAt: Date.now(), turns: active.turns.filter((item) => item.id !== turn.id) })}>حذف</button>
                      </div>
                    </div>
                  ))}
                </div>
                {analysis && analyzedTurn && (
                  <div className="panel" style={{ padding: 12, marginTop: 12 }}>
                    <strong>تحلیل نوبت ثبت‌شده</strong>
                    <p>حرکت ثبت‌شده: <strong>{analyzedTurn.move}</strong></p>
                    <p>بهترین پیشنهاد موتور: <strong>{bestCandidate?.move_notation ?? "در دسترس نیست"}</strong></p>
                    {playedCandidate && bestCandidate ? (
                      <p>
                        {playedCandidate.rank === 1 ? "حرکت ثبت‌شده در رتبهٔ اول موتور قرار دارد." : `رتبهٔ حرکت ثبت‌شده: ${playedCandidate.rank} از ${analysis.result.moves.length} پیشنهاد`}
                        {" · "}
                        {playedCandidate.equity_kind === "Heuristic" ? "اختلاف امتیاز تقریبی" : "افت Equity"}:
                        {" "}
                        {Math.max(0, bestCandidate.engine_equity - playedCandidate.engine_equity).toFixed(3)}
                      </p>
                    ) : (
                      <p className="muted">حرکت ثبت‌شده در فهرست پیشنهادهای برتر موتور پیدا نشد؛ این موضوع به‌تنهایی به معنی غیرقانونی یا اشتباه قطعی بودن حرکت نیست.</p>
                    )}
                    <p className="muted">موتور: {analysis.result.engine_id} · عمق: {analysis.result.native_ply_label} · زمان: {analysis.result.elapsed_ms} ms</p>
                    <ol>
                      {analysis.result.moves.slice(0, 5).map((candidate) => (
                        <li key={candidate.rank}>{candidate.move_notation} — {candidate.equity_kind === "Heuristic" ? "رتبه‌بندی تقریبی" : candidate.engine_equity.toFixed(3)}</li>
                      ))}
                    </ol>
                  </div>
                )}
              </>
            )}
          </div>
        </div>
      </section>
    </div>
  );
};
