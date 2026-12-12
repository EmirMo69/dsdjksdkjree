import { afterEach, describe, expect, it, vi } from "vitest";
import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { HintPanel } from "../HintPanel";
import type { HintAnalysisResult, RolloutResult } from "../../types/game";

afterEach(cleanup);

function makeHintResult(): HintAnalysisResult {
  const probabilities = {
    p0_win: 0.4827,
    p1_win_gammon: 0.12,
    p2_win_bg: 0.01,
    p3_lose_gammon: 0.08,
    p4_lose_bg: 0.005,
  };
  return {
    engine_id: "hedgehog-fox",
    engine_version: "Fox v1.0",
    lookahead_rolls: 2,
    native_ply_label: "HedgeHog Fox · 2-ply",
    elapsed_ms: 125,
    raw_output: "",
    moves: Array.from({ length: 5 }, (_, idx) => ({
      rank: idx + 1,
      move_notation: idx === 0 ? "24/21 13/11" : `move-${idx + 1}`,
      steps: [],
      probabilities,
      equity_kind: "Cubeless",
      engine_equity: 0.5 - idx * 0.02,
      equity_diff: idx === 0 ? null : idx * 0.02,
      cubeless_equity: 0.5 - idx * 0.02,
      depth_label: "2-ply",
    })),
  };
}

