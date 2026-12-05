import React from "react";
import { EngineInfo, EngineKind, HintAnalysisResult, RolloutProfile, RolloutResult } from "../types/game";
import type { HedgeHogModelId } from "../engine/hedgehog";

interface HintPanelProps {
  activeEngine: EngineKind;
  hedgehogModel: HedgeHogModelId;
  onHedgehogModelChange: (model: HedgeHogModelId) => void;
  onEngineChange: (engine: EngineKind) => void;
  uiMode: "simple" | "expert";
  engineInfo: EngineInfo | null;
  enginePathInput: string;
  onEnginePathInputChange: (val: string) => void;
  onSaveEnginePath: () => void;
  hintResult: HintAnalysisResult | null;
  selectedMoveIdx?: number;
  onSelectMoveIdx?: (idx: number) => void;
  isAnalyzing: boolean;
  canAnalyze: boolean;
  engineBusy?: boolean;
  lookaheadRolls: number;
  onLookaheadChange: (val: number) => void;
  onAnalyze: () => void;
  onCancel: () => void;
  analysisError: string | null;
  rolloutResult: RolloutResult | null;
  isRollingOut: boolean;
  onRunRollout: (profile: RolloutProfile) => void;
  rolloutTrials?: number;
  onRolloutTrialsChange?: (trials: number) => void;
  onResetRollout?: () => void;
  rolloutLastProfile?: RolloutProfile | null;
  onCancelRollout: () => void;
}

