import { useCallback, useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Board } from "./components/Board";
import { HintPanel } from "./components/HintPanel";
import { GameSummaryDecisionList } from "./components/GameSummaryDecisionList";
import { findGameSummaryDecisionIndex } from "./engine/gameReview";
import { PracticePanel } from "./components/PracticePanel";
import { StudyPanel } from "./components/StudyPanel";
import { TranscribePanel } from "./components/TranscribePanel";
import { GuideModal } from "./components/GuideModal";
import { hedgeHog, hedgeHogSharded, HedgeHogCubeOwner, HedgeHogModelId, HedgeHogMove, HedgeHogShouldTake } from "./engine/hedgehog";
import { buildHedgeHogCubeOfferAdvice, buildHedgeHogShouldTakeContext, getCubeDecisionPositionKey, isCubeOfferAdviceRelevant, isPendingOpponentCubeOffer, isUsableHedgeHogTakeAdvice, type CubeDecisionMetadata } from "./engine/cubeAdvice";
import { formatTutorScoreLoss, makeTutorMoveKey, topTutorCandidates } from "./engine/tutorMoves";
import { getDeferredTutorOutcome, getTutorAnalysisEngine, getTutorPolicyAction, isTutorPositionCurrent, shouldShowTutorBestMoveArrows, type TutorHoldFrom } from "./engine/tutorPolicy";
import { shouldAnalyzeTutorChecker, shouldAnalyzeTutorCube, type TutorHelpFor } from "./engine/tutorScope";
import { getReplayCubeAtHistory, getReplayPhase, getReplayResignationOffer, getReplayScoreAtHistory, getReplayTurn } from "./engine/replayState";
import { getAnalysisPositionKey, isAnalysisPositionCurrent } from "./engine/analysisFreshness";
import { getDeferredHintsOutcome, isCompleteLegalMove, shouldDeferHintsUntilAiIdle } from "./engine/hintsScheduling";
import { DEFAULT_AI_STEP_DELAY_MS, INSTANT_AI_STEP_DELAY_MS, createCancellableSleep, getAutoPlayStepWaitMs, getAutoPlayTiming, shouldAutoPlayStartAnotherGame, shouldCancelComputerTurnOnAutoPlayStop, shouldCancelComputerTurnBeforeModeSwitch, shouldRunComputerTurn } from "./engine/autoPlay";
import { isCurrentAiCancellation } from "./engine/aiCancellation";
import { getAvailableResignationLevels } from "./engine/resignation";
import { createSerialTaskQueue } from "./utils/serialTaskQueue";
import { getOpeningRollPlayerDice } from "./utils/openingRoll";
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
  setSoundVolume,
} from "./utils/sound";
import {
  Board as BoardType,
  CheckerStep,
  ClockMode,
  ClockState,
  CubeOfferAdvice,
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
  ResignationLevel,
  ResumeGamePayload,
  ResumePromptInfo,
  RolloutProfile,
  RolloutResult,
  SavedMatchSummary,
} from "./types/game";
import "./styles/app.css";


function formatClockTime(milliseconds: number): string {
  const seconds = Math.ceil(Math.max(0, milliseconds) / 1000);
  return String(Math.floor(seconds / 60)).padStart(2, "0") + ":" + String(seconds % 60).padStart(2, "0");
}

