import { act, cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { Board as BoardType, CubeDecisionContext, EngineInfo, MatchSnapshot, MatchState, TurnRecord } from "./types/game";

const mocks = vi.hoisted(() => ({
  invoke: vi.fn(),
  getMoves: vi.fn(),
  getCubeDecision: vi.fn(),
  shouldTake: vi.fn(),
  evaluate: vi.fn(),
  interrupt: vi.fn(),
  interruptSingle: vi.fn(),
  dispose: vi.fn(),
  preloadModel: vi.fn(),
}));

vi.mock("@tauri-apps/api/core", () => ({ invoke: mocks.invoke }));

vi.mock("./engine/hedgehog", () => ({
  hedgeHog: {
    interrupt: mocks.interruptSingle,
    dispose: mocks.dispose,
    preloadModel: mocks.preloadModel,
    getMoves: mocks.getMoves,
    getCubeDecision: mocks.getCubeDecision,
    shouldTake: mocks.shouldTake,
    evaluate: mocks.evaluate,
  },
  hedgeHogSharded: {
    interrupt: mocks.interrupt,
    dispose: mocks.dispose,
    preloadModel: mocks.preloadModel,
    getMoves: mocks.getMoves,
    getCubeDecision: vi.fn(),
  },
}));

vi.mock("./components/Board", async () => {
  const React = await import("react");
  return {
    Board: (props: any) => React.createElement("div", {
      "data-testid": "board",
      "data-phase": props.phase,
      "data-turn": props.turn,
      "data-cube-value": String(props.cube?.value ?? ""),
      "data-score": props.score?.join(",") ?? "",
      "data-resignation-level": props.resignationOffer?.level ?? "none",
      "data-resignation-offerer": props.resignationOffer?.offered_by ?? "none",
      "data-resume-phase": props.resignationOffer?.resume_phase ?? "none",
      "data-beaver-allowed": String(Boolean(props.beaverAllowed)),
    }),
  };
});

vi.mock("./components/HintPanel", async () => {
  const React = await import("react");
  return {
    HintPanel: () => React.createElement("div", { "data-testid": "hint-panel-mock" }),
  };
});

vi.mock("./components/TutorFeedbackDetails", () => ({ TutorFeedbackDetails: () => null }));
vi.mock("./components/GameSummaryDecisionList", () => ({ GameSummaryDecisionList: () => null }));
vi.mock("./components/PracticePanel", () => ({ PracticePanel: () => null }));
vi.mock("./components/StudyPanel", () => ({ StudyPanel: () => null }));
vi.mock("./components/TranscribePanel", () => ({ TranscribePanel: () => null }));
vi.mock("./components/GuideModal", () => ({ GuideModal: () => null }));
vi.mock("./utils/sound", () => ({
  playBlockedSound: vi.fn(),
  playCubeDropSound: vi.fn(),
  playCubeOfferSound: vi.fn(),
  playCubeTakeSound: vi.fn(),
  playDiceSound: vi.fn(),
  playGameEndSound: vi.fn(),
  setSoundEnabled: vi.fn(),
  setSoundVolume: vi.fn(),
}));

import App from "./App";

const emptyBoard: BoardType = {
  points: Array(24).fill(0),
  bar: [0, 0],
  off: [0, 0],
};

const engineInfo: EngineInfo = {
  capabilities: {
    engine_id: "native",
    display_name: "Native",
    version: "1",
    integration_kind: "native",
    max_lookahead_rolls: 2,
    supports_rollout: true,
    supports_bearoff_db: false,
    is_ready: true,
  },
  executable_path: null,
  notes: "",
};

let currentSnapshot: MatchSnapshot;
let generation = 0;

function makeSnapshot(overrides: Partial<MatchState> = {}): MatchSnapshot {
  const state: MatchState = {
    id: "live-match",
    mode: "MoneyGame",
    target_score: 0,
    score: [0, 0],
    is_crawford: false,
    crawford_used: false,
    jacoby: false,
    beaver: false,
    turn: "White",
    phase: "NeedRollOrDouble",
    dice: null,
    board: emptyBoard,
    cube: { value: 1, owner: null, offered_by: null },
    game_number: 1,
    turn_index: 0,
    move_history: [],
    last_game_winner: null,
    resignation_offer: null,
    ...overrides,
  };
  return {
    state,
    xgid: "XGID:test",
    ogid: "OGID:test",
    pip_white: 0,
    pip_black: 0,
    can_double: false,
    legal_moves: [],
  };
}

function makeRecord(
  action_type: string,
  player: "White" | "Black",
  cube_context_before: CubeDecisionContext,
  resignation_level?: TurnRecord["resignation_level"],
): TurnRecord {
  return {
    game_number: 1,
    turn_index: 2,
    player,
    action_type,
    dice: null,
    steps: [],
    board_after: emptyBoard,
    cube_context_before,
    resignation_level,
  };
}

function configureInvoke() {
  mocks.invoke.mockImplementation(async (command: string, args?: any) => {
    switch (command) {
      case "check_resumable_game": return null;
      case "get_match_snapshot": return currentSnapshot;
      case "list_saved_matches": return [];
      case "get_engine_info": return engineInfo;
      case "get_active_engine_kind": return window.localStorage.getItem("bg_active_engine") ?? "hedgehog";
      case "get_current_mwc": return null;
      case "begin_ai_turn": return ++generation;
      case "cancel_ai_turn": return currentSnapshot;
      case "set_active_engine_kind": return args?.kind ?? "auto";
      case "get_ai_best_move": return null;
      case "resolve_hedgehog_move": return [];
      case "apply_ai_move_if_unchanged": return currentSnapshot;
      case "play_ai_turn": return currentSnapshot;
      case "sync_ui_autosave": return null;
      case "sync_ui_autosave_state": return null;
      case "get_cube_offer_advice": return null;
      default: return currentSnapshot;
    }
  });
}

beforeEach(() => {
  cleanup();
  mocks.evaluate.mockReset();
  mocks.evaluate.mockResolvedValue({ win: 0.484, gammon_win: 0.133, bg_win: 0.007, gammon_loss: 0.208, bg_loss: 0.01, equity: 0 });
  window.localStorage.clear();
  window.localStorage.setItem("bg_active_engine", "hedgehog");
  window.localStorage.setItem("bg_vs_computer", "false");
  window.localStorage.setItem("bg_tutor_mode", "hands_off");
  window.localStorage.setItem("bg_ai_step_delay_ms", "80");
  currentSnapshot = makeSnapshot();
  generation = 0;
  mocks.invoke.mockReset();
  mocks.getMoves.mockReset().mockResolvedValue([]);
  mocks.getCubeDecision.mockReset();
  mocks.shouldTake.mockReset();
  mocks.interrupt.mockReset();
  mocks.interruptSingle.mockReset();
  mocks.dispose.mockReset();
  mocks.preloadModel.mockReset().mockResolvedValue(undefined);
  configureInvoke();
});

afterEach(() => {
  cleanup();
});

describe("Play integration", () => {
  it("replays a historical resignation offer instead of leaking the live match state", async () => {
    const context: CubeDecisionContext = {
      mode: "MatchPlay",
      target_score: 7,
      score: [2, 3],
      is_crawford: false,
      jacoby: false,
      beaver: false,
      cube: { value: 1, owner: null, offered_by: null },
    };
    const offer = makeRecord("resignation_offer", "White", context, "Gammon");
    currentSnapshot = makeSnapshot({
      mode: "MatchPlay",
      target_score: 7,
      score: [5, 4],
      turn: "Black",
      phase: "NeedRollOrDouble",
      cube: { value: 16, owner: "Black", offered_by: null },
      game_number: 2,
      turn_index: 10,
      move_history: [offer],
    });

    render(<App />);
    await screen.findByTestId("board");
    fireEvent.click(screen.getByRole("button", { name: /Resignation offered/i }));

    await waitFor(() => {
      const board = screen.getByTestId("board");
      expect(board.getAttribute("data-phase")).toBe("ResignationOffered");
      expect(board.getAttribute("data-turn")).toBe("White");
      expect(board.getAttribute("data-cube-value")).toBe("1");
      expect(board.getAttribute("data-score")).toBe("2,3");
      expect(board.getAttribute("data-resignation-level")).toBe("Gammon");
      expect(board.getAttribute("data-resignation-offerer")).toBe("White");
      expect(board.getAttribute("data-resume-phase")).toBe("NeedRollOrDouble");
    });
    expect(mocks.invoke.mock.calls.some(([command]) => command === "cancel_ai_turn")).toBe(true);
  });

  it("cancels a delayed AI move on Replay entry and restarts the live turn on exit", async () => {
    const context: CubeDecisionContext = {
      mode: "MoneyGame",
      target_score: 0,
      score: [0, 0],
      is_crawford: false,
      jacoby: false,
      beaver: false,
      cube: { value: 1, owner: null, offered_by: null },
    };
    const offer = makeRecord("resignation_offer", "White", context, "Gammon");
    currentSnapshot = makeSnapshot({
      turn: "Black",
      phase: "NeedMove",
      dice: { d1: 1, d2: 2 },
      cube: { value: 4, owner: "White", offered_by: null },
      move_history: [offer],
    });
    window.localStorage.setItem("bg_vs_computer", "true");

    let resolveMoves!: (moves: any[]) => void;
    mocks.getMoves
      .mockImplementationOnce(() => new Promise((resolve) => {
        resolveMoves = resolve;
      }))
      .mockResolvedValue([]);

    render(<App />);
    await waitFor(() => expect(mocks.getMoves).toHaveBeenCalled(), { timeout: 8000 });

    fireEvent.click(screen.getByRole("button", { name: /Resignation offered/i }));
    await waitFor(() => {
      const board = screen.getByTestId("board");
      expect(board.getAttribute("data-phase")).toBe("ResignationOffered");
      expect(board.getAttribute("data-turn")).toBe("White");
      expect(board.getAttribute("data-resignation-level")).toBe("Gammon");
      expect(mocks.invoke.mock.calls.some(([command]) => command === "cancel_ai_turn")).toBe(true);
    });

    await act(async () => {
      resolveMoves([{
        move_notation: "13/10",
        resulting_ogid: "OGID:late",
        equity_nply: 0,
        cubeless_equity: 0,
        checkers_off: 0,
      }]);
      await Promise.resolve();
    });
    await new Promise((resolve) => setTimeout(resolve, 120));
    expect(mocks.invoke.mock.calls.some(([command]) => command === "apply_ai_move_if_unchanged")).toBe(false);

    fireEvent.click(screen.getByRole("button", { name: "Live" }));
    await waitFor(() => {
      expect(mocks.invoke.mock.calls.filter(([command]) => command === "begin_ai_turn").length).toBeGreaterThanOrEqual(2);
    });
  });

  it("keeps the new-match menu open when the backend refuses to start a match", async () => {
    render(<App />);
    await screen.findByTestId("board");
    const previousImplementation = mocks.invoke.getMockImplementation();
    mocks.invoke.mockImplementation(async (command: string, args?: any) => {
      if (command === "new_match") throw new Error("forced new-match persistence failure");
      return previousImplementation?.(command, args);
    });

    fireEvent.click(screen.getByRole("button", { name: /مسابقهٔ جدید/ }));
    fireEvent.click(screen.getByRole("button", { name: "نامحدود (Unlimited)" }));
    fireEvent.click(screen.getByRole("button", { name: "No cube" }));
    fireEvent.click(screen.getByTestId("new-match-start"));

    await waitFor(() => {
      expect(mocks.invoke.mock.calls.some(([command]) => command === "new_match")).toBe(true);
    });
    expect(screen.getByTestId("new-match-modal")).toBeTruthy();
  });

  it("does not interrupt the active computer worker when new-match persistence fails", async () => {
    window.localStorage.setItem("bg_vs_computer", "true");
    currentSnapshot = makeSnapshot({
      turn: "Black",
      phase: "NeedMove",
      dice: { d1: 1, d2: 2 },
    });
    mocks.getMoves.mockImplementation(() => new Promise(() => {}));

    render(<App />);
    await waitFor(() => expect(mocks.getMoves).toHaveBeenCalled(), { timeout: 8000 });
    mocks.interrupt.mockClear();
    mocks.interruptSingle.mockClear();

    const previousImplementation = mocks.invoke.getMockImplementation();
    mocks.invoke.mockImplementation(async (command: string, args?: any) => {
      if (command === "new_match") throw new Error("forced new-match persistence failure");
      return previousImplementation?.(command, args);
    });
    fireEvent.click(screen.getByRole("button", { name: /مسابقهٔ جدید/ }));
    fireEvent.click(screen.getByRole("button", { name: "نامحدود (Unlimited)" }));
    fireEvent.click(screen.getByRole("button", { name: "No cube" }));
    fireEvent.click(screen.getByTestId("new-match-start"));

    await waitFor(() => expect(mocks.invoke.mock.calls.some(([command]) => command === "new_match")).toBe(true));
    expect(screen.getByTestId("new-match-modal")).toBeTruthy();
    expect(mocks.interrupt).not.toHaveBeenCalled();
    expect(mocks.interruptSingle).not.toHaveBeenCalled();
  });

  it("reconstructs the historical Beaver phase, responder, cube and availability", async () => {
    const context: CubeDecisionContext = {
      mode: "MoneyGame",
      target_score: 0,
      score: [0, 0],
      is_crawford: false,
      jacoby: false,
      beaver: true,
      cube: { value: 1, owner: null, offered_by: "White" },
    };
    const beaverOffer = makeRecord("beaver_offer", "Black", context);
    currentSnapshot = makeSnapshot({
      mode: "MoneyGame",
      beaver: true,
      turn: "Black",
      phase: "NeedRollOrDouble",
      cube: { value: 32, owner: "Black", offered_by: null },
      game_number: 2,
      turn_index: 10,
      move_history: [beaverOffer],
    });

    render(<App />);
    await screen.findByTestId("board");
    fireEvent.click(screen.getByRole("button", { name: /Beaver offered/i }));

    await waitFor(() => {
      const board = screen.getByTestId("board");
      expect(board.getAttribute("data-phase")).toBe("BeaverOffered");
      expect(board.getAttribute("data-turn")).toBe("White");
      expect(board.getAttribute("data-cube-value")).toBe("4");
      expect(board.getAttribute("data-beaver-allowed")).toBe("true");
    });
  });

  it("keeps the cube response card mounted and shows only HedgeHog Take plus responder MWC probabilities", async () => {
    window.localStorage.setItem("bg_tutor_mode", "tutor");
    window.localStorage.setItem("bg_vs_computer", "true");
    currentSnapshot = makeSnapshot({
      mode: "MatchPlay",
      target_score: 7,
      score: [2, 3],
      turn: "White",
      phase: "CubeOffered",
      cube: { value: 2, owner: null, offered_by: "Black" },
      turn_index: 0,
    });
    currentSnapshot.ogid = "11jjjjjhhhccccc:ooddddd88866666:N1O::B:D:2:3:7:0";
    mocks.shouldTake.mockResolvedValue({
      shouldTake: true,
      takePoint: 0.2564574182033539,
      winProb: 0.4988517165184021,
      equity: -0.01828974485397339,
      cubeDisabled: false,
    });

    render(<App />);
    const card = await screen.findByTestId("cube-response-advice");
    const action = await screen.findByTestId("cube-response-action");
    expect(action.textContent).toBe("Take");
    expect(action.className).toContain("cube-response-action--take");
    expect(card.textContent).toContain("Win probability:");
    expect(card.textContent).toContain("49.9% MWC");
    expect(card.textContent).toContain("Take point:");
    expect(card.textContent).toContain("25.6% MWC");
    expect(card.textContent).not.toContain("EMG");
    expect(card.textContent).not.toContain("GNUbg");
    expect(card.textContent).not.toContain("توضیح");
    expect(mocks.shouldTake).toHaveBeenCalledWith({
      ogid: "11jjjjjhhhccccc:ooddddd88866666:N1N::B:C:2:3:7:0",
      cubeValue: 2,
      cubeOwner: "center",
      matchLength: 7,
      myScore: 2,
      oppScore: 3,
      isCrawford: false,
    }, expect.any(String));
    expect(mocks.invoke).not.toHaveBeenCalledWith("get_cube_response_advice");
  });

  it("shows Tutor Take/Pass advice for an opponent cube offer in Free Play", async () => {
    window.localStorage.setItem("bg_tutor_mode", "tutor");
    window.localStorage.setItem("bg_vs_computer", "true");
    currentSnapshot = makeSnapshot({
      mode: "FreePlay",
      target_score: 0,
      score: [0, 0],
      turn: "White",
      phase: "CubeOffered",
      cube: { value: 2, owner: null, offered_by: "Black" },
      turn_index: 0,
    });
    currentSnapshot.ogid = "11jjjjjhhhccccc:ooddddd88866666:N1O::B:D:0:0:0:0";
    mocks.shouldTake.mockResolvedValue({
      shouldTake: true,
      cubeDisabled: false,
    });

    render(<App />);
    const card = await screen.findByTestId("cube-response-advice");
    expect(await screen.findByTestId("cube-response-action")).toBeTruthy();
    expect(card.textContent).toContain("Take");
    expect(card.textContent).toContain("پیشنهاد مربی: کیوب را قبول کن");
    expect(card.textContent).not.toContain("MWC");
    expect(mocks.shouldTake).toHaveBeenCalledWith({
      ogid: "11jjjjjhhhccccc:ooddddd88866666:N1N::B:C:0:0:0:0",
      cubeValue: 2,
      cubeOwner: "center",
      matchLength: 0,
      myScore: 0,
      oppScore: 0,
      isCrawford: false,
    }, expect.any(String));
  });

  it("shows Pass in red with Money Game win probability and the pre-double opponent-owned cube", async () => {
    window.localStorage.setItem("bg_tutor_mode", "tutor");
    currentSnapshot = makeSnapshot({
      mode: "MoneyGame",
      target_score: 0,
      score: [0, 0],
      turn: "White",
      phase: "CubeOffered",
      cube: { value: 1, owner: "Black", offered_by: "Black" },
      turn_index: 0,
    });
    currentSnapshot.ogid = "11jjjjjhhhccccc:ooddddd88866666:B0O::B:D:0:0:0:0";
    mocks.shouldTake.mockResolvedValue({
      shouldTake: false,
      takePoint: 0.3800729811191559,
      winProb: 0.2303546518087387,
      equity: -1.0691380500793457,
      cubeDisabled: false,
    });

    render(<App />);
    const card = await screen.findByTestId("cube-response-advice");
    const action = await screen.findByTestId("cube-response-action");
    expect(action.textContent).toBe("Pass");
    expect(action.className).toContain("cube-response-action--pass");
    expect(card.textContent).toContain("Win probability:");
    expect(card.textContent).toContain("23.0%");
    expect(card.textContent).toContain("Take point:");
    expect(card.textContent).toContain("38.0%");
    expect(card.textContent).not.toContain("MWC");
    expect(mocks.shouldTake).toHaveBeenCalledWith({
      ogid: "11jjjjjhhhccccc:ooddddd88866666:B0N::B:C:0:0:0:0",
      cubeValue: 1,
      cubeOwner: "opponent",
      matchLength: 0,
      myScore: 0,
      oppScore: 0,
      isCrawford: false,
    }, expect.any(String));
  });

  it("shows no cube card until a cube decision exists", async () => {
    window.localStorage.setItem("bg_tutor_mode", "tutor");
    render(<App />);
    await screen.findByTestId("board");
    expect(screen.queryByTestId("tutor-cube-card")).toBeNull();
    expect(screen.queryByTestId("cube-response-action")).toBeNull();
  });

  it("shows the Tutor button only above Hands-off and keeps the three coaching levels", async () => {
    window.localStorage.setItem("bg_tutor_mode", "hands_off");
    render(<App />);
    await screen.findByTestId("board");
    expect(screen.queryByTestId("tutor-toggle")).toBeNull();
    cleanup();

    window.localStorage.setItem("bg_tutor_mode", "hints");
    render(<App />);
    expect(await screen.findByTestId("tutor-toggle")).toBeTruthy();
  });

  it("starts a Match from the New Match dialog and applies the chosen coaching level", async () => {
    render(<App />);
    await screen.findByTestId("board");
    fireEvent.click(screen.getByRole("button", { name: /مسابقهٔ جدید/ }));
    expect(screen.getByTestId("new-match-points").textContent).toBe("5");
    fireEvent.click(screen.getByRole("button", { name: "بیشتر" }));
    expect(screen.getByTestId("new-match-points").textContent).toBe("7");
    fireEvent.click(screen.getByRole("button", { name: "Hints" }));
    fireEvent.click(screen.getByTestId("new-match-start"));

    await waitFor(() => expect(mocks.invoke).toHaveBeenCalledWith("new_match", { mode: "MatchPlay", targetScore: 7, jacoby: false, beaver: false }));
    await waitFor(() => expect(window.localStorage.getItem("bg_tutor_mode")).toBe("hints"));
    await waitFor(() => expect(screen.queryByTestId("new-match-modal")).toBeNull());
  });

  it("analyses the position by itself when Tutor is on, and not when it is off", async () => {
    const withDice = () => makeSnapshot({ phase: "NeedMove", dice: { d1: 6, d2: 5 } as any });

    window.localStorage.setItem("bg_tutor_mode", "hands_off");
    currentSnapshot = withDice();
    render(<App />);
    await screen.findByTestId("board");
    await act(async () => { await new Promise((resolve) => setTimeout(resolve, 50)); });
    expect(mocks.getMoves).not.toHaveBeenCalled();
    cleanup();

    window.localStorage.setItem("bg_tutor_mode", "tutor");
    currentSnapshot = withDice();
    render(<App />);
    await waitFor(() => expect(mocks.getMoves).toHaveBeenCalled());
  });

  it("evaluates the human player's Double/No Double decision in Tutor mode", async () => {
    window.localStorage.setItem("bg_tutor_mode", "tutor");
    window.localStorage.setItem("bg_vs_computer", "true");
    currentSnapshot = makeSnapshot({
      mode: "MatchPlay",
      target_score: 7,
      score: [0, 0],
      turn: "White",
      phase: "NeedRollOrDouble",
    });
    currentSnapshot.can_double = true;
    mocks.getCubeDecision.mockResolvedValueOnce({
      action: "double",
      shouldDouble: true,
      shouldTake: true,
      cubeDisabled: false,
      reason: "Double is preferred.",
      noDoubleEquity: 0.1,
      doubleTakeEquity: 0.2,
      doublePassEquity: 0.3,
      noDoubleNormEq: 0.1,
      doubleTakeNormEq: 0.2,
      doublePassNormEq: 0.3,
    });

    render(<App />);

    const advice = await screen.findByTestId("cube-offer-advice");
    expect(advice.textContent).toContain("Double");
    expect(advice.textContent).toContain("No double");
    const probs = await screen.findByTestId("cube-probs");
    expect(probs.textContent).toContain("48.4");
    expect(mocks.getCubeDecision).toHaveBeenCalled();
    expect(mocks.getCubeDecision.mock.calls[0].slice(0, 8)).toEqual([
      "OGID:test",
      1,
      "center",
      7,
      0,
      0,
      2,
      false,
    ]);
  });

  it("binds the GNUbg cube fallback to the exact HedgeHog decision position", async () => {
    window.localStorage.setItem("bg_vs_computer", "true");
    currentSnapshot = makeSnapshot({ turn: "Black", phase: "NeedRollOrDouble" });
    currentSnapshot.can_double = true;
    mocks.getCubeDecision.mockRejectedValueOnce(new Error("cube worker unavailable"));

    render(<App />);
    await waitFor(() => {
      const fallbackCall = mocks.invoke.mock.calls.find(([command]) => command === "check_ai_turn_decision");
      expect(fallbackCall).toBeDefined();
      expect(fallbackCall?.[1]?.expectedState).toEqual(currentSnapshot.state);
      expect(fallbackCall?.[1]?.expectedGeneration).toBeGreaterThan(0);
    });
  });

  it("binds direct backend AI move searches to the captured turn state", async () => {
    window.localStorage.setItem("bg_active_engine", "auto");
    window.localStorage.setItem("bg_vs_computer", "true");
    currentSnapshot = makeSnapshot({
      turn: "Black",
      phase: "NeedMove",
      dice: { d1: 1, d2: 2 },
    });
    const fallbackSteps = [{ from: 24, to: 23, hit: false }];
    const previousImplementation = mocks.invoke.getMockImplementation();
    mocks.invoke.mockImplementation(async (command: string, args?: any) => {
      if (command === "get_ai_best_move") return fallbackSteps;
      if (command === "apply_ai_move_if_unchanged") return currentSnapshot;
      return previousImplementation?.(command, args);
    });

    render(<App />);
    await waitFor(() => {
      const moveCall = mocks.invoke.mock.calls.find(([command]) => command === "get_ai_best_move");
      expect(moveCall?.[1]?.expectedState).toEqual(currentSnapshot.state);
      expect(moveCall?.[1]?.expectedGeneration).toBeGreaterThan(0);
    });
  });

  it("falls back to the backend move engine when the live HedgeHog search fails", async () => {
    window.localStorage.setItem("bg_vs_computer", "true");
    currentSnapshot = makeSnapshot({
      turn: "Black",
      phase: "NeedMove",
      dice: { d1: 1, d2: 2 },
    });
    mocks.getMoves.mockRejectedValueOnce(new Error("worker unavailable"));
    const fallbackSteps = [{ from: 24, to: 23, hit: false }];
    const previousImplementation = mocks.invoke.getMockImplementation();
    mocks.invoke.mockImplementation(async (command: string, args?: any) => {
      if (command === "get_ai_best_move") return fallbackSteps;
      if (command === "apply_ai_move_if_unchanged") return currentSnapshot;
      return previousImplementation?.(command, args);
    });

    render(<App />);
    await waitFor(() => {
      expect(mocks.invoke.mock.calls.some(([command, args]) =>
        command === "get_ai_best_move" &&
        args?.expectedState === currentSnapshot.state &&
        args?.expectedGeneration === generation
      )).toBe(true);
      expect(mocks.invoke.mock.calls.some(([command, args]) =>
        command === "set_active_engine_kind" && args?.kind === "auto"
      )).toBe(true);
      expect(mocks.invoke.mock.calls.some(([command, args]) =>
        command === "apply_ai_move_if_unchanged" &&
        JSON.stringify(args?.steps) === JSON.stringify(fallbackSteps)
      )).toBe(true);
    });
  });

  it("keeps gameplay settings in their dedicated reference-style sections", async () => {
    render(<App />);
    await screen.findByTestId("board");
    fireEvent.click(screen.getByRole("button", { name: "تنظیمات" }));

    expect(screen.getByRole("tab", { name: "Play" })).toBeTruthy();
    expect(screen.getByLabelText("سطح مربی")).toBeTruthy();
    expect(screen.getByLabelText("کمک برای")).toBeTruthy();
    expect(screen.getByLabelText("پس از پایان دست")).toBeTruthy();
    expect(screen.getByLabelText("بازبینی هر دست")).toBeTruthy();

    fireEvent.click(screen.getByRole("tab", { name: "Analysis" }));
    expect(screen.getByLabelText("دقت نمایش Equity")).toBeTruthy();
    expect(screen.getByLabelText("نمایش فهرست حرکات")).toBeTruthy();

    fireEvent.click(screen.getByRole("tab", { name: "Board" }));
    expect(screen.getByLabelText("تم تخته")).toBeTruthy();
    expect(screen.getByLabelText("Pip count")).toBeTruthy();

    fireEvent.click(screen.getByRole("tab", { name: "Engine" }));
    expect(screen.getByLabelText("موتور تحلیل")).toBeTruthy();
  });

  it("invalidates a pending HedgeHog move before switching engines", async () => {
    window.localStorage.setItem("bg_vs_computer", "true");
    currentSnapshot = makeSnapshot({
      turn: "Black",
      phase: "NeedMove",
      dice: { d1: 1, d2: 2 },
    });

    let resolveMoves!: (moves: any[]) => void;
    mocks.getMoves.mockImplementation(() => new Promise((resolve) => {
      resolveMoves = resolve;
    }));

    render(<App />);
    await waitFor(() => expect(mocks.getMoves).toHaveBeenCalled(), { timeout: 8000 });
    // Ignore any worker setup/turn-start interrupts; assert the engine switch
    // itself cancels both the single-worker analysis client and sharded AI client.
    mocks.interrupt.mockClear();
    mocks.interruptSingle.mockClear();

    fireEvent.click(screen.getByRole("button", { name: "تنظیمات" }));
    fireEvent.click(screen.getByRole("tab", { name: "Engine" }));
    fireEvent.change(screen.getByLabelText("موتور تحلیل"), { target: { value: "gnubg" } });

    await waitFor(() => {
      const calls = mocks.invoke.mock.calls.map(([command]) => command);
      const cancelIndex = calls.indexOf("cancel_ai_turn");
      const engineIndex = calls.findIndex((command, index) => index > cancelIndex && command === "set_active_engine_kind");
      expect(cancelIndex).toBeGreaterThanOrEqual(0);
      expect(engineIndex).toBeGreaterThan(cancelIndex);
      expect(mocks.invoke.mock.calls.some(([command, args]) => command === "set_active_engine_kind" && args?.kind === "gnubg")).toBe(true);
      expect(mocks.interrupt).toHaveBeenCalled();
      expect(mocks.interruptSingle).toHaveBeenCalled();
    });

    await act(async () => {
      resolveMoves([{
        move_notation: "13/10",
        resulting_ogid: "OGID:after",
        equity_nply: 0,
        cubeless_equity: 0,
        checkers_off: 0,
      }]);
      await Promise.resolve();
    });

    await new Promise((resolve) => setTimeout(resolve, 120));
    expect(mocks.invoke.mock.calls.some(([command]) => command === "apply_ai_move_if_unchanged")).toBe(false);
  });
});