export const HintPanel: React.FC<HintPanelProps> = ({
  activeEngine,
  hedgehogModel,
  onHedgehogModelChange,
  onEngineChange,
  uiMode,
  engineInfo,
  enginePathInput,
  onEnginePathInputChange,
  onSaveEnginePath,
  hintResult,
  selectedMoveIdx = 0,
  onSelectMoveIdx,
  isAnalyzing,
  canAnalyze,
  engineBusy = false,
  lookaheadRolls,
  onLookaheadChange,
  onAnalyze,
  onCancel,
  analysisError,
  rolloutResult,
  isRollingOut,
  onRunRollout,
  onCancelRollout,
  rolloutTrials = 1000,
  onRolloutTrialsChange = () => {},
  onResetRollout = () => {},
  rolloutLastProfile = null,
}) => {
  const isHedgeHog = activeEngine === "hedgehog";
  const isReady = isHedgeHog || (engineInfo?.capabilities.is_ready ?? false);
  const canResumeRollout = Boolean(rolloutResult?.stopped_reason.includes("Paused / Cancelled"));

  return (
    <div className="panel hint-panel">
      <div className="hint-header">
        <h3>{uiMode === "simple" ? "راهنما و بهترین حرکت" : "Hint & Analysis"}</h3>
        <span className={`status-pill ${isReady ? "pill-ok" : "pill-warn"}`}>
          {isHedgeHog ? "HedgeHog Local" : isReady ? "GNUbg Connected" : "Heuristic"}
        </span>
      </div>
      <label className="analysis-engine-select">
        Analysis engine
        <select value={activeEngine} onChange={(e) => onEngineChange(e.target.value as EngineKind)} disabled={isAnalyzing || engineBusy}>
          <option value="auto">Auto (GNUbg / Heuristic)</option>
          <option value="gnubg">GNU Backgammon</option>
          <option value="heuristic">Built-in Heuristic</option>
          <option value="hedgehog">HedgeHog Local (FOX / Aureus · 2-ply)</option>
        </select>
      </label>

      {isHedgeHog && (
        <label className="analysis-engine-select">
          Local neural model
          <select value={hedgehogModel} onChange={(e) => onHedgehogModelChange(e.target.value as HedgeHogModelId)} disabled={isAnalyzing || engineBusy}>
            <option value="fox">FOX v1.0 — سریع و قدرتمند</option>
            <option value="aureus">Aureus v0.12 — قوی‌تر، اما کندتر</option>
          </select>
        </label>
      )}

      {uiMode === "expert" && (
        <>
          <div className="engine-meta">
            <div>
              <strong>Engine:</strong>{" "}
              {isHedgeHog ? "HedgeHog WebAssembly" : engineInfo?.capabilities.display_name ?? "GNU Backgammon (External)"}
            </div>
            <div>
              <strong>Version:</strong>{" "}
              {isHedgeHog ? (hedgehogModel === "aureus" ? "Aureus v0.12 · 2-ply max" : "Fox v1.0 · 2-ply max") : engineInfo?.capabilities.version ?? "Unavailable"}
            </div>
          </div>

          {!isHedgeHog && <div className="engine-path-row">
            <input
              type="text"
              placeholder="Path to gnubg-cli.exe (auto-detect if blank)"
              value={enginePathInput}
              onChange={(e) => onEnginePathInputChange(e.target.value)}
            />
            <button onClick={onSaveEnginePath}>Set Path</button>
          </div>}
        </>
      )}

      {!isReady && (
        <p className="muted">
          GNU Backgammon was not detected — Analyze Move &amp; Rollout run using the built-in Heuristic engine. Install gnubg-cli.exe for neural-network equity.
        </p>
      )}

      {isHedgeHog && <p className="muted">HedgeHog runs locally from the bundled WebAssembly files. Public build depth is limited to 2-ply.</p>}

      <div className="analyze-controls">
        {isHedgeHog ? (
          <span className="muted">Depth ثابت: HedgeHog {hedgehogModel === "aureus" ? "Aureus" : "Fox"} · 2-ply</span>
        ) : (
          <label title="GNUbg: 0-ply = static NN; 1-ply and 2-ply add lookahead">
            Depth:
            <select value={lookaheadRolls} onChange={(e) => onLookaheadChange(Number(e.target.value))} disabled={isAnalyzing || engineBusy}>
              <option value={0}>0-ply (Static NN)</option>
              <option value={1}>1-ply</option>
              <option value={2}>2-ply</option>
            </select>
          </label>
        )}

        {!isAnalyzing ? (
          <button
            className="btn-primary"
            disabled={!canAnalyze || engineBusy}
            onClick={onAnalyze}
          >
            Analyze Move
          </button>
        ) : (
          <button className="btn-danger" onClick={onCancel}>
            Cancel
          </button>
        )}
      </div>

      {analysisError && <div className="alert alert-error">{analysisError}</div>}

      {hintResult && (
        <div className="hint-results">
          {(hintResult.engine_id === "heuristic-internal" ||
            hintResult.moves[0]?.equity_kind === "Heuristic") && (
            <p className="muted" role="status">
              Heuristic fallback: move ordering only. Win probabilities and equity are unavailable
              without a neural-network engine, so no numerical equity is displayed.
            </p>
          )}
          <div className="hint-stats-bar">
            <span>
              <strong>Depth:</strong> {hintResult.native_ply_label}
            </span>
            <span>
              <strong>Time:</strong> {hintResult.elapsed_ms} ms
            </span>
          </div>

          {hintResult.engine_id !== "heuristic-internal" &&
            hintResult.moves[0]?.equity_kind !== "Heuristic" &&
            (() => {
              const active = hintResult.moves[selectedMoveIdx] ?? hintResult.moves[0];
              if (!active) return null;
              return (
              <div className="hh-prob-grid">
                <div><span>Win</span><strong>{(active.probabilities.p0_win * 100).toFixed(1)}%</strong></div>
                <div><span>W g</span><strong>{(active.probabilities.p1_win_gammon * 100).toFixed(1)}%</strong></div>
                <div><span>W bg</span><strong>{(active.probabilities.p2_win_bg * 100).toFixed(1)}%</strong></div>
                <div><span>L g</span><strong>{(active.probabilities.p3_lose_gammon * 100).toFixed(1)}%</strong></div>
                <div><span>L bg</span><strong>{(active.probabilities.p4_lose_bg * 100).toFixed(1)}%</strong></div>
              </div>
              );
            })()}

          <div className="hint-table-wrap">
            <table className="hint-table">
              <thead>
                <tr>
                  <th>#</th>
                  <th>Move</th>
                  <th>
                    {hintResult.moves[0]?.equity_kind === "Heuristic"
                      ? "Move Rank"
                      : hintResult.moves[0]?.equity_kind === "MWC"
                        ? "MWC / Diff"
                        : `${hintResult.moves[0]?.equity_kind ?? "Equity"} / Diff`}
                  </th>
                </tr>
              </thead>
              <tbody>
                {hintResult.moves.map((m, idx) => (
                  <tr
                    key={m.rank}
                    className={`hint-row-click ${idx === selectedMoveIdx ? "hint-row-active" : ""}`}
                    onClick={() => onSelectMoveIdx?.(idx)}
                    title="Click to preview move arrows on board"
                  >
                    <td>{m.rank}</td>
                    <td className="mono">{m.move_notation}</td>
                    <td className="mono">
                      {m.equity_kind === "Heuristic"
                        ? "—"
                        : m.equity_kind === "MWC"
                          ? idx === 0 || m.equity_diff == null
                            ? `${m.engine_equity.toFixed(2)}%`
                            : `(-${m.equity_diff.toFixed(2)}%)`
                          : idx === 0 || m.equity_diff == null
                            ? `${(m.engine_equity >= 0 ? "+" : "") + m.engine_equity.toFixed(3)}`
                            : `(-${m.equity_diff.toFixed(3)})`}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </div>
      )}

      {uiMode === "expert" && (
        <div className="rollout-box">
          <div className="rollout-actions">
            <strong title="Monte Carlo simulation using heuristic-playout-v1 (not a trained neural network)">
              Rollout (Heuristic Sim):
            </strong>
            {!isRollingOut ? (
              <>
                <button className="btn-small" onClick={() => onRunRollout("NativeFast")}>
                  {canResumeRollout && rolloutLastProfile === "NativeFast" ? "Resume Fast" : "Fast"} (42)
                </button>
                <button className="btn-small" onClick={() => onRunRollout("NativeStandard")}>
                  {canResumeRollout && rolloutLastProfile === "NativeStandard" ? "Resume Standard" : "Standard"} (180–360)
                </button>
                <button className="btn-small" onClick={() => onRunRollout("NativeDeep")}>
                  {canResumeRollout && rolloutLastProfile === "NativeDeep" ? "Resume Deep" : "Deep"} (216–576)
                </button>
                <label className="rollout-custom-control">
                  <span>{canResumeRollout && rolloutLastProfile === "Custom" ? "ادامهٔ سفارشی" : "سفارشی"}</span>
                  <input
                    type="number"
                    min={100}
                    max={10000}
                    step={100}
                    value={rolloutTrials}
                    onChange={(e) => onRolloutTrialsChange(Math.max(100, Math.min(10000, Number(e.target.value) || 100)))}
                    aria-label="تعداد شبیه‌سازی سفارشی"
                  />
                  <button className="btn-small" onClick={() => onRunRollout("Custom")}>اجرا</button>
                </label>
              </>
            ) : (
              <button className="btn-small btn-danger" onClick={onCancelRollout}>
                Pause / Save
              </button>
            )}
          </div>
          {rolloutResult && (
            <div className="rollout-stats muted">
              <div className="rollout-result-actions">
                <strong>{rolloutResult.stopped_reason.includes("Paused / Cancelled") ? "Checkpoint saved · run again to resume" : "Rollout result"}</strong>
                <button type="button" className="btn-small" onClick={onResetRollout}>شروع دوباره از صفر</button>
              </div>
              <div>
                <strong>Policy:</strong> {rolloutResult.policy_name}
              </div>
              <div>
                <strong>Cubeful / Doubling Cube:</strong>{" "}
                {rolloutResult.cubeful_supported ? "Supported" : "Not Supported (Cubeless Only)"}
              </div>
              <div>
                Trials: <strong>{rolloutResult.completed_trials}</strong> (Unfinished:{" "}
                {rolloutResult.unfinished_games}) | Mean Eq:{" "}
                <strong>{rolloutResult.mean_equity.toFixed(3)}</strong>
              </div>
              <div>
                <strong>{rolloutResult.ci_status}:</strong> Half{" "}
                <strong>±{rolloutResult.ci_95_half_width.toFixed(3)}</strong> | Full{" "}
                {rolloutResult.ci_95_full_width.toFixed(3)}
              </div>
              <div>
                Win: {(rolloutResult.win_rate * 100).toFixed(1)}% | G:{" "}
                {(rolloutResult.gammon_rate * 100).toFixed(1)}% | {rolloutResult.stopped_reason}
              </div>
            </div>
          )}
        </div>
      )}
    </div>
  );
};
