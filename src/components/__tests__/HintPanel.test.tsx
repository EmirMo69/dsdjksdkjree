import { afterEach, describe, expect, it, vi } from "vitest";
import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { HintPanel } from "../HintPanel";
import type { HintAnalysisResult } from "../../types/game";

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
  it("hides raw probabilities and equity in simple coaching mode while keeping move choices", () => {
    render(
      <HintPanel
        activeEngine="hedgehog"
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

    expect(screen.queryByText("48.3%")).toBeNull();
    expect(screen.queryByText("12.0%")).toBeNull();
    expect(screen.queryByText("+0.500")).toBeNull();
    expect(screen.queryByText("Cubeless / Diff")).toBeNull();
    expect(screen.getByText("راهنما")).toBeTruthy();
    expect(screen.getByText("بهترین حرکت")).toBeTruthy();
    expect(screen.getByText("گزینه جایگزین")).toBeTruthy();
    expect(screen.getAllByRole("row")).toHaveLength(6);
  });

  it("selects a ranked row so the board can preview that move", () => {
    const onSelectMoveIdx = vi.fn();
    render(
      <HintPanel
        activeEngine="hedgehog"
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
        onEngineChange={vi.fn()}
        uiMode="expert"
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

    expect(screen.getByText("MWC / Diff")).toBeTruthy();
    expect(screen.getByText("48.27%")).toBeTruthy();
    expect(screen.getByText("(-0.18%)")).toBeTruthy();
  });
});
