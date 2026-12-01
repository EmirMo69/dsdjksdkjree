import React from "react";
import { EngineInfo, HintAnalysisResult, RolloutProfile, RolloutResult } from "../types/game";

interface HintPanelProps {
  uiMode: "simple" | "expert";
  engineInfo: EngineInfo | null;
  enginePathInput: string;
  onEnginePathInputChange: (val: string) => void;
  onSaveEnginePath: () => void;
  hintResult: HintAnalysisResult | null;
  isAnalyzing: boolean;
  canAnalyze: boolean;
  lookaheadRolls: number;
  onLookaheadChange: (val: number) => void;
  onAnalyze: () => void;
  onCancel: () => void;
  analysisError: string | null;
  rolloutResult: RolloutResult | null;
  isRollingOut: boolean;
  onRunRollout: (profile: RolloutProfile) => void;
  onCancelRollout: () => void;
}

export const HintPanel: React.FC<HintPanelProps> = ({
  uiMode,
  engineInfo,
  enginePathInput,
  onEnginePathInputChange,
  onSaveEnginePath,
  hintResult,
  isAnalyzing,
  canAnalyze,
  lookaheadRolls,
  onLookaheadChange,
  onAnalyze,
  onCancel,
  analysisError,
  rolloutResult,
  isRollingOut,
  onRunRollout,
  onCancelRollout,
}) => {
  const isReady = engineInfo?.capabilities.is_ready ?? false;

  return (
    <div className="panel hint-panel">
      <div className="hint-header">
        <h3>{uiMode === "simple" ? "راهنما و بهترین حرکت" : "Hint, Equity & Rollout"}</h3>
        <span className={`status-pill ${isReady ? "pill-ok" : "pill-warn"}`}>
          {isReady ? "GNUbg Connected" : "Heuristic (Offline)"}
        </span>
      </div>

      {uiMode === "expert" && (
        <>
          <div className="engine-meta">
            <div>
              <strong>Engine:</strong>{" "}
              {engineInfo?.capabilities.display_name ?? "GNU Backgammon (External)"}
            </div>
            <div>
              <strong>Version:</strong>{" "}
              {engineInfo?.capabilities.version ?? "Unavailable"}
            </div>
          </div>

          <div className="engine-path-row">
            <input
              type="text"
              placeholder="Path to gnubg-cli.exe (auto-detect if blank)"
              value={enginePathInput}
              onChange={(e) => onEnginePathInputChange(e.target.value)}
            />
            <button onClick={onSaveEnginePath}>Set Path</button>
          </div>
        </>
      )}

      {!isReady && (
        <p className="muted">
          GNU Backgammon was not detected — Analyze Move &amp; Rollout run using the built-in Heuristic engine. Install gnubg-cli.exe for neural-network equity.
        </p>
      )}

      <div className="analyze-controls">
        <label title="GNUbg counts plies from 0 (0-ply = static NN eval; 1-ply = 1-roll lookahead; 2-ply = 2-roll lookahead)">
          Depth:
          <select
            value={lookaheadRolls}
            onChange={(e) => onLookaheadChange(Number(e.target.value))}
            disabled={isAnalyzing}
          >
            <option value={0}>GNUbg 0-ply (Static NN)</option>
            <option value={1}>GNUbg 1-ply (1-roll lookahead)</option>
            <option value={2}>GNUbg 2-ply (2-roll lookahead)</option>
          </select>
        </label>

        {!isAnalyzing ? (
          <button
            className="btn-primary"
            disabled={!canAnalyze}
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
          <div className="hint-stats-bar">
            <span>
              <strong>Depth:</strong> {hintResult.native_ply_label}
            </span>
            <span>
              <strong>Time:</strong> {hintResult.elapsed_ms} ms
            </span>
          </div>

          <div className="best-move-box">
            <strong>Best:</strong> {hintResult.moves[0]?.move_notation ?? "Unavailable"}
            {" | "}
            <strong>Win:</strong>{" "}
            {hintResult.moves[0]
              ? `${(hintResult.moves[0].probabilities.p0_win * 100).toFixed(1)}%`
              : "Unavailable"}
            {uiMode === "expert" && hintResult.moves[0] && (
              <>
                {" | "}
                <strong>{hintResult.moves[0].equity_kind} Eq:</strong>{" "}
                {(hintResult.moves[0].engine_equity >= 0 ? "+" : "") +
                  hintResult.moves[0].engine_equity.toFixed(3)}
              </>
            )}
          </div>

          {uiMode === "expert" && (
            <div className="hint-table-wrap">
              <table className="hint-table">
                <thead>
                  <tr>
                    <th>#</th>
                    <th>Move</th>
                    <th title="Engine-reported Cubeful/Cubeless Equity (not substituted by Cubeless formula)">
                      {hintResult.moves[0]?.equity_kind ?? "Engine"} Eq
                    </th>
                    <th title="Cubeless Money Equity calculated from 5-element ProbabilityVector: (2p0-1)+(p1-p3)+(p2-p4)">
                      Cubeless
                    </th>
                    <th title="Total probability of winning (Normal + Gammon + Backgammon)">Win</th>
                    <th title="Probability of winning a Gammon or Backgammon">W(g)</th>
                    <th title="Probability of winning a Backgammon">W(bg)</th>
                    <th title="Probability of losing a Gammon or Backgammon">L(g)</th>
                    <th title="Probability of losing a Backgammon">L(bg)</th>
                  </tr>
                </thead>
                <tbody>
                  {hintResult.moves.map((m) => (
                    <tr key={m.rank}>
                      <td>{m.rank}</td>
                      <td className="mono">{m.move_notation}</td>
                      <td className="mono">
                        {m.engine_equity >= 0 ? "+" : ""}
                        {m.engine_equity.toFixed(3)}
                      </td>
                      <td className="mono">
                        {m.cubeless_equity >= 0 ? "+" : ""}
                        {m.cubeless_equity.toFixed(3)}
                      </td>
                      <td className="mono">{(m.probabilities.p0_win * 100).toFixed(1)}%</td>
                      <td className="mono">{(m.probabilities.p1_win_gammon * 100).toFixed(1)}%</td>
                      <td className="mono">{(m.probabilities.p2_win_bg * 100).toFixed(1)}%</td>
                      <td className="mono">{(m.probabilities.p3_lose_gammon * 100).toFixed(1)}%</td>
                      <td className="mono">{(m.probabilities.p4_lose_bg * 100).toFixed(1)}%</td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          )}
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
                  Fast (42)
                </button>
                <button className="btn-small" onClick={() => onRunRollout("NativeStandard")}>
                  Standard (360)
                </button>
              </>
            ) : (
              <button className="btn-small btn-danger" onClick={onCancelRollout}>
                Pause / Save
              </button>
            )}
          </div>
          {rolloutResult && (
            <div className="rollout-stats muted">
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
