import { useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Board } from "./components/Board";
import { HintPanel } from "./components/HintPanel";
import { TutorFeedbackDetails } from "./components/TutorFeedbackDetails";
import { GameSummaryDecisionList } from "./components/GameSummaryDecisionList";
import { findGameSummaryDecisionIndex } from "./engine/gameReview";
import { PracticePanel } from "./components/PracticePanel";
import { StudyPanel } from "./components/StudyPanel";
import { TranscribePanel } from "./components/TranscribePanel";
import { GuideModal } from "./components/GuideModal";
import { hedgeHog, hedgeHogSharded, HedgeHogModelId } from "./engine/hedgehog";
import { formatTutorErrorClass, formatTutorScoreLoss, topTutorCandidates } from "./engine/tutorMoves";
import { getTutorAnalysisEngine, getTutorPolicyAction, isTutorEvaluationCurrent, isTutorPositionCurrent } from "./engine/tutorPolicy";
import { getReplayCube } from "./engine/replayState";
import { getAnalysisPositionKey, isAnalysisPositionCurrent } from "./engine/analysisFreshness";
import { filterHintMovesByRemainingSteps } from "./engine/pendingMoveAnalysis";
import { shouldCancelHintsForUserMove, shouldDeferHintsUntilAiIdle } from "./engine/hintsScheduling";
import { DEFAULT_AI_STEP_DELAY_MS, INSTANT_AI_STEP_DELAY_MS, canHumanInteractWithBoard, canUseManualGameplayShortcut, createCancellableSleep, getAutoPlayStepWaitMs, getAutoPlayTiming, shouldAutoPlayStartAnotherGame } from "./engine/autoPlay";
import { DEFAULT_CHECKER_ANIMATION_DURATION_MS, clampCheckerAnimationDuration, parseCheckerAnimationDuration } from "./engine/boardAnimation";
import {
  answerPracticeCard,
  countDuePracticeCards,
  createPracticeCard,
  getPracticeQueue,
  loadPracticeCards,
  mergePracticeCards,
  savePracticeCards,
  PracticeAnswer,
  PracticeCard,
} from "./engine/practice";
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
  CubeResponseAdvice,
  EngineInfo,
  EngineKind,
  GameMode,
  GameSummary,
  HintAnalysisResult,
  MatchMwcInfo,
  MatchSnapshot,
  MatchState,
  MoveDecisionEvaluation,
  Player,
  ResumeGamePayload,
  ResumePromptInfo,
  RolloutProfile,
  RolloutResult,
  SavedMatchSummary,
} from "./types/game";
import "./styles/app.css";

