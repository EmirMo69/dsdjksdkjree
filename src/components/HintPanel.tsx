import React from "react";
import { EngineInfo, HintAnalysisResult } from "../types/game";

interface HintPanelProps {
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
}

export const HintPanel: React.FC<HintPanelProps> = ({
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
}) => {
  const isReady = engineInfo?.capabilities.is_ready ?? false;

  return (
    <div className="panel hint-panel">
      <div className="hint-header">
        <h3>Hint &amp; Engine Analysis</h3>
        <span className={`status-pill ${isReady ? "pill-ok" : "pill-warn"}`}>
          {isReady ? "Connected" : "Not Installed"}
        </span>
      </div>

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

      {!isReady && (
        <p className="muted">
          GNU Backgammon was not detected. Install GNU Backgammon separately and set its CLI path above. Game play remains fully functional offline.
        </p>
      )}

      <div className="analyze-controls">
        <label>
          Lookahead:
          <select
            value={lookaheadRolls}
            onChange={(e) => onLookaheadChange(Number(e.target.value))}
            disabled={isAnalyzing}
          >
            <option value={0}>GnuBG 0-ply (0-roll / static)</option>
            <option value={1}>GnuBG 1-ply (1-roll lookahead)</option>
            <option value={2}>GnuBG 2-ply (2-roll lookahead)</option>
          </select>
        </label>

        {!isAnalyzing ? (
          <button
            className="btn-primary"
            disabled={!isReady || !canAnalyze}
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
            <strong>Best Move:</strong> {hintResult.moves[0]?.move_notation ?? "Unavailable"}
            {" | "}
            <strong>Eq:</strong>{" "}
            {hintResult.moves[0]
              ? (hintResult.moves[0].engine_equity >= 0 ? "+" : "") +
                hintResult.moves[0].engine_equity.toFixed(3)
              : "Unavailable"}
          </div>

          <div className="hint-table-wrap">
            <table className="hint-table">
              <thead>
                <tr>
                  <th>#</th>
                  <th>Move</th>
                  <th title="Cubeful/Engine Equity from Player-on-Roll perspective">Eq</th>
                  <th title="Total probability of winning the game (Normal + Gammon + Backgammon)">Win</th>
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
        </div>
      )}
    </div>
  );
};
