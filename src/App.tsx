import { useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Board } from "./components/Board";
import { HintPanel } from "./components/HintPanel";
import { applyStepSequence, boardsEqual } from "./utils/legalStepMatcher";
import { hedgeHogClient, HedgeHogStatus } from "./engine/hedgehogClient";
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
  Board as BoardType,
  CheckerStep,
  EngineInfo,
  EngineKind,
  GameMode,
  GameSummary,
  HintAnalysisResult,
  MatchMwcInfo,
  MatchSnapshot,
  Player,
  ResumeGamePayload,
  ResumePromptInfo,
  RolloutProfile,
  RolloutResult,
  SavedMatchSummary,
} from "./types/game";
import "./styles/app.css";

type TutorFeedbackGrade = "best" | "good" | "inaccuracy" | "mistake" | "blunder" | "unranked" | "heuristic";

interface TutorFeedback {
  player: Player;
  grade: TutorFeedbackGrade;
  playedMove: string;
  bestMove: string;
  equityLoss: number | null;
  engineLabel: string;
  explanation: string;
}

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
  const aiRunIdRef = useRef(0);
  const autoHintRunRef = useRef<string | null>(null);
  const autoHintPromiseRef = useRef<{ key: string; promise: Promise<HintAnalysisResult | null> } | null>(null);
  const [aiPendingSteps, setAiPendingSteps] = useState<CheckerStep[]>([]);
  const [tutorEnabled, setTutorEnabled] = useState(false);
  const [tutorWarning, setTutorWarning] = useState<{
    messageFa: string;
    pendingSteps: CheckerStep[];
    feedback: TutorFeedback;
  } | null>(null);
  const [tutorFeedback, setTutorFeedback] = useState<TutorFeedback | null>(null);
  const [feedbackExpanded, setFeedbackExpanded] = useState(false);
  const [snapshot, setSnapshot] = useState<MatchSnapshot | null>(null);
  const [mwcInfo, setMwcInfo] = useState<MatchMwcInfo | null>(null);
  const [savedList, setSavedList] = useState<SavedMatchSummary[]>([]);
  const [engineInfo, setEngineInfo] = useState<EngineInfo | null>(null);
  const [enginePathInput, setEnginePathInput] = useState("");
  const [hintResult, setHintResult] = useState<HintAnalysisResult | null>(null);
  const [selectedHintIdx, setSelectedHintIdx] = useState(0);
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
  const [replayIndex, setReplayIndex] = useState<number | null>(null);
  const [gameSummary, setGameSummary] = useState<GameSummary | null>(null);
  const [isSummarizing, setIsSummarizing] = useState(false);
  const [activeEngine, setActiveEngine] = useState<EngineKind>("auto");
  const [hedgeHogStatus, setHedgeHogStatus] = useState<HedgeHogStatus>({ ready: false });
  const [aiPace, setAiPace] = useState<"normal" | "fast" | "instant">(() => {
    try {
      const saved = window.localStorage?.getItem("bg_ai_pace");
      if (saved === "normal" || saved === "fast" || saved === "instant") return saved;
    } catch {
      // ignore
    }
    return "fast";
  });
  const [savedSearch, setSavedSearch] = useState("");
  const [undoTrigger, setUndoTrigger] = useState(0);
  const [ogxmExport, setOgxmExport] = useState<string | null>(null);

  const computePipCount = (b: BoardType, p: Player): number => {
    const pIdx = p === "White" ? 0 : 1;
    let pips = b.bar[pIdx] * 25;
    for (let pt = 1; pt <= 24; pt++) {
      const idx = p === "White" ? pt - 1 : 24 - pt;
      const val = p === "White" ? b.points[idx] : -b.points[idx];
      if (val > 0) pips += val * pt;
    }
    return pips;
  };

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
      try {
        const kind = await invoke<EngineKind>("get_active_engine_kind");
        setActiveEngine(kind);
      } catch {
        // default auto
      }
      hedgeHogClient.getStatus().then(setHedgeHogStatus).catch(() => {});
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

  // Keyboard shortcuts: Space = Roll/Opening, Z = Undo, Left/Right = Replay scrub, Escape = Live
  useEffect(() => {
    const handleKeyDown = (e: KeyboardEvent) => {
      const tag = (e.target as HTMLElement | null)?.tagName;
      if (tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT") return;
      if (!snapshot || resumePrompt !== null) return;

      if (e.key === " " || e.code === "Space") {
        if (replayIndex !== null) return;
        const { phase, turn } = snapshot.state;
        if (phase === "OpeningRoll") {
          e.preventDefault();
          runAction("roll_opening_dice");
        } else if (phase === "NeedRollOrDouble" && (!vsComputer || turn === "White")) {
          e.preventDefault();
          runAction("roll_dice", { d1: null, d2: null });
        }
      } else if ((e.key === "z" || e.key === "Z") && replayIndex === null) {
        if (snapshot.state.phase === "NeedMove") {
          e.preventDefault();
          setUndoTrigger((c) => c + 1);
        }
      } else if (e.key === "ArrowLeft") {
        const histLen = snapshot.state.move_history.length;
        if (histLen > 0) {
          e.preventDefault();
          setReplayIndex((cur) => (cur === null ? histLen - 1 : Math.max(0, cur - 1)));
        }
      } else if (e.key === "ArrowRight" && replayIndex !== null) {
        const histLen = snapshot.state.move_history.length;
        e.preventDefault();
        setReplayIndex((cur) => (cur === null || cur >= histLen - 1 ? null : cur + 1));
      } else if (e.key === "Escape" && replayIndex !== null) {
        e.preventDefault();
        setReplayIndex(null);
      }
    };
    window.addEventListener("keydown", handleKeyDown);
    return () => window.removeEventListener("keydown", handleKeyDown);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [snapshot, resumePrompt, replayIndex, vsComputer]);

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
    const myRunId = ++aiRunIdRef.current;
    const isCurrentRun = () => !cancelled && aiRunIdRef.current === myRunId;
    const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

    const runStepByStepAi = async () => {
      aiRunningRef.current = true;
      setIsAiThinking(true);
      try {
        if (phase === "CubeOffered") {
          await sleep(600);
          if (!isCurrentRun()) return;
          const nextSnap = await invoke<MatchSnapshot>("play_ai_turn");
          if (isCurrentRun()) {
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

        const pace =
          aiPace === "instant"
            ? { roll: 40, think: 40, step: 60, end: 40 }
            : aiPace === "normal"
              ? { roll: 380, think: 450, step: 480, end: 280 }
              : { roll: 180, think: 200, step: 260, end: 160 };

        if (phase === "NeedRollOrDouble") {
          await sleep(pace.roll);
          if (!isCurrentRun()) return;
          const rolledSnap = await invoke<MatchSnapshot>("roll_dice", { d1: null, d2: null });
          if (isCurrentRun()) {
            handleRollResultFeedback(rolledSnap);
            setSnapshot(rolledSnap);
            setHintResult(null);
          }
          return;
        }

        if (phase === "NeedMove") {
          await sleep(pace.think);
          if (!isCurrentRun()) return;
          const aiSteps = await invoke<CheckerStep[] | null>("get_ai_best_move");
          if (!isCurrentRun() || !aiSteps || aiSteps.length === 0) return;

          // Capture the engine ranking for this exact pre-move position. The result is
          // only shown after the computer's checker animation has completed.
          const tutorAnalysisPromise: Promise<HintAnalysisResult | null> = tutorEnabled
            ? invoke<HintAnalysisResult>("analyze_current_hint", { lookaheadRolls }).catch(() => null)
            : Promise.resolve(null);

          setAiPendingSteps([]);
          for (let i = 0; i < aiSteps.length; i++) {
            if (!isCurrentRun()) return;
            setAiPendingSteps(aiSteps.slice(0, i + 1));
            await sleep(pace.step);
          }
          await sleep(pace.end);
          if (!isCurrentRun()) return;

          const aiTutorAnalysis = await tutorAnalysisPromise;
          if (!isCurrentRun()) return;
          const aiTutorFeedback =
            tutorEnabled && aiTutorAnalysis && snapshot
              ? await createTutorFeedback(snapshot, aiSteps, aiTutorAnalysis)
              : null;

          const finalSnap = await invoke<MatchSnapshot>("apply_move", { steps: aiSteps });
          if (isCurrentRun()) {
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
            setHintResult(null);
            if (aiTutorFeedback) {
              setTutorFeedback(aiTutorFeedback);
              setFeedbackExpanded(false);
            }
            const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
            if (isCurrentRun()) setMwcInfo(mwc);
          }
        }
      } catch (e) {
        if (isCurrentRun()) setErrorMsg(String(e));
      } finally {
        if (aiRunIdRef.current === myRunId) {
          aiRunningRef.current = false;
          setAiPendingSteps([]);
          setIsAiThinking(false);
        }
      }
    };

    runStepByStepAi();
    return () => {
      cancelled = true;
      if (aiRunIdRef.current === myRunId) {
        aiRunningRef.current = false;
      }
    };
  }, [vsComputer, snapshot, resumePrompt, tutorEnabled, lookaheadRolls]);

  // Automatic Tutor hint for the human's decision turn. Computer moves are
  // deliberately excluded here so no guide arrows flash during AI animation.
  useEffect(() => {
    if (!tutorEnabled || !snapshot || replayIndex !== null) return;
    if (snapshot.state.phase !== "NeedMove" || !snapshot.state.dice) return;
    if (vsComputer && snapshot.state.turn !== "White") return;
    const key = [
      snapshot.state.id,
      snapshot.state.game_number,
      snapshot.state.turn_index,
      snapshot.state.turn,
      snapshot.state.dice.d1,
      snapshot.state.dice.d2
    ].join(":");
    if (autoHintRunRef.current === key || hintResult) return;
    autoHintRunRef.current = key;
    let cancelled = false;
    setIsAnalyzing(true);
    const promise = invoke<HintAnalysisResult>("analyze_current_hint", { lookaheadRolls })
      .catch((error) => {
        if (!cancelled) setAnalysisError(String(error));
        return null;
      });
    autoHintPromiseRef.current = { key, promise };
    promise
      .then((result) => {
        if (!cancelled && result) {
          setHintResult(result);
          setSelectedHintIdx(0);
        }
      })
      .finally(() => {
        if (!cancelled) setIsAnalyzing(false);
      });
    return () => {
      cancelled = true;
    };
  }, [tutorEnabled, snapshot, replayIndex, vsComputer, lookaheadRolls, hintResult]);

  const runAction = async (
    cmd: string,
    args?: Record<string, unknown>,
    msg?: string
  ): Promise<boolean> => {
    try {
      setRestoredPendingSteps([]);
      setRestoredDiceSwapped(false);
      if (cmd === "new_match") {
        aiRunIdRef.current += 1;
        aiRunningRef.current = false;
        setAiPendingSteps([]);
        setIsAiThinking(false);
        setIsAnalyzing(false);
        setIsRollingOut(false);
        invoke("cancel_engine_analysis").catch(() => {});
        invoke("cancel_rollout").catch(() => {});
      }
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
      if (["new_match", "load_saved_match", "load_xgid_position", "load_ogid_position", "import_ogxm"].includes(cmd)) {
        setTutorFeedback(null);
        setFeedbackExpanded(false);
      }
      setReplayIndex(null);
      setGameSummary(null);
      setOgxmExport(null);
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
      setSelectedHintIdx(0);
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

  const createTutorFeedback = async (
    before: MatchSnapshot,
    steps: CheckerStep[],
    result: HintAnalysisResult
  ): Promise<TutorFeedback | null> => {
    const best = result.moves[0];
    if (!best) return null;

    const playedBoard = applyStepSequence(before.state.board, before.state.turn, steps);
    const playedKey = stepsKey(steps);
    const played = result.moves.find((candidate) =>
      candidate.steps && candidate.steps.length > 0
        ? boardsEqual(
            playedBoard,
            applyStepSequence(before.state.board, before.state.turn, candidate.steps)
          ) || stepsKey(candidate.steps) === playedKey
        : false
    );
    const engineLabel = result.engine_id === "gnubg-external" ? "GNU Backgammon" : "Heuristic (ابتکاری)";
    const bestMove = best.move_notation;

    if (!played) {
      return {
        player: before.state.turn,
        grade: "unranked",
        playedMove: stepsKey(steps),
        bestMove,
        equityLoss: null,
        engineLabel,
        explanation:
          "حرکت انتخابی در فهرست گزینه‌های برگشتی موتور نیست. چون ارزیابی مستقیم این حرکت هنوز انجام نشده، اختلاف امتیاز و برچسب خطا را حدس نمی‌زنیم."
      };
    }

    const isBest =
      boardsEqual(playedBoard, applyStepSequence(before.state.board, before.state.turn, best.steps ?? [])) ||
      stepsKey(best.steps ?? []) === playedKey;
    const loss = Math.max(0, best.engine_equity - played.engine_equity);
    const isHeuristic = played.equity_kind === "Heuristic" || result.engine_id !== "gnubg-external";

    let grade: TutorFeedbackGrade;
    if (isHeuristic) {
      grade = "heuristic";
    } else if (isBest || loss < 0.02) {
      grade = isBest ? "best" : "good";
    } else if (loss < 0.04) {
      grade = "inaccuracy";
    } else if (loss < 0.08) {
      grade = "mistake";
    } else {
      grade = "blunder";
    }

    let explanation = isBest
      ? "حرکت شما با بهترین گزینه ثبت‌شده توسط موتور مطابقت دارد."
      : isHeuristic
        ? "این ارزیابی با موتور ابتکاری داخلی انجام شده و برای برچسب‌گذاری قطعی خطا یا محاسبه Equity حرفه‌ای کافی نیست."
        : loss < 0.02
          ? "حرکت شما به بهترین گزینه نزدیک است و اختلاف قابل‌توجهی در ارزیابی موتور ندارد."
          : "بهترین حرکت جایگزین را با حرکت انتخابی خود مقایسه کنید.";

    if (!isHeuristic && !isBest && loss >= 0.02 && best.steps?.length) {
      try {
        explanation = await invoke<string>("explain_move_persian", {
          playedSteps: steps,
          bestSteps: best.steps,
          equityLoss: loss
        });
      } catch {
        // Keep the factual fallback explanation if the explainer is unavailable.
      }
    }

    return {
      player: before.state.turn,
      grade,
      playedMove: played.move_notation,
      bestMove,
      equityLoss: isHeuristic ? null : loss,
      engineLabel,
      explanation
    };
  };

  const handlePlayMoveWithTutor = async (steps: CheckerStep[]): Promise<boolean> => {
    if (tutorEnabled && snapshot) {
      try {
        const before = snapshot;
        const hintKey = [
          before.state.id,
          before.state.game_number,
          before.state.turn_index,
          before.state.turn,
          before.state.dice?.d1 ?? 0,
          before.state.dice?.d2 ?? 0
        ].join(":");
        const pendingHint = autoHintPromiseRef.current?.key === hintKey
          ? autoHintPromiseRef.current.promise
          : invoke<HintAnalysisResult>("analyze_current_hint", { lookaheadRolls });
        const res = await pendingHint;
        if (!res) throw new Error("Tutor analysis is not available for this position.");
        setHintResult(res);
        const feedback = await createTutorFeedback(before, steps, res);
        const best = res.moves[0];
        const reliableEngine = res.engine_id === "gnubg-external" &&
          best?.equity_kind !== "Heuristic";
        if (reliableEngine && feedback?.grade === "blunder") {
          setTutorWarning({
            messageFa: feedback.explanation,
            pendingSteps: steps,
            feedback
          });
          return false;
        }
        const accepted = await runAction("apply_move", { steps });
        if (accepted && feedback) {
          setTutorFeedback(feedback);
          setFeedbackExpanded(false);
        }
        return accepted;
      } catch {
        // If engine fails, allow the move to proceed without a fabricated evaluation.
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
            onClick={() => {
              setTutorEnabled((v) => {
                const next = !v;
                if (!next) {
                  setHintResult(null);
                  autoHintRunRef.current = null;
                  autoHintPromiseRef.current = null;
                }
                return next;
              });
            }}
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
                  onClick={async () => {
                    const accepted = await runAction("apply_move", { steps: tutorWarning.pendingSteps });
                    if (accepted) {
                      setTutorFeedback(tutorWarning.feedback);
                      setFeedbackExpanded(false);
                    }
                  }}
                >
                  ثبت همین حرکت
                </button>
              </div>
            </div>
          )}

          {tutorFeedback && (
            <div className="panel tutor-feedback-panel" dir="rtl">
              <div className="tutor-feedback-heading">
                <strong>بازخورد مربی — {tutorFeedback.player === "White" ? "سفید" : "سیاه"}</strong>
                <span className={`tutor-grade tutor-grade-${tutorFeedback.grade}`}>
                  {{
                    best: "بهترین حرکت",
                    good: "حرکت خوب",
                    inaccuracy: "کم‌دقتی",
                    mistake: "اشتباه",
                    blunder: "اشتباه فاحش",
                    unranked: "ارزیابی ناقص",
                    heuristic: "ارزیابی تقریبی"
                  }[tutorFeedback.grade]}
                </span>
              </div>
              <div className="tutor-feedback-summary">
                <span>حرکت شما: <strong className="mono">{tutorFeedback.playedMove}</strong></span>
                <span>بهترین گزینه: <strong className="mono">{tutorFeedback.bestMove}</strong></span>
                {tutorFeedback.equityLoss !== null && (
                  <span>افت Equity: <strong>{tutorFeedback.equityLoss.toFixed(3)}</strong></span>
                )}
                <span className="muted">{tutorFeedback.engineLabel}</span>
              </div>
              <button
                type="button"
                className="btn-small"
                onClick={() => setFeedbackExpanded((expanded) => !expanded)}
              >
                {feedbackExpanded ? "بستن جزئیات" : "توضیح کامل"}
              </button>
              {feedbackExpanded && (
                <div className="tutor-feedback-details">
                  <p>{tutorFeedback.explanation}</p>
                  <p>این ارزیابی مربوط به موقعیت و تاس پیش از ثبت همین حرکت است.</p>
                  {tutorFeedback.equityLoss === null && (
                    <p>امتیاز خطا در این مورد ارائه نمی‌شود، چون داده کافی برای یک مقایسه عددی معتبر وجود ندارد.</p>
                  )}
                </div>
              )}
            </div>
          )}

          <Board
            matchId={state.id}
            board={replayIndex !== null && state.move_history[replayIndex] ? state.move_history[replayIndex].board_after : state.board}
            turn={replayIndex !== null && state.move_history[replayIndex] ? state.move_history[replayIndex].player : state.turn}
            phase={replayIndex !== null ? "NeedMove" : state.phase}
            dice={replayIndex !== null && state.move_history[replayIndex] ? state.move_history[replayIndex].dice : state.dice}
            cube={state.cube}
            canDouble={replayIndex === null && can_double && state.phase !== "OpeningRoll"}
            beaverAllowed={state.beaver && state.cube.value < 32}
            pipWhite={replayIndex !== null && state.move_history[replayIndex] ? computePipCount(state.move_history[replayIndex].board_after, "White") : pip_white}
            pipBlack={replayIndex !== null && state.move_history[replayIndex] ? computePipCount(state.move_history[replayIndex].board_after, "Black") : pip_black}
            legalMoves={replayIndex !== null ? [] : legal_moves}
            bestArrowSteps={
              replayIndex === null
                ? (hintResult?.moves[selectedHintIdx]?.steps ?? hintResult?.moves[0]?.steps ?? null)
                : null
            }
            externalPendingSteps={replayIndex !== null ? [] : aiPendingSteps}
            initialPendingSteps={replayIndex !== null ? [] : restoredPendingSteps}
            initialDiceSwapped={replayIndex !== null ? false : restoredDiceSwapped}
            interactiveTurn={
              replayIndex === null &&
              (!vsComputer || state.phase === "OpeningRoll" || activeDecisionPlayer === "White")
            }
            lastGameWinner={replayIndex !== null ? null : state.last_game_winner}
            score={state.score}
            targetScore={state.target_score}
            vsComputer={vsComputer}
            undoTrigger={undoTrigger}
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
            selectedMoveIdx={selectedHintIdx}
            onSelectMoveIdx={setSelectedHintIdx}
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
              <div>
                {state.move_history.length > 0 && (
                  <div className="replay-bar">
                    <span>
                      {replayIndex === null
                        ? "Live"
                        : `Replay #${state.move_history[replayIndex].turn_index} (G${state.move_history[replayIndex].game_number})`}
                    </span>
                    <div className="replay-btns">
                      <button
                        type="button"
                        className="btn-small"
                        onClick={() => setReplayIndex(0)}
                        title="First move"
                      >
                        |&lt;
                      </button>
                      <button
                        type="button"
                        className="btn-small"
                        onClick={() =>
                          setReplayIndex((cur) =>
                            cur === null ? state.move_history.length - 1 : Math.max(0, cur - 1)
                          )
                        }
                        title="Previous move (Left Arrow)"
                      >
                        &lt;
                      </button>
                      <button
                        type="button"
                        className="btn-small"
                        disabled={replayIndex === null}
                        onClick={() =>
                          setReplayIndex((cur) =>
                            cur === null || cur >= state.move_history.length - 1 ? null : cur + 1
                          )
                        }
                        title="Next move (Right Arrow)"
                      >
                        &gt;
                      </button>
                      <button
                        type="button"
                        className="btn-small"
                        disabled={replayIndex === null}
                        onClick={() => setReplayIndex(null)}
                        title="Return to Live (Esc)"
                      >
                        Live
                      </button>
                    </div>
                  </div>
                )}

                <div className="scroll-list">
                  {state.move_history.length === 0 ? (
                    <p className="muted">No moves played yet in Game {state.game_number}.</p>
                  ) : (
                    state.move_history.map((rec, idx) => (
                      <button
                        type="button"
                        key={idx}
                        className={`move-log-btn ${replayIndex === idx ? "move-log-active" : ""}`}
                        onClick={() => setReplayIndex(idx)}
                      >
                        <span className="muted-inline">{rec.turn_index}.</span>
                        <span className="mono">
                          {rec.dice ? `${rec.dice.d1}${rec.dice.d2}` : rec.action_type}
                        </span>
                        <span className="mono">
                          {rec.steps.length > 0 ? formatSteps(rec.steps) : ""}
                        </span>
                      </button>
                    ))
                  )}
                </div>

                {state.move_history.length > 0 && (
                  <div style={{ marginTop: 8 }}>
                    <button
                      type="button"
                      className="btn-small"
                      disabled={isSummarizing}
                      onClick={async () => {
                        setIsSummarizing(true);
                        try {
                          const summary = await invoke<GameSummary>("analyze_game_summary", {
                            gameNumber: state.game_number,
                          });
                          setGameSummary(summary);
                        } catch (e) {
                          setErrorMsg(String(e));
                        } finally {
                          setIsSummarizing(false);
                        }
                      }}
                    >
                      {isSummarizing ? "Analyzing PR..." : "Analyze Game (PR)"}
                    </button>
                    {gameSummary && (
                      <div className="pr-summary-box" data-testid="pr-summary-box">
                        <div>
                          <strong>PR:</strong>{" "}
                          {gameSummary.provisional_pr !== null
                            ? gameSummary.provisional_pr.toFixed(1)
                            : "N/A"}
                          {" • "}Decisions: {gameSummary.total_decisions}
                        </div>
                        <div>
                          Inaccuracies: {gameSummary.inaccuracies} • Mistakes: {gameSummary.mistakes} • Blunders: {gameSummary.blunders}
                        </div>
                        <div className="muted">{gameSummary.note}</div>
                      </div>
                    )}
                  </div>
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
                    placeholder="Paste XGID=..., OGID, or OGXM JSON..."
                    value={xgidInput}
                    onChange={(e) => setXgidInput(e.target.value)}
                  />
                  <button
                    type="button"
                    onClick={() => {
                      const trimmed = xgidInput.trim();
                      if (trimmed.startsWith("{")) {
                        runAction("import_ogxm", { ogxm: trimmed }, "Imported OGXM match");
                      } else if (trimmed.startsWith("XGID=")) {
                        runAction("load_xgid_position", { xgid: trimmed }, "Loaded XGID position");
                      } else {
                        runAction("load_ogid_position", { ogid: trimmed }, "Loaded OGID position");
                      }
                    }}
                  >
                    Load
                  </button>
                </div>

                <div className="settings-row">
                  <button
                    type="button"
                    className="btn-small"
                    onClick={async () => {
                      try {
                        const doc = await invoke<string>("export_ogxm");
                        setOgxmExport(doc);
                        await navigator.clipboard?.writeText(doc).catch(() => {});
                        setStatusMsg("Exported OGXM match.");
                      } catch (e) {
                        setErrorMsg(String(e));
                      }
                    }}
                  >
                    Export OGXM
                  </button>
                  <label>
                    AI Engine:{" "}
                    <select
                      value={activeEngine}
                      onChange={async (e) => {
                        const next = e.target.value as EngineKind;
                        setActiveEngine(next);
                        if (next !== "hedgehog") {
                          await invoke("set_active_engine_kind", { kind: next }).catch(() => {});
                        }
                      }}
                    >
                      <option value="auto">Auto (GNUbg/Heuristic)</option>
                      <option value="gnubg">GNUbg</option>
                      <option value="heuristic">Heuristic</option>
                      <option value="hedgehog">
                        HedgeHog WASM {hedgeHogStatus.ready ? "(Ready)" : "(Not Installed)"}
                      </option>
                    </select>
                  </label>
                  <label>
                    AI Pace:{" "}
                    <select
                      value={aiPace}
                      onChange={(e) => {
                        const next = e.target.value as "normal" | "fast" | "instant";
                        setAiPace(next);
                        try {
                          window.localStorage?.setItem("bg_ai_pace", next);
                        } catch {
                          // ignore
                        }
                      }}
                    >
                      <option value="fast">Fast</option>
                      <option value="normal">Normal</option>
                      <option value="instant">Instant</option>
                    </select>
                  </label>
                </div>

                {ogxmExport && (
                  <textarea
                    readOnly
                    rows={4}
                    value={ogxmExport}
                    style={{ width: "100%", marginTop: 6, fontSize: 10 }}
                  />
                )}

                <input
                  type="text"
                  placeholder="Search saved matches..."
                  value={savedSearch}
                  onChange={(e) => setSavedSearch(e.target.value)}
                  style={{ width: "100%", marginTop: 8 }}
                />

                <div className="scroll-list" style={{ marginTop: 6 }}>
                  {savedList
                    .filter((item) => {
                      const q = savedSearch.trim().toLowerCase();
                      if (!q) return true;
                      return (
                        item.mode.toLowerCase().includes(q) ||
                        item.id.toLowerCase().includes(q) ||
                        `${item.score_white}-${item.score_black}`.includes(q)
                      );
                    })
                    .map((item) => (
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
