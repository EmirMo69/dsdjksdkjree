import { useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Board } from "./components/Board";
import { HintPanel } from "./components/HintPanel";
import { applyStepSequence, boardsEqual } from "./utils/legalStepMatcher";
import {
  playBlockedSound,
  playCubeDropSound,
  playCubeOfferSound,
  playCubeTakeSound,
  playDiceSound,
  playGameEndSound,
  setSoundEnabled,
} from "./utils/sound";
import {
  CheckerStep,
  EngineInfo,
  GameMode,
  HintAnalysisResult,
  MatchMwcInfo,
  MatchSnapshot,
  ResumeGamePayload,
  ResumePromptInfo,
  RolloutProfile,
  RolloutResult,
  SavedMatchSummary,
} from "./types/game";
import "./styles/app.css";

export function App() {
  const [uiMode, setUiMode] = useState<"simple" | "expert">("expert");
  const [vsComputer, setVsComputer] = useState(true);
  const [soundOn, setSoundOn] = useState(true);
  const [autoSaveError, setAutoSaveError] = useState<string | null>(null);
  const [resumePrompt, setResumePrompt] = useState<ResumePromptInfo | null>(null);
  const [restoredPendingSteps, setRestoredPendingSteps] = useState<CheckerStep[]>([]);
  const [restoredDiceSwapped, setRestoredDiceSwapped] = useState(false);
  const [isAiThinking, setIsAiThinking] = useState(false);
  const aiRunningRef = useRef(false);
  const [aiPendingSteps, setAiPendingSteps] = useState<CheckerStep[]>([]);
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
  const [showMatchMenu, setShowMatchMenu] = useState(false);
  const [sidebarTab, setSidebarTab] = useState<"moves" | "legal" | "saved">("moves");

  const refresh = async () => {
    try {
      try {
        const resumable = await invoke<ResumePromptInfo | null>("check_resumable_game");
        if (resumable) {
          setResumePrompt(resumable);
        }
      } catch (autoErr) {
        setAutoSaveError(
          `خطا در خواندن بازی ذخیره‌شده قبلی (${String(autoErr)}). برنامه با بازی جدید باز شد و بازی‌های قبلی در Saved محفوظ هستند.`
        );
      }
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

  const syncUiAutoSave = async (
    pendingSteps: CheckerStep[],
    diceSwapped: boolean,
    nextVsComputer = vsComputer
  ) => {
    try {
      await invoke("sync_ui_autosave", {
        pendingSteps,
        diceSwapped,
        vsComputer: nextVsComputer,
      });
      setAutoSaveError(null);
    } catch (e) {
      setAutoSaveError(`خطا در ذخیره خودکار: ${String(e)}`);
    }
  };

  const handleResumePreviousGame = async () => {
    try {
      const payload = await invoke<ResumeGamePayload>("resume_previous_game");
      setRestoredPendingSteps(payload.pending_steps);
      setRestoredDiceSwapped(payload.dice_swapped);
      setVsComputer(payload.vs_computer);
      setSnapshot(payload.snapshot);
      const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
      setMwcInfo(mwc);
      setResumePrompt(null);
      setAutoSaveError(null);
      setStatusMsg("بازی قبلی با موفقیت بازیابی شد.");
    } catch (e) {
      setErrorMsg(String(e));
      setResumePrompt(null);
    }
  };

  const handleStartFreshFromPrompt = async () => {
    try {
      const snap = await invoke<MatchSnapshot>("discard_autosave_and_start_new");
      setRestoredPendingSteps([]);
      setRestoredDiceSwapped(false);
      setSnapshot(snap);
      const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
      setSavedList(list);
      const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
      setMwcInfo(mwc);
      setResumePrompt(null);
      setAutoSaveError(null);
      setStatusMsg("بازی جدید شروع شد (بازی قبلی در لیست Saved ذخیره ماند).");
    } catch (e) {
      setErrorMsg(String(e));
      setResumePrompt(null);
    }
  };

  useEffect(() => {
    refresh();
  }, []);

  // Automatically re-roll when OpeningRoll lands on equal dice after a brief visual pause
  useEffect(() => {
    if (!snapshot || resumePrompt !== null) return;
    const { phase, dice } = snapshot.state;
    if (phase !== "OpeningRoll" || !dice || dice.d1 !== dice.d2) return;

    const timer = setTimeout(() => {
      runAction("roll_opening_dice");
    }, 700);
    return () => clearTimeout(timer);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [snapshot, resumePrompt]);

  const handleRollResultFeedback = (snap: MatchSnapshot) => {
    playDiceSound();
    const last = snap.state.move_history[snap.state.move_history.length - 1];
    if (last && last.action_type === "pass_no_legal_move" && last.dice) {
      playBlockedSound();
    }
  };

  useEffect(() => {
    if (!vsComputer || !snapshot || aiRunningRef.current || resumePrompt !== null) return;
    const { turn, phase, cube } = snapshot.state;
    const activeDecisionPlayer =
      phase === "CubeOffered" ? (cube.offered_by === "White" ? "Black" : "White") : turn;
    if (
      activeDecisionPlayer !== "Black" ||
      phase === "OpeningRoll" ||
      phase === "GameOver" ||
      phase === "MatchOver"
    ) {
      return;
    }

    let cancelled = false;
    const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

    const runStepByStepAi = async () => {
      aiRunningRef.current = true;
      setIsAiThinking(true);
      try {
        if (phase === "CubeOffered") {
          await sleep(600);
          if (cancelled) return;
          const nextSnap = await invoke<MatchSnapshot>("play_ai_turn");
          if (!cancelled) {
            if (nextSnap.state.phase === "GameOver" || nextSnap.state.phase === "MatchOver") {
              playCubeDropSound();
              if (nextSnap.state.last_game_winner) {
                playGameEndSound(
                  nextSnap.state.last_game_winner[0] === "White",
                  nextSnap.state.phase === "MatchOver"
                );
              }
            } else {
              playCubeTakeSound();
            }
            setSnapshot(nextSnap);
          }
          return;
        }

        if (phase === "NeedRollOrDouble") {
          await sleep(180);
          if (cancelled) return;
          const rolledSnap = await invoke<MatchSnapshot>("roll_dice", { d1: null, d2: null });
          if (!cancelled) {
            handleRollResultFeedback(rolledSnap);
            setSnapshot(rolledSnap);
            setHintResult(null);
          }
          return;
        }

        if (phase === "NeedMove") {
          await sleep(200);
          if (cancelled) return;
          const aiSteps = await invoke<CheckerStep[] | null>("get_ai_best_move");
          if (cancelled || !aiSteps || aiSteps.length === 0) return;

          setAiPendingSteps([]);
          for (let i = 0; i < aiSteps.length; i++) {
            if (cancelled) return;
            setAiPendingSteps(aiSteps.slice(0, i + 1));
            await sleep(260);
          }
          await sleep(160);
          if (cancelled) return;

          const finalSnap = await invoke<MatchSnapshot>("apply_move", { steps: aiSteps });
          if (!cancelled) {
            if (
              (finalSnap.state.phase === "GameOver" || finalSnap.state.phase === "MatchOver") &&
              finalSnap.state.last_game_winner
            ) {
              playGameEndSound(
                finalSnap.state.last_game_winner[0] === "White",
                finalSnap.state.phase === "MatchOver"
              );
            }
            setAiPendingSteps([]);
            setSnapshot(finalSnap);
            const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
            if (!cancelled) setMwcInfo(mwc);
          }
        }
      } catch (e) {
        if (!cancelled) setErrorMsg(String(e));
      } finally {
        aiRunningRef.current = false;
        setAiPendingSteps([]);
        setIsAiThinking(false);
      }
    };

    runStepByStepAi();
    return () => {
      cancelled = true;
      aiRunningRef.current = false;
    };
  }, [vsComputer, snapshot, resumePrompt]);

  const runAction = async (
    cmd: string,
    args?: Record<string, unknown>,
    msg?: string
  ): Promise<boolean> => {
    try {
      setRestoredPendingSteps([]);
      setRestoredDiceSwapped(false);
      const snap = await invoke<MatchSnapshot>(cmd, args);
      if (cmd === "roll_dice" || cmd === "roll_opening_dice") {
        handleRollResultFeedback(snap);
        if (cmd === "roll_opening_dice" && snap.state.dice) {
          const { d1, d2 } = snap.state.dice;
          if (snap.state.phase === "OpeningRoll") {
            msg = `Opening roll tie (${d1} vs ${d2})! Both players must roll again.`;
          } else {
            const starter =
              snap.state.turn === "White"
                ? "White"
                : vsComputer
                  ? "Computer (Black)"
                  : "Black";
            msg = `Opening roll: White ${d1} vs Black ${d2} — ${starter} starts!`;
          }
        }
      } else if (cmd === "offer_double") {
        playCubeOfferSound();
      } else if (cmd === "respond_double") {
        if (args?.take) {
          playCubeTakeSound();
        } else {
          playCubeDropSound();
        }
      }
      if (
        (snap.state.phase === "GameOver" || snap.state.phase === "MatchOver") &&
        snap.state.last_game_winner
      ) {
        playGameEndSound(
          snap.state.last_game_winner[0] === "White",
          snap.state.phase === "MatchOver"
        );
      }
      setSnapshot(snap);
      if (cmd === "new_match") {
        const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
        setSavedList(list);
      }
      const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
      setMwcInfo(mwc);
      setHintResult(null);
      setRolloutResult(null);
      setTutorWarning(null);
      setAnalysisError(null);
      setErrorMsg(null);
      if (msg) setStatusMsg(msg);
      return true;
    } catch (e) {
      setErrorMsg(String(e));
      (window as unknown as Record<string, unknown>).__BG_LAST_BACKEND_ERROR__ = {
        cmd,
        args,
        error: String(e),
      };
      return false;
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

  const handlePlayMoveWithTutor = async (steps: CheckerStep[]): Promise<boolean> => {
    if (tutorEnabled && engineInfo?.capabilities.is_ready && snapshot) {
      try {
        const res = await invoke<HintAnalysisResult>("analyze_current_hint", { lookaheadRolls });
        setHintResult(res);
        const playedKey = stepsKey(steps);
        const playedBoard = applyStepSequence(snapshot.state.board, snapshot.state.turn, steps);
        const played = res.moves.find((m) =>
          m.steps && m.steps.length > 0
            ? boardsEqual(
                playedBoard,
                applyStepSequence(snapshot.state.board, snapshot.state.turn, m.steps)
              ) || stepsKey(m.steps) === playedKey
            : false
        );
        const best = res.moves[0];
        const bestDiffers =
          best && best.steps && best.steps.length > 0
            ? !boardsEqual(
                playedBoard,
                applyStepSequence(snapshot.state.board, snapshot.state.turn, best.steps)
              ) && stepsKey(best.steps) !== playedKey
            : false;
        if (
          played &&
          best &&
          best.steps &&
          bestDiffers &&
          best.engine_equity - played.engine_equity >= 0.08
        ) {
          const loss = best.engine_equity - played.engine_equity;
          const faMsg = await invoke<string>("explain_move_persian", {
            playedSteps: steps,
            bestSteps: best.steps,
            equityLoss: loss,
          });
          setTutorWarning({ messageFa: faMsg, pendingSteps: steps });
          return false;
        }
      } catch {
        // If engine fails, allow move to proceed offline
      }
    }
    return runAction("apply_move", { steps });
  };

  const handleSave = async () => {
    try {
      const id = await invoke<string>("save_current_match");
      setStatusMsg(`Match saved (ID: ${id.slice(0, 8)}...)`);
      const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
      setSavedList(list);
      setErrorMsg(null);
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  if (!snapshot) {
    return <div className="loading">Loading Backgammon Studio...</div>;
  }

  const { state, xgid, ogid, pip_white, pip_black, can_double, legal_moves } = snapshot;
  const targetLabel = state.target_score > 0 ? `${state.target_score} pt` : "Unlimited";
  const activeDecisionPlayer =
    state.phase === "CubeOffered"
      ? state.cube.offered_by === "White"
        ? "Black"
        : "White"
      : state.turn;

  const formatSteps = (steps: CheckerStep[]) =>
    steps
      .map((s) => `${s.from === 25 ? "bar" : s.from}/${s.to === 0 ? "off" : s.to}${s.hit ? "*" : ""}`)
      .join(" ");

  return (
    <div className="app-shell">
      <header className="topbar">
        <div className="brand">
          <h1>Backgammon Studio</h1>
          <span className="badge">MVP v0.1.0</span>
          <button
            type="button"
            className="btn-small"
            onClick={() => setUiMode(uiMode === "expert" ? "simple" : "expert")}
          >
            {uiMode === "expert" ? "Simple Mode" : "Expert Mode"}
          </button>
        </div>

        <div className="mode-controls">
          <button
            type="button"
            className={`tutor-pill ${soundOn ? "tutor-pill-on" : ""}`}
            onClick={() => {
              const next = !soundOn;
              setSoundOn(next);
              setSoundEnabled(next);
            }}
            title="Toggle sound effects"
          >
            {soundOn ? "Sound ON" : "Sound OFF"}
          </button>
          <button
            type="button"
            className={`tutor-pill ${vsComputer ? "tutor-pill-on" : ""}`}
            onClick={() => {
              const next = !vsComputer;
              setVsComputer(next);
              syncUiAutoSave(restoredPendingSteps, restoredDiceSwapped, next);
            }}
            title="Toggle Computer opponent for Black"
          >
            {vsComputer ? "vs Computer" : "2-Player"}
          </button>
          <button
            type="button"
            className={`tutor-pill ${tutorEnabled ? "tutor-pill-on" : ""}`}
            onClick={() => setTutorEnabled((v) => !v)}
          >
            Tutor {tutorEnabled ? "ON" : "OFF"}
          </button>
          <button type="button" onClick={handleSave}>
            Save
          </button>
          <button
            type="button"
            className="btn-primary"
            onClick={() => setShowMatchMenu((v) => !v)}
          >
            + New Match
          </button>
        </div>
      </header>

      {showMatchMenu && (
        <div className="match-drawer">
          <button
            type="button"
            onClick={() => {
              runAction("new_match", { mode: "FreePlay" as GameMode, targetScore: 0, jacoby: false, beaver: false }, "Started Free Play");
              setShowMatchMenu(false);
            }}
          >
            Free Play
          </button>
          <div className="match-group">
            <select value={matchLength} onChange={(e) => setMatchLength(Number(e.target.value))}>
              <option value={3}>3 pt</option>
              <option value={5}>5 pt</option>
              <option value={7}>7 pt</option>
              <option value={11}>11 pt</option>
            </select>
            <button
              type="button"
              onClick={() => {
                runAction("new_match", { mode: "MatchPlay" as GameMode, targetScore: matchLength, jacoby: false, beaver: false }, `Started ${matchLength}-pt Match`);
                setShowMatchMenu(false);
              }}
            >
              Start Match
            </button>
          </div>
          <button
            type="button"
            onClick={() => {
              runAction("new_match", { mode: "MoneyGame" as GameMode, targetScore: 0, jacoby: true, beaver: true }, "Started Money Game (Jacoby + Beaver)");
              setShowMatchMenu(false);
            }}
          >
            Money Game (Jacoby + Beaver)
          </button>
        </div>
      )}

      {errorMsg && <div className="alert alert-error">{errorMsg}</div>}
      {autoSaveError && <div className="alert alert-error">{autoSaveError}</div>}
      {statusMsg && <div className="alert alert-info">{statusMsg}</div>}

      {resumePrompt && (
        <div className="resume-modal-backdrop" role="dialog" aria-modal="true" dir="rtl">
          <div className="resume-modal-card">
            <h3>بازی قبلی شما هنوز تمام نشده است.</h3>
            <p>آیا می‌خواهید بازی قبلی را ادامه دهید یا یک بازی جدید شروع کنید؟</p>
            <div className="resume-meta">
              <span>حالت: {resumePrompt.mode}</span>
              <span>•</span>
              <span>
                امتیاز: سفید {resumePrompt.score_white} – {resumePrompt.score_black} سیاه
                {resumePrompt.target_score > 0 ? ` (تا ${resumePrompt.target_score})` : ""}
              </span>
              <span>•</span>
              <span>دست {resumePrompt.game_number}</span>
            </div>
            <div className="resume-actions">
              <button
                type="button"
                className="btn-primary"
                onClick={handleResumePreviousGame}
              >
                ادامه بازی قبلی
              </button>
              <button type="button" onClick={handleStartFreshFromPrompt}>
                شروع بازی جدید
              </button>
            </div>
          </div>
        </div>
      )}

      <main className="main-grid">
        <section className="board-section">
          <div className="player-strip">
            <div className="player-id">
              <span className="player-score-big">
                {state.score[1]}
                <small>/{state.target_score > 0 ? state.target_score : "∞"}</small>
              </span>
              <span className={`turn-dot ${state.turn === "Black" ? "turn-dot-active" : ""}`} />
              <strong>{vsComputer ? "Computer (Black)" : "Black"}</strong>
              {isAiThinking && <span className="muted-inline">Thinking...</span>}
              <span className="muted-inline">Off: {state.board.off[1]}</span>
            </div>
            <div className="player-meta">
              {state.is_crawford && <span className="crawford-tag">CRAWFORD</span>}
              {mwcInfo && uiMode === "expert" && (
                <span className="mwc-tag" title={mwcInfo.source_note}>
                  MWC:{" "}
                  {mwcInfo.mwc_white !== null
                    ? `${(mwcInfo.mwc_white * 100).toFixed(1)}%`
                    : mwcInfo.status}
                </span>
              )}
            </div>
          </div>

          {tutorWarning && (
            <div className="alert alert-warn" dir="rtl">
              <strong>هشدار Tutor:</strong> {tutorWarning.messageFa}
              <div style={{ marginTop: 6, display: "flex", gap: 8 }}>
                <button type="button" className="btn-small" onClick={() => setTutorWarning(null)}>
                  بازگشت و اصلاح حرکت
                </button>
                <button
                  type="button"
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
            phase={state.phase}
            dice={state.dice}
            cube={state.cube}
            canDouble={can_double && state.phase !== "OpeningRoll"}
            beaverAllowed={state.beaver && state.cube.value < 32}
            pipWhite={pip_white}
            pipBlack={pip_black}
            legalMoves={legal_moves}
            bestArrowSteps={hintResult?.moves[0]?.steps ?? null}
            externalPendingSteps={aiPendingSteps}
            initialPendingSteps={restoredPendingSteps}
            initialDiceSwapped={restoredDiceSwapped}
            interactiveTurn={
              !vsComputer || state.phase === "OpeningRoll" || activeDecisionPlayer === "White"
            }
            lastGameWinner={state.last_game_winner}
            score={state.score}
            targetScore={state.target_score}
            vsComputer={vsComputer}
            onPlayMove={handlePlayMoveWithTutor}
            onPendingStateChange={(steps, swapped) => {
              setRestoredPendingSteps(steps);
              setRestoredDiceSwapped(swapped);
              syncUiAutoSave(steps, swapped, vsComputer);
            }}
            onChangeDice={(d1, d2) => runAction("set_manual_dice", { d1, d2 })}
            onRollDice={() =>
              state.phase === "OpeningRoll"
                ? runAction("roll_opening_dice")
                : runAction("roll_dice", { d1: null, d2: null })
            }
            onOfferDouble={() => runAction("offer_double")}
            onRespondDouble={(take, isBeaver) =>
              runAction("respond_double", { take, isBeaver })
            }
            onStartNextGame={() => runAction("start_next_game")}
            onNewMatch={() => setShowMatchMenu(true)}
          />

          <div className="player-strip">
            <div className="player-id">
              <span className="player-score-big">
                {state.score[0]}
                <small>/{state.target_score > 0 ? state.target_score : "∞"}</small>
              </span>
              <span className={`turn-dot ${state.turn === "White" ? "turn-dot-active" : ""}`} />
              <strong>White (You)</strong>
              <span className="muted-inline">Off: {state.board.off[0]}</span>
            </div>
            <div className="player-meta">
              <span className="muted-inline">
                Turn: <strong>{state.turn}</strong> • {state.phase}
              </span>
              {state.phase === "GameOver" && (
                <button
                  type="button"
                  className="btn-primary btn-small"
                  onClick={() => runAction("start_next_game")}
                >
                  Start Next Game
                </button>
              )}
            </div>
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

          <div className="score-strip-card">
            <span>White {state.score[0]}</span>
            <span className="muted-inline">{targetLabel}</span>
            <span>Black {state.score[1]}</span>
          </div>

          <div className="panel">
            <div className="tab-row">
              <button
                type="button"
                className={`tab-btn ${sidebarTab === "moves" ? "tab-active" : ""}`}
                onClick={() => setSidebarTab("moves")}
              >
                Moves ({state.move_history.length})
              </button>
              <button
                type="button"
                className={`tab-btn ${sidebarTab === "legal" ? "tab-active" : ""}`}
                onClick={() => setSidebarTab("legal")}
              >
                Legal ({legal_moves.length})
              </button>
              <button
                type="button"
                className={`tab-btn ${sidebarTab === "saved" ? "tab-active" : ""}`}
                onClick={() => setSidebarTab("saved")}
              >
                Saved / XGID
              </button>
            </div>

            {sidebarTab === "moves" && (
              <div className="scroll-list">
                {state.move_history.length === 0 ? (
                  <p className="muted">No moves played yet in Game {state.game_number}.</p>
                ) : (
                  state.move_history.map((rec, idx) => (
                    <div key={idx} className="move-log-row">
                      <span className="muted-inline">{rec.turn_index}.</span>
                      <span className="mono">
                        {rec.dice ? `${rec.dice.d1}${rec.dice.d2}` : rec.action_type}
                      </span>
                      <span className="mono">
                        {rec.steps.length > 0 ? formatSteps(rec.steps) : ""}
                      </span>
                    </div>
                  ))
                )}
              </div>
            )}

            {sidebarTab === "legal" && (
              <div className="scroll-list">
                {legal_moves.map((m, idx) => (
                  <button
                    type="button"
                    key={idx}
                    className="move-option"
                    onClick={() => handlePlayMoveWithTutor(m.steps)}
                  >
                    {formatSteps(m.steps)}
                  </button>
                ))}
              </div>
            )}

            {sidebarTab === "saved" && (
              <div className="saved-xgid-box">
                <code className="xgid-box">{xgid}</code>
                {ogid && <code className="xgid-box">OGID: {ogid}</code>}
                <div className="xgid-load">
                  <input
                    type="text"
                    placeholder="Paste XGID=... or OGID..."
                    value={xgidInput}
                    onChange={(e) => setXgidInput(e.target.value)}
                  />
                  <button
                    type="button"
                    onClick={() => {
                      const trimmed = xgidInput.trim();
                      if (trimmed.startsWith("XGID=")) {
                        runAction("load_xgid_position", { xgid: trimmed }, "Loaded XGID position");
                      } else {
                        runAction("load_ogid_position", { ogid: trimmed }, "Loaded OGID position");
                      }
                    }}
                  >
                    Load
                  </button>
                </div>
                <div className="scroll-list" style={{ marginTop: 8 }}>
                  {savedList.map((item) => (
                    <button
                      type="button"
                      key={item.id}
                      className="move-option"
                      onClick={() => runAction("load_saved_match", { id: item.id }, "Loaded saved match")}
                    >
                      {item.mode} ({item.score_white}-{item.score_black}) • G{item.game_number}
                    </button>
                  ))}
                </div>
              </div>
            )}
          </div>
        </aside>
      </main>
    </div>
  );
}

export default App;
