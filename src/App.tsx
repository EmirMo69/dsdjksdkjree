import { useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Board } from "./components/Board";
import { HintPanel } from "./components/HintPanel";
import {
  CheckerStep,
  EngineInfo,
  GameMode,
  HintAnalysisResult,
  MatchMwcInfo,
  MatchSnapshot,
  RolloutProfile,
  RolloutResult,
  SavedMatchSummary,
} from "./types/game";
import "./styles/app.css";

export function App() {
  const [uiMode, setUiMode] = useState<"simple" | "expert">("expert");
  const [tutorEnabled, setTutorEnabled] = useState(false);
  const [tutorWarning, setTutorWarning] = useState<{
    messageFa: string;
    pendingSteps: CheckerStep[];
  } | null>(null);
  const [snapshot, setSnapshot] = useState<MatchSnapshot | null>(null);
  const [mwcInfo, setMwcInfo] = useState<MatchMwcInfo | null>(null);
  const [savedList, setSavedList] = useState<SavedMatchSummary[]>([]);
  const [engineInfo, setEngineInfo] = useState<EngineInfo | null>(null);
  const [enginePathInput, setEnginePathInput] = useState("");
  const [hintResult, setHintResult] = useState<HintAnalysisResult | null>(null);
  const [isAnalyzing, setIsAnalyzing] = useState(false);
  const [lookaheadRolls, setLookaheadRolls] = useState(0);
  const [analysisError, setAnalysisError] = useState<string | null>(null);
  const [rolloutResult, setRolloutResult] = useState<RolloutResult | null>(null);
  const [isRollingOut, setIsRollingOut] = useState(false);
  const [xgidInput, setXgidInput] = useState("");
  const [errorMsg, setErrorMsg] = useState<string | null>(null);
  const [statusMsg, setStatusMsg] = useState<string | null>(null);
  const [matchLength, setMatchLength] = useState(5);

  const refresh = async () => {
    try {
      const snap = await invoke<MatchSnapshot>("get_match_snapshot");
      setSnapshot(snap);
      const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
      setSavedList(list);
      const eng = await invoke<EngineInfo>("get_engine_info");
      setEngineInfo(eng);
      setEnginePathInput(eng.executable_path ?? "");
      const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
      setMwcInfo(mwc);
      setErrorMsg(null);
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  useEffect(() => {
    refresh();
  }, []);

  const runAction = async (cmd: string, args?: Record<string, unknown>, msg?: string) => {
    try {
      const snap = await invoke<MatchSnapshot>(cmd, args);
      setSnapshot(snap);
      const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
      setMwcInfo(mwc);
      setHintResult(null);
      setRolloutResult(null);
      setTutorWarning(null);
      setAnalysisError(null);
      setErrorMsg(null);
      if (msg) setStatusMsg(msg);
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  const handleSaveEnginePath = async () => {
    try {
      const info = await invoke<EngineInfo>("set_engine_path", { path: enginePathInput });
      setEngineInfo(info);
      setAnalysisError(null);
      setStatusMsg(info.capabilities.is_ready ? "Engine connected." : "Engine path saved (not ready).");
    } catch (e) {
      setAnalysisError(String(e));
    }
  };

  const handleAnalyze = async () => {
    setIsAnalyzing(true);
    setAnalysisError(null);
    try {
      const res = await invoke<HintAnalysisResult>("analyze_current_hint", { lookaheadRolls });
      setHintResult(res);
    } catch (e) {
      setAnalysisError(String(e));
    } finally {
      setIsAnalyzing(false);
    }
  };

  const handleCancelAnalysis = async () => {
    try {
      await invoke("cancel_engine_analysis");
    } catch (e) {
      setAnalysisError(String(e));
    }
  };

  const handleRunRollout = async (profile: RolloutProfile) => {
    setIsRollingOut(true);
    try {
      const res = await invoke<RolloutResult>("run_position_rollout", { profile, jobId: null });
      setRolloutResult(res);
    } catch (e) {
      setAnalysisError(String(e));
    } finally {
      setIsRollingOut(false);
    }
  };

  const handleCancelRollout = async () => {
    await invoke("cancel_rollout");
  };

  const stepsKey = (steps: CheckerStep[]) =>
    [...steps]
      .sort((a, b) => (a.from !== b.from ? a.from - b.from : a.to - b.to))
      .map((s) => `${s.from}/${s.to}`)
      .join(" ");

  const handlePlayMoveWithTutor = async (steps: CheckerStep[]) => {
    if (tutorEnabled && engineInfo?.capabilities.is_ready && snapshot) {
      try {
        const res = await invoke<HintAnalysisResult>("analyze_current_hint", { lookaheadRolls });
        setHintResult(res);
        const playedKey = stepsKey(steps);
        const played = res.moves.find((m) =>
          m.steps && m.steps.length > 0 ? stepsKey(m.steps) === playedKey : false
        );
        const best = res.moves[0];
        if (
          played &&
          best &&
          best.steps &&
          best.steps.length > 0 &&
          stepsKey(best.steps) !== playedKey &&
          best.engine_equity - played.engine_equity >= 0.08
        ) {
          const loss = best.engine_equity - played.engine_equity;
          const faMsg = await invoke<string>("explain_move_persian", {
            playedSteps: steps,
            bestSteps: best.steps,
            equityLoss: loss,
          });
          setTutorWarning({ messageFa: faMsg, pendingSteps: steps });
          return;
        }
      } catch {
        // If engine fails, allow move to proceed offline
      }
    }
    await runAction("apply_move", { steps });
  };

  const handleSave = async () => {
    try {
      const id = await invoke<string>("save_current_match");
      setStatusMsg(`Match saved to SQLite (ID: ${id.slice(0, 8)}...)`);
      const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
      setSavedList(list);
      setErrorMsg(null);
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  if (!snapshot) {
    return <div className="loading">Loading Backgammon Studio (Phase 1)...</div>;
  }

  const { state, xgid, pip_white, pip_black, can_double, legal_moves } = snapshot;

  return (
    <div className="app-shell">
      <header className="topbar">
        <div className="brand">
          <h1>Backgammon Studio</h1>
          <span className="badge">Windows MVP v0.1.0</span>
          <button
            className="btn-small"
            onClick={() => setUiMode(uiMode === "expert" ? "simple" : "expert")}
          >
            {uiMode === "expert" ? "Switch to Simple Mode" : "Switch to Expert Mode"}
          </button>
          <label className="tutor-toggle">
            <input
              type="checkbox"
              checked={tutorEnabled}
              onChange={(e) => setTutorEnabled(e.target.checked)}
            />
            Tutor Mode
          </label>
        </div>
        <div className="mode-controls">
          <button onClick={() => runAction("new_match", { mode: "FreePlay" as GameMode, targetScore: 0, jacoby: false, beaver: false }, "Started Free Play")}>
            New Free Play
          </button>
          <div className="match-group">
            <select value={matchLength} onChange={(e) => setMatchLength(Number(e.target.value))}>
              <option value={3}>3 pt</option>
              <option value={5}>5 pt</option>
              <option value={7}>7 pt</option>
              <option value={11}>11 pt</option>
            </select>
            <button onClick={() => runAction("new_match", { mode: "MatchPlay" as GameMode, targetScore: matchLength, jacoby: false, beaver: false }, `Started ${matchLength}-pt Match`)}>
              New Match
            </button>
          </div>
          <button onClick={() => runAction("new_match", { mode: "MoneyGame" as GameMode, targetScore: 0, jacoby: true, beaver: true }, "Started Money Game (Jacoby + Beaver)")}>
            New Money Game
          </button>
          <button className="btn-accent" onClick={handleSave}>Save Game</button>
        </div>
      </header>

      {errorMsg && <div className="alert alert-error">{errorMsg}</div>}
      {statusMsg && <div className="alert alert-info">{statusMsg}</div>}

      <main className="main-grid">
        <section className="board-section">
          <div className="hud-bar">
            <div>
              <strong>Turn:</strong> {state.turn} | <strong>Phase:</strong> {state.phase}
              {state.is_crawford && <span className="crawford-tag">CRAWFORD</span>}
            </div>
            <div>
              <strong>Score:</strong> White {state.score[0]} – {state.score[1]} Black
              {state.target_score > 0 ? ` (to ${state.target_score})` : " (Unlimited)"}
            </div>
            <div>
              <strong>Cube:</strong> {state.cube.value}
              {state.cube.owner ? ` (${state.cube.owner})` : " (Center)"}
            </div>
            <div>
              <strong>Pips:</strong> W {pip_white} / B {pip_black}
              {mwcInfo && uiMode === "expert" && (
                <span className="mwc-tag" title={mwcInfo.source_note}>
                  {" "}
                  | <strong>MWC:</strong>{" "}
                  {mwcInfo.mwc_white !== null
                    ? `${(mwcInfo.mwc_white * 100).toFixed(1)}% (${mwcInfo.status})`
                    : `Unavailable (${mwcInfo.status})`}
                </span>
              )}
            </div>
          </div>

          {tutorWarning && (
            <div className="alert alert-warn" dir="rtl">
              <strong>هشدار Tutor:</strong> {tutorWarning.messageFa}
              <div style={{ marginTop: 6, display: "flex", gap: 8 }}>
                <button className="btn-small" onClick={() => setTutorWarning(null)}>
                  بازگشت و اصلاح حرکت
                </button>
                <button
                  className="btn-small btn-warn"
                  onClick={() => runAction("apply_move", { steps: tutorWarning.pendingSteps })}
                >
                  ثبت همین حرکت
                </button>
              </div>
            </div>
          )}

          <Board
            board={state.board}
            turn={state.turn}
            dice={state.dice}
            legalMoves={legal_moves}
            canInteract={state.phase === "NeedMove"}
            onPlayMove={handlePlayMoveWithTutor}
            onChangeDice={(d1, d2) => runAction("set_manual_dice", { d1, d2 })}
          />

          <div className="action-bar">
            {state.phase === "NeedRollOrDouble" && (
              <>
                <button className="btn-primary" onClick={() => runAction("roll_dice", { d1: null, d2: null })}>
                  Roll Dice
                </button>
                {can_double && (
                  <button className="btn-warn" onClick={() => runAction("offer_double")}>
                    Double ({state.cube.value * 2})
                  </button>
                )}
              </>
            )}

            {state.phase === "CubeOffered" && (
              <>
                <button className="btn-primary" onClick={() => runAction("respond_double", { take: true, isBeaver: false })}>
                  Take
                </button>
                <button className="btn-danger" onClick={() => runAction("respond_double", { take: false, isBeaver: false })}>
                  Pass
                </button>
                {state.beaver && state.cube.value < 32 && (
                  <button className="btn-warn" onClick={() => runAction("respond_double", { take: true, isBeaver: true })}>
                    Beaver ({state.cube.value * 4})
                  </button>
                )}
              </>
            )}

            {state.phase === "NeedMove" && state.dice && (
              <div className="dice-display">
                Click checker &amp; destination, pick a legal move, or click a die on the board to adjust.
              </div>
            )}

            {state.phase === "GameOver" && (
              <button className="btn-primary" onClick={() => runAction("start_next_game")}>
                Start Next Game
              </button>
            )}
          </div>
        </section>

        <aside className="sidebar">
          <HintPanel
            uiMode={uiMode}
            engineInfo={engineInfo}
            enginePathInput={enginePathInput}
            onEnginePathInputChange={setEnginePathInput}
            onSaveEnginePath={handleSaveEnginePath}
            hintResult={hintResult}
            isAnalyzing={isAnalyzing}
            canAnalyze={state.phase === "NeedMove" && state.dice !== null}
            lookaheadRolls={lookaheadRolls}
            onLookaheadChange={setLookaheadRolls}
            onAnalyze={handleAnalyze}
            onCancel={handleCancelAnalysis}
            analysisError={analysisError}
            rolloutResult={rolloutResult}
            isRollingOut={isRollingOut}
            onRunRollout={handleRunRollout}
            onCancelRollout={handleCancelRollout}
          />

          <div className="panel">
            <h3>Legal Moves ({legal_moves.length})</h3>
            <div className="scroll-list">
              {legal_moves.map((m, idx) => (
                <button
                  key={idx}
                  className="move-option"
                  onClick={() => runAction("apply_move", { steps: m.steps })}
                >
                  {m.steps.map((s) => `${s.from === 25 ? "bar" : s.from}/${s.to === 0 ? "off" : s.to}${s.hit ? "*" : ""}`).join(" ")}
                </button>
              ))}
            </div>
          </div>

          <div className="panel">
            <h3>XGID</h3>
            <code className="xgid-box">{xgid}</code>
            <div className="xgid-load">
              <input
                type="text"
                placeholder="Paste XGID=..."
                value={xgidInput}
                onChange={(e) => setXgidInput(e.target.value)}
              />
              <button onClick={() => runAction("load_xgid_position", { xgid: xgidInput }, "Loaded XGID position")}>
                Load
              </button>
            </div>
          </div>

          <div className="panel">
            <h3>Saved Matches ({savedList.length})</h3>
            <div className="scroll-list">
              {savedList.map((item) => (
                <button
                  key={item.id}
                  className="move-option"
                  onClick={() => runAction("load_saved_match", { id: item.id }, "Loaded saved match")}
                >
                  {item.mode} ({item.score_white}-{item.score_black}) • G{item.game_number}
                </button>
              ))}
            </div>
          </div>
        </aside>
      </main>
    </div>
  );
}

export default App;