function toHedgeHogTutorCandidates(candidates: HedgeHogMove[]) {
  return candidates.map((candidate, index) => {
    const equity = [candidate.equity_nply, candidate.cubeless_equity, candidate.eval?.equity]
      .find((value): value is number => typeof value === "number" && Number.isFinite(value));
    if (equity === undefined) throw new Error(`HedgeHog candidate ${index + 1} has no finite equity score.`);
    return { resulting_ogid: candidate.resulting_ogid, move_notation: candidate.move_notation, equity, mwc: candidate.mwc ?? null };
  });
}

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
  const [soundVolume, setSoundVolumeState] = useState(() => {
    try {
      const value = Number(window.localStorage?.getItem("bg_sound_volume") ?? "100");
      return Number.isFinite(value) ? Math.max(0, Math.min(100, value)) : 100;
    } catch { return 100; }
  });
  const [boardTheme, setBoardTheme] = useState<"slate" | "burrow" | "warren" | "bristle" | "hedgerow">(() => {
    try {
      const value = window.localStorage?.getItem("bg_board_theme");
      return value === "slate" || value === "warren" || value === "bristle" || value === "hedgerow" ? value : "burrow";
    } catch { return "burrow"; }
  });
  const [pipCountMode, setPipCountMode] = useState<"show" | "hover" | "hide">(() => {
    try {
      const saved = window.localStorage?.getItem("bg_pip_count_mode");
      if (saved === "show" || saved === "hover" || saved === "hide") return saved;
      return window.localStorage?.getItem("bg_show_pip_counts") === "false" ? "hide" : "show";
    } catch { return "show"; }
  });
  const [showPointNumbers, setShowPointNumbers] = useState(() => {
    try { return window.localStorage?.getItem("bg_show_point_numbers") !== "false"; } catch { return true; }
  });
  const [autoSaveError, setAutoSaveError] = useState<string | null>(null);
  const [resumePrompt, setResumePrompt] = useState<ResumePromptInfo | null>(null);
  const [homeScreen, setHomeScreen] = useState(false);
  const [restoredPendingSteps, setRestoredPendingSteps] = useState<CheckerStep[]>([]);
  const [restoredDiceSwapped, setRestoredDiceSwapped] = useState(false);
  const [isAiThinking, setIsAiThinking] = useState(false);
  const aiRunningRef = useRef(false);
  const aiRunIdRef = useRef(0);
  const aiCancelRequestRef = useRef(0);
  const [aiPendingSteps, setAiPendingSteps] = useState<CheckerStep[]>([]);
  const [tutorMode, setTutorMode] = useState<"hands_off" | "hints" | "tutor">(() => {
    try {
      const saved = window.localStorage?.getItem("bg_tutor_mode");
      if (saved === "hands_off" || saved === "hints" || saved === "tutor") return saved;
    } catch { /* use safe default */ }
    return "hands_off";
  });
  const [tutorHelpFor, setTutorHelpFor] = useState<TutorHelpFor>(() => {
    try {
      const saved = window.localStorage?.getItem("bg_tutor_help_for");
      return saved === "checker" || saved === "cube" ? saved : "all";
    } catch { return "all"; }
  });
  const [tutorHoldFrom, setTutorHoldFrom] = useState<TutorHoldFrom>(() => {
    try {
      return window.localStorage?.getItem("bg_tutor_hold_from") === "blunders" ? "blunders" : "errors";
    } catch { return "errors"; }
  });
  const [tutorWarning, setTutorWarning] = useState<{
    messageFa: string;
    pendingSteps: CheckerStep[];
    committed: boolean;
    bestSteps?: CheckerStep[] | null;
    showHint?: boolean;
    evaluation?: MoveDecisionEvaluation | null;
  } | null>(null);
  const [pendingHint, setPendingHint] = useState<{
    positionBefore: MatchState;
    steps: CheckerStep[];
    positionOgid: string;
  } | null>(null);
  const [tutorFeedback, setTutorFeedback] = useState<MoveDecisionEvaluation | null>(null);
  const [cubeResponseAdvice, setCubeResponseAdvice] = useState<HedgeHogShouldTake | null>(null);
  const [cubeAdviceLoading, setCubeAdviceLoading] = useState(false);
  const [cubeAdviceError, setCubeAdviceError] = useState<string | null>(null);
  const [cubeOfferAdvice, setCubeOfferAdvice] = useState<CubeOfferAdvice | null>(null);
  const [cubeOfferAdviceLoading, setCubeOfferAdviceLoading] = useState(false);
  const [cubeOfferAdviceError, setCubeOfferAdviceError] = useState<string | null>(null);
  const cubeOfferRunIdRef = useRef(0);
  const [isTutorAnalyzing, setIsTutorAnalyzing] = useState(false);
  const tutorRunIdRef = useRef(0);
  const tutorEvaluationRef = useRef<{
    key: string;
    runId: number;
    promise: Promise<MoveDecisionEvaluation | null>;
  } | null>(null);
  const lastBlockedSoundKeyRef = useRef<string | null>(null);
  const [snapshot, setSnapshot] = useState<MatchSnapshot | null>(null);
  const [clockState, setClockState] = useState<ClockState | null>(null);
  const snapshotRef = useRef<MatchSnapshot | null>(null);
  snapshotRef.current = snapshot;
  const cubeDecisionPositionKey = snapshot?.state && snapshot.state.phase === "NeedRollOrDouble" && snapshot.can_double
    ? getCubeDecisionPositionKey(snapshot.state) : null;
  const [mwcInfo, setMwcInfo] = useState<MatchMwcInfo | null>(null);
  const [savedList, setSavedList] = useState<SavedMatchSummary[]>([]);
  const [engineInfo, setEngineInfo] = useState<EngineInfo | null>(null);
  const [enginePathInput, setEnginePathInput] = useState("");
  const [hintResult, setHintResult] = useState<HintAnalysisResult | null>(null);
  const [hintResultPositionKey, setHintResultPositionKey] = useState<string | null>(null);
  const [selectedHintIdx, setSelectedHintIdx] = useState(0);
  const [isAnalyzing, setIsAnalyzing] = useState(false);
  const analysisRunIdRef = useRef(0);
  const [reviewEachGameMode, setReviewEachGameMode] = useState<"unlimited" | "always" | "never">(() => {
    try {
      const saved = window.localStorage?.getItem("bg_review_each_game_mode");
      if (saved === "unlimited" || saved === "always" || saved === "never") return saved;
      return window.localStorage?.getItem("bg_review_each_game") === "true" ? "always" : "never";
    } catch { return "never"; }
  });
  const [afterGameBehavior, setAfterGameBehavior] = useState<"wait" | "auto">(() => {
    try { return window.localStorage?.getItem("bg_after_game_behavior") === "auto" ? "auto" : "wait"; }
    catch { return "wait"; }
  });
  const reviewedGameRef = useRef<string | null>(null);
  const autoStartedGameRef = useRef<string | null>(null);
  const [playDepth, setPlayDepth] = useState<1 | 2 | 3>(() => {
    try {
      const value = Number(window.localStorage?.getItem("bg_play_depth") ?? "2");
      return value === 1 || value === 3 ? value : 2;
    } catch { return 2; }
  });
  const [lookaheadRolls, setLookaheadRolls] = useState(() => {
    try {
      const saved = Number(window.localStorage?.getItem("bg_analysis_depth") ?? "0");
      return Number.isInteger(saved) && saved >= 0 && saved <= 3 ? saved : 0;
    } catch { return 0; }
  });
  const [equityPrecision, setEquityPrecision] = useState<1 | 2 | 3 | 4>(() => {
    try {
      const value = Number(window.localStorage?.getItem("bg_equity_precision") ?? "2");
      return value === 1 || value === 3 || value === 4 ? value : 2;
    } catch { return 3; }
  });
  const [moveListDensity, setMoveListDensity] = useState<"compact" | "detailed">(() => {
    try { return window.localStorage?.getItem("bg_move_list_density") === "compact" ? "compact" : "detailed"; }
    catch { return "detailed"; }
  });
  const [analysisError, setAnalysisError] = useState<string | null>(null);
  const visibleHintResult = hintResult && isAnalysisPositionCurrent(hintResultPositionKey, snapshot) ? hintResult : null;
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
  const [newMatchClockMode, setNewMatchClockMode] = useState<ClockMode>("disabled");
  const [newMatchClockMinutes, setNewMatchClockMinutes] = useState(10);
  const [newMatchClockReservePerPoint, setNewMatchClockReservePerPoint] = useState(120);
  const [newMatchClockDelay, setNewMatchClockDelay] = useState(12);
  const [newMatchClockIncrement, setNewMatchClockIncrement] = useState(3);
  const [newMatchClockReset, setNewMatchClockReset] = useState(false);
  const [newMatchTimeoutRule, setNewMatchTimeoutRule] = useState<"forfeit_match" | "lose_game" | "penalty_points">("lose_game");
  const [newMatchType, setNewMatchType] = useState<"match" | "unlimited">("match");
  const [newMatchCoaching, setNewMatchCoaching] = useState<"hands_off" | "hints" | "tutor">("tutor");
  const [newMatchCube, setNewMatchCube] = useState<"cube" | "no_cube">("cube");
  const [newMatchMore, setNewMatchMore] = useState(false);
  const [newMatchJacoby, setNewMatchJacoby] = useState(true);
  const [newMatchBeaver, setNewMatchBeaver] = useState(true);
  const [showMatchMenu, setShowMatchMenu] = useState(false);
  const [showResignationMenu, setShowResignationMenu] = useState(false);
  const [showSettings, setShowSettings] = useState(false);
  const [showTutorPopover, setShowTutorPopover] = useState(false);
  const [missedDoublePrompt, setMissedDoublePrompt] = useState<number | null>(null);
  const [activeSettingsTab, setActiveSettingsTab] = useState<"play" | "analysis" | "board" | "engine">("play");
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
  const [checkerAnimationEnabled, setCheckerAnimationEnabled] = useState(() => {
    try { return window.localStorage?.getItem("bg_checker_animation_enabled") !== "false"; } catch { return true; }
  });
  const [autoPlay, setAutoPlay] = useState(false);
  const aiCycleStoppingRef = useRef(false);
  const [autoPlayScope, setAutoPlayScope] = useState<"one_game" | "whole_match">(() => {
    try {
      return window.localStorage?.getItem("bg_auto_play_scope") === "whole_match" ? "whole_match" : "one_game";
    } catch { return "one_game"; }
  });
  const aiStepDelayRef = useRef(aiStepDelayMs);
  const checkerAnimationDurationRef = useRef(checkerAnimationDurationMs);
  const autoPlayScopeRef = useRef(autoPlayScope);
  useEffect(() => { aiStepDelayRef.current = aiStepDelayMs; }, [aiStepDelayMs]);
  useEffect(() => { checkerAnimationDurationRef.current = checkerAnimationEnabled ? checkerAnimationDurationMs : 0; }, [checkerAnimationDurationMs, checkerAnimationEnabled]);
  useEffect(() => { setSoundEnabled(soundOn); }, [soundOn]);
  useEffect(() => { setSoundVolume(soundVolume); }, [soundVolume]);
  useEffect(() => { autoPlayScopeRef.current = autoPlayScope; }, [autoPlayScope]);
  const [savedSearch, setSavedSearch] = useState("");
  const [undoTrigger, setUndoTrigger] = useState(0);
  const [clearPendingTrigger, setClearPendingTrigger] = useState(0);
  const uiAutosaveQueueRef = useRef(createSerialTaskQueue());
  const [ogxmExport, setOgxmExport] = useState<string | null>(null);

  // A late cancellation response must not overwrite a newer live-game snapshot.
  const cancelAiTurn = useCallback(async () => {
    const requestId = ++aiCancelRequestRef.current;
    // Rust cancels GNUbg; both local clients must also be interrupted because
    // live Auto-play uses the sharded client while Tutor/Hints use the single worker.
    hedgeHog.interrupt();
    hedgeHogSharded.interrupt();
    const cancelledSnapshot = await invoke<MatchSnapshot>("cancel_ai_turn");
    if (isCurrentAiCancellation(requestId, aiCancelRequestRef.current)) {
      setSnapshot(cancelledSnapshot);
    }
    return cancelledSnapshot;
  }, []);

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
          setHomeScreen(true);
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
          // HedgeHog is a frontend worker engine; keep Auto selected in Rust
          // so its emergency live-move fallback is GNUbg -> native heuristic.
          await invoke("set_active_engine_kind", { kind: saved === "hedgehog" ? "auto" : saved });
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

  const syncUiAutoSave = (
    pendingSteps: CheckerStep[],
    diceSwapped: boolean,
    nextVsComputer = vsComputer
  ): Promise<boolean> => uiAutosaveQueueRef.current(async () => {
    try {
      await invoke("sync_ui_autosave", {
        pendingSteps,
        diceSwapped,
        vsComputer: nextVsComputer,
      });
      setAutoSaveError(null);
      return true;
    } catch (e) {
      setAutoSaveError(`خطا در ذخیره خودکار: ${String(e)}`);
      return false;
    }
  });

  const handleResumePreviousGame = async () => {
    try {
      const payload = await invoke<ResumeGamePayload>("resume_previous_game");
      tutorRunIdRef.current += 1;
      setTutorFeedback(null);
      setRestoredPendingSteps(payload.pending_steps);
      setRestoredDiceSwapped(payload.dice_swapped);
      setVsComputer(payload.vs_computer);
      try { window.localStorage?.setItem("bg_vs_computer", String(payload.vs_computer)); } catch { /* session choice still applies */ }
      setSnapshot(payload.snapshot);
      const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
      setMwcInfo(mwc);
      setResumePrompt(null);
      setHomeScreen(false);
      setAutoSaveError(null);
      setStatusMsg("بازی قبلی با موفقیت بازیابی شد.");
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  const handleStartFreshFromPrompt = async () => {
    try {
      const snap = await invoke<MatchSnapshot>("discard_autosave_and_start_new");
      tutorRunIdRef.current += 1;
      setTutorFeedback(null);
      setRestoredPendingSteps([]);
      setRestoredDiceSwapped(false);
      setVsComputer(false);
      setAutoPlay(false);
      setAiPendingSteps([]);
      setIsAiThinking(false);
      try { window.localStorage?.setItem("bg_vs_computer", "false"); } catch { /* session choice still applies */ }
      setSnapshot(snap);
      const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
      setSavedList(list);
      const mwc = await invoke<MatchMwcInfo | null>("get_current_mwc");
      setMwcInfo(mwc);
      setResumePrompt(null);
      setHomeScreen(false);
      setAutoSaveError(null);
      setStatusMsg("بازی جدید شروع شد (بازی قبلی در لیست Saved ذخیره ماند).");
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  useEffect(() => {
    setSoundEnabled(soundOn);
  }, [soundOn]);

  useEffect(() => {
    refresh();
  }, []);

  // Replay is read-only. Cancel once on entry, not on every history scrub.
  // Ignore a late response if the user leaves Replay or a newer action starts.
  const isReplaying = replayIndex !== null;
  useEffect(() => {
    setClockState(snapshot?.state.clock ?? null);
  }, [snapshot?.state.clock]);

  useEffect(() => {
    // Keep backend ticking/checkpointing even while read-only history replay is open.
    if (!clockState?.running) return;
    let cancelled = false;
    let inFlight = false;
    const timer = window.setInterval(async () => {
      if (inFlight) return;
      inFlight = true;
      try {
        const next = await invoke<MatchSnapshot>("tick_match_clock");
        if (cancelled) return;
        setClockState(next.state.clock ?? null);
        const current = snapshotRef.current;
        const stateChanged = !current
          || next.state.phase !== current.state.phase
          || next.state.score[0] !== current.state.score[0]
          || next.state.score[1] !== current.state.score[1]
          || next.state.clock?.running !== current.state.clock?.running
          || next.state.clock?.active_player !== current.state.clock?.active_player
          || next.state.clock?.timed_out_by !== current.state.clock?.timed_out_by
          || next.state.cube_disabled_for_game !== current.state.cube_disabled_for_game;
        if (stateChanged && (!isReplaying || next.state.clock?.timed_out_by != null)) setSnapshot(next);
      } catch (error) {
        if (!cancelled) setErrorMsg("خطا در به‌روزرسانی ساعت: " + String(error));
      } finally {
        inFlight = false;
      }
    }, 500);
    return () => { cancelled = true; window.clearInterval(timer); };
  }, [isReplaying, clockState?.running, clockState?.active_player]);

  useEffect(() => {
    if (!isReplaying) return;
    let active = true;
    void cancelAiTurn().catch((error) => {
      if (active) setErrorMsg(`توقف نوبت رایانه هنگام ورود به بازپخش ناموفق بود: ${String(error)}`);
    });
    return () => {
      active = false;
      aiCancelRequestRef.current += 1;
    };
  }, [isReplaying, cancelAiTurn]);

  // Keyboard shortcuts: Space = Roll/Opening/Confirm, Z = Undo, Left/Right = Replay scrub, Escape = Live
  useEffect(() => {
    const handleKeyDown = (e: KeyboardEvent) => {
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
        if (e.repeat || replayIndex !== null || autoPlay) return;
        const { phase, turn } = snapshot.state;
        if (phase === "OpeningRoll") {
          e.preventDefault();
          runAction("roll_opening_dice");
        } else if (phase === "NeedRollOrDouble" && (!vsComputer || turn === "White")) {
          e.preventDefault();
          runAction("roll_dice");
        }
      } else if ((e.key === "z" || e.key === "Z") && replayIndex === null) {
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

  // Evaluate the exact pending offer from the responder's pre-double perspective.
  // A stable position key keeps the card mounted without re-running analysis on clock ticks.
  const cubeResponseOffer = snapshot?.state;
  const cubeResponsePlayer = cubeResponseOffer?.cube.offered_by === "White" ? "Black" : "White";
  const shouldAnalyzeCubeResponse = Boolean(
    cubeResponseOffer &&
    isPendingOpponentCubeOffer(
      cubeResponseOffer,
      replayIndex !== null,
      vsComputer ? "White" : cubeResponsePlayer,
    )
  );
  const cubeResponsePositionKey = shouldAnalyzeCubeResponse && cubeResponseOffer
    ? getCubeDecisionPositionKey(cubeResponseOffer)
    : null;
  const cubeResponseOgid = shouldAnalyzeCubeResponse ? snapshot?.ogid ?? null : null;

  useEffect(() => {
    if (!cubeResponsePositionKey || !cubeResponseOgid || !snapshot) {
      setCubeResponseAdvice(null);
      setCubeAdviceError(null);
      setCubeAdviceLoading(false);
      return;
    }

    let cancelled = false;
    setCubeResponseAdvice(null);
    setCubeAdviceError(null);
    setCubeAdviceLoading(true);

    try {
      const context = buildHedgeHogShouldTakeContext({ ...snapshot, ogid: cubeResponseOgid });
      hedgeHog.shouldTake(context, hedgehogModel)
        .then((advice) => {
          // HedgeHog's shouldTake API guarantees the decision itself, but
          // winProb/takePoint are optional in the public response. Do not discard
          // a valid Take/Pass verdict just because optional display metrics are absent.
          if (!isUsableHedgeHogTakeAdvice(advice)) {
            throw new Error(advice.reason || "HedgeHog could not determine a Take/Pass decision for this cube offer.");
          }
          if (!cancelled) {
            setCubeResponseAdvice(advice);
          }
        })
        .catch((error) => {
          if (!cancelled) setCubeAdviceError(String(error));
        })
        .finally(() => {
          if (!cancelled) setCubeAdviceLoading(false);
        });
    } catch (error) {
      setCubeAdviceError(String(error));
      setCubeAdviceLoading(false);
    }

    return () => { cancelled = true; };
  }, [cubeResponsePositionKey, cubeResponseOgid, hedgehogModel]);


  // Tutor evaluates the current player's Double/No Double decision before it is committed.
  // Match Play and standard Money Games use HedgeHog; Jacoby/Beaver or an explicitly
  // selected GNUbg engine use GNUbg's cubeful analysis.
  useEffect(() => {
    const state = snapshot?.state;
    if (!shouldAnalyzeTutorCube(tutorMode, tutorHelpFor) || replayIndex !== null || autoPlay || !state ||
        !cubeDecisionPositionKey || !snapshot?.can_double || (vsComputer && state.turn !== "White")) {
      const current = snapshotRef.current?.state;
      if (!current || !cubeOfferAdvice || !isCubeOfferAdviceRelevant(current, cubeOfferAdvice)) {
        setCubeOfferAdvice(null);
        setCubeOfferAdviceError(null);
        setCubeOfferAdviceLoading(false);
      }
      return;
    }

    const metadata: CubeDecisionMetadata = {
      decision_match_id: state.id,
      decision_game_number: state.game_number,
      decision_turn_index: state.turn_index,
      decision_player: state.turn,
      position_key: cubeDecisionPositionKey,
    };
    const runId = ++cubeOfferRunIdRef.current;
    let cancelled = false;
    const specialMoneyRules = state.mode === "MoneyGame" && (state.jacoby || state.beaver);
    const useHedgeHog = state.mode === "MatchPlay" || (activeEngine !== "gnubg" && !specialMoneyRules);
    setCubeOfferAdvice(null);
    setCubeOfferAdviceError(null);
    setCubeOfferAdviceLoading(true);

    const analyze = async (): Promise<CubeOfferAdvice> => {
      if (!useHedgeHog) {
        return invoke<CubeOfferAdvice>("get_cube_offer_advice", { decisionState: state });
      }
      if (!snapshot.ogid) throw new Error("OGID برای تحلیل تصمیم کیوب در دسترس نیست.");
      const owner: HedgeHogCubeOwner = state.cube.owner === null
        ? "center" : state.cube.owner === state.turn ? "self" : "opponent";
      const index = state.turn === "White" ? 0 : 1;
      const decision = await hedgeHog.getCubeDecision(
        snapshot.ogid, state.cube.value, owner, state.target_score,
        state.score[index] ?? 0, state.score[1 - index] ?? 0, 2,
        state.is_crawford, hedgehogModel,
      );
      return buildHedgeHogCubeOfferAdvice(decision, state);
    };

    void analyze()
      .then((advice) => {
        if (cancelled || runId !== cubeOfferRunIdRef.current) return;
        if (isCubeOfferAdviceRelevant(snapshotRef.current?.state, metadata)) {
          setCubeOfferAdvice({ ...advice, ...metadata });
        }
      })
      .catch((error) => {
        if (!cancelled && runId === cubeOfferRunIdRef.current) setCubeOfferAdviceError(String(error));
      })
      .finally(() => {
        if (!cancelled && runId === cubeOfferRunIdRef.current) setCubeOfferAdviceLoading(false);
      });

    return () => {
      const current = snapshotRef.current?.state;
      if (!isCubeOfferAdviceRelevant(current, metadata)) {
        cancelled = true;
        if (runId === cubeOfferRunIdRef.current) {
          cubeOfferRunIdRef.current += 1;
          if (useHedgeHog) hedgeHog.interrupt();
          else void invoke("cancel_engine_analysis").catch(() => {});
        }
      }
    };
  }, [cubeDecisionPositionKey, tutorMode, tutorHelpFor, replayIndex, autoPlay, snapshot, vsComputer, activeEngine, hedgehogModel]);

  useEffect(() => {
    if (cubeOfferAdvice && !isCubeOfferAdviceRelevant(snapshot?.state, cubeOfferAdvice)) {
      setCubeOfferAdvice(null);
    }
  }, [snapshot, cubeOfferAdvice]);

  // Deliberately do not run Tutor searches while the player is moving.
  // Analysis starts only after the player submits a move, avoiding background
  // engine load and keeping checker dragging/animation responsive.

  const handleRollResultFeedback = (snap: MatchSnapshot) => {
    playDiceSound();
    const last = snap.state.move_history[snap.state.move_history.length - 1];
    if (last && last.action_type === "pass_no_legal_move" && last.dice) {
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
        setStatusMsg("Forced — هیچ حرکت قانونی با این تاس‌ها نبود؛ نوبت خودکار منتقل شد.");
      }
    }
  };

  useEffect(() => {
    if (!snapshot) return;
    if (!shouldRunComputerTurn(vsComputer, autoPlay, true, homeScreen, aiRunningRef.current, resumePrompt !== null, replayIndex !== null, aiCycleStoppingRef.current)) return;
    const { turn, phase, cube, dice, resignation_offer } = snapshot.state;
    // Manual play uses the visible Re-roll Opening action; Auto-play re-rolls
    // through this loop. Never run both paths for the same tie.
    if (phase === "OpeningRoll" && dice && dice.d1 === dice.d2 && !autoPlay) return;
    const activeDecisionPlayer =
      phase === "ResignationOffered" && resignation_offer
        ? (resignation_offer.offered_by === "White" ? "Black" : "White")
        : phase === "CubeOffered" || phase === "BeaverOffered"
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
        // Every asynchronous Auto-play cycle gets a backend cancellation token.
        // Home/mode changes invalidate it even if the board snapshot itself is unchanged.
        const expectedGeneration = await invoke<number>("begin_ai_turn");
        if (cancelled) return;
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
          const nextSnap = await invoke<MatchSnapshot>("start_next_game_if_unchanged", { expectedState: snapshot.state, expectedGeneration });
          if (!cancelled) {
            setSnapshot(nextSnap);
          }
          return;
        }
        if (phase === "OpeningRoll") {
          await sleep(pace.roll);
          if (cancelled) return;
          const openingSnap = await invoke<MatchSnapshot>("roll_opening_dice_if_unchanged", { expectedState: snapshot.state, expectedGeneration });
          if (!cancelled) {
            handleRollResultFeedback(openingSnap);
            setSnapshot(openingSnap);
          }
          return;
        }
        if (phase === "ResignationOffered") {
          await sleep(pace.decision);
          if (cancelled) return;
          const nextSnap = await invoke<MatchSnapshot>("play_ai_turn", { expectedState: snapshot.state, expectedGeneration, autoPlay });
          if (!cancelled) {
            if (
              (nextSnap.state.phase === "GameOver" || nextSnap.state.phase === "MatchOver") &&
              nextSnap.state.last_game_winner
            ) {
              playGameEndSound(
                nextSnap.state.last_game_winner[0] === "White",
                nextSnap.state.phase === "MatchOver"
              );
            }
            setSnapshot(nextSnap);
            setStatusMsg(nextSnap.state.last_game_winner
              ? "پاسخ به پیشنهاد انصراف ثبت شد."
              : "رایانه پیشنهاد انصراف را رد کرد و بازی ادامه دارد.");
          }
          return;
        }

        if (phase === "CubeOffered" || phase === "BeaverOffered") {
          await sleep(pace.decision);
          if (cancelled) return;
          const nextSnap = await invoke<MatchSnapshot>("play_ai_turn", { expectedState: snapshot.state, expectedGeneration, autoPlay });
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

          // The live AI may make a cube decision, but it never offers resignation.
          // Standard positions use HedgeHog 2-ply; Jacoby/Beaver keep GNUbg's
          // verified cube path. Both paths are revalidated against this snapshot.
          const requiresGnuBgCubeRules =
            snapshot.state.mode === "MoneyGame" &&
            (snapshot.state.jacoby || snapshot.state.beaver);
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
              if (!cubeDecision.eval) {
                throw new Error("HedgeHog 2-ply cube analysis returned no evaluation.");
              }
              cubeSnap = await invoke<MatchSnapshot>("apply_ai_cube_decision_from_hedgehog", {
                expectedState: snapshot.state,
                expectedGeneration,
                shouldDouble: cubeDecision.shouldDouble,
                cubeDisabled: cubeDecision.cubeDisabled,
                autoPlay,
              });
            } catch (error) {
              if (cancelled) return;
              // Never stall the live turn if the local cube API is unavailable.
              cubeSnap = await invoke<MatchSnapshot>("check_ai_turn_decision", {
                expectedState: snapshot.state,
                expectedGeneration,
                includeCube: true,
                autoPlay,
              });
            }
          } else {
            cubeSnap = await invoke<MatchSnapshot>("check_ai_turn_decision", {
              expectedState: snapshot.state,
              expectedGeneration,
              includeCube: true,
              autoPlay,
            });
          }
          if (cancelled) return;
          if (cubeSnap.state.phase === "CubeOffered") {
            playCubeOfferSound();
            setSnapshot(cubeSnap);
            setHintResult(null);
            setStatusMsg("رایانه پیشنهاد دوبرابر کردن مکعب را داده است.");
            return;
          }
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
            expectedGeneration,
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
                try {
                  if (!snapshot.ogid || !snapshot.state.dice) {
                    throw new Error("HedgeHog به شناسه OGID و تاس‌های معتبر نیاز دارد.");
                  }
                  const candidates = await hedgeHogSharded.getMoves(
                    snapshot.ogid,
                    snapshot.state.dice.d1,
                    snapshot.state.dice.d2,
                    Math.min(playDepth, 2),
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
                } catch (hedgehogError) {
                  if (cancelled) throw hedgehogError;
                  // The backend Auto engine tries GNUbg and then the native heuristic.
                  // The final commit still validates this exact snapshot and generation.
                  const fallbackSteps = await invoke<CheckerStep[] | null>("get_ai_best_move", {
                    expectedState: snapshot.state,
                    expectedGeneration,
                    lookaheadRolls: playDepth,
                  });
                  if (!fallbackSteps?.length) {
                    throw new Error(
                      `HedgeHog failed (${String(hedgehogError)}); the fallback engine could not produce a legal move either.`
                    );
                  }
                  setStatusMsg("HedgeHog در این نوبت پاسخ نداد؛ حرکت با موتور جایگزین انتخاب شد.");
                  return fallbackSteps;
                }
              })()
            : await invoke<CheckerStep[] | null>("get_ai_best_move", {
                expectedState: snapshot.state,
                expectedGeneration,
                lookaheadRolls: playDepth,
              });
          if (cancelled) return;
          // Live dice rolls resolve forced passes before entering NeedMove.
          // An absent or empty engine result here is therefore a failed AI
          // decision, not a move that can be committed to the match.
          if (!aiSteps || aiSteps.length === 0) {
            setErrorMsg("رایانه نتوانست برای این وضعیت حرکت قانونی پیدا کند. وضعیت بازی تغییر نکرده است.");
            return;
          }

          setAiPendingSteps([]);
          for (let i = 0; i < aiSteps.length; i++) {
            if (cancelled) return;
            const animationDurationForStep = checkerAnimationDurationRef.current;
            setAiPendingSteps(aiSteps.slice(0, i + 1));
            await sleep(getAutoPlayStepWaitMs(aiStepDelayRef.current, animationDurationForStep));
          }
          await sleep(pace.end);
          if (cancelled) return;

          const finalSnap = await invoke<MatchSnapshot>("apply_ai_move_if_unchanged", { expectedState: snapshot.state, steps: aiSteps, expectedGeneration });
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
      hedgeHogSharded.interrupt();
      if (aiRunIdRef.current === myRunId) {
        aiRunningRef.current = false;
      }
    };
  }, [vsComputer, autoPlay, snapshot, homeScreen, resumePrompt, replayIndex, tutorMode, activeEngine, hedgehogModel, playDepth]);

  const runAction = async (
    cmd: string,
    args?: Record<string, unknown>,
    msg?: string,
    preserveTutorState = false
  ): Promise<boolean> => {
    const resetRestoredMove =
      ["new_match", "roll_dice", "roll_opening_dice", "apply_move", "start_next_game",
        "discard_autosave_and_start_new", "respond_double", "respond_beaver",
        "import_ogxm", "load_xgid_position", "load_ogid_position"].includes(cmd) ||
      (cmd === "respond_resignation" && Boolean(args?.accept)) ||
      (cmd === "load_saved_match" && args?.id !== snapshot?.state.id);

    // Drain queued staged-step writes before every command that clears or
    // replaces transient Play state, not just before match switching. This
    // prevents an older autosave from landing after a move, accepted
    // resignation, import, roll, or next-game transition.
    if (resetRestoredMove || cmd === "load_saved_match") {
      const pendingForCommit = cmd === "apply_move" && Array.isArray(args?.steps)
        ? args.steps as CheckerStep[]
        : restoredPendingSteps;
      const saved = await syncUiAutoSave(pendingForCommit, restoredDiceSwapped);
      if (!saved) return false;
    }
    aiCancelRequestRef.current += 1;
    try {
      if (cmd !== "save_current_match" && cmd !== "export_ogxm") {
        analysisRunIdRef.current += 1;
        setHintResult(null);
        setSelectedHintIdx(0);
        setIsAnalyzing(false);
      }
      if (["new_match", "load_saved_match", "resume_previous_game", "start_next_game", "discard_autosave_and_start_new"].includes(cmd)) {
        setPendingHint(null);
      }
      const snap = await invoke<MatchSnapshot>(cmd, args);
      // The backend persists the replacement before invalidating its AI generation.
      // Mirror that ordering in the frontend: a failed new-match transaction must
      // not strand the still-active game's computer turn or its local worker.
      if (cmd === "new_match") {
        aiRunIdRef.current += 1;
        aiRunningRef.current = false;
        setAiPendingSteps([]);
        setIsAiThinking(false);
        setIsAnalyzing(false);
        setIsRollingOut(false);
        hedgeHog.interrupt();
        hedgeHogSharded.interrupt();
        invoke("cancel_engine_analysis").catch(() => {});
        invoke("cancel_rollout").catch(() => {});
      }
      // Reset staged UI state only after the backend transition succeeds. A
      // failed move/roll must leave the user's in-progress sequence intact.
      if (resetRestoredMove) {
        setRestoredPendingSteps([]);
        setRestoredDiceSwapped(false);
      }
      // A committed move may be followed by the opponent's turn while its
      // Tutor evaluation is still running. Invalidate only when the match or
      // analysis position is replaced; newer Tutor evaluations supersede older ones.
      if (
        !preserveTutorState &&
        ["new_match", "load_saved_match", "resume_previous_game", "start_next_game",
          "discard_autosave_and_start_new", "import_ogxm", "load_xgid_position",
          "load_ogid_position"].includes(cmd)
      ) tutorRunIdRef.current += 1;
      if (cmd === "roll_dice" || cmd === "roll_opening_dice") {
        handleRollResultFeedback(snap);
        if (cmd === "roll_opening_dice" && snap.state.dice) {
          const { d1, d2 } = snap.state.dice;
          if (snap.state.phase === "OpeningRoll") {
            msg = `Opening roll tie (${d1} vs ${d2})! Both players must roll again.`;
          } else {
            const { whiteDie, blackDie } = getOpeningRollPlayerDice(snap.state.turn, snap.state.dice);
            const starter =
              snap.state.turn === "White"
                ? "White"
                : vsComputer
                  ? "Computer (Black)"
                  : "Black";
            msg = `Opening roll: White ${whiteDie} vs Black ${blackDie} — ${starter} starts!`;
          }
        }
      } else if (cmd === "offer_double") {
        playCubeOfferSound();
      } else if (cmd === "respond_double" || cmd === "respond_beaver") {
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
      if (cmd === "load_saved_match" && snapshot?.state.id !== snap.state.id) {
        // The backend has switched matches successfully; discard any queued
        // HedgeHog work still tied to the outgoing position.
        hedgeHog.interrupt();
        hedgeHogSharded.interrupt();
        aiRunIdRef.current += 1;
        aiRunningRef.current = false;
        setAiPendingSteps([]);
        setIsAiThinking(false);
        invoke("cancel_engine_analysis").catch(() => {});
        invoke("cancel_rollout").catch(() => {});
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
      if (cmd === "new_match" || cmd === "load_saved_match") {
        setResumePrompt(null);
        setHomeScreen(false);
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
              resignation_offer: null,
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
    const analysisPositionKey = getAnalysisPositionKey(snapshot);
    if (!snapshot || !analysisPositionKey) return;
    const analysisRunId = ++analysisRunIdRef.current;
    setHintResult(null);
    setHintResultPositionKey(null);
    setSelectedHintIdx(0);
    setIsAnalyzing(true);
    setAnalysisError(null);
    const startedAt = performance.now();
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
        const rankedCandidates = topTutorCandidates(candidates, 5, showMatchMwc ? "mwc" : "equity");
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
        res = {
          engine_id: hedgehogModel === "aureus" ? "hedgehog-aureus" : "hedgehog-fox",
          engine_version: hedgehogModel === "aureus" ? "Aureus v0.12" : "Fox v1.0",
          lookahead_rolls: 2,
          native_ply_label: `HedgeHog ${hedgehogModel === "aureus" ? "Aureus" : "Fox"} · 2-ply`,
          elapsed_ms: Math.round(performance.now() - startedAt),
          moves,
          raw_output: "",
        };
      } else {
        res = await invoke<HintAnalysisResult>("analyze_current_hint", { lookaheadRolls });
      }
      // Validate against the backend after the search: React state may lag a completed move.
      const latestSnapshot = await invoke<MatchSnapshot>("get_match_snapshot");
      if (analysisRunIdRef.current !== analysisRunId || !isAnalysisPositionCurrent(analysisPositionKey, latestSnapshot)) return;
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

  // Tutor on = best-move arrows and the Hint box appear on their own every turn.
  const handleAnalyzeRef = useRef(handleAnalyze);
  handleAnalyzeRef.current = handleAnalyze;
  const autoHintKeyRef = useRef<string | null>(null);
  const autoHintPositionKey = getAnalysisPositionKey(snapshot);
  const autoHintReady =
    tutorMode === "tutor" &&
    replayIndex === null &&
    snapshot?.state.phase === "NeedMove" &&
    snapshot.state.dice !== null &&
    (!vsComputer || snapshot.state.turn === "White") &&
    tutorHelpFor !== "cube" &&
    !visibleHintResult &&
    !isAnalyzing &&
    !isTutorAnalyzing &&
    !isAiThinking &&
    pendingHint === null &&
    !tutorWarning;
  useEffect(() => {
    if (!autoHintReady || !autoHintPositionKey) return;
    if (aiRunningRef.current || autoHintKeyRef.current === autoHintPositionKey) return;
    autoHintKeyRef.current = autoHintPositionKey;
    void handleAnalyzeRef.current();
  }, [autoHintReady, autoHintPositionKey]);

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
      candidates: toHedgeHogTutorCandidates(candidates),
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
    requireCurrentPosition = tutorMode === "hints",
  ): Promise<MoveDecisionEvaluation | null> => {
    const runId = ++tutorRunIdRef.current;
    const tutorEngine = getTutorAnalysisEngine(positionBefore.mode, activeEngine);
    const requiresUnchangedPosition = requireCurrentPosition;
    const isCurrentContext = () => runId === tutorRunIdRef.current && (!requiresUnchangedPosition || isTutorPositionCurrent(snapshotRef.current?.ogid ?? null, snapshotRef.current?.state ?? null, positionOgid, positionBefore));
    setTutorFeedback(null);
    setIsTutorAnalyzing(true);
    setAnalysisError(null);
    try {
      let result: MoveDecisionEvaluation;
      if (tutorEngine === "hedgehog") {
        const dice = positionBefore.dice;
        if (!dice) throw new Error("تاس اصلی برای ارزیابی مربی در دسترس نیست.");
        // Coaching level changes intervention, not the configured play depth.
        const tutorPly = 2;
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
          candidates: toHedgeHogTutorCandidates(candidates),
        });
      } else {
        result = await invoke<MoveDecisionEvaluation>("analyze_move_decision", {
          positionBefore,
          playedSteps: steps,
          // Coaching level changes intervention, not the configured analysis depth.
          lookaheadRolls,
        });
      }
      if (!isCurrentContext()) return null;
      setTutorFeedback(result);
      return result;
    } catch (e) {
      if (isCurrentContext()) {
        setAnalysisError(`ارزیابی حرکت انجام نشد: ${String(e)}`);
      }
      return null;
    } finally {
      if (runId === tutorRunIdRef.current) setIsTutorAnalyzing(false);
    }
  };

  const startTutorEvaluation = (
    positionBefore: MatchState,
    steps: CheckerStep[],
    positionOgid: string,
  ) => {
    const key = makeTutorMoveKey(positionOgid, steps, positionBefore);
    if (tutorEvaluationRef.current?.key === key) return tutorEvaluationRef.current;
    const promise = evaluateTutorDecision(positionBefore, steps, positionOgid);
    const entry = { key, runId: tutorRunIdRef.current, promise };
    tutorEvaluationRef.current = entry;
    return entry;
  };

  const changeTutorHelpFor = (helpFor: TutorHelpFor) => {
    tutorRunIdRef.current += 1;
    cubeOfferRunIdRef.current += 1;
    if (isTutorAnalyzing) {
      const tutorEngine = snapshotRef.current
        ? getTutorAnalysisEngine(snapshotRef.current.state.mode, activeEngine)
        : activeEngine;
      if (tutorEngine === "hedgehog") hedgeHog.dispose();
      else invoke("cancel_engine_analysis").catch(() => {});
    }
    if (cubeOfferAdviceLoading) {
      const state = snapshotRef.current?.state;
      const specialMoneyRules = state?.mode === "MoneyGame" && (state.jacoby || state.beaver);
      const usesHedgeHog = state?.mode === "MatchPlay" || (activeEngine !== "gnubg" && !specialMoneyRules);
      if (usesHedgeHog) hedgeHog.interrupt();
      else invoke("cancel_engine_analysis").catch(() => {});
    }
    if (cubeAdviceLoading) invoke("cancel_engine_analysis").catch(() => {});
    tutorEvaluationRef.current = null;
    setPendingHint(null);
    setIsTutorAnalyzing(false);
    setTutorFeedback(null);
    setTutorWarning(null);
    setCubeOfferAdvice(null);
    setCubeOfferAdviceLoading(false);
    setCubeOfferAdviceError(null);
    setCubeResponseAdvice(null);
    setCubeAdviceLoading(false);
    setCubeAdviceError(null);
    setTutorHelpFor(helpFor);
    try { window.localStorage?.setItem("bg_tutor_help_for", helpFor); } catch { /* session choice still applies */ }
  };

  // Win / gammon / backgammon chances shown above the cube table (cubeless HedgeHog evaluation, player on roll).
  const [cubeProbs, setCubeProbs] = useState<{ key: string; win: number; gw: number; bgw: number; gl: number; bgl: number } | null>(null);
  const probsOgid = snapshot?.state?.phase === "NeedRollOrDouble" ? snapshot?.ogid ?? null : null;
  const probsWanted = probsOgid !== null && tutorMode !== "hands_off" && shouldAnalyzeTutorCube(tutorMode, tutorHelpFor);
  useEffect(() => {
    if (!probsWanted || !probsOgid) { setCubeProbs(null); return; }
    let cancelled = false;
    hedgeHog.evaluate(probsOgid, hedgehogModel).then((ev) => {
      if (!cancelled) setCubeProbs({ key: probsOgid, win: ev.win, gw: ev.gammon_win, bgw: ev.bg_win, gl: ev.gammon_loss, bgl: ev.bg_loss });
    }).catch(() => { if (!cancelled) setCubeProbs(null); });
    return () => { cancelled = true; };
  }, [probsWanted, probsOgid, hedgehogModel]);

  // Cube card: appears when a cube decision first exists, then stays mounted while only its data changes.
  const lastOfferAdviceRef = useRef<typeof cubeOfferAdvice>(null);
  const liveOfferAdvice = cubeOfferAdvice && snapshot?.state && isCubeOfferAdviceRelevant(snapshot.state, cubeOfferAdvice) ? cubeOfferAdvice : null;
  if (liveOfferAdvice) lastOfferAdviceRef.current = liveOfferAdvice;
  const shownOfferAdvice = liveOfferAdvice ?? (cubeOfferAdviceLoading && snapshot?.state?.phase === "NeedRollOrDouble" ? lastOfferAdviceRef.current : null);
  if (!liveOfferAdvice && !cubeOfferAdviceLoading) lastOfferAdviceRef.current = null;
  const cubeCardVisible = Boolean(shownOfferAdvice) || Boolean(cubeResponsePositionKey) || (cubeOfferAdviceLoading && snapshot?.state?.phase === "NeedRollOrDouble") || (Boolean(cubeOfferAdviceError) && snapshot?.state?.phase === "NeedRollOrDouble");

  // Tutor: rolling while a clear Double is available asks for confirmation first.
  const missedDoubleGain: number | null = (() => {
    if (tutorMode !== "tutor" || !shouldAnalyzeTutorCube(tutorMode, tutorHelpFor)) return null;
    const st = snapshot?.state;
    if (!st || st.phase !== "NeedRollOrDouble" || !cubeOfferAdvice || !isCubeOfferAdviceRelevant(st, cubeOfferAdvice)) return null;
    if (cubeOfferAdvice.recommended_action !== "Double") return null;
    const gain = cubeOfferAdvice.equity_loss_if_no_double;
    if (gain === null || !Number.isFinite(gain)) return null;
    // HedgeHog's error ladder (reference/hedgehog-public-source ladder.js), in EMG:
    // Error >= 0.050, Blunder >= 0.080. Other units are not compared, never guessed.
    if (cubeOfferAdvice.grade_unit !== "EMG") return null;
    return gain >= (tutorHoldFrom === "blunders" ? 0.08 : 0.05) ? gain : null;
  })();

  const changeTutorMode = (mode: "hands_off" | "hints" | "tutor") => {
    tutorRunIdRef.current += 1;
    if (isTutorAnalyzing) {
      const tutorEngine = snapshotRef.current
        ? getTutorAnalysisEngine(snapshotRef.current.state.mode, activeEngine)
        : activeEngine;
      if (tutorEngine === "hedgehog") hedgeHog.dispose();
      else invoke("cancel_engine_analysis").catch(() => {});
    }
    tutorEvaluationRef.current = null;
    setPendingHint(null);
    setIsTutorAnalyzing(false);
    setTutorMode(mode);
    try { window.localStorage?.setItem("bg_tutor_mode", mode); } catch { /* session choice remains active */ }
    setTutorWarning(null);
    setTutorFeedback(null);
  };

  const handlePlayMoveWithTutor = async (steps: CheckerStep[]): Promise<boolean> => {
    analysisRunIdRef.current += 1;
    setHintResult(null);
    setSelectedHintIdx(0);
    setIsAnalyzing(false);
    const positionBefore = snapshot?.state;
    const positionOgid = snapshot?.ogid ?? "";
    const commitMove = async (): Promise<boolean> => {
      const dice = positionBefore?.dice;
      const diceCapacity = dice ? (dice.d1 === dice.d2 ? 4 : 2) : 0;
      const maximumLegalSteps = legal_moves[0]?.steps.length;
      const playerIndex = positionBefore?.turn === "White" ? 0 : 1;
      const gameWon = Boolean(
        positionBefore &&
        positionBefore.board.off[playerIndex] + steps.filter((step) => step.to === 0).length >= 15
      );
      const forcedTurnEnd =
        !gameWon &&
        diceCapacity > 0 &&
        maximumLegalSteps !== undefined &&
        maximumLegalSteps < diceCapacity;
      const committed = await runAction("apply_move", { steps });
      if (committed && forcedTurnEnd) {
        setStatusMsg("Forced — امکان استفاده از همهٔ تاس‌ها نبود؛ نوبت خودکار پایان یافت.");
      }
      return committed;
    };

    if (!shouldAnalyzeTutorChecker(tutorMode, tutorHelpFor) || !positionBefore || !positionOgid) {
      return commitMove();
    }

    if (tutorMode === "hints") {
      // Hints is the only mode that evaluates a complete preview before commit.
      // If the live AI owns the worker, keep the preview staged and evaluate later.
      if (shouldDeferHintsUntilAiIdle(aiRunningRef.current, isAiThinking)) {
        setPendingHint({ positionBefore, steps, positionOgid });
        return false;
      }
      const evaluationEntry = startTutorEvaluation(positionBefore, steps, positionOgid);
      const evaluation = await evaluationEntry.promise;
      if (
        evaluationEntry.runId !== tutorRunIdRef.current ||
        !isTutorPositionCurrent(
          snapshotRef.current?.ogid ?? null,
          snapshotRef.current?.state ?? null,
          positionOgid,
          positionBefore,
        )
      ) return false;

      if (getTutorPolicyAction("hints", evaluation?.error_class) === "commit_with_warning" && evaluation) {
        const label = evaluation.error_class === "Blunder"
          ? "اشتباه فاحش (Blunder)"
          : evaluation.error_class === "Mistake"
            ? "اشتباه (Mistake)"
            : "بی‌دقتی (Inaccuracy)";
        setTutorWarning({
          messageFa: `${label}. ${evaluation.explanation_fa} بهترین حرکت: ${evaluation.best_move}`,
          pendingSteps: steps,
          committed: false,
          bestSteps: evaluation.best_steps ?? null,
          showHint: false,
        });
        return false;
      }
      // A clean or unavailable Hints evaluation never blocks a legal move.
      return commitMove();
    }

    if (tutorMode === "tutor") {
      // HedgeHog-style Tutor evaluates the complete legal move before it is
      // committed. A classified Mistake/Blunder is held for an explicit choice;
      // clean moves and unavailable analysis remain non-blocking.
      if (shouldDeferHintsUntilAiIdle(aiRunningRef.current, isAiThinking)) {
        setPendingHint({ positionBefore, steps, positionOgid });
        return false;
      }
      const evaluationEntry = startTutorEvaluation(positionBefore, steps, positionOgid);
      const evaluation = await evaluationEntry.promise;
      if (
        evaluationEntry.runId !== tutorRunIdRef.current ||
        !isTutorPositionCurrent(
          snapshotRef.current?.ogid ?? null,
          snapshotRef.current?.state ?? null,
          positionOgid,
          positionBefore,
        )
      ) return false;

      if (getTutorPolicyAction("tutor", evaluation?.error_class, tutorHoldFrom) === "block_with_warning" && evaluation) {
        const label = evaluation.error_class === "Blunder"
          ? "اشتباه فاحش (Blunder)"
          : "اشتباه (Mistake)";
        setTutorWarning({
          messageFa: `${label}. افت ارزش: ${formatTutorScoreLoss(evaluation.score_label, evaluation.equity_loss)}. ${evaluation.explanation_fa} بهترین حرکت: ${evaluation.best_move}`,
          pendingSteps: steps,
          committed: false,
          bestSteps: evaluation.best_steps ?? null,
          showHint: false,
          evaluation,
        });
        return false;
      }

      // Evaluation is advisory: never block a legal move when analysis is
      // unavailable or classifies it below the Tutor hold threshold.
      return commitMove();
    }

    return commitMove();
  };

  useEffect(() => {
    if (!pendingHint) return;
    if (!shouldAnalyzeTutorChecker(tutorMode, tutorHelpFor)) {
      setPendingHint(null);
      return;
    }
    // The live computer search always has priority over advisory Hints work.
    if (shouldDeferHintsUntilAiIdle(aiRunningRef.current, isAiThinking)) return;

    const queued = pendingHint;
    setPendingHint(null);

    // Tutor's deferred pre-commit analysis must still hold the pending move
    // when it is a Mistake/Blunder; do not silently downgrade it to post-move
    // feedback after the shared engine becomes available.
    if (tutorMode === "tutor") {
      const evaluationEntry = startTutorEvaluation(
        queued.positionBefore,
        queued.steps,
        queued.positionOgid,
      );
      void evaluationEntry.promise.then((evaluation) => {
        if (tutorRunIdRef.current !== evaluationEntry.runId || tutorMode !== "tutor") return;
        const stillBeforeCommit = isTutorPositionCurrent(
          snapshotRef.current?.ogid ?? null,
          snapshotRef.current?.state ?? null,
          queued.positionOgid,
          queued.positionBefore,
        );
        const outcome = getDeferredTutorOutcome(stillBeforeCommit, evaluation?.error_class, tutorHoldFrom);
        if (outcome === "discard") return;
        if (outcome === "confirm_again") {
          setStatusMsg(evaluation
            ? "تحلیل Tutor کامل شد و به آستانهٔ توقف نرسید؛ حرکت هنوز ثبت نشده است. برای ثبت دوباره تأیید کنید."
            : "تحلیل Tutor در دسترس نبود یا نتیجه نامشخص بود؛ حرکت هنوز ثبت نشده است. برای ثبت دوباره تأیید کنید.");
          return;
        }
        if (outcome === "warn" && evaluation) {
          const label = evaluation.error_class === "Blunder"
            ? "اشتباه فاحش (Blunder)"
            : "اشتباه (Mistake)";
          setTutorWarning({
            messageFa: `${label}. افت ارزش: ${formatTutorScoreLoss(evaluation.score_label, evaluation.equity_loss)}. ${evaluation.explanation_fa} بهترین حرکت: ${evaluation.best_move}`,
            pendingSteps: queued.steps,
            committed: false,
            bestSteps: evaluation.best_steps ?? null,
            showHint: false,
            evaluation,
          });
        }
      });
      return;
    }

    const evaluationEntry = startTutorEvaluation(
      queued.positionBefore,
      queued.steps,
      queued.positionOgid,
    );
    if (tutorMode !== "hints") return;

    void evaluationEntry.promise.then((evaluation) => {
      if (tutorRunIdRef.current !== evaluationEntry.runId || tutorMode !== "hints") return;
      const stillBeforeCommit = isTutorPositionCurrent(
        snapshotRef.current?.ogid ?? null,
        snapshotRef.current?.state ?? null,
        queued.positionOgid,
        queued.positionBefore,
      );
      const deferredOutcome = getDeferredHintsOutcome("hints", stillBeforeCommit, evaluation?.error_class);
      if (deferredOutcome === "discard") return;
      if (deferredOutcome === "unavailable") {
        setStatusMsg("تحلیل Hints در دسترس نبود؛ حرکت همچنان پیش‌نمایش است و هنوز ثبت نشده. برای ثبت دوباره تأیید کنید.");
        return;
      }
      if (deferredOutcome === "ready_to_confirm") {
        setStatusMsg("تحلیل Hints پس از آزادشدن موتور کامل شد و خطای قابل‌هشدار پیدا نشد؛ حرکت هنوز پیش‌نمایش است. برای ثبت آن دوباره تأیید کنید.");
        return;
      }
      const classification = evaluation!.error_class;
      const label = classification === "Blunder"
        ? "اشتباه فاحش (Blunder)"
        : classification === "Mistake"
          ? "اشتباه (Mistake)"
          : "بی‌دقتی (Inaccuracy)";
      setTutorWarning({
        messageFa: `${label}. ${evaluation!.explanation_fa} بهترین حرکت: ${evaluation!.best_move}`,
        pendingSteps: queued.steps,
        committed: false,
        bestSteps: evaluation!.best_steps ?? null,
        showHint: false,
      });
    });
  }, [pendingHint, isAiThinking, snapshot, vsComputer, tutorMode, tutorHelpFor, tutorHoldFrom, activeEngine, hedgehogModel, lookaheadRolls]);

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

  useEffect(() => {
    const completed = snapshot?.state;
    const shouldReview = reviewEachGameMode === "always" ||
      (reviewEachGameMode === "unlimited" && completed?.mode === "MoneyGame" && completed.target_score === 0);
    if (!shouldReview || !completed || (completed.phase !== "GameOver" && completed.phase !== "MatchOver")) return;
    const reviewKey = `${completed.id}:${completed.game_number}`;
    if (reviewedGameRef.current === reviewKey) return;
    reviewedGameRef.current = reviewKey;
    let active = true;
    setIsSummarizing(true);
    invoke<GameSummary>("analyze_game_summary", { gameNumber: completed.game_number })
      .then((summary) => {
        if (!active) return;
        setGameSummary(summary);
        setGameSummaryGame(completed.game_number);
      })
      .catch((error) => {
        if (active) setStatusMsg(`تحلیل خودکار دست انجام نشد: ${String(error)}`);
      })
      .finally(() => {
        if (active) setIsSummarizing(false);
      });
    return () => { active = false; };
  }, [reviewEachGameMode, snapshot?.state.id, snapshot?.state.mode, snapshot?.state.target_score, snapshot?.state.phase, snapshot?.state.game_number]);

  useEffect(() => {
    const completed = snapshot?.state;
    if (afterGameBehavior !== "auto" || replayIndex !== null || !completed || completed.phase !== "GameOver") return;
    const gameKey = completed.id + ":" + completed.game_number;
    if (autoStartedGameRef.current === gameKey) return;
    autoStartedGameRef.current = gameKey;
    void runAction("start_next_game").then((started) => {
      if (!started) autoStartedGameRef.current = null;
    });
  }, [afterGameBehavior, replayIndex, snapshot?.state.id, snapshot?.state.phase, snapshot?.state.game_number]);

  if (!snapshot) {
    return <div className="loading">Loading Backgammon Studio...</div>;
  }

  const { state, xgid, ogid, pip_white, pip_black, can_double, legal_moves } = snapshot;
  const resignationResponder: Player | null = state.resignation_offer
    ? (state.resignation_offer.offered_by === "White" ? "Black" : "White")
    : null;
  const currentDecisionPlayer = state.phase === "ResignationOffered" && resignationResponder
    ? resignationResponder
    : state.phase === "CubeOffered" || state.phase === "BeaverOffered"
      ? (state.cube.offered_by === "White" ? "Black" : "White")
      : state.turn;
  const canOfferResignation = replayIndex === null && !autoPlay &&
    (state.phase === "NeedRollOrDouble" || state.phase === "NeedMove") &&
    (!vsComputer || currentDecisionPlayer === "White");
  const resignationOptions: ResignationLevel[] = getAvailableResignationLevels(
    state.board,
    state.turn,
    state.mode,
  );

  const formatSteps = (steps: CheckerStep[]) =>
    steps
      .map((s) => `${s.from === 25 ? "bar" : s.from}/${s.to === 0 ? "off" : s.to}${s.hit ? "*" : ""}`)
      .join(" ");

  const formatHistoryAction = (action: string) => ({
    no_double: "No double",
    double_offer: "Double offered",
    double_take: "Take",
    double_pass: "Pass",
    beaver: "Beaver",
    beaver_offer: "Beaver offered",
    beaver_take: "Beaver taken",
    beaver_pass: "Beaver dropped",
    pass_no_legal_move: "Forced pass",
    resignation_offer: "Resignation offered",
    resignation_accept: "Resignation accepted",
    resignation_reject: "Resignation declined",
    match_resignation_accept: "Match resignation accepted",
    match_resignation_reject: "Match resignation declined",
  } as Record<string, string>)[action] ?? action.replace(/_/g, " ");

  return (
    <div className="app-shell">
      <header className="topbar">
        <div className="brand">
          <h1>Backgammon Studio</h1>
          <span className="badge">MVP v0.1.0</span>
        </div>
        {clockState && clockState.config.mode !== "disabled" && (
          <div className="clock-strip" dir="ltr" aria-label="Match clock">
            {(["White", "Black"] as const).map((player, index) => {
              const clock = clockState;
              const elapsedSinceTick = clock.running && clock.active_player === player
                ? Math.max(0, Date.now() - clock.last_tick_ms) : 0;
              // Bronstein has already charged elapsed time in remaining_ms;
              // Simple Delay charges only the part beyond delay_remaining_ms.
              const chargedElapsed = clock.config.mode === "bronstein"
                ? elapsedSinceTick
                : Math.max(0, elapsedSinceTick - clock.delay_remaining_ms);
              const remaining = Math.max(0, clock.remaining_ms[index] - chargedElapsed);
              return <div key={player} className={clock.active_player === player && clock.running ? "clock-player clock-active" : "clock-player"} data-testid={"clock-" + player.toLowerCase()}>
                <span>{player === "White" ? "سفید" : vsComputer ? "رایانه" : "سیاه"}</span><strong>{formatClockTime(remaining)}</strong>
              </div>;
            })}
            {clockState.timed_out_by === null && snapshot?.state.phase !== "OpeningRoll" && snapshot?.state.phase !== "GameOver" && snapshot?.state.phase !== "MatchOver" && !(vsComputer && clockState.active_player === "Black") && <button type="button" className="clock-pause" onClick={async () => {
              try {
                const next = await invoke<MatchSnapshot>("set_match_clock_paused", { paused: clockState.running });
                setSnapshot(next);
              } catch (error) { setErrorMsg("تغییر وضعیت ساعت ناموفق بود: " + String(error)); }
            }}>{clockState.running ? "توقف" : "ادامه"}</button>}
          </div>
        )}

        <div className="mode-controls">
          <button type="button" className="tutor-pill" onClick={async () => {
            setAutoPlay(false);
            aiRunIdRef.current += 1;
            aiRunningRef.current = false;
            setAiPendingSteps([]);
            setIsAiThinking(false);
            // Pause the computer-turn effect before awaiting persistence. Otherwise
            // vsComputer can keep playing while the Home screen is opening.
            setHomeScreen(true);
            hedgeHog.interrupt();
            hedgeHogSharded.interrupt();
            try {
              await cancelAiTurn();
            } catch (error) {
              setHomeScreen(false);
              setErrorMsg(`توقف نوبت رایانه ناموفق بود: ${String(error)}`);
              return;
            }
            const saved = await syncUiAutoSave(restoredPendingSteps, restoredDiceSwapped);
            if (!saved) {
              setHomeScreen(false);
              return;
            }
            setShowMatchMenu(false);
            setShowResignationMenu(false);
            setShowSettings(false);
          }}>خانه</button>
          <button type="button" className="tutor-pill" onClick={() => setShowGuide(true)}>راهنما و آموزش</button>
          <button
            type="button"
            className={`tutor-pill ${vsComputer ? "tutor-pill-on" : ""}`}
            onClick={() => {
              const next = !vsComputer;
              const applyModeChange = () => {
                setVsComputer(next);
                try { window.localStorage?.setItem("bg_vs_computer", String(next)); } catch { /* session choice still applies */ }
                syncUiAutoSave(restoredPendingSteps, restoredDiceSwapped, next);
              };
              // Do not hand the board to a human until the backend has invalidated
              // the in-flight computer decision and returned its authoritative state.
              if (shouldCancelComputerTurnBeforeModeSwitch(next, autoPlay, currentDecisionPlayer)) {
                if (aiCycleStoppingRef.current) return;
                aiCycleStoppingRef.current = true;
                void cancelAiTurn()
                  .then(() => {
                    applyModeChange();
                    aiCycleStoppingRef.current = false;
                  })
                  .catch((error) => {
                    aiCycleStoppingRef.current = false;
                    setErrorMsg(`توقف نوبت رایانه ناموفق بود: ${String(error)}`);
                  });
                return;
              }
              applyModeChange();
            }}
            title="Toggle Computer opponent for Black"
          >
            {vsComputer ? "vs Computer" : "2-Player"}
          </button>
          <button
            type="button"
            className={`tutor-pill ${autoPlay ? "tutor-pill-on" : ""}`}
            aria-pressed={autoPlay}
            onClick={() => {
              if (autoPlay && shouldCancelComputerTurnOnAutoPlayStop(vsComputer, currentDecisionPlayer)) {
                if (aiCycleStoppingRef.current) return;
                // Keep the board non-interactive until Rust confirms cancellation;
                // otherwise a human move can race the stale Auto-play snapshot.
                // Block replacement effects synchronously while Rust invalidates
                // the active generation and returns its authoritative snapshot.
                aiCycleStoppingRef.current = true;
                void cancelAiTurn()
                  .then(() => {
                    aiCycleStoppingRef.current = false;
                    setAutoPlay(false);
                  })
                  .catch((error) => {
                    aiCycleStoppingRef.current = false;
                    setErrorMsg(`توقف اجرای خودکار ناموفق بود: ${String(error)}`);
                  });
                return;
              }
              setAutoPlay(!autoPlay);
            }}
            title="اجرای خودکار بازی برای هر دو بازیکن"
          >
            {autoPlay ? "■ توقف اجرای خودکار" : "▶ اجرای خودکار"}
          </button>
          <details className="tools-menu">
            <summary className="tutor-pill">ابزارها</summary>
            <div className="tools-menu-panel">
              <button type="button" className="tutor-pill" onClick={() => setShowStudy(true)}>مطالعه</button>
              <button type="button" className="tutor-pill" onClick={() => setShowTranscribe(true)}>ثبت و بازبینی</button>
              <button type="button" className="tutor-pill" onClick={startDuePractice}>
                تمرین ({countDuePracticeCards(practiceCards)})
              </button>
            </div>
          </details>
          <button
            type="button"
            className="tutor-pill"
            onClick={() => { setActiveSettingsTab("play"); setShowSettings(true); }}
            aria-label="تنظیمات"
            title="تنظیمات"
          >
            ⚙ تنظیمات
          </button>
          {canOfferResignation && (
            <button type="button" className="btn-small btn-warn" onClick={() => setShowResignationMenu(true)}>
              انصراف
            </button>
          )}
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
          <section className="settings-modal panel" dir="rtl">
            <div className="settings-modal-header">
              <h2>تنظیمات</h2>
              <button type="button" className="btn-small" onClick={() => setShowSettings(false)}>بستن</button>
            </div>
            <nav className="settings-tabs" role="tablist" aria-label="دسته‌بندی تنظیمات">
              {([
                ["play", "Play"],
                ["analysis", "Analysis"],
                ["board", "Board"],
                ["engine", "Engine"],
              ] as const).map(([tab, label]) => (
                <button key={tab} type="button" role="tab" aria-selected={activeSettingsTab === tab}
                  className={activeSettingsTab === tab ? "settings-tab settings-tab-active" : "settings-tab"}
                  onClick={() => setActiveSettingsTab(tab)}>{label}</button>
              ))}
            </nav>
            {activeSettingsTab === "play" && (
              <div className="settings-tab-content" role="tabpanel">
            <label className="settings-field">
              <span>پس از پایان دست</span>
              <select value={afterGameBehavior} onChange={(event) => {
                const next = event.target.value as "wait" | "auto";
                setAfterGameBehavior(next);
                try { window.localStorage?.setItem("bg_after_game_behavior", next); } catch { /* session choice still applies */ }
              }}>
                <option value="wait">انتظار برای تأیید شما</option>
                <option value="auto">شروع خودکار دست بعدی</option>
              </select>
            </label>
            <label className="settings-field">
              <span>بازبینی هر دست</span>
              <select value={reviewEachGameMode} onChange={(event) => {
                const next = event.target.value as "unlimited" | "always" | "never";
                setReviewEachGameMode(next);
                try {
                  window.localStorage?.setItem("bg_review_each_game_mode", next);
                  window.localStorage?.setItem("bg_review_each_game", String(next !== "never"));
                } catch { /* session choice still applies */ }
              }}>
                <option value="unlimited">فقط بازی نامحدود</option>
                <option value="always">همیشه</option>
                <option value="never">هرگز</option>
              </select>
            </label>

            <label className="settings-field">
              <span>عمق بازی کامپیوتر</span>
              <select value={playDepth} onChange={async (e) => {
                const next = Number(e.target.value) as 1 | 2 | 3;
                try {
                  await cancelAiTurn();
                  setPlayDepth(next);
                  try { window.localStorage?.setItem("bg_play_depth", String(next)); } catch { /* session choice still applies */ }
                } catch (error) {
                  setErrorMsg(`تغییر عمق بازی ناموفق بود: ${String(error)}`);
                }
              }}>
                <option value={1}>۱-ply · سریع</option>
                <option value={2}>۲-ply · متعادل</option>
                <option value={3}>۳-ply · عمیق</option>
              </select>
              <small>در موتور HedgeHog عمق تا سقف ۲-ply محدود است.</small>
            </label>

            <label className="settings-field">
              <span>سطح مربی</span>
              <select value={tutorMode} onChange={(e) => changeTutorMode(e.target.value as "hands_off" | "hints" | "tutor")}>
                <option value="hands_off">Hands-off — بدون کمک</option>
                <option value="hints">Hints — راهنما با دکمهٔ Tutor</option>
                <option value="tutor">Tutor — فلش خودکار و هشدار اشتباه</option>
              </select>
            </label>
            <label className="settings-field">
              <span>کمک برای</span>
              <select value={tutorHelpFor} onChange={(event) => {
                changeTutorHelpFor(event.target.value as TutorHelpFor);
              }}>
                <option value="all">همهٔ تصمیم‌ها</option>
                <option value="checker">فقط حرکت مهره‌ها</option>
                <option value="cube">فقط تصمیم‌های کیوب</option>
              </select>
            </label>
            <label className="settings-field">
              <span>توقف روی</span>
              <select value={tutorHoldFrom} onChange={(event) => {
                const next = event.target.value as TutorHoldFrom;
                setTutorHoldFrom(next);
                try { window.localStorage?.setItem("bg_tutor_hold_from", next); } catch { /* session choice still applies */ }
              }}>
                <option value="errors">اشتباه‌ها و خطاهای فاحش</option>
                <option value="blunders">فقط خطاهای فاحش</option>
              </select>
            </label>
            <label className="settings-toggle">
              <span>بازی در برابر کامپیوتر</span>
              <input type="checkbox" checked={vsComputer} onChange={(e) => {
                const next = e.target.checked;
                const cancelComputerTurn = shouldCancelComputerTurnBeforeModeSwitch(next, autoPlay, currentDecisionPlayer);
                const applyModeChange = () => {
                  if (cancelComputerTurn) {
                    setAiPendingSteps([]);
                    setIsAiThinking(false);
                  }
                  setVsComputer(next);
                  try { window.localStorage?.setItem("bg_vs_computer", String(next)); } catch { /* session choice still applies */ }
                  syncUiAutoSave(restoredPendingSteps, restoredDiceSwapped, next);
                };
                if (cancelComputerTurn) {
                  // Keep the computer as the active owner until Rust has cancelled
                  // its turn; on White's turn no computer action needs cancellation.
                  void cancelAiTurn()
                    .then(applyModeChange)
                    .catch((error) => setErrorMsg(`توقف نوبت رایانه ناموفق بود: ${String(error)}`));
                  return;
                }
                applyModeChange();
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
              </div>
            )}
            {activeSettingsTab === "analysis" && (
              <div className="settings-tab-content" role="tabpanel">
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
                  <option value={3}>۳-ply · بسیار عمیق</option>
                </select>
              </label>
            )}

            <label className="settings-field">
              <span>دقت نمایش Equity</span>
              <select value={equityPrecision} onChange={(e) => {
                const next = Number(e.target.value) as 1 | 2 | 3 | 4;
                setEquityPrecision(next);
                try { window.localStorage?.setItem("bg_equity_precision", String(next)); } catch { /* session choice still applies */ }
              }}>
                <option value={1}>0.0</option>
                <option value={2}>0.00</option>
                <option value={3}>0.000</option>
                <option value={4}>0.0000</option>
              </select>
            </label>
            <label className="settings-field">
              <span>نمایش فهرست حرکات</span>
              <select value={moveListDensity} onChange={(e) => {
                const next = e.target.value as "compact" | "detailed";
                setMoveListDensity(next);
                try { window.localStorage?.setItem("bg_move_list_density", next); } catch { /* session choice still applies */ }
              }}>
                <option value="compact">Compact — فشرده</option>
                <option value="detailed">Detailed — کامل</option>
              </select>
            </label>

            <div className="settings-field">
              <span>Analysis threads</span>
              <strong>Automatic</strong>
              <small>تحلیل دستی با یک Worker اجرا می‌شود؛ جست‌وجوی نوبت کامپیوتر در سخت‌افزار سازگار از دو بخش موازی استفاده می‌کند. موتورهای فعلی تنظیم دستی تعداد Thread را ارائه نمی‌کنند.</small>
            </div>
            <details className="panel advanced-analysis" data-testid="advanced-analysis">
              <summary dir="rtl">تحلیل دستی و تنظیمات موتور</summary>
          {state.phase !== "CubeOffered" && <HintPanel
            activeEngine={activeEngine}
            hedgehogModel={hedgehogModel}
            onHedgehogModelChange={async (model) => {
              try {
                await cancelAiTurn();
                setHedgehogModel(model);
                try { window.localStorage?.setItem("bg_hedgehog_model", model); } catch { /* session choice still applies */ }
                clearHintResult();
                setStatusMsg(`مدل محلی HedgeHog: ${model === "aureus" ? "Aureus v0.12" : "FOX v1.0"}`);
              } catch (error) {
                setAnalysisError(String(error));
              }
            }}
            onEngineChange={async (next) => {
              try {
                await cancelAiTurn();
                // Keep Rust Auto ready as the fallback behind the HedgeHog worker.
                await invoke("set_active_engine_kind", { kind: next === "hedgehog" ? "auto" : next });
                setActiveEngine(next);
                clearHintResult();
                try {
                  window.localStorage?.setItem("bg_active_engine", next);
                } catch {
                  // Engine selection still applies for this session if storage is unavailable.
                }
                if (next === "hedgehog") {
                  setStatusMsg("HedgeHog محلی انتخاب شد؛ مدل هنگام تحلیل بارگذاری می‌شود.");
                }
                setHintResult(null);
              } catch (error) {
                setAnalysisError(String(error));
              }
            }}
            uiMode={uiMode}
            engineInfo={engineInfo}
            enginePathInput={enginePathInput}
            onEnginePathInputChange={setEnginePathInput}
            onSaveEnginePath={handleSaveEnginePath}
            hintResult={visibleHintResult}
            hideProbabilities={probsWanted}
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
          />}
            </details>
              </div>
            )}
            {activeSettingsTab === "board" && (
              <div className="settings-tab-content" role="tabpanel">
            <label className="settings-field">
              <span>تم تخته</span>
              <select value={boardTheme} onChange={(e) => {
                const next = e.target.value as typeof boardTheme;
                setBoardTheme(next);
                try { window.localStorage?.setItem("bg_board_theme", next); } catch { /* session choice still applies */ }
              }}>
                <option value="slate">Slate</option>
                <option value="burrow">Burrow</option>
                <option value="warren">Warren</option>
                <option value="bristle">Bristle</option>
                <option value="hedgerow">Hedgerow</option>
              </select>
            </label>
            <label className="settings-field">
              <span>Pip count</span>
              <select value={pipCountMode} onChange={(e) => {
                const next = e.target.value as "show" | "hover" | "hide";
                setPipCountMode(next);
                try {
                  window.localStorage?.setItem("bg_pip_count_mode", next);
                  window.localStorage?.setItem("bg_show_pip_counts", String(next !== "hide"));
                } catch { /* session choice still applies */ }
              }}>
                <option value="show">Always — همیشه</option>
                <option value="hover">On hover — با بردن نشانگر</option>
                <option value="hide">Hide — مخفی</option>
              </select>
            </label>
            <label className="settings-toggle">
              <span>نمایش شمارهٔ خانه‌ها</span>
              <input type="checkbox" checked={showPointNumbers} onChange={(e) => {
                const next = e.target.checked; setShowPointNumbers(next);
                try { window.localStorage?.setItem("bg_show_point_numbers", String(next)); } catch { /* session choice still applies */ }
              }} />
            </label>

            <label className="settings-field">
              <span>صدای تخته</span>
              <select value={soundOn ? "wood" : "mute"} onChange={(e) => {
                const next = e.target.value === "wood";
                setSoundOn(next); setSoundEnabled(next);
                try { window.localStorage?.setItem("bg_sound_enabled", String(next)); } catch { /* session choice still applies */ }
              }}>
                <option value="wood">Wooden — صدای چوبی</option>
                <option value="mute">Mute — بی‌صدا</option>
              </select>
            </label>
            <label className="settings-field">
              <span>شدت صدا: {soundVolume}%</span>
              <input type="range" min={0} max={100} step={5} value={soundVolume}
                onChange={(e) => {
                  const next = Number(e.target.value);
                  setSoundVolumeState(next);
                  try { window.localStorage?.setItem("bg_sound_volume", String(next)); } catch { /* session choice still applies */ }
                }} aria-label="شدت صدا" />
            </label>
            
            <label className="settings-toggle">
              <span>انیمیشن حرکت مهره‌ها</span>
              <input type="checkbox" checked={checkerAnimationEnabled} onChange={(e) => {
                const next = e.target.checked;
                setCheckerAnimationEnabled(next);
                checkerAnimationDurationRef.current = next ? checkerAnimationDurationMs : 0;
                try { window.localStorage?.setItem("bg_checker_animation_enabled", String(next)); } catch { /* session choice still applies */ }
              }} />
            </label>
            <div className="settings-field">
              <span>سرعت انیمیشن حرکت مهره‌ها: {checkerAnimationDurationMs.toLocaleString("fa-IR")} میلی‌ثانیه</span>
              <input
                type="range"
                aria-label="سرعت انیمیشن مهره‌ها"
                min={80}
                max={600}
                step={5}
                value={checkerAnimationDurationMs}
                disabled={!checkerAnimationEnabled}
                onChange={(e) => {
                  const next = clampCheckerAnimationDuration(Number(e.target.value));
                  checkerAnimationDurationRef.current = next;
                  setCheckerAnimationDurationMs(next);
                  try { window.localStorage?.setItem("bg_checker_animation_ms", String(next)); } catch { /* session choice still applies */ }
                }}
              />
              <small>کمتر = سریع‌تر؛ بیشتر = آهسته‌تر</small>
            </div>
              </div>
            )}
            {activeSettingsTab === "engine" && (
              <div className="settings-tab-content" role="tabpanel">
            <label className="settings-field">
              <span>موتور تحلیل</span>
              <select value={activeEngine} onChange={async (e) => {
                const next = e.target.value as EngineKind;
                try {
                  await cancelAiTurn();
                  // HedgeHog runs in the frontend worker; Rust Auto is its fallback route.
                  await invoke("set_active_engine_kind", { kind: next === "hedgehog" ? "auto" : next });
                  setActiveEngine(next);
                  try { window.localStorage?.setItem("bg_active_engine", next); } catch { /* session choice still applies */ }
                  clearHintResult();
                  if (next === "hedgehog") {
                    setStatusMsg("HedgeHog محلی انتخاب شد؛ مدل هنگام تحلیل بارگذاری می‌شود.");
                  }
                  setHintResult(null);
                } catch (error) {
                  setAnalysisError(String(error));
                }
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
                <select value={hedgehogModel} onChange={async (e) => {
                  const next = e.target.value as HedgeHogModelId;
                  try {
                    await cancelAiTurn();
                    setHedgehogModel(next);
                    try { window.localStorage?.setItem("bg_hedgehog_model", next); } catch { /* session choice still applies */ }
                    clearHintResult();
                  } catch (error) {
                    setAnalysisError(String(error));
                  }
                }}>
                  <option value="fox">FOX v1.0 · سریع‌تر</option>
                  <option value="aureus">Aureus v0.12 · دقیق‌تر، کندتر</option>
                </select>
              </label>
            )}

            <div className="settings-field">
              <span>نسخهٔ موتور فعال</span>
              <strong>{activeEngine === "hedgehog"
                ? (hedgehogModel === "aureus" ? "Aureus v0.12" : "FOX v1.0")
                : engineInfo?.capabilities.version ?? "در دسترس نیست"}</strong>
            </div>
              </div>
            )}
          </section>
        </div>
      )}
      {showResignationMenu && (
        <div className="resume-modal-backdrop" role="dialog" aria-modal="true" aria-label="انصراف از بازی" dir="rtl">
          <div className="resume-modal-card">
            <h3>انصراف از بازی</h3>
            <p>نوع انصراف را انتخاب کنید. حریف فقط پس از ثبت پیشنهاد می‌تواند آن را بپذیرد یا رد کند.</p>
            <div className="resume-actions">
              {resignationOptions.map((level) => (
                <button
                  key={level}
                  type="button"
                  className={level === "Match" ? "btn-warn" : "btn-small"}
                  onClick={async () => {
                    const labels: Record<ResignationLevel, string> = {
                      Single: "تک",
                      Gammon: "گامون",
                      Backgammon: "بک‌گامون",
                      Match: "کل مسابقه",
                    };
                    const offered = await runAction(
                      "offer_resignation",
                      { level },
                      "پیشنهاد انصراف (" + labels[level] + ") ثبت شد."
                    );
                    if (offered) setShowResignationMenu(false);
                  }}
                >
                  {level === "Single" ? "تک" :
                   level === "Gammon" ? "گامون" :
                   level === "Backgammon" ? "بک‌گامون" : "کل مسابقه"}
                </button>
              ))}
              <button type="button" className="btn-small" onClick={() => setShowResignationMenu(false)}>لغو</button>
            </div>
          </div>
        </div>
      )}

      {showMatchMenu && (
        <div className="settings-backdrop" role="dialog" aria-modal="true" aria-label="مسابقهٔ جدید" dir="rtl" onMouseDown={(e) => { if (e.target === e.currentTarget) setShowMatchMenu(false); }}>
          <section className="settings-modal panel new-match-modal" data-testid="new-match-modal">
            <div className="settings-modal-header">
              <h2>مسابقهٔ جدید</h2>
              <button type="button" className="btn-small" aria-label="بستن" onClick={() => setShowMatchMenu(false)}>×</button>
            </div>
            <div className="nm-group">
              <span className="nm-label">نوع</span>
              <div className="nm-options">
                <button type="button" className={newMatchType === "match" ? "nm-option nm-option-active" : "nm-option"} aria-pressed={newMatchType === "match"} onClick={() => setNewMatchType("match")}>مسابقه (Match)</button>
                <button type="button" className={newMatchType === "unlimited" ? "nm-option nm-option-active" : "nm-option"} aria-pressed={newMatchType === "unlimited"} onClick={() => { setNewMatchType("unlimited"); }}>نامحدود (Unlimited)</button>
              </div>
            </div>
            <div className="nm-group">
              <span className="nm-label">مربی (Coaching)</span>
              <div className="nm-options nm-options-3">
                <button type="button" className={newMatchCoaching === "hands_off" ? "nm-option nm-option-active" : "nm-option"} aria-pressed={newMatchCoaching === "hands_off"} onClick={() => setNewMatchCoaching("hands_off")}>Hands-off</button>
                <button type="button" className={newMatchCoaching === "hints" ? "nm-option nm-option-active" : "nm-option"} aria-pressed={newMatchCoaching === "hints"} onClick={() => setNewMatchCoaching("hints")}>Hints</button>
                <button type="button" className={newMatchCoaching === "tutor" ? "nm-option nm-option-active" : "nm-option"} aria-pressed={newMatchCoaching === "tutor"} onClick={() => setNewMatchCoaching("tutor")}>Tutor</button>
              </div>
            </div>
            {newMatchType === "match" && (
              <div className="nm-group">
                <span className="nm-label">امتیاز (Points)</span>
                <div className="nm-stepper">
                  <button type="button" className="nm-option" aria-label="کمتر" disabled={matchLength <= 3} onClick={() => setMatchLength((v) => Math.max(3, v - 2))}>-</button>
                  <strong data-testid="new-match-points">{matchLength}</strong>
                  <button type="button" className="nm-option" aria-label="بیشتر" disabled={matchLength >= 25} onClick={() => setMatchLength((v) => Math.min(25, v + 2))}>+</button>
                </div>
              </div>
            )}
            <div className="nm-group nm-clock-settings">
              <span className="nm-label">ساعت مسابقه (Match Clock)</span>
              <div className="nm-options nm-options-3">
                {([
                  ["disabled", "بدون ساعت"], ["wbgf", "استاندارد WBGF"],
                  ["bronstein", "Bronstein"], ["fischer", "Fischer"], ["custom", "HedgeHog Custom"]
                ] as const).map(([mode, label]) => (
                  <button key={mode} type="button" className={newMatchClockMode === mode ? "nm-option nm-option-active" : "nm-option"}
                    aria-pressed={newMatchClockMode === mode} disabled={mode === "wbgf" && newMatchType !== "match"}
                    onClick={() => {
                      setNewMatchClockMode(mode);
                      if (mode === "bronstein") { setNewMatchClockDelay(12); setNewMatchClockIncrement(0); }
                      if (mode === "fischer") { setNewMatchClockDelay(0); setNewMatchClockIncrement(3); }
                      if (mode === "custom") { setNewMatchClockDelay(12); setNewMatchClockIncrement(3); }
                    }}>{label}</button>
                ))}
              </div>
              {newMatchClockMode === "wbgf" && <p className="muted">۲ دقیقه به‌ازای هر امتیاز برای هر بازیکن · تأخیر سادهٔ ۱۲ ثانیه · بدون Increment</p>}
              {(newMatchClockMode === "bronstein" || newMatchClockMode === "fischer" || newMatchClockMode === "custom") && (
                <div className="nm-clock-fields">
                  <label>زمان پایه (دقیقه)
                    <input type="number" min="1" max="1440" value={newMatchClockMinutes} onChange={(e) => setNewMatchClockMinutes(Math.max(1, Math.min(1440, Number(e.target.value) || 1)))} />
                  </label>
                  <label>ذخیره به‌ازای هر امتیاز (ثانیه؛ صفر = زمان پایه)
                    <input type="number" min="0" max="86400" value={newMatchClockReservePerPoint} onChange={(e) => setNewMatchClockReservePerPoint(Math.max(0, Math.min(86400, Number(e.target.value) || 0)))} />
                  </label>
                  {newMatchClockMode !== "fischer" && <label>تأخیر هر نوبت (ثانیه)
                    <input type="number" min="0" max="3600" value={newMatchClockDelay} onChange={(e) => setNewMatchClockDelay(Math.max(0, Math.min(3600, Number(e.target.value) || 0)))} />
                  </label>}
                  {newMatchClockMode !== "bronstein" && <label>افزایش پس از حرکت (ثانیه)
                    <input type="number" min="0" max="3600" value={newMatchClockIncrement} onChange={(e) => setNewMatchClockIncrement(Math.max(0, Math.min(3600, Number(e.target.value) || 0)))} />
                  </label>}
                  <label className="nm-clock-check"><input type="checkbox" checked={newMatchClockReset} onChange={(e) => setNewMatchClockReset(e.target.checked)} /> بازنشانی ساعت در شروع هر دست</label>
                  <label>قانون اتمام زمان
                    <select value={newMatchTimeoutRule} onChange={(e) => setNewMatchTimeoutRule(e.target.value as typeof newMatchTimeoutRule)}>
                      <option value="lose_game">باخت دست (XG2 ABT)</option>
                      <option value="forfeit_match" disabled={newMatchType !== "match"}>باخت مسابقه</option>
                      <option value="penalty_points" disabled={newMatchType !== "match"}>جریمهٔ امتیازی</option>
                    </select>
                  </label>
                </div>
              )}
            </div>
            <div className="nm-group">
              <span className="nm-label">کیوب (Cube)</span>
              <div className="nm-options nm-options-3">
                <button type="button" className={newMatchCube === "cube" ? "nm-option nm-option-active" : "nm-option"} aria-pressed={newMatchCube === "cube"} onClick={() => setNewMatchCube("cube")}>Cube</button>
                <button type="button" className={newMatchCube === "no_cube" ? "nm-option nm-option-active" : "nm-option"} aria-pressed={newMatchCube === "no_cube"} disabled={newMatchType === "match"} title={newMatchType === "match" ? "در Match همیشه کیوب دارد" : undefined} onClick={() => setNewMatchCube("no_cube")}>No cube</button>
                <button type="button" className={newMatchMore ? "nm-option nm-option-active" : "nm-option"} aria-pressed={newMatchMore} disabled={newMatchType === "match" || newMatchCube === "no_cube"} onClick={() => setNewMatchMore((v) => !v)}>بیشتر (More)</button>
              </div>
              {newMatchMore && newMatchType === "unlimited" && newMatchCube === "cube" && (
                <div className="nm-more">
                  <label><input type="checkbox" checked={newMatchJacoby} onChange={(e) => setNewMatchJacoby(e.target.checked)} /> قانون Jacoby</label>
                  <label><input type="checkbox" checked={newMatchBeaver} onChange={(e) => setNewMatchBeaver(e.target.checked)} /> Beaver</label>
                </div>
              )}
            </div>
            <div className="nm-footer">
              <button type="button" onClick={() => setShowMatchMenu(false)}>انصراف</button>
              <button
                type="button"
                className="btn-primary"
                data-testid="new-match-start"
                onClick={async () => {
                  const noCube = newMatchType === "unlimited" && newMatchCube === "no_cube";
                  const mode = (newMatchType === "match" ? "MatchPlay" : noCube ? "FreePlay" : "MoneyGame") as GameMode;
                  const selectedClockMode = newMatchClockMode === "wbgf" && mode !== "MatchPlay" ? "disabled" : newMatchClockMode;
                  const clockConfig = selectedClockMode === "disabled"
                    ? { mode: "disabled", base_time_seconds: 600, reserve_per_point_seconds: 0, delay_seconds: 0, increment_seconds: 0, reset_each_game: false, timeout_rule: "lose_game", timeout_penalty_points: 1 }
                    : selectedClockMode === "wbgf"
                      ? { mode: "wbgf", base_time_seconds: 600, reserve_per_point_seconds: 120, delay_seconds: 12, increment_seconds: 0, reset_each_game: false, timeout_rule: "forfeit_match", timeout_penalty_points: 1 }
                      : { mode: selectedClockMode, base_time_seconds: newMatchClockMinutes * 60, reserve_per_point_seconds: newMatchClockReservePerPoint,
                          delay_seconds: selectedClockMode === "fischer" ? 0 : newMatchClockDelay,
                          increment_seconds: selectedClockMode === "bronstein" ? 0 : newMatchClockIncrement,
                          reset_each_game: newMatchClockReset, timeout_rule: newMatchTimeoutRule, timeout_penalty_points: 1 };
                  const clockArgs = selectedClockMode === "disabled" ? {} : { clockConfig };
                  const args = mode === "MatchPlay"
                    ? { mode, targetScore: matchLength, jacoby: false, beaver: false, ...clockArgs }
                    : mode === "MoneyGame"
                      ? { mode, targetScore: 0, jacoby: newMatchJacoby, beaver: newMatchBeaver, ...clockArgs }
                      : { mode, targetScore: 0, jacoby: false, beaver: false, ...clockArgs };
                  const label = mode === "MatchPlay" ? `Started ${matchLength}-pt Match` : mode === "MoneyGame" ? "Started Money Game" : "Started Free Play";
                  const ok = await runAction("new_match", args, label);
                  if (ok) {
                    if (newMatchCoaching !== tutorMode) changeTutorMode(newMatchCoaching);
                    setShowMatchMenu(false);
                  }
                }}
              >
                شروع
              </button>
            </div>
          </section>
        </div>
      )}

      <div className="sr-only" role="status" aria-live="polite">
        {errorMsg || autoSaveError || statusMsg || ""}
      </div>

      {homeScreen && (
        <section className="resume-modal-backdrop" role="dialog" aria-modal="true" dir="rtl" style={{ zIndex: 1200, padding: "16px" }}>
          <div className="resume-modal-card" style={{ width: "min(760px, 100%)", maxWidth: "760px", maxHeight: "90vh", minHeight: 0, overflow: "hidden", gap: 16 }}>
            <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", gap: 12, flexWrap: "wrap" }}>
              <div><h2 style={{ margin: 0 }}>Backgammon Studio</h2><p className="muted" style={{ margin: "6px 0 0" }}>خانه</p></div>
              {!resumePrompt && <button type="button" onClick={() => setHomeScreen(false)}>بازگشت به بازی</button>}
            </div>
            {resumePrompt ? (
              <div className="alert" style={{ display: "grid", gap: 10 }}>
                <strong>بازی ناتمام برای ادامه وجود دارد</strong>
                <div className="resume-meta">
                  <span>حالت: {resumePrompt.mode}</span><span>امتیاز: سفید {resumePrompt.score_white} – {resumePrompt.score_black} سیاه</span>
                  <span>{resumePrompt.target_score > 0 ? `مسابقه تا ${resumePrompt.target_score}` : "بازی آزاد"}</span><span>دست {resumePrompt.game_number}</span>
                </div>
                <button type="button" className="btn-primary" onClick={handleResumePreviousGame}>ادامهٔ بازی قبلی</button>
              </div>
            ) : snapshot.state.phase === "GameOver" ? (
              <div className="alert" style={{ display: "grid", gap: 10 }}>
                <strong>این دست به پایان رسیده است</strong>
                <div className="resume-meta"><span>حالت: {state.mode}</span><span>امتیاز: سفید {state.score[0]} – {state.score[1]} سیاه</span><span>دست {state.game_number}</span></div>
                <button type="button" className="btn-primary" onClick={async () => {
                  const ok = await runAction("start_next_game", undefined, "دست بعدی آغاز شد.");
                  if (ok) setHomeScreen(false);
                }}>شروع دست بعدی</button>
              </div>
            ) : snapshot.state.phase === "MatchOver" ? (
              <div className="alert" style={{ display: "grid", gap: 10 }}>
                <strong>مسابقه به پایان رسیده است</strong>
                <div className="resume-meta"><span>امتیاز نهایی: سفید {state.score[0]} – {state.score[1]} سیاه</span></div>
                <p className="muted">برای شروع مسابقهٔ تازه، یکی از حالت‌های پایین را انتخاب کنید.</p>
              </div>
            ) : (
              <div className="alert" style={{ display: "grid", gap: 10 }}>
                <strong>بازی جاری</strong>
                <div className="resume-meta"><span>حالت: {state.mode}</span><span>امتیاز: سفید {state.score[0]} – {state.score[1]} سیاه</span><span>دست {state.game_number}</span></div>
                <button type="button" className="btn-primary" onClick={() => setHomeScreen(false)}>ادامهٔ بازی</button>
              </div>
            )}
            <div style={{ display: "grid", gap: 8 }}>
              <h3 style={{ margin: 0 }}>شروع بازی جدید</h3>
              <div style={{ display: "flex", flexWrap: "wrap", gap: 8 }}>
                <button type="button" onClick={async () => {
                  if (!window.confirm("بازی فعلی در ذخیره‌های قبلی نگه داشته می‌شود. بازی آزاد جدید شروع شود؟")) return;
                  const ok = await runAction("new_match", { mode: "FreePlay" as GameMode, targetScore: 0, jacoby: false, beaver: false }, "Started Free Play");
                  if (ok) { setResumePrompt(null); setHomeScreen(false); }
                }}>بازی آزاد</button>
                {[3, 5, 7, 11].map((targetScore) => (
                  <button key={targetScore} type="button" onClick={async () => {
                    if (!window.confirm(`بازی فعلی در ذخیره‌های قبلی نگه داشته می‌شود. مسابقهٔ ${targetScore} امتیازی جدید شروع شود؟`)) return;
                    const ok = await runAction("new_match", { mode: "MatchPlay" as GameMode, targetScore, jacoby: false, beaver: false }, `Started ${targetScore}-point Match`);
                    if (ok) { setResumePrompt(null); setHomeScreen(false); }
                  }}>مسابقهٔ {targetScore} امتیازی</button>
                ))}
                <button type="button" onClick={async () => {
                  if (!window.confirm("بازی فعلی در ذخیره‌های قبلی نگه داشته می‌شود. Money Game جدید شروع شود؟")) return;
                  const ok = await runAction("new_match", { mode: "MoneyGame" as GameMode, targetScore: 0, jacoby: true, beaver: true }, "Started Money Game");
                  if (ok) { setResumePrompt(null); setHomeScreen(false); }
                }}>Money Game</button>
              </div>
            </div>
            <div className="saved-match-section" style={{ display: "flex", flexDirection: "column", gap: 8, minHeight: 0 }}>
              <h3 style={{ margin: 0, flex: "0 0 auto" }}>بازی‌های ذخیره‌شده</h3>
              <div className="saved-match-list">
              {savedList.length === 0 ? <p className="muted">هنوز بازی ذخیره‌شده‌ای وجود ندارد.</p> : savedList.slice(0, 8).map((item) => (
                <div key={item.id} className="saved-match-row">
                  <button type="button" className="move-option saved-match-load" onClick={async () => {
                    if (item.id !== state.id && !window.confirm("بارگذاری این ذخیره، بازی جاری را جایگزین می‌کند. پیشرفت فعلی ابتدا در فهرست ذخیره‌ها نگه داشته می‌شود. ادامه می‌دهید؟")) return;
                    const ok = await runAction("load_saved_match", { id: item.id }, "Loaded saved match");
                    if (ok) setHomeScreen(false);
                  }}>
                    <strong>{item.mode} · {item.score_white}-{item.score_black}</strong>
                    <span className="muted-inline">دست {item.game_number} · {new Date(item.updated_at).toLocaleString()}</span>
                  </button>
                </div>
              ))}
              </div>
            </div>
          </div>
        </section>
      )}

      {resumePrompt && !homeScreen && (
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
          <div className="player-strip player-strip-opponent">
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

          {missedDoublePrompt !== null && (
            <div className="resume-modal-backdrop">
              <div className="panel tutor-popover" role="alertdialog" aria-modal="true" data-testid="missed-double-dialog" dir="rtl">
                <div className="tutor-popover-head">
                  <strong>You are missing a double — دابل را از دست می‌دهید</strong>
                  <button type="button" className="btn-small" aria-label="بستن" onClick={() => setMissedDoublePrompt(null)}>✕</button>
                </div>
                <p>Doubling gains <bdi dir="ltr">{missedDoublePrompt.toFixed(3)}</bdi> over rolling.</p>
                <div className="nm-footer">
                  <button type="button" className="btn-small" data-testid="missed-double-anyway"
                    onClick={() => { setMissedDoublePrompt(null); void runAction("roll_dice"); }}>Play it anyway</button>
                  <button type="button" className="btn-small btn-warn" data-testid="missed-double-rethink"
                    onClick={() => setMissedDoublePrompt(null)}>Undo &amp; rethink</button>
                </div>
              </div>
            </div>
          )}
          {showTutorPopover && (
            <div className="resume-modal-backdrop" onClick={() => setShowTutorPopover(false)}>
              <div className="panel tutor-popover" role="dialog" aria-modal="true" aria-label="تنظیمات مربی" data-testid="tutor-popover" dir="rtl" onClick={(e) => e.stopPropagation()}>
                <div className="tutor-popover-head">
                  <strong>Tutor</strong>
                  <button type="button" className="btn-small" aria-label="بستن" onClick={() => setShowTutorPopover(false)}>✕</button>
                </div>
                <div className="tutor-popover-label">سطح مربی</div>
                <div className="nm-options nm-options-3">
                  {([["hands_off", "Hands-off"], ["hints", "Hints"], ["tutor", "Tutor"]] as const).map(([value, label]) => (
                    <button key={value} type="button" className={`nm-option${tutorMode === value ? " nm-option-active" : ""}`}
                      onClick={() => { changeTutorMode(value); if (value === "hands_off") setShowTutorPopover(false); }}>{label}</button>
                  ))}
                </div>
                {tutorMode === "tutor" && (
                  <>
                    <div className="tutor-popover-label">توقف روی</div>
                    <div className="nm-options">
                      {([["errors", "اشتباه‌ها و فاحش‌ها"], ["blunders", "فقط خطاهای فاحش"]] as const).map(([value, label]) => (
                        <button key={value} type="button" className={`nm-option${tutorHoldFrom === value ? " nm-option-active" : ""}`}
                          onClick={() => {
                            setTutorHoldFrom(value);
                            try { window.localStorage?.setItem("bg_tutor_hold_from", value); } catch { /* session choice still applies */ }
                          }}>{label}</button>
                      ))}
                    </div>
                  </>
                )}
              </div>
            </div>
          )}
          {tutorWarning && (
            <div
              className={tutorWarning.committed ? "tutor-warning-committed" : "tutor-warning-backdrop"}
              dir="rtl"
            >
              <section
                className={tutorWarning.committed ? "alert alert-warn" : "panel tutor-warning-dialog"}
                role={tutorWarning.committed ? "status" : "alertdialog"}
                aria-modal={tutorWarning.committed ? undefined : true}
                aria-labelledby="tutor-warning-title"
                aria-live="polite"
              >
              <strong id="tutor-warning-title">
                {tutorWarning.committed
                  ? "هشدار حرکت (ثبت شده):"
                  : tutorMode === "hints"
                    ? "هشدار پیش از تأیید حرکت:"
                    : "Tutor حرکت را نگه داشته است:"}
              </strong>{" "}
              {tutorWarning.messageFa}
              {!tutorWarning.committed && (
                <p className="muted" style={{ margin: "6px 0 0" }}>
                  حرکت هنوز ثبت نشده و فقط پیش‌نمایش است. می‌توانید اصلاحش کنید، Hint را ببینید یا آگاهانه همین حرکت را ثبت کنید.
                </p>
              )}
              <div className="tutor-warning-actions">
                {tutorWarning.committed ? (
                  <button type="button" className="btn-small" onClick={() => setTutorWarning(null)}>
                    متوجه شدم
                  </button>
                ) : (
                  <>
                    {tutorWarning.bestSteps?.length && tutorMode !== "tutor" ? (
                      <button
                        type="button"
                        className="btn-small"
                        aria-pressed={Boolean(tutorWarning.showHint)}
                        onClick={() => setTutorWarning((current) => current ? { ...current, showHint: !current.showHint } : current)}
                      >
                        {tutorWarning.showHint ? "پنهان‌کردن Hint" : "نمایش Hint"}
                      </button>
                    ) : tutorWarning.bestSteps?.length && tutorMode === "tutor" ? (
                      <span className="muted-inline" role="status">فلش‌های بهترین حرکت روی تخته نمایش داده شده‌اند.</span>
                    ) : null}
                    <button
                      type="button"
                      className="btn-small"
                      onClick={() => {
                        setTutorWarning(null);
                        setTutorFeedback(null);
                        setPendingHint(null);
                        setClearPendingTrigger((value) => value + 1);
                      }}
                    >
                      Undo & rethink — واگرد و انتخاب دوباره
                    </button>
                    <button
                      type="button"
                      className="btn-small btn-warn"
                      onClick={async () => {
                        const warning = tutorWarning;
                        const committed = await runAction("apply_move", { steps: warning.pendingSteps });
                        if (committed) {
                          if (warning.evaluation) setTutorFeedback(warning.evaluation);
                          setTutorWarning(null);
                        }
                      }}
                    >
                      Play Anyway — ثبت همین حرکت
                    </button>
                    {tutorMode === "tutor" && (
                      <label className="tutor-warning-continue">
                        <input
                          type="checkbox"
                          checked
                          onChange={(event) => changeTutorMode(event.target.checked ? "tutor" : "hands_off")}
                        />
                        ادامهٔ Tutor برای تصمیم‌های بعدی
                      </label>
                    )}
                  </>
                )}
              </div>
              </section>
            </div>
          )}

          <div className="board-play-area">
          {replayIndex === null && state.cube_disabled_for_game && <p className="muted">کیوب به‌دلیل جریمهٔ اتمام زمان تا پایان این دست غیرفعال است.</p>}
          <Board
            matchId={state.id}
            board={
              replayIndex !== null && state.move_history[replayIndex]
                ? (replayBefore && state.move_history[replayIndex].board_before
                    ? state.move_history[replayIndex].board_before
                    : state.move_history[replayIndex].board_after)
                : state.board
            }
            turn={replayIndex !== null ? (getReplayTurn(state.move_history[replayIndex], replayBefore) ?? state.turn) : state.turn}
            phase={
              replayIndex !== null
                ? (getReplayPhase(state.move_history[replayIndex], replayBefore) ??
                    (replayBefore
                      ? (state.move_history[replayIndex]?.dice ? "NeedMove" : "NeedRollOrDouble")
                      : "NeedMove"))
                : state.phase
            }
            dice={replayIndex !== null && state.move_history[replayIndex] ? state.move_history[replayIndex].dice : state.dice}
            cube={
              replayIndex !== null
                ? getReplayCubeAtHistory(state.move_history, replayIndex, replayBefore)
                : state.cube
            }
            canDouble={replayIndex === null && can_double && state.phase !== "OpeningRoll"}
            beaverAllowed={
              state.mode === "MoneyGame" &&
              state.beaver &&
              (replayIndex !== null
                ? getReplayCubeAtHistory(state.move_history, replayIndex, replayBefore).value
                : state.cube.value) <= 16
            }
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
            showFullRoute={
              replayIndex === null &&
              shouldShowTutorBestMoveArrows(tutorMode, Boolean(tutorWarning), Boolean(tutorWarning?.showHint))
            }
            bestArrowSteps={
              replayIndex !== null
                ? (replayBefore ? replayBestSteps : null)
                : shouldShowTutorBestMoveArrows(tutorMode, Boolean(tutorWarning), Boolean(tutorWarning?.showHint))
                  ? (tutorWarning?.bestSteps ?? null)
                  : (visibleHintResult?.moves[selectedHintIdx]?.steps ?? visibleHintResult?.moves[0]?.steps ?? null)
            }
            externalPendingSteps={replayIndex !== null ? [] : aiPendingSteps}
            checkerAnimationDurationMs={checkerAnimationEnabled ? checkerAnimationDurationMs : 0}
            boardTheme={boardTheme}
            showPipCounts={pipCountMode !== "hide"}
            pipCountMode={pipCountMode}
            showPointNumbers={showPointNumbers}
            initialPendingSteps={replayIndex !== null ? [] : restoredPendingSteps}
            initialDiceSwapped={replayIndex !== null ? false : restoredDiceSwapped}
            interactiveTurn={
              replayIndex === null &&
              !autoPlay &&
              (!vsComputer || state.phase === "OpeningRoll" || currentDecisionPlayer === "White")
            }
            lastGameWinner={replayIndex !== null ? null : state.last_game_winner}
            // The score is constant throughout a game; use that game's historical
            // pre-action score when replaying instead of the current match total.
            score={
              replayIndex !== null
                ? getReplayScoreAtHistory(state.move_history, replayIndex, replayBefore)
                : state.score
            }
            targetScore={
              replayIndex !== null
                ? state.move_history[replayIndex]?.cube_context_before?.target_score ?? state.target_score
                : state.target_score
            }
            vsComputer={vsComputer}
            undoTrigger={undoTrigger}
            clearPendingTrigger={clearPendingTrigger}
            onPlayMove={handlePlayMoveWithTutor}
            onPendingStateChange={(steps, swapped) => {
              const nextKey = steps.length && snapshot?.ogid
                ? makeTutorMoveKey(snapshot.ogid, steps, snapshot.state)
                : null;
              const queuedKey = pendingHint
                ? makeTutorMoveKey(pendingHint.positionOgid, pendingHint.steps, pendingHint.positionBefore)
                : null;
              const activeKey = tutorEvaluationRef.current?.key ?? null;
              if (
                tutorMode !== "hands_off" &&
                ((activeKey && activeKey !== nextKey) || (queuedKey && queuedKey !== nextKey))
              ) {
                tutorRunIdRef.current += 1;
                tutorEvaluationRef.current = null;
                setPendingHint(null);
                if (isTutorAnalyzing) {
                  const tutorEngine = snapshot ? getTutorAnalysisEngine(snapshot.state.mode, activeEngine) : activeEngine;
                  if (tutorEngine === "hedgehog") hedgeHog.dispose();
                  else invoke("cancel_engine_analysis").catch(() => {});
                  setIsTutorAnalyzing(false);
                }
              }
              if ((activeKey && activeKey !== nextKey) || (queuedKey && queuedKey !== nextKey)) {
                // Do not leave the previous move's clean evaluation visible
                // while the player is staging a different decision.
                setTutorFeedback(null);
              }
              setTutorWarning(null);
              setRestoredPendingSteps(steps);
              setRestoredDiceSwapped(swapped);
              syncUiAutoSave(steps, swapped, vsComputer);
              if (
                tutorMode === "hints" &&
                snapshot?.state &&
                snapshot.ogid &&
                isCompleteLegalMove(steps, legal_moves)
              ) {
                const completeKey = makeTutorMoveKey(snapshot.ogid, steps, snapshot.state);
                if (tutorEvaluationRef.current?.key !== completeKey && queuedKey !== completeKey) {
                  setPendingHint({ positionBefore: snapshot.state, steps, positionOgid: snapshot.ogid });
                }
              }
            }}
            onRollDice={() => {
              if (state.phase === "OpeningRoll") return runAction("roll_opening_dice");
              const gain = missedDoubleGain;
              if (gain !== null) {
                setMissedDoublePrompt(gain);
                return Promise.resolve(false);
              }
              return runAction("roll_dice");
            }}
            onOfferDouble={() => runAction("offer_double")}
            onRespondDouble={(take, isBeaver) =>
              runAction("respond_double", { take, isBeaver })
            }
            onRespondBeaver={(take) => runAction("respond_beaver", { take })}
            resignationOffer={
              replayIndex !== null
                ? getReplayResignationOffer(state.move_history[replayIndex], replayBefore)
                : state.resignation_offer
            }
            onRespondResignation={(accept) =>
              runAction("respond_resignation", { accept }, accept ? "انصراف پذیرفته شد." : "انصراف رد شد؛ بازی ادامه دارد.")
            }
            onStartNextGame={() => runAction("start_next_game")}
            onNewMatch={() => setShowMatchMenu(true)}
          />
          </div>

          <div className="player-strip player-strip-human">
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

        <aside className="sidebar" aria-label="Game controls and analysis">
          <section className="ref-sidebar-top" dir="ltr" data-testid="tutor-feedback" aria-live="polite">
            <div className="ref-actions">
              {tutorMode !== "hands_off" && tutorFeedback && !isTutorAnalyzing && (() => {
                const cls = tutorFeedback.error_class;
                const text = cls === "Blunder" ? "خطای فاحش بود."
                  : cls === "Mistake" ? "اشتباه بود."
                  : cls === "Inaccuracy" ? "کمی دقیق‌تر ممکن بود."
                  : "خوب بود.";
                const showBest = cls === "Blunder" || cls === "Mistake" || cls === "Inaccuracy";
                return (
                  <div className={`tutor-bubble tutor-bubble-${cls === "None" || !cls ? "good" : "bad"}`} dir="rtl" role="status" data-testid="tutor-bubble-move">
                    <span>{text}</span>
                    {showBest && tutorFeedback.best_move && (
                      <span className="mono"> بهترین: <bdi dir="ltr">{tutorFeedback.best_move}</bdi></span>
                    )}
                  </div>
                );
              })()}
              {tutorMode === "tutor" && cubeOfferAdvice && isCubeOfferAdviceRelevant(state, cubeOfferAdvice) && state.phase === "NeedRollOrDouble" && cubeOfferAdvice.recommended_action === "Double" && (
                <div className="tutor-bubble" dir="rtl" role="status" data-testid="tutor-bubble">اینجا دابل کن.</div>
              )}
              {tutorMode !== "hands_off" && (
                <button
                  type="button"
                  className={visibleHintResult ? "ref-btn ref-btn-active" : "ref-btn"}
                  aria-pressed={Boolean(visibleHintResult)}
                  data-testid="tutor-toggle"
                  disabled={!visibleHintResult && (state.phase !== "NeedMove" || state.dice === null || (vsComputer && state.turn !== "White") || isAnalyzing || isTutorAnalyzing || isAiThinking)}
                  onClick={() => {
                    if (visibleHintResult) {
                      // Dismiss for this position; the automatic Tutor run must not bring it back.
                      autoHintKeyRef.current = autoHintPositionKey;
                      clearHintResult();
                    } else {
                      void handleAnalyze();
                    }
                  }}
                >
                  Tutor
                </button>
              )}
              <button type="button" className="ref-btn" data-testid="sidebar-new-match" onClick={() => setShowMatchMenu(true)}>+ New Match</button>
            </div>

            {((shouldAnalyzeTutorCube(tutorMode, tutorHelpFor) && cubeCardVisible) || Boolean(cubeResponsePositionKey)) && (
              <section className="ref-hint-card" data-testid="tutor-cube-card" aria-label="راهنمای کیوب">
                <div className="ref-hint-head">
                  <strong>Hint</strong>
                  <span className="ref-hint-head-actions">
                    <button type="button" className="ref-icon-btn" aria-label="تنظیمات مربی" title="تنظیمات مربی" data-testid="tutor-gear" onClick={() => setShowTutorPopover(true)}>⚙</button>
                  </span>
                </div>
                {state.phase === "NeedRollOrDouble" && (shownOfferAdvice || cubeOfferAdviceLoading || cubeOfferAdviceError) && (() => {
                  // Keep the cube table mounted during refreshes; only its values change.
                  // Missing values are shown as placeholders instead of replacing the table with a loader.
                  const adv = shownOfferAdvice;
                  const unit = adv?.primary_unit ?? "EMG";
                  const nd = adv?.no_double_equity ?? null;
                  const dt = adv?.double_take_equity ?? null;
                  const dp = adv?.double_pass_equity ?? null;
                  const doubled = dt != null && dp != null ? Math.min(dt, dp) : null;
                  const best = nd != null && doubled != null ? Math.max(nd, doubled) : null;
                  const diff = (v: number | null) => v == null || best == null ? "—" : Math.abs(v - best) < 1e-9 ? "-" : `${v - best > 0 ? "+" : ""}${unit === "MWC" ? ((v - best) * 100).toFixed(2) + "%" : (v - best).toFixed(3)}`;
                  const val = (v: number | null) => v == null ? "—" : unit === "MWC" ? `${(v * 100).toFixed(2)}%` : v.toFixed(3);
                  const wantsDouble = adv?.recommended_action === "Double";
                  const takes = dt != null && dp != null ? dt <= dp : true;
                  const rows: Array<[string, number | null, boolean]> = [
                    ["No double", nd, Boolean(adv) && !wantsDouble],
                    ["Double/Take", dt, Boolean(adv) && wantsDouble && takes],
                    ["Double/Pass", dp, Boolean(adv) && wantsDouble && !takes],
                  ];
                  const hasProbs = Boolean(cubeProbs && cubeProbs.key === probsOgid);
                  return (
                    <div className="ref-cube-table" data-testid="cube-offer-advice" dir="ltr" aria-busy={cubeOfferAdviceLoading}>
                      {probsWanted && (
                        <div className="ref-prob-row" data-testid="cube-probs">
                          {([["Win", cubeProbs?.win], ["W g", cubeProbs?.gw], ["W bg", cubeProbs?.bgw], ["L g", cubeProbs?.gl], ["L bg", cubeProbs?.bgl]] as const).map(([label, v]) => (
                            <div key={label}><span>{label}</span><b className="mono">{hasProbs && v != null ? (v * 100).toFixed(1) : "—"}</b></div>
                          ))}
                        </div>
                      )}
                      <div className="ref-cube-row ref-cube-row-head"><span>Action</span><span>{unit}</span><span>Diff</span></div>
                      {rows.map(([name, v, isBest]) => (
                        <div key={name} className={`ref-cube-row${isBest ? " ref-cube-row-best" : ""}`}><span>{name}</span><span className="mono">{val(v)}</span><span className="mono">{diff(v)}</span></div>
                      ))}
                      <div className="ref-cube-verdict">{adv ? `${wantsDouble ? "Double" : "No double"}, ${takes ? "take" : "pass"}` : cubeOfferAdviceLoading ? "در حال تحلیل…" : "—"}</div>
                    </div>
                  );
                })()}
                {cubeOfferAdviceError && state.phase === "NeedRollOrDouble" && (
                  <div className="ref-muted" role="status">{cubeOfferAdviceError.replace(/^Error: /, "")}</div>
                )}
            <section className="cube-response-advice" data-testid="cube-response-advice" role="status" aria-label="راهنمای پاسخ کیوب">
              {cubeResponsePositionKey && cubeAdviceLoading && (
                <span className="muted-inline">در حال تحلیل پاسخ کیوب…</span>
              )}
              {cubeResponsePositionKey && cubeResponseAdvice && (
                <div className="cube-response-advice-content">
                  <strong
                    className={`cube-response-action ${cubeResponseAdvice.shouldTake ? "cube-response-action--take" : "cube-response-action--pass"}`}
                    data-testid="cube-response-action"
                  >
                    {cubeResponseAdvice.shouldTake ? "Take" : "Pass"}
                  </strong>
                  <span>
                    Win probability: <bdi dir="ltr">{typeof cubeResponseAdvice.winProb === "number" && Number.isFinite(cubeResponseAdvice.winProb) ? (cubeResponseAdvice.winProb * 100).toFixed(1) + "%" + (state.mode === "MatchPlay" ? " MWC" : "") : "—"}</bdi>
                  </span>
                  <span>
                    Take point: <bdi dir="ltr">{typeof cubeResponseAdvice.takePoint === "number" && Number.isFinite(cubeResponseAdvice.takePoint) ? (cubeResponseAdvice.takePoint * 100).toFixed(1) + "%" + (state.mode === "MatchPlay" ? " MWC" : "") : "—"}</bdi>
                  </span>
                  {tutorMode === "tutor" && (
                    <div className="tutor-bubble" dir="rtl" role="status" data-testid="tutor-cube-response-message">
                      {cubeResponseAdvice.shouldTake
                        ? "پیشنهاد مربی: کیوب را قبول کن (Take)."
                        : "پیشنهاد مربی: کیوب را رد کن (Pass)."}
                      {cubeResponseAdvice.reason && <span> {cubeResponseAdvice.reason}</span>}
                    </div>
                  )}
                </div>
              )}
              {cubeResponsePositionKey && cubeAdviceError && (
                <span className="muted-inline">{cubeAdviceError.replace(/^Error: /, "")}</span>
              )}
            </section>
              </section>
            )}
          {tutorMode === "tutor" ? (
          <HintPanel
            activeEngine={activeEngine}
            hedgehogModel={hedgehogModel}
            onHedgehogModelChange={async (model) => {
              try {
                await cancelAiTurn();
                setHedgehogModel(model);
                try { window.localStorage?.setItem("bg_hedgehog_model", model); } catch { /* session choice still applies */ }
                clearHintResult();
                setStatusMsg(`مدل محلی HedgeHog: ${model === "aureus" ? "Aureus v0.12" : "FOX v1.0"}`);
              } catch (error) {
                setAnalysisError(String(error));
              }
            }}
            onEngineChange={async (next) => {
              try {
                await cancelAiTurn();
                // Keep Rust Auto ready as the fallback behind the HedgeHog worker.
                await invoke("set_active_engine_kind", { kind: next === "hedgehog" ? "auto" : next });
                setActiveEngine(next);
                clearHintResult();
                try {
                  window.localStorage?.setItem("bg_active_engine", next);
                } catch {
                  // Engine selection still applies for this session if storage is unavailable.
                }
                if (next === "hedgehog") {
                  setStatusMsg("HedgeHog محلی انتخاب شد؛ مدل هنگام تحلیل بارگذاری می‌شود.");
                }
                setHintResult(null);
              } catch (error) {
                setAnalysisError(String(error));
              }
            }}
            uiMode={uiMode}
            engineInfo={engineInfo}
            enginePathInput={enginePathInput}
            onEnginePathInputChange={setEnginePathInput}
            onSaveEnginePath={handleSaveEnginePath}
            hintResult={state.phase === "NeedMove" ? visibleHintResult : null}
            hideProbabilities={state.phase !== "NeedMove" || probsWanted}
            onOpenTutorSettings={() => setShowTutorPopover(true)}
            onDismissHint={() => { autoHintKeyRef.current = autoHintPositionKey; clearHintResult(); }}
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
            equityPrecision={equityPrecision}
            moveListDensity={moveListDensity}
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
            embedded
          />
          ) : null}
          <div className="tutor-match-score" aria-label="امتیاز مسابقه" dir="ltr">
            <div className="tutor-match-player"><i className="tutor-score-dot" /> <span>شما</span> <strong>{state.score[0]}</strong></div>
            <div className="tutor-match-length">{state.target_score > 0 ? `Match · ${state.target_score} pt` : "Money Game"}</div>
            <div className="tutor-match-player"><i className="tutor-score-dot dark" /> <span>Computer</span> <strong>{state.score[1]}</strong></div>
          </div>
          </section>

          <div className="panel history-panel">
            <div className="tab-row" role="tablist" aria-label="Match information">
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