export function App() {
  const [uiMode, setUiMode] = useState<"simple" | "expert">(() => {
    try { return window.localStorage?.getItem("bg_ui_mode") === "simple" ? "simple" : "expert"; }
    catch { return "expert"; }
  });
  const [vsComputer, setVsComputer] = useState(() => {
    try { return window.localStorage?.getItem("bg_vs_computer") !== "false"; }
    catch { return true; }
  });
  const [soundOn, setSoundOn] = useState(() => {
    try { return window.localStorage?.getItem("bg_sound_enabled") !== "false"; }
    catch { return true; }
  });
  const [autoSaveError, setAutoSaveError] = useState<string | null>(null);
  const [resumePrompt, setResumePrompt] = useState<ResumePromptInfo | null>(null);
  const [restoredPendingSteps, setRestoredPendingSteps] = useState<CheckerStep[]>([]);
  const restoredPendingStepsRef = useRef<CheckerStep[]>([]);
  restoredPendingStepsRef.current = restoredPendingSteps;
  const [restoredDiceSwapped, setRestoredDiceSwapped] = useState(false);
  const [isAiThinking, setIsAiThinking] = useState(false);
  const aiRunningRef = useRef(false);
  const aiRunIdRef = useRef(0);
  const [aiPendingSteps, setAiPendingSteps] = useState<CheckerStep[]>([]);
  const [tutorMode, setTutorMode] = useState<"hands_off" | "hints" | "tutor">(() => {
    try {
      const saved = window.localStorage?.getItem("bg_tutor_mode");
      if (saved === "hands_off" || saved === "hints" || saved === "tutor") return saved;
    } catch { /* use safe default */ }
    return "hands_off";
  });
  const [tutorWarning, setTutorWarning] = useState<{
    messageFa: string;
    pendingSteps: CheckerStep[];
    positionBefore: MatchState;
    committed: boolean;
  } | null>(null);
  const [pendingHint, setPendingHint] = useState<{
    positionBefore: MatchState;
    steps: CheckerStep[];
    positionOgid: string;
  } | null>(null);
  const [tutorFeedback, setTutorFeedback] = useState<MoveDecisionEvaluation | null>(null);
  const [cubeResponseAdvice, setCubeResponseAdvice] = useState<CubeResponseAdvice | null>(null);
  const [cubeAdviceLoading, setCubeAdviceLoading] = useState(false);
  const [cubeAdviceError, setCubeAdviceError] = useState<string | null>(null);
  const [isTutorAnalyzing, setIsTutorAnalyzing] = useState(false);
  const tutorRunIdRef = useRef(0);
  const lastBlockedSoundKeyRef = useRef<string | null>(null);
  const [snapshot, setSnapshot] = useState<MatchSnapshot | null>(null);
  const snapshotRef = useRef<MatchSnapshot | null>(null);
  snapshotRef.current = snapshot;
  const [mwcInfo, setMwcInfo] = useState<MatchMwcInfo | null>(null);
  const [savedList, setSavedList] = useState<SavedMatchSummary[]>([]);
  const [engineInfo, setEngineInfo] = useState<EngineInfo | null>(null);
  const [enginePathInput, setEnginePathInput] = useState("");
  const [hintResult, setHintResult] = useState<HintAnalysisResult | null>(null);
  const [hintResultPositionKey, setHintResultPositionKey] = useState<string | null>(null);
  const [selectedHintIdx, setSelectedHintIdx] = useState(0);
  const [isAnalyzing, setIsAnalyzing] = useState(false);
  const analysisRunIdRef = useRef(0);
  const [lookaheadRolls, setLookaheadRolls] = useState(() => {
    try {
      const saved = Number(window.localStorage?.getItem("bg_analysis_depth") ?? "0");
      return Number.isInteger(saved) && saved >= 0 && saved <= 2 ? saved : 0;
    } catch { return 0; }
  });
  const [analysisError, setAnalysisError] = useState<string | null>(null);
  const visibleHintResult = hintResult && isAnalysisPositionCurrent(hintResultPositionKey, snapshot, restoredPendingSteps) ? hintResult : null;
  const clearHintResult = () => {
    analysisRunIdRef.current += 1;
    setHintResult(null);
    setHintResultPositionKey(null);
    setSelectedHintIdx(0);
    setIsAnalyzing(false);
  };
  const [rolloutResult, setRolloutResult] = useState<RolloutResult | null>(null);
  const [isRollingOut, setIsRollingOut] = useState(false);
  const [rolloutTrials, setRolloutTrials] = useState(() => {
    try {
      const saved = Number(window.localStorage?.getItem("bg_rollout_trials") ?? "1000");
      return Number.isInteger(saved) && saved >= 100 && saved <= 10_000 ? saved : 1000;
    } catch { return 1000; }
  });
  const [rolloutJobId, setRolloutJobId] = useState<string | null>(null);
  const [rolloutLastProfile, setRolloutLastProfile] = useState<RolloutProfile | null>(null);
  const [xgidInput, setXgidInput] = useState("");
  const [errorMsg, setErrorMsg] = useState<string | null>(null);
  const [statusMsg, setStatusMsg] = useState<string | null>(null);
  const [matchLength, setMatchLength] = useState(5);
  const [cubeLimit, setCubeLimit] = useState(64);
  const [moneyJacoby, setMoneyJacoby] = useState(true);
  const [moneyBeaver, setMoneyBeaver] = useState(true);
  const [moneyRaccoon, setMoneyRaccoon] = useState(true);
  const [showMatchMenu, setShowMatchMenu] = useState(false);
  const [showSettings, setShowSettings] = useState(false);
  const [showGuide, setShowGuide] = useState(false);
  const [sidebarTab, setSidebarTab] = useState<"moves" | "legal" | "saved">("moves");
  const [historyGameFilter, setHistoryGameFilter] = useState<number | "all">("all");
  const [replayIndex, setReplayIndex] = useState<number | null>(null);
  const [replayBefore, setReplayBefore] = useState(false);
  const [replayBestSteps, setReplayBestSteps] = useState<CheckerStep[] | null>(null);
  const [gameSummary, setGameSummary] = useState<GameSummary | null>(null);
  const [gameSummaryGame, setGameSummaryGame] = useState<number | null>(null);
  const [practiceCards, setPracticeCards] = useState<PracticeCard[]>(() => loadPracticeCards(window.localStorage));
  const [practiceSession, setPracticeSession] = useState<PracticeCard[]>([]);
  const [showStudy, setShowStudy] = useState(false);
  const [studyPreviewSnapshot, setStudyPreviewSnapshot] = useState<MatchSnapshot | null>(null);
  const studyPreviewRequestRef = useRef(0);
  const [showTranscribe, setShowTranscribe] = useState(false);
  const [isSummarizing, setIsSummarizing] = useState(false);
  const [activeEngine, setActiveEngine] = useState<EngineKind>(() => {
    try {
      const saved = window.localStorage?.getItem("bg_active_engine");
      if (saved === "auto" || saved === "gnubg" || saved === "heuristic" || saved === "hedgehog") {
        return saved;
      }
    } catch {
      // Storage may be unavailable in restricted webviews; keep the safe default.
    }
    return "auto";
  });
  const [hedgehogModel, setHedgehogModel] = useState<HedgeHogModelId>(() => {
    try { return window.localStorage?.getItem("bg_hedgehog_model") === "aureus" ? "aureus" : "fox"; } catch { return "fox"; }
  });
  const [aiStepDelayMs, setAiStepDelayMs] = useState(() => {
    try {
      const saved = Number(window.localStorage?.getItem("bg_ai_step_delay_ms"));
      if (Number.isFinite(saved) && saved >= 80 && saved <= 2500) return saved;
      const legacy = window.localStorage?.getItem("bg_ai_pace");
      if (legacy === "normal") return 1000;
      if (legacy === "instant") return INSTANT_AI_STEP_DELAY_MS;
    } catch { /* use the learning-friendly default */ }
    return DEFAULT_AI_STEP_DELAY_MS;
  });
  const [checkerAnimationDurationMs, setCheckerAnimationDurationMs] = useState(() => {
    try { return parseCheckerAnimationDuration(window.localStorage?.getItem("bg_checker_animation_ms") ?? null); }
    catch { return DEFAULT_CHECKER_ANIMATION_DURATION_MS; }
  });
  const [autoPlay, setAutoPlay] = useState(false);
  const [autoPlayScope, setAutoPlayScope] = useState<"one_game" | "whole_match">(() => {
    try {
      return window.localStorage?.getItem("bg_auto_play_scope") === "whole_match" ? "whole_match" : "one_game";
    } catch { return "one_game"; }
  });
  const aiStepDelayRef = useRef(aiStepDelayMs);
  const checkerAnimationDurationRef = useRef(checkerAnimationDurationMs);
  const autoPlayScopeRef = useRef(autoPlayScope);
  useEffect(() => { aiStepDelayRef.current = aiStepDelayMs; }, [aiStepDelayMs]);
  useEffect(() => { checkerAnimationDurationRef.current = checkerAnimationDurationMs; }, [checkerAnimationDurationMs]);
  useEffect(() => { autoPlayScopeRef.current = autoPlayScope; }, [autoPlayScope]);
  const [savedSearch, setSavedSearch] = useState("");
  const [undoTrigger, setUndoTrigger] = useState(0);
  const [ogxmExport, setOgxmExport] = useState<string | null>(null);
  const [hedgehogOgxmProjection, setHedgehogOgxmProjection] = useState<string | null>(null);
  const ogxmFileInputRef = useRef<HTMLInputElement | null>(null);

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
        const saved = window.localStorage?.getItem("bg_active_engine");
        if (saved === "auto" || saved === "gnubg" || saved === "heuristic" || saved === "hedgehog") {
          setActiveEngine(saved);
          if (saved !== "hedgehog") {
            await invoke("set_active_engine_kind", { kind: saved });
          }
        } else {
          const kind = await invoke<EngineKind>("get_active_engine_kind");
          setActiveEngine(kind);
        }
      } catch {
        try {
          const kind = await invoke<EngineKind>("get_active_engine_kind");
          setActiveEngine(kind);
        } catch {
          // Keep the initialized safe default.
        }
      }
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
      tutorRunIdRef.current += 1;
      setTutorFeedback(null);
      restoredPendingStepsRef.current = payload.pending_steps;
      setRestoredPendingSteps(payload.pending_steps);
      setRestoredDiceSwapped(payload.dice_swapped);
      setVsComputer(payload.vs_computer);
      try { window.localStorage?.setItem("bg_vs_computer", String(payload.vs_computer)); } catch { /* session choice still applies */ }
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
      tutorRunIdRef.current += 1;
      setTutorFeedback(null);
      restoredPendingStepsRef.current = [];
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
    setSoundEnabled(soundOn);
  }, [soundOn]);

  useEffect(() => {
    refresh();
  }, []);

  // Keyboard shortcuts: Space = Roll/Opening, Z = Undo (both blocked during Auto-play); Left/Right = Replay scrub, Escape = Live
  useEffect(() => {
    const handleKeyDown = (e: KeyboardEvent) => {
      // A focused board handles Space itself; avoid running the global shortcut twice.
      if (e.defaultPrevented) return;
      const target = e.target as HTMLElement | null;
      const tag = target?.tagName;
      if (
        tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT" || tag === "BUTTON" ||
        target?.closest("button") || target?.isContentEditable || target?.closest("[contenteditable='true']")
      ) return;
      // Do not steal browser shortcuts such as Ctrl+R / Cmd+R.
      if (e.altKey || e.ctrlKey || e.metaKey) return;
      if (!snapshot || resumePrompt !== null) return;

      if (e.key === " " || e.code === "Space") {
        if (!canUseManualGameplayShortcut(autoPlay) || e.repeat || replayIndex !== null) return;
        const { phase, turn } = snapshot.state;
        if (phase === "OpeningRoll") {
          e.preventDefault();
          runAction("roll_opening_dice");
        } else if (phase === "NeedRollOrDouble" && (!vsComputer || turn === "White")) {
          e.preventDefault();
          runAction("roll_dice");
        }
      } else if ((e.key === "z" || e.key === "Z") && replayIndex === null) {
        if (!canUseManualGameplayShortcut(autoPlay)) return;
        if (snapshot.state.phase === "NeedMove") {
          e.preventDefault();
          setUndoTrigger((c) => c + 1);
        }
      } else if (e.key === "ArrowLeft") {
        const visible = snapshot.state.move_history
          .map((rec, index) => ({ rec, index }))
          .filter(({ rec }) => historyGameFilter === "all" || rec.game_number === historyGameFilter)
          .map(({ index }) => index);
        if (visible.length > 0) {
          e.preventDefault();
          const current = replayIndex === null ? visible.length : visible.indexOf(replayIndex);
          setReplayBefore(false);
          setReplayBestSteps(null);
          setReplayIndex(visible[Math.max(0, current - 1)]);
        }
      } else if (e.key === "ArrowRight" && replayIndex !== null) {
        const visible = snapshot.state.move_history
          .map((rec, index) => ({ rec, index }))
          .filter(({ rec }) => historyGameFilter === "all" || rec.game_number === historyGameFilter)
          .map(({ index }) => index);
        e.preventDefault();
        const current = visible.indexOf(replayIndex);
        setReplayBefore(false);
        setReplayBestSteps(null);
        setReplayIndex(current < 0 || current >= visible.length - 1 ? null : visible[current + 1]);
      } else if (e.key === "Escape" && replayIndex !== null) {
        e.preventDefault();
        setReplayBefore(false);
        setReplayBestSteps(null);
        setReplayIndex(null);
      }
    };
    window.addEventListener("keydown", handleKeyDown);
    return () => window.removeEventListener("keydown", handleKeyDown);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [snapshot, resumePrompt, replayIndex, vsComputer, autoPlay, historyGameFilter]);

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


  // Keep the live-AI worker pair warm while a computer game is active.
  // Optional Tutor/analysis work remains on the separate single-worker client.
  useEffect(() => {
    if (activeEngine !== "hedgehog" || (!vsComputer && !autoPlay)) {
      hedgeHogSharded.dispose();
      return;
    }
    void hedgeHogSharded.preloadModel(hedgehogModel).catch(() => {
      // The AI path falls back to its normal worker if preloading is unavailable.
    });
  }, [activeEngine, vsComputer, autoPlay, hedgehogModel]);

  // Tutor evaluates a computer's cube offer before the human chooses Take/Pass.
  // The backend binds the result to the exact pending offer and rejects stale analysis.
  useEffect(() => {
    const offer = snapshot?.state;
    const shouldAnalyze = Boolean(
      offer &&
      replayIndex === null &&
      tutorMode === "tutor" &&
      vsComputer &&
      offer.phase === "CubeOffered" &&
      offer.cube.offered_by === "Black"
    );
    if (!shouldAnalyze) {
      setCubeResponseAdvice(null);
      setCubeAdviceError(null);
      setCubeAdviceLoading(false);
      return;
    }

    let cancelled = false;
    setCubeResponseAdvice(null);
    setCubeAdviceError(null);
    setCubeAdviceLoading(true);
    invoke<CubeResponseAdvice>("get_cube_response_advice")
      .then((advice) => {
        if (!cancelled) setCubeResponseAdvice(advice);
      })
      .catch((error) => {
        if (!cancelled) setCubeAdviceError(String(error));
      })
      .finally(() => {
        if (!cancelled) setCubeAdviceLoading(false);
      });
    return () => { cancelled = true; };
  }, [snapshot, replayIndex, tutorMode, vsComputer]);

  // Deliberately do not run Tutor searches while the player is moving.
  // Analysis starts only after the player submits a move, avoiding background
  // engine load and keeping checker dragging/animation responsive.

  const handleRollResultFeedback = (snap: MatchSnapshot) => {
    playDiceSound();
    const last = snap.state.move_history[snap.state.move_history.length - 1];
    if (
      snap.state.phase === "NeedRollOrDouble" &&
      last &&
      last.action_type === "pass_no_legal_move" &&
      last.dice
    ) {
      setStatusMsg("");
      // A forced pass belongs to the whole roll, not to each individual die.
      // Guard against the same snapshot being reported twice by overlapping UI paths.
      const blockedKey = [
        last.game_number,
        last.turn_index,
        last.player,
        last.dice.d1,
        last.dice.d2,
      ].join(":");
      if (lastBlockedSoundKeyRef.current !== blockedKey) {
        lastBlockedSoundKeyRef.current = blockedKey;
        playBlockedSound();
      }
    } else {
      // A successful roll starts the next turn; don't leave the previous
      // forced-pass message visible throughout the opponent's move.
      setStatusMsg("");
    }
  };

  useEffect(() => {
    if ((!vsComputer && !autoPlay) || !snapshot || aiRunningRef.current || resumePrompt !== null || replayIndex !== null) return;
    const { turn, phase, cube, dice } = snapshot.state;
    // Equal opening dice are re-rolled by the dedicated tie handler below.
    // Do not race it with the Auto-play loop.
    if (phase === "OpeningRoll" && dice && dice.d1 === dice.d2) return;
    const activeDecisionPlayer =
      phase === "CubeOffered"
        ? (cube.offered_by === "White" ? "Black" : "White")
        : turn;
    if (
      (phase !== "GameOver" && phase !== "MatchOver" &&
        activeDecisionPlayer !== "Black" &&
        !(autoPlay && activeDecisionPlayer === "White")) ||
      (phase === "OpeningRoll" && !autoPlay)
    ) {
      return;
    }

    // A live HedgeHog turn must not wait behind an optional user analysis.
    // Terminating the current worker cancels its active WASM search; the AI
    // request below starts a fresh worker and keeps gameplay responsive.
    if (phase === "NeedMove" && activeDecisionPlayer === "Black" && activeEngine === "hedgehog") {
      hedgeHog.interrupt();
    }

    let cancelled = false;
    const myRunId = ++aiRunIdRef.current;
    const aiSleep = createCancellableSleep();
    const sleep = aiSleep.sleep;

    const runStepByStepAi = async () => {
      aiRunningRef.current = true;
      setIsAiThinking(true);
      try {
        const pace = getAutoPlayTiming(aiStepDelayRef.current);
        if (phase === "MatchOver") {
          setAutoPlay(false);
          return;
        }
        if (phase === "GameOver") {
          if (!autoPlay || !shouldAutoPlayStartAnotherGame(phase, autoPlayScopeRef.current)) {
            setAutoPlay(false);
            return;
          }
          await sleep(Math.max(500, pace.step));
          if (cancelled) return;
          const nextSnap = await invoke<MatchSnapshot>("start_next_game");
          if (!cancelled) {
            setSnapshot(nextSnap);
          }
          return;
        }
        if (phase === "OpeningRoll") {
          await sleep(pace.roll);
          if (cancelled) return;
          const openingSnap = await invoke<MatchSnapshot>("roll_opening_dice");
          if (!cancelled) {
            handleRollResultFeedback(openingSnap);
            setSnapshot(openingSnap);
          }
          return;
        }
        if (phase === "CubeOffered") {
          await sleep(pace.decision);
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
          await sleep(pace.roll);
          if (cancelled) return;

          // Check the cube only.
          // HedgeHog can evaluate standard pre-roll cube decisions locally.
          // Jacoby/Beaver Money Games retain the verified GNUbg path.
          const requiresGnuBgCubeRules =
            snapshot.state.mode === "MoneyGame" &&
            (snapshot.state.jacoby || snapshot.state.beaver || snapshot.state.raccoon);
          let cubeSnap: MatchSnapshot;
          if (activeEngine === "hedgehog" && !requiresGnuBgCubeRules && snapshot.can_double) {
            try {
              if (!snapshot.ogid) throw new Error("Missing OGID for HedgeHog cube analysis.");
              const cubeOwner: "center" | "self" | "opponent" =
                snapshot.state.cube.owner === null
                  ? "center"
                  : snapshot.state.cube.owner === snapshot.state.turn
                    ? "self"
                    : "opponent";
              const scoreIndex = snapshot.state.turn === "White" ? 0 : 1;
              const matchLength = snapshot.state.mode === "MatchPlay" ? snapshot.state.target_score : 0;
              const cubeDecision = await hedgeHogSharded.getCubeDecision(
                snapshot.ogid,
                snapshot.state.cube.value,
                cubeOwner,
                matchLength,
                snapshot.state.score[scoreIndex],
                snapshot.state.score[1 - scoreIndex],
                2,
                snapshot.state.is_crawford,
                hedgehogModel,
                "high"
              );
              cubeSnap = await invoke<MatchSnapshot>("apply_ai_cube_decision_from_hedgehog", {
                expectedState: snapshot.state,
                shouldDouble: cubeDecision.shouldDouble,
                cubeDisabled: cubeDecision.cubeDisabled,
              });
            } catch (error) {
              if (cancelled) return;
              // Never stall the live turn if the local cube API is unavailable.
              // GNUbg remains the fallback.
              cubeSnap = await invoke<MatchSnapshot>("check_ai_cube");
            }
          } else {
            cubeSnap = await invoke<MatchSnapshot>("check_ai_cube");
          }
          if (cancelled) return;
          if (cubeSnap.state.phase === "CubeOffered") {
            playCubeOfferSound();
            setSnapshot(cubeSnap);
            setHintResult(null);
            setStatusMsg("رایانه پیشنهاد دوبرابر کردن مکعب را داده است.");
            return;
          }
          // If the position changed while GNUbg was evaluating, use the returned
          // snapshot and do not roll against a stale decision.
          if (
            cubeSnap.state.id !== snapshot.state.id ||
            cubeSnap.state.turn_index !== snapshot.state.turn_index ||
            cubeSnap.state.turn !== turn ||
            cubeSnap.state.phase !== "NeedRollOrDouble" ||
            cubeSnap.ogid !== snapshot.ogid
          ) {
            setSnapshot(cubeSnap);
            return;
          }

          // Revalidate and roll atomically in Rust. A cube offer, board
          // edit, turn change, or score change after analysis must not
          // allow this stale Auto-play cycle to roll the new position.
          const rolledSnap = await invoke<MatchSnapshot>("roll_ai_dice_if_unchanged", {
            expectedState: snapshot.state,
          });
          if (cancelled) return;
          const rollWasSkipped =
            rolledSnap.state.id === snapshot.state.id &&
            rolledSnap.state.turn_index === snapshot.state.turn_index &&
            rolledSnap.state.phase === "NeedRollOrDouble" &&
            rolledSnap.state.dice === null &&
            rolledSnap.ogid === snapshot.ogid;
          if (rollWasSkipped) {
            setSnapshot(rolledSnap);
            return;
          }
          handleRollResultFeedback(rolledSnap);
          setSnapshot(rolledSnap);
          setHintResult(null);
          return;
        }

        if (phase === "NeedMove") {
          await sleep(pace.think);
          if (cancelled) return;
          const aiSteps = activeEngine === "hedgehog"
            ? await (async () => {
                if (!snapshot.ogid || !snapshot.state.dice) {
                  throw new Error("HedgeHog به شناسه OGID و تاس‌های معتبر نیاز دارد.");
                }
                const candidates = await hedgeHogSharded.getMoves(
                  snapshot.ogid,
                  snapshot.state.dice.d1,
                  snapshot.state.dice.d2,
                  2,
                  undefined,
                  hedgehogModel,
                  "high"
                );
                const useMatchMwc = snapshot.state.mode === "MatchPlay";
                if (useMatchMwc && candidates.some((candidate) =>
                  !Number.isFinite(candidate.mwc) || candidate.mwc! < 0 || candidate.mwc! > 1
                )) {
                  throw new Error("HedgeHog برای انتخاب حرکت در این مسابقه MWC معتبر برنگرداند.");
                }
                // The worker returns generation order; always choose the top move in the correct currency.
                const best = topTutorCandidates(candidates, 1, useMatchMwc ? "mwc" : "equity")[0];
                if (!best) {
                  throw new Error("HedgeHog حرکتی برنگرداند.");
                }
                // Resolve by the engine's resulting position, not by guessing
                // point coordinates: this also handles bar entry and bearing off.
                return await invoke<CheckerStep[]>("resolve_hedgehog_move", {
                  positionBefore: snapshot.state,
                  resultingOgid: best.resulting_ogid,
                });
              })()
            : await invoke<CheckerStep[] | null>("get_ai_best_move");
          // An empty sequence is a valid forced pass. apply_move validates
          // it against the app's legal move generator and advances the turn.
          if (cancelled || !aiSteps) return;

          setAiPendingSteps([]);
          for (let i = 0; i < aiSteps.length; i++) {
            if (cancelled) return;
            const animationDurationForStep = checkerAnimationDurationRef.current;
            setAiPendingSteps(aiSteps.slice(0, i + 1));
            await sleep(getAutoPlayStepWaitMs(aiStepDelayRef.current, animationDurationForStep));
          }
          await sleep(pace.end);
          if (cancelled) return;

          const finalSnap = await invoke<MatchSnapshot>("apply_move", {
            steps: aiSteps,
            expectedState: snapshot.state,
          });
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
      aiSleep.cancel();
      if (aiRunIdRef.current === myRunId) {
        aiRunningRef.current = false;
      }
    };
  }, [vsComputer, autoPlay, snapshot, resumePrompt, replayIndex, tutorMode, activeEngine, hedgehogModel]);

  const runAction = async (
    cmd: string,
    args?: Record<string, unknown>,
    msg?: string,
    preserveTutorState = false
  ): Promise<boolean> => {
    try {
      if (cmd !== "save_current_match" && cmd !== "export_ogxm") {
        analysisRunIdRef.current += 1;
        setHintResult(null);
        setSelectedHintIdx(0);
        setIsAnalyzing(false);
      }
      restoredPendingStepsRef.current = [];
      setRestoredPendingSteps([]);
      setRestoredDiceSwapped(false);
      if (cmd === "new_match") {
        setPendingHint(null);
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
      // Most state changes invalidate older Tutor work. Hints deliberately
      // keeps its just-committed move evaluation alive to show the warning.
      if (!preserveTutorState) tutorRunIdRef.current += 1;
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
      setReplayIndex(null);
      setReplayBefore(false);
      setReplayBestSteps(null);
      setGameSummary(null);
      setGameSummaryGame(null);
      if (["new_match", "load_saved_match", "import_ogxm", "load_xgid_position", "load_ogid_position"].includes(cmd)) {
        setHistoryGameFilter("all");
      }
      setOgxmExport(null);
      setHedgehogOgxmProjection(null);
      if (cmd === "new_match") {
        const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
        setSavedList(list);
      }
      const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
      setMwcInfo(mwc);
      setHintResult(null);
      setRolloutResult(null);
      if (!preserveTutorState) setTutorWarning(null);
      setAnalysisError(null);
      setErrorMsg(null);
      if (msg && cmd !== "roll_opening_dice") setStatusMsg(msg);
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

  const startPracticeFromSummary = () => {
    if (!gameSummary || gameSummaryGame === null) return;
    const records = state.move_history.filter((record) => record.game_number === gameSummaryGame);
    const incoming: PracticeCard[] = [];
    for (const decision of gameSummary.decisions) {
      if (
        decision.is_forced ||
        decision.error_class === "None" ||
        decision.equity_loss_emg < 0.02 ||
        !decision.best_move ||
        !decision.played_move ||
        decision.best_move === decision.played_move
      ) continue;
      const record = records.find((item) => item.turn_index === decision.turn_index);
      if (!record?.board_before) continue;
      const kind = decision.is_cube_decision ? "cube" : "checker";
      if (kind === "checker" && !record.dice) continue;
      if (kind === "cube" && !record.cube_context_before) continue;
      const cubeContext = record.cube_context_before ?? null;
      const positionKey = JSON.stringify({
        board: record.board_before,
        dice: record.dice,
        cube: cubeContext,
        player: record.player,
      });
      incoming.push(createPracticeCard({
        positionKey,
        sourceMatchId: state.id,
        gameNumber: gameSummaryGame,
        turnIndex: decision.turn_index,
        player: decision.player,
        kind,
        bestAction: decision.best_move,
        playedAction: decision.played_move,
        equityLoss: decision.equity_loss_emg,
        errorClass: decision.error_class as "Inaccuracy" | "Mistake" | "Blunder",
        board: record.board_before,
        bestSteps: decision.best_steps ?? undefined,
        explanationFa: decision.explanation_fa ?? undefined,
        dice: record.dice,
        cubeContext,
        positionState: kind === "checker" && decision.best_steps?.length
          ? {
              ...state,
              board: record.board_before,
              turn: record.player,
              phase: "NeedMove",
              dice: record.dice,
              cube: cubeContext?.cube ?? { value: 1, owner: null, offered_by: null },
              score: cubeContext?.score ?? [0, 0],
              mode: cubeContext?.mode ?? state.mode,
              target_score: cubeContext?.target_score ?? state.target_score,
              is_crawford: cubeContext?.is_crawford ?? false,
              jacoby: cubeContext?.jacoby ?? state.jacoby,
              beaver: cubeContext?.beaver ?? state.beaver,
              move_history: [],
              last_game_winner: null,
            }
          : undefined,
        alternatives: [
          { action: decision.best_move, equityLoss: 0 },
          { action: decision.played_move, equityLoss: decision.equity_loss_emg },
        ],
      }));
    }
    const merged = mergePracticeCards(practiceCards, incoming);
    setPracticeCards(merged);
    savePracticeCards(window.localStorage, merged);
    const queue = getPracticeQueue(merged, Date.now(), 10);
    setPracticeSession(queue);
    if (queue.length === 0) {
      setStatusMsg("تمرین جدیدی برای این دست پیدا نشد؛ شاید همهٔ سؤال‌ها قبلاً تمرین شده یا موعد مرورشان نرسیده باشد.");
    }
  };

  const handleReplayPracticePosition = (card: PracticeCard) => {
    if (card.sourceMatchId !== state.id) {
      setErrorMsg("مسابقهٔ مبدأ این تمرین دیگر مسابقهٔ فعلی نیست؛ برای جلوگیری از نمایش موقعیت اشتباه، بازپخش انجام نشد.");
      return;
    }
    const recordIndex = state.move_history.findIndex((record) =>
      record.game_number === card.gameNumber &&
      record.turn_index === card.turnIndex &&
      record.board_before !== null &&
      record.board_before !== undefined
    );
    if (recordIndex < 0) {
      setErrorMsg("موقعیت پیش از حرکت در تاریخچه موجود نیست و امکان بازپخش دقیق آن وجود ندارد.");
      return;
    }
    setHistoryGameFilter(card.gameNumber);
    setSidebarTab("moves");
    setReplayBefore(true);
    setReplayBestSteps(card.bestSteps ?? null);
    setReplayIndex(recordIndex);
    setPracticeSession([]);
    setStatusMsg("موقعیت دقیق پیش از تصمیم انتخاب‌شده در تاریخچه نمایش داده شد؛ بازی اصلی تغییر نکرده است.");
  };

  const startDuePractice = () => {
    const queue = getPracticeQueue(practiceCards, Date.now(), 10);
    setPracticeSession(queue);
    if (queue.length === 0) setStatusMsg("امروز کارت تمرین سررسیدشده‌ای نداری.");
  };

  const handlePracticeAnswer = (card: PracticeCard, selectedAction: string): PracticeAnswer => {
    const result = answerPracticeCard(card, selectedAction);
    setPracticeCards((current) => {
      const updated = current.map((item) => item.id === card.id ? result.card : item);
      savePracticeCards(window.localStorage, updated);
      return updated;
    });
    return result;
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
    // Never let an optional manual search compete with the live computer turn.
    if (aiRunningRef.current || isAiThinking || isTutorAnalyzing || pendingHint !== null || (vsComputer && snapshot?.state.turn === "Black")) return;
    const pendingSteps = [...restoredPendingStepsRef.current];
    const analysisPositionKey = getAnalysisPositionKey(snapshot, pendingSteps);
    if (!snapshot || !analysisPositionKey) return;
    const analysisRunId = ++analysisRunIdRef.current;
    // Keep the previous panel mounted while the replacement analysis runs.
    // Its position key hides it automatically if the board or pending prefix changed.
    setSelectedHintIdx(0);
    setIsAnalyzing(true);
    setAnalysisError(null);
    const startedAt = performance.now();
    const resolveRemainingCandidates = async (moves: HintAnalysisResult["moves"]) => {
      if (pendingSteps.length === 0) return moves;
      const remainingSteps = await invoke<Array<CheckerStep[] | null>>("resolve_pending_move_suffixes", {
        positionBefore: snapshot.state,
        candidateMoves: moves.map((move) => move.steps ?? null),
        pendingSteps,
      });
      return filterHintMovesByRemainingSteps(moves, remainingSteps);
    };
    try {
      let res: HintAnalysisResult;
      if (activeEngine === "hedgehog") {
        if (!snapshot?.ogid || !snapshot.state.dice) {
          throw new Error("برای تحلیل HedgeHog باید موقعیت OGID و تاس معتبر موجود باشد.");
        }
        const { d1, d2 } = snapshot.state.dice;
        const candidates = await hedgeHog.getMoves(snapshot.ogid, d1, d2, 2, undefined, hedgehogModel);
        const showMatchMwc = snapshot.state.mode === "MatchPlay";
        if (showMatchMwc && candidates.some((candidate) =>
          !Number.isFinite(candidate.mwc) || candidate.mwc! < 0 || candidate.mwc! > 1
        )) {
          throw new Error("HedgeHog did not return valid 0–1 MWC values for this match position.");
        }
        // Match play is ranked by MET-aware MWC, not the derived EMG currency.
        const rankedCandidates = topTutorCandidates(candidates, candidates.length, showMatchMwc ? "mwc" : "equity");
        if (rankedCandidates.length === 0) {
          throw new Error("HedgeHog did not return any candidates with valid ranking scores.");
        }
        const bestEquity = showMatchMwc
          ? (rankedCandidates[0]?.mwc ?? 0) * 100
          : rankedCandidates[0]?.equity_nply ?? 0;
        const moves = await Promise.all(rankedCandidates.map(async (candidate, idx) => {
          const steps = await invoke<CheckerStep[]>("resolve_hedgehog_move", {
            positionBefore: snapshot.state,
            resultingOgid: candidate.resulting_ogid,
          });
          const candidateValue = showMatchMwc
            ? (candidate.mwc as number) * 100
            : candidate.equity_nply;
          return {
            rank: idx + 1,
            move_notation: candidate.move_notation,
            steps,
            probabilities: {
              p0_win: candidate.eval.win,
              p1_win_gammon: candidate.eval.gammon_win,
              p2_win_bg: candidate.eval.bg_win,
              p3_lose_gammon: candidate.eval.gammon_loss,
              p4_lose_bg: candidate.eval.bg_loss,
            },
            equity_kind: showMatchMwc ? "MWC" : (candidate.currency ?? "Cubeless"),
            engine_equity: candidateValue,
            equity_diff: idx === 0 ? null : bestEquity - candidateValue,
            cubeless_equity: candidate.cubeless_equity ?? candidate.equity_nply,
            mwc: candidate.mwc ?? null,
            cubeless_mwc: candidate.cubeless_mwc ?? null,
            depth_label: "2-ply",
          };
        }));
        const prefixFilteredMoves = await resolveRemainingCandidates(moves);
        if (prefixFilteredMoves.length === 0) {
          throw new Error("هیچ ادامهٔ قانونی‌ای با حرکت‌های انجام‌شدهٔ فعلی پیدا نشد؛ حرکت‌های موقت را بررسی یا Undo کنید.");
        }
        res = {
          engine_id: hedgehogModel === "aureus" ? "hedgehog-aureus" : "hedgehog-fox",
          engine_version: hedgehogModel === "aureus" ? "Aureus v0.12" : "Fox v1.0",
          lookahead_rolls: 2,
          native_ply_label: `HedgeHog ${hedgehogModel === "aureus" ? "Aureus" : "Fox"} · 2-ply`,
          elapsed_ms: Math.round(performance.now() - startedAt),
          moves: prefixFilteredMoves.slice(0, 5),
          raw_output: "",
        };
      } else {
        const fullTurnResult = await invoke<HintAnalysisResult>("analyze_current_hint", { lookaheadRolls, maxMoves: pendingSteps.length > 0 ? 32 : 12 });
        const prefixFilteredMoves = await resolveRemainingCandidates(fullTurnResult.moves);
        if (prefixFilteredMoves.length === 0) {
          throw new Error("موتور تحلیلی هیچ ادامهٔ قانونی‌ای مطابق حرکت‌های موقت فعلی برنگرداند؛ حرکت‌ها را بررسی یا Undo کنید.");
        }
        res = { ...fullTurnResult, moves: prefixFilteredMoves.slice(0, 5) };
      }
      // Validate against the backend after the search: React state may lag a completed move.
      const latestSnapshot = await invoke<MatchSnapshot>("get_match_snapshot");
      if (analysisRunIdRef.current !== analysisRunId || !isAnalysisPositionCurrent(analysisPositionKey, latestSnapshot, restoredPendingStepsRef.current)) return;
      setHintResult(res);
      setHintResultPositionKey(analysisPositionKey);
      setSelectedHintIdx(0);
    } catch (e) {
      // A live AI turn or a board change intentionally interrupts optional analysis.
      if (analysisRunIdRef.current === analysisRunId && !aiRunningRef.current) setAnalysisError(String(e));
    } finally {
      if (analysisRunIdRef.current === analysisRunId) setIsAnalyzing(false);
    }
  };

  const handleAnalyzeStudyPosition = async (position: MatchState): Promise<HintAnalysisResult> => {
    const preview = await invoke<MatchSnapshot>("preview_study_state", { position });
    const dice = preview.state.dice;
    if (!preview.ogid || !dice) {
      throw new Error("برای تحلیل مطالعه باید موقعیت دارای OGID و دو تاس معتبر باشد.");
    }
    const startedAt = performance.now();
    const candidates = await hedgeHog.getMoves(preview.ogid, dice.d1, dice.d2, 2, undefined, hedgehogModel);
    const showMatchMwc = position.mode === "MatchPlay";
    if (showMatchMwc && candidates.some((candidate) =>
      !Number.isFinite(candidate.mwc) || candidate.mwc! < 0 || candidate.mwc! > 1
    )) {
      throw new Error("HedgeHog برای این موقعیت Match Play مقدار معتبر ۰ تا ۱ برای MWC برنگرداند.");
    }
    const rankedCandidates = topTutorCandidates(candidates, 12, showMatchMwc ? "mwc" : "equity");
    if (rankedCandidates.length === 0) {
      throw new Error("HedgeHog هیچ حرکت معتبری برای تحلیل این موقعیت برنگرداند.");
    }
    const bestValue = showMatchMwc ? (rankedCandidates[0]?.mwc ?? 0) * 100 : rankedCandidates[0]?.equity_nply ?? 0;
    const moves = await Promise.all(rankedCandidates.map(async (candidate, index) => {
      const steps = await invoke<CheckerStep[]>("resolve_hedgehog_move", {
        positionBefore: preview.state,
        resultingOgid: candidate.resulting_ogid,
      });
      const value = showMatchMwc ? (candidate.mwc as number) * 100 : candidate.equity_nply;
      return {
        rank: index + 1,
        move_notation: candidate.move_notation,
        steps,
        probabilities: {
          p0_win: candidate.eval.win,
          p1_win_gammon: candidate.eval.gammon_win,
          p2_win_bg: candidate.eval.bg_win,
          p3_lose_gammon: candidate.eval.gammon_loss,
          p4_lose_bg: candidate.eval.bg_loss,
        },
        equity_kind: showMatchMwc ? "MWC" : "EMG",
        engine_equity: value,
        equity_diff: index === 0 ? null : bestValue - value,
        cubeless_equity: candidate.cubeless_equity ?? candidate.equity_nply,
        mwc: candidate.mwc ?? null,
        cubeless_mwc: candidate.cubeless_mwc ?? null,
        depth_label: "2-ply",
      };
    }));
    return {
      engine_id: hedgehogModel === "aureus" ? "hedgehog-aureus" : "hedgehog-fox",
      engine_version: hedgehogModel === "aureus" ? "HedgeHog Aureus v0.12" : "HedgeHog Fox v1.0",
      lookahead_rolls: 2,
      native_ply_label: `HedgeHog ${hedgehogModel === "aureus" ? "Aureus" : "Fox"} · 2-ply`,
      elapsed_ms: Math.round(performance.now() - startedAt),
      moves,
      raw_output: "",
    };
  };

  const handleEvaluateStudyMove = async (
    position: MatchState,
    steps: CheckerStep[]
  ): Promise<MoveDecisionEvaluation> => {
    const preview = await invoke<MatchSnapshot>("preview_study_state", { position });
    const dice = preview.state.dice;
    if (!preview.ogid || !dice) {
      throw new Error("برای ارزیابی حرکت مطالعه باید موقعیت و تاس معتبر باشند.");
    }
    const candidates = await hedgeHog.getMoves(preview.ogid, dice.d1, dice.d2, 2, undefined, hedgehogModel);
    return invoke<MoveDecisionEvaluation>("analyze_hedgehog_move_decision", {
      positionBefore: preview.state,
      playedSteps: steps,
      depthLabel: "2-ply",
      engineId: hedgehogModel === "aureus" ? "HedgeHog Aureus v0.12" : "HedgeHog Fox v1.0",
      candidates: candidates.map((candidate) => ({
        resulting_ogid: candidate.resulting_ogid,
        move_notation: candidate.move_notation,
        equity: candidate.equity_nply,
        mwc: candidate.mwc ?? null,
      })),
    });
  };

  const handleCancelAnalysis = async () => {
    clearHintResult();
    try {
      await invoke("cancel_engine_analysis");
    } catch (e) {
      setAnalysisError(String(e));
    }
  };

  const handleRunRollout = async (profile: RolloutProfile) => {
    setIsRollingOut(true);
    setRolloutResult(null);
    try {
      const jobId = `${snapshot?.xgid ?? "position"}:${profile}:${profile === "Custom" ? rolloutTrials : "default"}`;
      setRolloutJobId(jobId);
      setRolloutLastProfile(profile);
      const res = await invoke<RolloutResult>("run_position_rollout", {
        profile,
        jobId,
        minTrials: profile === "Custom" ? 100 : null,
        maxTrials: profile === "Custom" ? rolloutTrials : null,
      });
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

  const handleResetRollout = async () => {
    if (!rolloutJobId) return;
    if (!window.confirm("پیشرفت این Rollout حذف شود و اجرای بعدی از صفر شروع شود؟")) return;
    try {
      await invoke("reset_rollout_checkpoint", { jobId: rolloutJobId });
      setRolloutResult(null);
      setStatusMsg("Rollout checkpoint reset. The next run starts from zero.");
    } catch (e) {
      setAnalysisError(String(e));
    }
  };

  // HedgeHog analysis starts only after the player submits a complete move.
  // Keeping the worker idle while checkers are being moved avoids CPU contention on older machines.


  const evaluateTutorDecision = async (
    positionBefore: MatchState,
    steps: CheckerStep[],
    positionOgid: string,
  ): Promise<MoveDecisionEvaluation | null> => {
    const runId = ++tutorRunIdRef.current;
    const tutorEngine = getTutorAnalysisEngine(positionBefore.mode, activeEngine);
    const requiresUnchangedPosition = tutorMode === "tutor";
    const isCurrentContext = () => runId === tutorRunIdRef.current && (!requiresUnchangedPosition || isTutorPositionCurrent(snapshotRef.current?.ogid ?? null, snapshotRef.current?.state ?? null, positionOgid, positionBefore));
    setTutorFeedback(null);
    setIsTutorAnalyzing(true);
    setAnalysisError(null);
    try {
      let result: MoveDecisionEvaluation;
      if (tutorEngine === "hedgehog") {
        const dice = positionBefore.dice;
        if (!dice) throw new Error("تاس اصلی برای ارزیابی مربی در دسترس نیست.");
        const tutorPly = tutorMode === "hints" ? 1 : 2;
        // Start the engine search only after the complete move is submitted.
        // This keeps checker movement and animation free of background CPU load.
        const candidates = await hedgeHog.getMoves(
          positionOgid,
          dice.d1,
          dice.d2,
          tutorPly,
          undefined,
          hedgehogModel
        );
        result = await invoke<MoveDecisionEvaluation>("analyze_hedgehog_move_decision", {
          positionBefore,
          playedSteps: steps,
          depthLabel: `${tutorPly}-ply`,
          engineId: hedgehogModel === "aureus" ? "HedgeHog Aureus v0.12" : "HedgeHog Fox v1.0",
          candidates: candidates.map((candidate) => ({
            resulting_ogid: candidate.resulting_ogid,
            move_notation: candidate.move_notation,
            equity: candidate.equity_nply,
            mwc: candidate.mwc ?? null,
          })),
        });
      } else {
        result = await invoke<MoveDecisionEvaluation>("analyze_move_decision", {
          positionBefore,
          playedSteps: steps,
          // Hints prioritizes responsiveness; Tutor retains the configured deeper search.
          lookaheadRolls: tutorMode === "hints" ? Math.min(1, lookaheadRolls) : lookaheadRolls,
        });
      }
      if (!isCurrentContext()) return null;
      setTutorFeedback(result);
      return result;
    } catch (e) {
      if (isCurrentContext()) {
        setAnalysisError(`ارزیابی پیش از ثبت حرکت انجام نشد: ${String(e)}`);
      }
      return null;
    } finally {
      if (runId === tutorRunIdRef.current) setIsTutorAnalyzing(false);
    }
  };

  const handlePlayMoveWithTutor = async (steps: CheckerStep[]): Promise<boolean> => {
    // Remove old-position arrows immediately, before Tutor evaluation or move commit.
    analysisRunIdRef.current += 1;
    setHintResult(null);
    setSelectedHintIdx(0);
    setIsAnalyzing(false);
    const positionBefore = snapshot?.state;
    const positionOgid = snapshot?.ogid ?? "";
    if (!positionBefore) return false;

    if (tutorMode !== "hands_off") {
      if (tutorMode === "hints") {
        // Commit first, then start the non-blocking evaluation. This keeps
        // both checker movement and its commit animation free of engine load.
        const committed = await runAction("apply_move", { steps, expectedState: positionBefore }, undefined, true);
        if (committed) {
          // Queue the post-move grade. In a vs-computer game the AI gets
          // exclusive use of the shared engine worker first.
          setPendingHint({ positionBefore, steps, positionOgid });
        }
        return committed;
      }

      const evaluationPromise = evaluateTutorDecision(positionBefore, steps, positionOgid);
      const evaluationRunId = tutorRunIdRef.current;
      const evaluation = await evaluationPromise;
      // A mode change or a newer evaluation makes this result stale.
      if (
        !isTutorEvaluationCurrent(evaluationRunId - 1, tutorRunIdRef.current) ||
        !isTutorPositionCurrent(snapshotRef.current?.ogid ?? null, snapshotRef.current?.state ?? null, positionOgid, positionBefore)
      ) return false;
      const policy = getTutorPolicyAction(tutorMode, evaluation?.error_class, evaluation?.score_label);
      if (policy === "block_unclassified") {
        setTutorWarning({
          messageFa: "موتور نتوانست کیفیت این حرکت را با اطمینان ارزیابی کند؛ این به معنی اشتباه بودن حرکت نیست. حرکت فعلاً ثبت نشده و برای جلوگیری از ثبت بدون ارزیابی معتبر متوقف مانده است.",
          pendingSteps: steps,
          positionBefore,
          committed: false,
        });
        return false;
      }
      if (policy === "block_with_warning") {
        const label = "اشتباه جدی (Blunder)";
        setTutorWarning({
          messageFa: evaluation
            ? `حرکت هنوز ثبت نشده است. ${label}. ${evaluation.explanation_fa} بهترین حرکت: ${evaluation.best_move}`
            : `حرکت هنوز ثبت نشده است. ${label}`,
          pendingSteps: steps,
          positionBefore,
          committed: false,
        });
        return false;
      }
      if (policy === "commit_with_warning" && evaluation?.score_label === "افت MWC") {
        const committed = await runAction("apply_move", { steps, expectedState: positionBefore });
        if (committed) {
          setTutorWarning({
            messageFa: `اختلاف MWC در Match Play. ${evaluation.explanation_fa} شدت این اختلاف با آستانه‌های Equity طبقه‌بندی نمی‌شود؛ حرکت قانونی شما ثبت شد.`,
            pendingSteps: steps,
            positionBefore,
            committed: true,
          });
        }
        return committed;
      }
    }

    return runAction("apply_move", { steps, expectedState: positionBefore });
  };

  useEffect(() => {
    if (!pendingHint) return;
    if (tutorMode !== "hints") {
      setPendingHint(null);
      return;
    }
    // The AI effect is declared earlier in this component and marks its
    // worker run synchronously. Wait until it has fully released the engine.
    if (shouldDeferHintsUntilAiIdle(aiRunningRef.current, isAiThinking)) return;

    const queued = pendingHint;
    setPendingHint(null);
    const evaluationPromise = evaluateTutorDecision(
      queued.positionBefore,
      queued.steps,
      queued.positionOgid,
    );
    const evaluationRunId = tutorRunIdRef.current;
    void evaluationPromise.then((evaluation) => {
      if (
        !evaluation ||
        tutorRunIdRef.current !== evaluationRunId ||
        tutorMode !== "hints" ||
        getTutorPolicyAction("hints", evaluation.error_class) !== "commit_with_warning"
      ) return;
      const classification = evaluation.error_class;
      const label = classification === "Blunder" ? "اشتباه جدی (Blunder)" : classification === "Mistake" ? "اشتباه (Mistake)" : "بی‌دقتی (Inaccuracy)";
      setTutorWarning({
        messageFa: `${label}. ${evaluation.explanation_fa} بهترین حرکت: ${evaluation.best_move}`,
        pendingSteps: queued.steps,
        positionBefore: queued.positionBefore,
        committed: true,
      });
    });
  }, [pendingHint, isAiThinking, snapshot, vsComputer, tutorMode, activeEngine, hedgehogModel, lookaheadRolls]);

  const handleSave = async (): Promise<boolean> => {
    try {
      const id = await invoke<string>("save_current_match");
      setStatusMsg(`Match saved (ID: ${id.slice(0, 8)}...)`);
      const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
      setSavedList(list);
      setErrorMsg(null);
      return true;
    } catch (e) {
      setErrorMsg(String(e));
      return false;
    }
  };

  if (!snapshot) {
    return <div className="loading">Loading Backgammon Studio...</div>;
  }

  const { state, xgid, ogid, pip_white, pip_black, can_double, can_raccoon, legal_moves } = snapshot;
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

  const formatHistoryAction = (action: string) => ({
    no_double: "No double",
    double_offer: "Double offered",
    double_take: "Take",
    double_pass: "Pass",
    beaver_offer: "Beaver",
    beaver_take: "Beaver taken (legacy save)",
    beaver_pass: "Beaver dropped (legacy save)",
    raccoon_offer: "Raccoon",
    pass_no_legal_move: "Forced pass",
  } as Record<string, string>)[action] ?? action.replace(/_/g, " ");

  return (
    <div className="app-shell">
      <header className="topbar">
        <div className="brand">
          <h1>Backgammon Studio</h1>
          <span className="badge">MVP v0.1.0</span>
          <button
            type="button"
            className="btn-small"
            onClick={() => {
              const next = uiMode === "expert" ? "simple" : "expert";
              setUiMode(next);
              try { window.localStorage?.setItem("bg_ui_mode", next); } catch { /* session choice still applies */ }
            }}
          >
            {uiMode === "expert" ? "Simple Mode" : "Expert Mode"}
          </button>
        </div>

        <div className="mode-controls">
          <button type="button" className="tutor-pill" onClick={() => setShowGuide(true)}>راهنما و آموزش</button>
          <button
            type="button"
            className={`tutor-pill ${soundOn ? "tutor-pill-on" : ""}`}
            onClick={() => {
              const next = !soundOn;
              setSoundOn(next);
              setSoundEnabled(next);
              try { window.localStorage?.setItem("bg_sound_enabled", String(next)); } catch { /* session choice still applies */ }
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
              try { window.localStorage?.setItem("bg_vs_computer", String(next)); } catch { /* session choice still applies */ }
              syncUiAutoSave(restoredPendingSteps, restoredDiceSwapped, next);
            }}
            title="Toggle Computer opponent for Black"
          >
            {vsComputer ? "vs Computer" : "2-Player"}
          </button>
          <button
            type="button"
            className={`tutor-pill ${autoPlay ? "tutor-pill-on" : ""}`}
            aria-pressed={autoPlay}
            onClick={() => setAutoPlay((running) => !running)}
            title="اجرای خودکار بازی برای هر دو بازیکن"
          >
            {autoPlay ? "■ توقف اجرای خودکار" : "▶ اجرای خودکار"}
          </button>
          <button type="button" className="tutor-pill" onClick={() => setShowStudy(true)}>مطالعه</button>
          <button type="button" className="tutor-pill" onClick={() => setShowTranscribe(true)}>ثبت و بازبینی</button>
          <button type="button" className="tutor-pill" onClick={startDuePractice}>
            تمرین ({countDuePracticeCards(practiceCards)})
          </button>
          <button
            type="button"
            className="tutor-pill"
            onClick={() => setShowSettings(true)}
            aria-label="تنظیمات"
            title="تنظیمات"
          >
            ⚙ تنظیمات
          </button>
          <button type="button" onClick={handleSave}>
            ذخیره
          </button>
          <button
            type="button"
            className="btn-primary"
            onClick={() => setShowMatchMenu((v) => !v)}
          >
            + مسابقهٔ جدید
          </button>

        </div>
      </header>

      {showSettings && (
        <div className="settings-backdrop" role="dialog" aria-modal="true" aria-label="تنظیمات" onMouseDown={(e) => { if (e.target === e.currentTarget) setShowSettings(false); }}>
          <section className="settings-modal panel">
            <div className="settings-modal-header">
              <h2>تنظیمات</h2>
              <button type="button" className="btn-small" onClick={() => setShowSettings(false)}>بستن</button>
            </div>
            <label className="settings-field">
              <span>حالت رابط</span>
              <select value={uiMode} onChange={(e) => {
                const next = e.target.value as "simple" | "expert";
                setUiMode(next);
                try { window.localStorage?.setItem("bg_ui_mode", next); } catch { /* session choice still applies */ }
              }}>
                <option value="simple">ساده — بازی و راهنمای ضروری</option>
                <option value="expert">حرفه‌ای — تحلیل و ابزارهای پیشرفته</option>
              </select>
            </label>
            <label className="settings-field">
              <span>موتور تحلیل</span>
              <select value={activeEngine} onChange={async (e) => {
                const next = e.target.value as EngineKind;
                setActiveEngine(next);
                clearHintResult();
                try { window.localStorage?.setItem("bg_active_engine", next); } catch { /* session choice still applies */ }
                if (next !== "hedgehog") {
                  try { await invoke("set_active_engine_kind", { kind: next }); }
                  catch (error) { setAnalysisError(String(error)); }
                } else {
                  setStatusMsg("HedgeHog محلی انتخاب شد؛ مدل هنگام تحلیل بارگذاری می‌شود.");
                }
                setHintResult(null);
              }}>
                <option value="auto">خودکار</option>
                <option value="gnubg">GNU Backgammon</option>
                <option value="heuristic">موتور ابتکاری داخلی</option>
                <option value="hedgehog">HedgeHog محلی</option>
              </select>
            </label>
            {activeEngine !== "hedgehog" && (
              <div className="engine-path-row">
                <input
                  type="text"
                  aria-label="مسیر فایل اجرایی GNU Backgammon"
                  placeholder="مسیر gnubg-cli.exe (خالی = تشخیص خودکار)"
                  value={enginePathInput}
                  onChange={(e) => setEnginePathInput(e.target.value)}
                />
                <button type="button" className="btn-small" onClick={handleSaveEnginePath}>ذخیره مسیر</button>
              </div>
            )}
            {activeEngine === "hedgehog" && (
              <label className="settings-field">
                <span>مدل HedgeHog</span>
                <select value={hedgehogModel} onChange={(e) => {
                  const next = e.target.value as HedgeHogModelId;
                  setHedgehogModel(next);
                  try { window.localStorage?.setItem("bg_hedgehog_model", next); } catch { /* session choice still applies */ }
                  clearHintResult();
                }}>
                  <option value="fox">FOX v1.0 · سریع‌تر</option>
                  <option value="aureus">Aureus v0.12 · دقیق‌تر، کندتر</option>
                </select>
              </label>
            )}
            {activeEngine === "hedgehog" ? (
              <div className="settings-field">
                <span>عمق تحلیل</span>
                <strong>2-ply · ثابت در نسخهٔ آفلاین</strong>
              </div>
            ) : (
              <label className="settings-field">
                <span>عمق پیش‌فرض تحلیل</span>
                <select value={lookaheadRolls} onChange={(e) => {
                  const next = Number(e.target.value);
                  setLookaheadRolls(next);
                  try { window.localStorage?.setItem("bg_analysis_depth", String(next)); } catch { /* session choice still applies */ }
                }}>
                  <option value={0}>۰-ply · سریع</option>
                  <option value={1}>۱-ply · متعادل</option>
                  <option value={2}>۲-ply · عمیق‌تر</option>
                </select>
              </label>
            )}
            <label className="settings-toggle">
              <span>جلوه‌های صوتی</span>
              <input type="checkbox" checked={soundOn} onChange={(e) => {
                const next = e.target.checked;
                setSoundOn(next);
                setSoundEnabled(next);
                try { window.localStorage?.setItem("bg_sound_enabled", String(next)); } catch { /* session choice still applies */ }
              }} />
            </label>
            <label className="settings-toggle">
              <span>بازی در برابر کامپیوتر</span>
              <input type="checkbox" checked={vsComputer} onChange={(e) => {
                const next = e.target.checked;
                setVsComputer(next);
                try { window.localStorage?.setItem("bg_vs_computer", String(next)); } catch { /* session choice still applies */ }
                syncUiAutoSave(restoredPendingSteps, restoredDiceSwapped, next);
              }} />
            </label>
            <div className="settings-field">
              <span>سرعت حرکت کامپیوتر: {aiStepDelayMs.toLocaleString("fa-IR")} میلی‌ثانیه برای هر مهره</span>
              <div className="ai-speed-controls">
                <input
                  aria-label="سرعت حرکت کامپیوتر"
                  type="range"
                  min={INSTANT_AI_STEP_DELAY_MS}
                  max={2500}
                  step={20}
                  value={aiStepDelayMs}
                  onChange={(e) => {
                    const next = Number(e.target.value);
                    aiStepDelayRef.current = next;
                    setAiStepDelayMs(next);
                    try { window.localStorage?.setItem("bg_ai_step_delay_ms", String(next)); } catch { /* session choice still applies */ }
                  }}
                />
                <button
                  type="button"
                  className="btn-small"
                  aria-pressed={aiStepDelayMs === INSTANT_AI_STEP_DELAY_MS}
                  onClick={() => {
                    aiStepDelayRef.current = INSTANT_AI_STEP_DELAY_MS;
                    setAiStepDelayMs(INSTANT_AI_STEP_DELAY_MS);
                    try { window.localStorage?.setItem("bg_ai_step_delay_ms", String(INSTANT_AI_STEP_DELAY_MS)); } catch { /* session choice still applies */ }
                  }}
                >
                  فوری
                </button>
              </div>
              <small>کندتر = فرصت بیشتر برای دیدن و دنبال‌کردن هر حرکت؛ فوری = کمترین تأخیر</small>
            </div>
            <div className="settings-field">
              <span>سرعت انیمیشن حرکت مهره‌ها: {checkerAnimationDurationMs.toLocaleString("fa-IR")} میلی‌ثانیه</span>
              <input
                type="range"
                aria-label="سرعت انیمیشن مهره‌ها"
                min={80}
                max={600}
                step={5}
                value={checkerAnimationDurationMs}
                onChange={(e) => {
                  const next = clampCheckerAnimationDuration(Number(e.target.value));
                  checkerAnimationDurationRef.current = next;
                  setCheckerAnimationDurationMs(next);
                  try { window.localStorage?.setItem("bg_checker_animation_ms", String(next)); } catch { /* session choice still applies */ }
                }}
              />
              <small>کمتر = سریع‌تر؛ بیشتر = آهسته‌تر</small>
            </div>
            <label className="settings-field">
              <span>محدودهٔ اجرای خودکار</span>
              <select value={autoPlayScope} onChange={(e) => {
                const next = e.target.value as "one_game" | "whole_match";
                setAutoPlayScope(next);
                try { window.localStorage?.setItem("bg_auto_play_scope", next); } catch { /* session choice still applies */ }
              }}>
                <option value="one_game">فقط یک دست</option>
                <option value="whole_match">تمام مسابقه</option>
              </select>
            </label>
          </section>
        </div>
      )}

      {showMatchMenu && (
        <div className="match-drawer">
          <button
            type="button"
            onClick={() => {
              runAction("new_match", { mode: "FreePlay" as GameMode, targetScore: 0, jacoby: false, beaver: false, raccoon: false, cubeLimit }, "Started Free Play");
              setShowMatchMenu(false);
            }}
          >
            Free Play
          </button>
          <div className="match-group">
            <label className="settings-field">
              <span>Match length</span>
              <select value={matchLength} onChange={(e) => setMatchLength(Number(e.target.value))}>
                {Array.from({ length: 50 }, (_, index) => index * 2 + 1).map((score) => (
                  <option key={score} value={score}>{score} pt</option>
                ))}
              </select>
            </label>
            <label className="settings-field">
              <span>Cube limit</span>
              <select value={cubeLimit} onChange={(e) => setCubeLimit(Number(e.target.value))}>
                <option value={0}>No cube</option>
                {[2, 4, 8, 16, 32, 64].map((limit) => <option key={limit} value={limit}>{limit}</option>)}
              </select>
            </label>
            <button
              type="button"
              onClick={() => {
                runAction("new_match", { mode: "MatchPlay" as GameMode, targetScore: matchLength, jacoby: false, beaver: false, raccoon: false, cubeLimit }, `Started ${matchLength}-pt Match`);
                setShowMatchMenu(false);
              }}
            >
              Start Match
            </button>
          </div>
          <label className="settings-field">
            <input type="checkbox" checked={moneyJacoby} onChange={(e) => setMoneyJacoby(e.target.checked)} />
            Jacoby rule for Money Game
          </label>
          <label className="settings-field">
            <input type="checkbox" checked={moneyBeaver} onChange={(e) => setMoneyBeaver(e.target.checked)} />
            Beaver rule for Money Game
          </label>
          <label className="settings-field">
            <input type="checkbox" checked={moneyRaccoon} disabled={!moneyBeaver} onChange={(e) => setMoneyRaccoon(e.target.checked)} />
            Raccoon rule for Money Game
          </label>
          <button
            type="button"
            onClick={() => {
              const enabledRules = [moneyJacoby ? "Jacoby" : null, moneyBeaver ? "Beaver" : null, moneyBeaver && moneyRaccoon ? "Raccoon" : null].filter(Boolean).join(" + ") || "standard rules";
              runAction("new_match", { mode: "MoneyGame" as GameMode, targetScore: 0, jacoby: moneyJacoby, beaver: moneyBeaver, raccoon: moneyBeaver && moneyRaccoon, cubeLimit }, "Started Money Game (" + enabledRules + ")");
              setShowMatchMenu(false);
            }}
          >
            Money Game ({[moneyJacoby ? "Jacoby" : null, moneyBeaver ? "Beaver" : null, moneyBeaver && moneyRaccoon ? "Raccoon" : null].filter(Boolean).join(" + ") || "Standard"})
          </button>
        </div>
      )}

      <div className="sr-only" role="status" aria-live="polite">
        {errorMsg || autoSaveError || statusMsg || ""}
      </div>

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
              <strong>{vsComputer || autoPlay ? "Computer (Black)" : "Black"}</strong>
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
            <div className="alert alert-warn" dir="rtl" role="status" aria-live="polite">
              <strong>
                {tutorWarning.committed
                  ? "هشدار حرکت (ثبت شده):"
                  : "حرکت متوقف شده و هنوز ثبت نشده است:"}
              </strong>{" "}
              {tutorWarning.messageFa}
              {!tutorWarning.committed && (
                <p className="muted" style={{ margin: "6px 0 0" }}>
                  حرکت روی تخته فعلاً پیش‌نمایش است و وارد بازی نشده. می‌توانی آن را روی تخته اصلاح کنی یا آگاهانه همین حرکت را ثبت کنی.
                </p>
              )}
              <div style={{ marginTop: 6, display: "flex", gap: 8 }}>
                {tutorWarning.committed ? (
                  <button type="button" className="btn-small" onClick={() => setTutorWarning(null)}>
                    متوجه شدم
                  </button>
                ) : (
                  <>
                    <button type="button" className="btn-small" onClick={() => setTutorWarning(null)}>
                      برگشت به تخته و اصلاح حرکت
                    </button>
                    <button
                      type="button"
                      className="btn-small btn-warn"
                      onClick={async () => {
                        const committed = await runAction("apply_move", {
                           steps: tutorWarning.pendingSteps,
                           expectedState: tutorWarning.positionBefore,
                         });
                        if (committed) setTutorWarning(null);
                      }}
                    >
                      همین حرکت را با مسئولیت خودم ثبت کن
                    </button>
                  </>
                )}
              </div>
            </div>
          )}

          <div className="board-play-area">
          <Board
            matchId={state.id}
            board={
              replayIndex !== null && state.move_history[replayIndex]
                ? (replayBefore && state.move_history[replayIndex].board_before
                    ? state.move_history[replayIndex].board_before
                    : state.move_history[replayIndex].board_after)
                : state.board
            }
            turn={replayIndex !== null && state.move_history[replayIndex] ? state.move_history[replayIndex].player : state.turn}
            phase={
              replayIndex !== null
                ? (replayBefore
                    ? (state.move_history[replayIndex]?.dice ? "NeedMove" : "NeedRollOrDouble")
                    : "NeedMove")
                : state.phase
            }
            dice={replayIndex !== null && state.move_history[replayIndex] ? state.move_history[replayIndex].dice : state.dice}
            cube={
              replayIndex !== null
                ? getReplayCube(state.move_history[replayIndex], state.cube)
                : state.cube
            }
            cubeEnabled={state.cube_limit !== 0 && (replayIndex !== null ? state.move_history[replayIndex]?.cube_context_before?.is_crawford !== true : !state.is_crawford)}
            forcedPass={replayIndex === null && state.move_history[state.move_history.length - 1]?.action_type === "pass_no_legal_move" && state.move_history[state.move_history.length - 1]?.game_number === state.game_number}
            canDouble={replayIndex === null && can_double && state.phase !== "OpeningRoll"}
             canTakeDouble={
               replayIndex === null &&
               state.cube.value > 0 &&
               state.cube.value * 2 <= (state.cube_limit ?? 64) &&
               state.cube.value * 2 <= 0xffff_ffff
             }
            canRaccoon={replayIndex === null && can_raccoon}
            beaverAllowed={state.mode === "MoneyGame" && state.beaver && state.cube.value <= 16 && state.cube_limit !== 0 && state.cube.value * 4 <= (state.cube_limit ?? 64)}
            pipWhite={
              replayIndex !== null && state.move_history[replayIndex]
                ? computePipCount(replayBefore && state.move_history[replayIndex].board_before
                    ? state.move_history[replayIndex].board_before
                    : state.move_history[replayIndex].board_after, "White")
                : pip_white
            }
            pipBlack={
              replayIndex !== null && state.move_history[replayIndex]
                ? computePipCount(replayBefore && state.move_history[replayIndex].board_before
                    ? state.move_history[replayIndex].board_before
                    : state.move_history[replayIndex].board_after, "Black")
                : pip_black
            }
            legalMoves={replayIndex !== null ? [] : legal_moves}
            bestArrowSteps={
              replayIndex !== null
                ? (replayBefore ? replayBestSteps : null)
                : (visibleHintResult?.moves[selectedHintIdx]?.steps ?? visibleHintResult?.moves[0]?.steps ?? null)
            }
            externalPendingSteps={replayIndex !== null ? [] : aiPendingSteps}
            checkerAnimationDurationMs={checkerAnimationDurationMs}
            initialPendingSteps={replayIndex !== null ? [] : restoredPendingSteps}
            initialDiceSwapped={replayIndex !== null ? false : restoredDiceSwapped}
            interactiveTurn={
              replayIndex === null &&
              canHumanInteractWithBoard(vsComputer, autoPlay, state.phase, activeDecisionPlayer)
            }
            lastGameWinner={replayIndex !== null ? null : state.last_game_winner}
            // The score is constant throughout a game; use that game's historical
            // pre-action score when replaying instead of the current match total.
            score={
              replayIndex !== null
                ? state.move_history[replayIndex]?.cube_context_before?.score ?? state.score
                : state.score
            }
            targetScore={
              replayIndex !== null
                ? state.move_history[replayIndex]?.cube_context_before?.target_score ?? state.target_score
                : state.target_score
            }
            vsComputer={vsComputer}
            undoTrigger={undoTrigger}
            onPlayMove={handlePlayMoveWithTutor}
            onPendingStateChange={(steps, swapped) => {
              // If the player starts a new move while a previous Hints grade
              // is still running, cancel that background task so the next AI
              // turn cannot sit behind a stale evaluation in the serial worker.
              if (shouldCancelHintsForUserMove(tutorMode, isTutorAnalyzing, steps.length, pendingHint !== null)) {
                tutorRunIdRef.current += 1;
                // A queued Hints grade has not acquired the engine yet; discard it
                // without interrupting the computer's active search.
                if (isTutorAnalyzing) {
                  if (activeEngine === "hedgehog") hedgeHog.dispose();
                  else invoke("cancel_engine_analysis").catch(() => {});
                  setIsTutorAnalyzing(false);
                }
                if (pendingHint) setPendingHint(null);
              }
              setTutorWarning(null);
              restoredPendingStepsRef.current = steps;
              setRestoredPendingSteps(steps);
              setRestoredDiceSwapped(swapped);
              syncUiAutoSave(steps, swapped, vsComputer);
            }}
            onRollDice={() =>
              state.phase === "OpeningRoll"
                ? runAction("roll_opening_dice")
                : runAction("roll_dice")
            }
            onOfferDouble={() => runAction("offer_double")}
            onRespondDouble={(take, isBeaver) =>
              runAction("respond_double", { take, isBeaver })
            }
            onOfferRaccoon={() => runAction("offer_raccoon")}
            onStartNextGame={() => runAction("start_next_game")}
            onNewMatch={() => setShowMatchMenu(true)}
          />
          </div>

          <div className="player-strip">
            <div className="player-id">
              <span className="player-score-big">
                {state.score[0]}
                <small>/{state.target_score > 0 ? state.target_score : "∞"}</small>
              </span>
              <span className={`turn-dot ${state.turn === "White" ? "turn-dot-active" : ""}`} />
              <strong>{autoPlay ? "Computer (White)" : "White (You)"}</strong>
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
          <section className="panel tutor-feedback" dir="rtl" data-testid="tutor-feedback" aria-live="polite">
            <div className="tutor-feedback-header">
              <strong>مربی حرکت</strong>
              <span className="muted-inline" role="status">
                {isTutorAnalyzing ? "در حال تحلیل حرکت…" : tutorFeedback ? "آخرین ارزیابی" : tutorMode === "hands_off" ? "Hands-off" : tutorMode === "hints" ? "Hints فعال" : "Tutor فعال"}
              </span>
            </div>
            <div className="tutor-mode-picker" role="group" aria-label="انتخاب سطح مربی">
              <button type="button" className={tutorMode === "hands_off" ? "tutor-mode-btn tutor-mode-active" : "tutor-mode-btn"} aria-pressed={tutorMode === "hands_off"} onClick={() => { tutorRunIdRef.current += 1; setIsTutorAnalyzing(false); setTutorMode("hands_off"); try { window.localStorage?.setItem("bg_tutor_mode", "hands_off"); } catch { /* session setting remains active */ } setTutorWarning(null); setTutorFeedback(null); }}>
                Hands-off
              </button>
              <button type="button" className={tutorMode === "hints" ? "tutor-mode-btn tutor-mode-active" : "tutor-mode-btn"} aria-pressed={tutorMode === "hints"} onClick={() => { tutorRunIdRef.current += 1; setIsTutorAnalyzing(false); setTutorMode("hints"); try { window.localStorage?.setItem("bg_tutor_mode", "hints"); } catch { /* session setting remains active */ } setTutorWarning(null); setTutorFeedback(null); }}>
                Hints
              </button>
              <button type="button" className={tutorMode === "tutor" ? "tutor-mode-btn tutor-mode-active" : "tutor-mode-btn"} aria-pressed={tutorMode === "tutor"} onClick={() => { tutorRunIdRef.current += 1; setIsTutorAnalyzing(false); setTutorMode("tutor"); try { window.localStorage?.setItem("bg_tutor_mode", "tutor"); } catch { /* session setting remains active */ } setTutorWarning(null); setTutorFeedback(null); }}>
                Tutor
              </button>
            </div>
            <p className="tutor-mode-description">
              {tutorMode === "hands_off"
                ? "بدون هشدار خودکار؛ تحلیل فقط با درخواست شما"
                : state.mode === "MatchPlay"
                  ? tutorMode === "hints"
                    ? "در Match Play، حرکت پس از ثبت با معیار MWC بررسی می‌شود؛ چون درجه‌بندی خطا فعال نیست، هشدار درجه‌بندی‌شده نمایش داده نمی‌شود."
                    : "در Match Play، حرکت پیش از ثبت با HedgeHog و معیار MWC بررسی می‌شود؛ اما متوقف نمی‌شود و فقط اختلاف MWC نمایش داده می‌شود."
                  : tutorMode === "hints"
                    ? "حرکت را متوقف نمی‌کند؛ هشدار پس از ثبت و آماده‌شدن تحلیل نمایش داده می‌شود"
                    : "حرکت بسیار اشتباه را پیش از ثبت متوقف می‌کند"}
            </p>
            {tutorMode !== "hands_off" && state.mode === "MatchPlay" && (
              <p className="muted" role="status" data-testid="match-play-tutor-engine">
                ارزیابی مربی در Match Play به‌صورت خودکار با HedgeHog و معیار MWC انجام می‌شود؛ انتخاب GNUbg فقط برای تحلیل مقایسه‌ای جداگانه است.
              </p>
            )}

            {tutorMode === "tutor" && vsComputer && state.phase === "CubeOffered" && state.cube.offered_by === "Black" && (
              <div className="tutor-feedback-line" data-testid="cube-response-advice" role="status">
                <strong>راهنمای تصمیم کیوب</strong>
                {cubeAdviceLoading ? (
                  <span>در حال ارزیابی کیوب با GNUbg…</span>
                ) : cubeResponseAdvice ? (
                  <>
                    <strong>
                      پیشنهاد مربی: {{
                        Take: "قبول (Take)",
                        Pass: "رد (Pass)",
                        Beaver: "بیور (Beaver)",
                      }[cubeResponseAdvice.recommended_action] ?? cubeResponseAdvice.recommended_action}
                    </strong>
                    <span>ارزش قبول: <b className="mono">{cubeResponseAdvice.take_equity.toFixed(3)}</b></span>
                    <span>ارزش رد: <b className="mono">{cubeResponseAdvice.pass_equity.toFixed(3)}</b></span>
                    {cubeResponseAdvice.beaver_equity !== null && (
                      <span>ارزش بیور: <b className="mono">{cubeResponseAdvice.beaver_equity.toFixed(3)}</b></span>
                    )}
                    <span>{cubeResponseAdvice.explanation_fa}</span>
                    <span>اختلاف ارزش تصمیم: <b className="mono">{cubeResponseAdvice.equity_loss_emg.toFixed(3)} EMG</b></span>
                    {cubeResponseAdvice.match_mwc_before !== null && cubeResponseAdvice.match_mwc_after_pass !== null && (
                      <>
                        <span>شانس برد مسابقهٔ شما در صورت قبول (Take): <b className="mono">{(cubeResponseAdvice.match_mwc_before * 100).toFixed(1)}٪</b></span>
                        <span>شانس برد مسابقهٔ شما در صورت Pass: <b className="mono">{(cubeResponseAdvice.match_mwc_after_pass * 100).toFixed(1)}٪</b></span>
                        <span className="muted-inline">{cubeResponseAdvice.match_mwc_met} · {cubeResponseAdvice.match_mwc_status}</span>
                      </>
                    )}
                    <span className="muted-inline">
                      Equityها از دید پاسخ‌دهنده و برحسب EMG هستند؛ MWC جداگانه و بر پایهٔ MET محاسبه می‌شود. GNUbg {cubeResponseAdvice.engine_version ?? ""} · {cubeResponseAdvice.lookahead_rolls}-ply · {cubeResponseAdvice.elapsed_ms} ms
                    </span>
                  </>
                ) : cubeAdviceError ? (
                  <span className="muted-inline">{cubeAdviceError.replace(/^Error: /, "")}</span>
                ) : null}
              </div>
            )}
            {tutorFeedback ? (
              <>
                <div className="tutor-feedback-line">
                  {tutorFeedback.error_class !== "NotClassified" && (
                    <strong>{tutorFeedback.player === "White" ? "سفید" : "سیاه"}: {formatTutorErrorClass(tutorFeedback.error_class)}</strong>
                  )}
                  <span>{tutorFeedback.score_label}: <b className="mono">{formatTutorScoreLoss(tutorFeedback.score_label, tutorFeedback.equity_loss)}</b></span>
                  <span>حرکت: <code>{tutorFeedback.played_move}</code></span>
                  <span>بهترین: <code>{tutorFeedback.best_move}</code></span>
                </div>
                <TutorFeedbackDetails feedback={tutorFeedback} uiMode={uiMode} />
              </>
            ) : (
              <div className="tutor-feedback-line muted-inline">
                {isTutorAnalyzing ? "در حال بررسی حرکت پیش از ثبت…" : tutorMode === "hands_off" ? "برای تحلیل، از پنل راهنمای حرکت استفاده کنید." : "حرکت ثبت می‌شود و هشدار پس از آماده‌شدن تحلیل نمایش داده می‌شود."}
              </div>
            )}
          </section>

          <HintPanel
            activeEngine={activeEngine}
            hedgehogModel={hedgehogModel}
            onHedgehogModelChange={(model) => {
              setHedgehogModel(model);
              try { window.localStorage?.setItem("bg_hedgehog_model", model); } catch { /* session choice still applies */ }
              clearHintResult();
              setStatusMsg(`مدل محلی HedgeHog: ${model === "aureus" ? "Aureus v0.12" : "FOX v1.0"}`);
            }}
            onEngineChange={async (next) => {
              setActiveEngine(next);
              clearHintResult();
              try {
                window.localStorage?.setItem("bg_active_engine", next);
              } catch {
                // Engine selection still applies for this session if storage is unavailable.
              }
              if (next !== "hedgehog") {
                await invoke("set_active_engine_kind", { kind: next }).catch(() => {});
              } else {
                setStatusMsg("HedgeHog محلی انتخاب شد؛ مدل هنگام تحلیل بارگذاری می‌شود.");
              }
              setHintResult(null);
            }}
            uiMode={uiMode}
            engineInfo={engineInfo}
            enginePathInput={enginePathInput}
            onEnginePathInputChange={setEnginePathInput}
            onSaveEnginePath={handleSaveEnginePath}
            hintResult={visibleHintResult}
            selectedMoveIdx={selectedHintIdx}
            onSelectMoveIdx={setSelectedHintIdx}
            isAnalyzing={isAnalyzing}
            canAnalyze={state.phase === "NeedMove" && state.dice !== null && (!vsComputer || state.turn === "White")}
            engineBusy={isAiThinking || isTutorAnalyzing || pendingHint !== null}
            lookaheadRolls={lookaheadRolls}
            onLookaheadChange={(next) => {
              setLookaheadRolls(next);
              try { window.localStorage?.setItem("bg_analysis_depth", String(next)); } catch { /* session choice still applies */ }
            }}
            onAnalyze={handleAnalyze}
            onCancel={handleCancelAnalysis}
            analysisError={analysisError}
            rolloutResult={rolloutResult}
            isRollingOut={isRollingOut}
            onRunRollout={handleRunRollout}
            onCancelRollout={handleCancelRollout}
            rolloutTrials={rolloutTrials}
            onRolloutTrialsChange={(trials) => {
              setRolloutTrials(trials);
              try { window.localStorage?.setItem("bg_rollout_trials", String(trials)); } catch { /* session choice still applies */ }
            }}
            onResetRollout={handleResetRollout}
            rolloutLastProfile={rolloutLastProfile}
          />

          <div className="panel">
            <div className="tab-row">
              <button
                type="button"
                className={`tab-btn ${sidebarTab === "moves" ? "tab-active" : ""}`}
                onClick={() => setSidebarTab("moves")}
              >
                History ({state.move_history.length})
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
                        onClick={() => {
                          const first = state.move_history.findIndex((rec) => historyGameFilter === "all" || rec.game_number === historyGameFilter);
                          setReplayBefore(false);
                          setReplayBestSteps(null);
                          setReplayIndex(first >= 0 ? first : null);
                        }}
                        title="First move"
                      >
                        |&lt;
                      </button>
                      <button
                        type="button"
                        className="btn-small"
                        onClick={() => {
                          const visible = state.move_history.map((rec, index) => ({ rec, index }))
                            .filter(({ rec }) => historyGameFilter === "all" || rec.game_number === historyGameFilter)
                            .map(({ index }) => index);
                          const current = replayIndex === null ? visible.length : visible.indexOf(replayIndex);
                          if (visible.length) { setReplayBefore(false); setReplayBestSteps(null); setReplayIndex(visible[Math.max(0, current - 1)]); }
                        }}
                        title="Previous move (Left Arrow)"
                      >
                        &lt;
                      </button>
                      <button
                        type="button"
                        className="btn-small"
                        disabled={replayIndex === null}
                        onClick={() => {
                          const visible = state.move_history.map((rec, index) => ({ rec, index }))
                            .filter(({ rec }) => historyGameFilter === "all" || rec.game_number === historyGameFilter)
                            .map(({ index }) => index);
                          const current = visible.indexOf(replayIndex ?? -1);
                          setReplayBefore(false);
                          setReplayBestSteps(null);
                          setReplayIndex(current < 0 || current >= visible.length - 1 ? null : visible[current + 1]);
                        }}
                        title="Next move (Right Arrow)"
                      >
                        &gt;
                      </button>
                      <button
                        type="button"
                        className="btn-small"
                        disabled={replayIndex === null}
                        onClick={() => { setReplayBefore(false); setReplayBestSteps(null); setReplayIndex(null); }}
                        title="Return to Live (Esc)"
                      >
                        Live
                      </button>
                    </div>
                  </div>
                )}

                <label className="settings-field history-game-filter">
                  <span>نمایش حرکت‌های</span>
                  <select value={historyGameFilter} onChange={(e) => {
                    setHistoryGameFilter(e.target.value === "all" ? "all" : Number(e.target.value));
                    setReplayBefore(false);
                    setReplayBestSteps(null);
                    setReplayIndex(null);
                    setGameSummary(null);
                    setGameSummaryGame(null);
                  }}>
                    <option value="all">همهٔ دست‌ها</option>
                    {Array.from(new Set(state.move_history.map((rec) => rec.game_number))).sort((a, b) => a - b).map((game) => (
                      <option key={game} value={game}>دست {game}</option>
                    ))}
                  </select>
                </label>
                <div className="scroll-list">
                  {state.move_history.length === 0 ? (
                    <p className="muted">No moves played yet in Game {state.game_number}.</p>
                  ) : (
                    state.move_history
                      .map((rec, idx) => ({ rec, idx }))
                      .filter(({ rec }) => historyGameFilter === "all" || rec.game_number === historyGameFilter)
                      .map(({ rec, idx }) => (
                        <button
                          type="button"
                          key={idx}
                          className={`move-log-btn ${replayIndex === idx ? "move-log-active" : ""}`}
                          onClick={() => { setReplayBefore(false); setReplayBestSteps(null); setReplayIndex(idx); }}
                        >
                          <span className="muted-inline">G{rec.game_number} · {rec.turn_index}.</span>
                          <span className="mono">
                            {rec.dice ? `${rec.dice.d1}${rec.dice.d2}` : formatHistoryAction(rec.action_type)}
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
                          const reportGame = historyGameFilter === "all" ? state.game_number : historyGameFilter;
                          const summary = await invoke<GameSummary>("analyze_game_summary", {
                            gameNumber: reportGame,
                          });
                          setGameSummary(summary);
                          setGameSummaryGame(reportGame);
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
                        <div><strong>گزارش دست {gameSummaryGame ?? state.game_number}</strong></div>
                        <div>
                          <strong>PR موقت:</strong>{" "}
                          {gameSummary.provisional_pr !== null
                            ? gameSummary.provisional_pr.toFixed(1)
                            : "N/A"}
                          {" • "}تصمیم‌های بررسی‌شده: {gameSummary.total_decisions}
                        </div>
                        <div>
                          مهره‌ها: {gameSummary.checker_decisions} • تصمیم‌های داو: {gameSummary.cube_decisions}
                        </div>
                        <div>
                          Inaccuracies: {gameSummary.inaccuracies} • Mistakes: {gameSummary.mistakes} • Blunders: {gameSummary.blunders}
                        </div>
                        <div className="muted">{gameSummary.note}</div>
                        {gameSummary.decisions.some((decision) =>
                          !decision.is_forced &&
                          decision.error_class !== "None" &&
                          decision.equity_loss_emg >= 0.02
                        ) && (
                          <button type="button" className="btn-primary btn-small" style={{ marginTop: 8 }} onClick={startPracticeFromSummary}>
                            تمرین اشتباهات این دست
                          </button>
                        )}
                        {gameSummary.decisions.length > 0 && (
                          <details className="tutor-feedback-details" style={{ marginTop: 8 }}>
                            <summary>جزئیات {gameSummary.decisions.length} تصمیم بررسی‌شده</summary>
                            <GameSummaryDecisionList
                              decisions={gameSummary.decisions}
                              onReviewDecision={(decision) => {
                                const reportGame = gameSummaryGame ?? state.game_number;
                                const historyIndex = findGameSummaryDecisionIndex(
                                  state.move_history,
                                  reportGame,
                                  decision
                                );
                                if (historyIndex < 0) {
                                  setErrorMsg("موقعیت تاریخی این تصمیم پیدا نشد؛ گزارش با تاریخچهٔ فعلی بازی هم‌خوان نیست.");
                                  return;
                                }
                                setSidebarTab("moves");
                                setHistoryGameFilter(reportGame);
                                setReplayBefore(true);
                                setReplayBestSteps(decision.best_steps ?? null);
                                setReplayIndex(historyIndex);
                              }}
                            />
                          </details>
                        )}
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
                <div className="settings-row">
                  <input ref={ogxmFileInputRef} type="file" accept=".ogxm,application/octet-stream" style={{ display: "none" }} onChange={async (event) => {
                    const file = event.currentTarget.files?.[0]; event.currentTarget.value = ""; if (!file) return;
                    try { const bytes = await file.arrayBuffer(); const document = await hedgeHog.parseOgxm(bytes);
                      const imported = await runAction("import_ogxm_projection", { projection: JSON.stringify(document) }, `Imported HedgeHog OGXM: ${file.name}`);
      if (imported) setHedgehogOgxmProjection(JSON.stringify(document));
                    } catch (error) { setErrorMsg(`OGXM import failed: ${String(error)}`); }
                  }} />
                  <button type="button" className="btn-small" onClick={() => ogxmFileInputRef.current?.click()}>Import HedgeHog .ogxm</button>
                </div>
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
                </div>

                {hedgehogOgxmProjection && (
                  <div className="settings-row">
                    <button type="button" className="btn-small" onClick={async () => {
                      try {
                        const bytes = await hedgeHog.serializeOgxm(JSON.parse(hedgehogOgxmProjection));
                        const url = URL.createObjectURL(new Blob([bytes], { type: "application/octet-stream" }));
                        const link = document.createElement("a"); link.href = url; link.download = "backgammon-match.ogxm"; link.click(); URL.revokeObjectURL(url);
                      } catch (error) { setErrorMsg(`OGXM export failed: ${String(error)}`); }
                    }}>Export original HedgeHog .ogxm</button>
                  </div>
                )}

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
                  {savedList.length === 0 && <p className="muted">هنوز مسابقه‌ای ذخیره نشده است.</p>}
                  {savedList
                    .filter((item) => {
                      const q = savedSearch.trim().toLowerCase();
                      if (!q) return true;
                      return (
                        item.mode.toLowerCase().includes(q) ||
                        item.id.toLowerCase().includes(q) ||
                        `${item.score_white}-${item.score_black}`.includes(q) ||
                        String(item.game_number).includes(q) ||
                        item.updated_at.toLowerCase().includes(q)
                      );
                    })
                    .map((item) => (
                      <div key={item.id} className="saved-match-row">
                        <button
                          type="button"
                          className="move-option saved-match-load"
                          onClick={() => runAction("load_saved_match", { id: item.id }, "Loaded saved match")}
                        >
                          <strong>{item.mode} ({item.score_white}-{item.score_black})</strong>
                          <span className="muted-inline">دست {item.game_number} · {new Date(item.updated_at).toLocaleString()}</span>
                        </button>
                        <button
                          type="button"
                          className="btn-small btn-danger"
                          aria-label="حذف مسابقه ذخیره‌شده"
                          title="حذف مسابقه ذخیره‌شده"
                          onClick={async () => {
                            if (!window.confirm("این مسابقهٔ ذخیره‌شده حذف شود؟ این کار قابل بازگشت نیست.")) return;
                            try {
                              await invoke("delete_saved_match", { id: item.id });
                              setSavedList((current) => current.filter((entry) => entry.id !== item.id));
                              setStatusMsg("مسابقهٔ ذخیره‌شده حذف شد.");
                            } catch (e) {
                              setErrorMsg(String(e));
                            }
                          }}
                        >
                          حذف
                        </button>
                      </div>
                    ))}
                </div>
              </div>
            )}
          </div>
        </aside>
      </main>
      {practiceSession.length > 0 && (
        <PracticePanel
          cards={practiceSession}
          onAnswer={handlePracticeAnswer}
          onReplayPosition={handleReplayPracticePosition}
          onClose={() => setPracticeSession([])}
        />
      )}
      {showStudy && (
        <StudyPanel
          currentOgid={snapshot?.ogid ?? null}
          currentDice={snapshot?.state.dice ? [snapshot.state.dice.d1, snapshot.state.dice.d2] : null}
          analysisModelId={hedgehogModel}
          previewSnapshot={studyPreviewSnapshot}
          onPreviewOgid={async (value) => {
            const requestId = ++studyPreviewRequestRef.current;
            try {
              const preview = await invoke<MatchSnapshot>("preview_ogid_position", { ogid: value });
              if (requestId === studyPreviewRequestRef.current) setStudyPreviewSnapshot(preview);
            } catch (error) {
              if (requestId === studyPreviewRequestRef.current) setErrorMsg(String(error));
            }
          }}
          onAnalyzePosition={handleAnalyzeStudyPosition}
          onEvaluateMove={handleEvaluateStudyMove}
          onAppendStudyMove={async (position, steps) =>
            invoke<string>("get_ogid_after_move", { positionBefore: position, playedSteps: steps })
          }
          onPreviewState={async (position) => {
            const requestId = ++studyPreviewRequestRef.current;
            const preview = await invoke<MatchSnapshot>("preview_study_state", { position });
            if (requestId === studyPreviewRequestRef.current) setStudyPreviewSnapshot(preview);
            return preview;
          }}
          onClose={() => { studyPreviewRequestRef.current += 1; setShowStudy(false); setStudyPreviewSnapshot(null); }}
        />
      )}
      {showTranscribe && (
        <TranscribePanel
          currentOgid={snapshot?.ogid ?? null}
          currentPlayer={snapshot?.state.turn ?? "White"}
          onClose={() => setShowTranscribe(false)}
        />
      )}
      {showGuide && <GuideModal onClose={() => setShowGuide(false)} />}
    </div>
  );
}

export default App;