describe("HedgeHog HintPanel", () => {

  it("disables analysis while the live engine is busy and keeps engine configuration in Settings", () => {
    render(
      <HintPanel
        activeEngine="hedgehog"
        hedgehogModel="fox"
        onHedgehogModelChange={vi.fn()}
        onEngineChange={vi.fn()}
        uiMode="simple"
        engineInfo={null}
        enginePathInput=""
        onEnginePathInputChange={vi.fn()}
        onSaveEnginePath={vi.fn()}
        hintResult={null}
        isAnalyzing={false}
        canAnalyze={true}
        engineBusy={true}
        lookaheadRolls={0}
        onLookaheadChange={vi.fn()}
        onAnalyze={vi.fn()}
        onCancel={vi.fn()}
        analysisError={null}
        rolloutResult={null}
        isRollingOut={false}
        onRunRollout={vi.fn()}
        onCancelRollout={vi.fn()}
      />
    );

    expect((screen.getByRole("button", { name: "تحلیل حرکت" }) as HTMLButtonElement).disabled).toBe(true);
    expect(screen.queryByLabelText("موتور تحلیل")).toBeNull();
    expect(screen.queryByLabelText("مدل عصبی محلی")).toBeNull();
    expect(screen.getByText(/عمق: ۲-ply ثابت/)).toBeTruthy();
  });

  it("renders percentage chances and negative relative values for ranked moves", () => {
    render(
      <HintPanel
        activeEngine="hedgehog"
        hedgehogModel="fox"
        onHedgehogModelChange={vi.fn()}
        onEngineChange={vi.fn()}
        uiMode="simple"
        engineInfo={null}
        enginePathInput=""
        onEnginePathInputChange={vi.fn()}
        onSaveEnginePath={vi.fn()}
        hintResult={makeHintResult()}
        selectedMoveIdx={0}
        onSelectMoveIdx={vi.fn()}
        isAnalyzing={false}
        canAnalyze={true}
        lookaheadRolls={0}
        onLookaheadChange={vi.fn()}
        onAnalyze={vi.fn()}
        onCancel={vi.fn()}
        analysisError={null}
        rolloutResult={null}
        isRollingOut={false}
        onRunRollout={vi.fn()}
        onCancelRollout={vi.fn()}
      />
    );

    expect(screen.getByText("Win")).toBeTruthy();
    expect(screen.getByText("W g")).toBeTruthy();
    expect(screen.getByText("W bg")).toBeTruthy();
    expect(screen.getByText("L g")).toBeTruthy();
    expect(screen.getByText("L bg")).toBeTruthy();
    expect(screen.queryByText("برد گامون")).toBeNull();
    expect(screen.getByText("48.3%")).toBeTruthy();
    expect(screen.getByText("12.0%")).toBeTruthy();
    expect(screen.getByText("+0.500")).toBeTruthy();
    expect(screen.getByText("−0.020")).toBeTruthy();
    expect(screen.getByText("بدون کیوب / اختلاف")).toBeTruthy();
    expect(screen.getAllByRole("row")).toHaveLength(6);
  });

  it("hides stale move probabilities when live cube-position probabilities are authoritative", () => {
    render(
      <HintPanel
        activeEngine="hedgehog"
        hedgehogModel="fox"
        onHedgehogModelChange={vi.fn()}
        onEngineChange={vi.fn()}
        uiMode="simple"
        engineInfo={null}
        enginePathInput=""
        onEnginePathInputChange={vi.fn()}
        onSaveEnginePath={vi.fn()}
        hintResult={makeHintResult()}
        hideProbabilities={true}
        selectedMoveIdx={0}
        isAnalyzing={false}
        canAnalyze={false}
        lookaheadRolls={0}
        onLookaheadChange={vi.fn()}
        onAnalyze={vi.fn()}
        onCancel={vi.fn()}
        analysisError={null}
        rolloutResult={null}
        isRollingOut={false}
        onRunRollout={vi.fn()}
        onCancelRollout={vi.fn()}
      />
    );

    expect(screen.queryByText("48.3%")).toBeNull();
    expect(screen.queryByText("12.0%")).toBeNull();
    expect(screen.getAllByRole("row")).toHaveLength(6);
  });

  it("selects a ranked row so the board can preview that move", () => {
    const onSelectMoveIdx = vi.fn();
    render(
      <HintPanel
        activeEngine="hedgehog"
        hedgehogModel="fox"
        onHedgehogModelChange={vi.fn()}
        onEngineChange={vi.fn()}
        uiMode="simple"
        engineInfo={null}
        enginePathInput=""
        onEnginePathInputChange={vi.fn()}
        onSaveEnginePath={vi.fn()}
        hintResult={makeHintResult()}
        selectedMoveIdx={0}
        onSelectMoveIdx={onSelectMoveIdx}
        isAnalyzing={false}
        canAnalyze={true}
        lookaheadRolls={0}
        onLookaheadChange={vi.fn()}
        onAnalyze={vi.fn()}
        onCancel={vi.fn()}
        analysisError={null}
        rolloutResult={null}
        isRollingOut={false}
        onRunRollout={vi.fn()}
        onCancelRollout={vi.fn()}
      />
    );

    fireEvent.click(screen.getByText("move-2"));
    expect(onSelectMoveIdx).toHaveBeenCalledWith(1);
  });

  it("renders direct match-winning chances as percentages, not money equity", () => {
    const hintResult = makeHintResult();
    hintResult.moves[0].equity_kind = "MWC";
    hintResult.moves[0].engine_equity = 48.27;
    hintResult.moves[1].equity_kind = "MWC";
    hintResult.moves[1].engine_equity = 48.09;
    hintResult.moves[1].equity_diff = 0.18;

    render(
      <HintPanel
        activeEngine="hedgehog"
        hedgehogModel="fox"
        onHedgehogModelChange={vi.fn()}
        onEngineChange={vi.fn()}
        uiMode="simple"
        engineInfo={null}
        enginePathInput=""
        onEnginePathInputChange={vi.fn()}
        onSaveEnginePath={vi.fn()}
        hintResult={hintResult}
        selectedMoveIdx={0}
        onSelectMoveIdx={vi.fn()}
        isAnalyzing={false}
        canAnalyze={true}
        lookaheadRolls={0}
        onLookaheadChange={vi.fn()}
        onAnalyze={vi.fn()}
        onCancel={vi.fn()}
        analysisError={null}
        rolloutResult={null}
        isRollingOut={false}
        onRunRollout={vi.fn()}
        onCancelRollout={vi.fn()}
      />
    );

    expect(screen.getByText("MWC / اختلاف")).toBeTruthy();
    expect(screen.getByText("48.27%")).toBeTruthy();
    expect(screen.getByText("−0.18%")).toBeTruthy();
  });
  it("exposes deep and custom rollout controls and lets a paused run resume or reset", () => {
    const onRunRollout = vi.fn();
    const onRolloutTrialsChange = vi.fn();
    const onResetRollout = vi.fn();
    const pausedResult: RolloutResult = {
      policy_name: "Heuristic Playout Policy (No NN, Cubeless Only)",
      cubeful_supported: false,
      completed_trials: 120,
      unfinished_games: 0,
      mean_equity: 0.1,
      std_dev: 0.9,
      ci_95_half_width: 0.16,
      ci_95_full_width: 0.32,
      ci_status: "Approximate 95% CI",
      win_rate: 0.55,
      gammon_rate: 0.12,
      backgammon_rate: 0.02,
      variance_reduction_applied: false,
      stratified_sampling_applied: true,
      stopped_reason: "Paused / Cancelled (checkpoint saved)",
    };
    render(
      <HintPanel
        activeEngine="auto"
        hedgehogModel="fox"
        onHedgehogModelChange={vi.fn()}
        onEngineChange={vi.fn()}
        uiMode="expert"
        engineInfo={null}
        enginePathInput=""
        onEnginePathInputChange={vi.fn()}
        onSaveEnginePath={vi.fn()}
        hintResult={null}
        isAnalyzing={false}
        canAnalyze={false}
        lookaheadRolls={1}
        onLookaheadChange={vi.fn()}
        onAnalyze={vi.fn()}
        onCancel={vi.fn()}
        analysisError={null}
        rolloutResult={pausedResult}
        isRollingOut={false}
        onRunRollout={onRunRollout}
        onCancelRollout={vi.fn()}
        rolloutTrials={2000}
        onRolloutTrialsChange={onRolloutTrialsChange}
        onResetRollout={onResetRollout}
        rolloutLastProfile="NativeFast"
      />
    );

    expect(screen.getByText("ادامهٔ سریع (42)")).toBeTruthy();
    expect(screen.getByText("عمیق (216–576)")).toBeTruthy();
    fireEvent.change(screen.getByLabelText("تعداد شبیه‌سازی سفارشی"), { target: { value: "2500" } });
    expect(onRolloutTrialsChange).toHaveBeenCalledWith(2500);
    fireEvent.click(screen.getByText("اجرا"));
    expect(onRunRollout).toHaveBeenCalledWith("Custom");
    fireEvent.click(screen.getByText("شروع دوباره از ابتدا"));
    expect(onResetRollout).toHaveBeenCalledOnce();
  });


  it("supports keyboard selection without replacing semantic table row roles", () => {
    const onSelectMoveIdx = vi.fn();
    render(
      <HintPanel
        activeEngine="hedgehog"
        hedgehogModel="fox"
        onHedgehogModelChange={vi.fn()}
        onEngineChange={vi.fn()}
        uiMode="simple"
        engineInfo={null}
        enginePathInput=""
        onEnginePathInputChange={vi.fn()}
        onSaveEnginePath={vi.fn()}
        hintResult={makeHintResult()}
        selectedMoveIdx={0}
        onSelectMoveIdx={onSelectMoveIdx}
        isAnalyzing={false}
        canAnalyze={true}
        lookaheadRolls={0}
        onLookaheadChange={vi.fn()}
        onAnalyze={vi.fn()}
        onCancel={vi.fn()}
        analysisError={null}
        rolloutResult={null}
        isRollingOut={false}
        onRunRollout={vi.fn()}
        onCancelRollout={vi.fn()}
      />
    );

    const row = screen.getByRole("row", { name: /پیش‌نمایش حرکت 2/ });
    expect(row.getAttribute("tabindex")).toBe("0");
    fireEvent.keyDown(row, { key: "Enter" });
    fireEvent.keyDown(row, { key: " " });
    expect(onSelectMoveIdx).toHaveBeenNthCalledWith(1, 1);
    expect(onSelectMoveIdx).toHaveBeenNthCalledWith(2, 1);
    expect(screen.getAllByRole("row")).toHaveLength(6);
  });

});
