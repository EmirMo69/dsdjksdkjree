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
  equityPrecision?: 1 | 2 | 3 | 4;
  moveListDensity?: "compact" | "detailed";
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
  equityPrecision,
  moveListDensity = "detailed",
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
    <div className="panel hint-panel sidebar-card">
      <div className="hint-header">
        <h3>{uiMode === "simple" ? "راهنما و بهترین حرکت" : "راهنما و تحلیل"}</h3>
        <span className={`status-pill ${isReady ? "pill-ok" : "pill-warn"}`}>
          {isHedgeHog ? "HedgeHog Local" : isReady ? "GNUbg Connected" : "Heuristic"}
        </span>
      </div>
      <details className="hint-advanced-settings">
        <summary>موتور و مدل تحلیل</summary>
      <label className="analysis-engine-select">
        موتور تحلیل
        <select value={activeEngine} onChange={(e) => onEngineChange(e.target.value as EngineKind)} disabled={isAnalyzing || engineBusy}>
          <option value="auto">خودکار (GNUbg / ابتکاری)</option>
          <option value="gnubg">GNU Backgammon</option>
          <option value="heuristic">موتور ابتکاری داخلی</option>
          <option value="hedgehog">HedgeHog محلی (FOX / Aureus · ۲-ply)</option>
        </select>
      </label>

      {isHedgeHog && (
        <label className="analysis-engine-select">
          مدل عصبی محلی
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
              <strong>موتور:</strong>{" "}
              {isHedgeHog ? "HedgeHog WebAssembly" : engineInfo?.capabilities.display_name ?? "GNU Backgammon (External)"}
            </div>
            <div>
              <strong>نسخه:</strong>{" "}
              {isHedgeHog ? (hedgehogModel === "aureus" ? "Aureus v0.12 · ۲-ply max" : "Fox v1.0 · ۲-ply max") : engineInfo?.capabilities.version ?? "Unavailable"}
            </div>
          </div>

          {!isHedgeHog && <div className="engine-path-row">
            <input
              type="text"
              placeholder="مسیر gnubg-cli.exe (در صورت خالی‌بودن، تشخیص خودکار)"
              value={enginePathInput}
              onChange={(e) => onEnginePathInputChange(e.target.value)}
            />
            <button onClick={onSaveEnginePath}>ثبت مسیر</button>
          </div>}
        </>
      )}

      </details>

      {!isReady && (
        <p className="muted">
          GNU Backgammon شناسایی نشد؛ تحلیل حرکت و شبیه‌سازی با موتور ابتکاری داخلی انجام می‌شود. برای محاسبهٔ Equity با شبکهٔ عصبی، gnubg-cli.exe را نصب کنید.
        </p>
      )}

      {isHedgeHog && <p className="muted">HedgeHog با فایل‌های WebAssembly همراه برنامه و به‌صورت محلی اجرا می‌شود. عمق نسخهٔ عمومی حداکثر ۲-ply است.</p>}

      <div className="analyze-controls">
        {isHedgeHog ? (
          <span className="muted">عمق ثابت: HedgeHog {hedgehogModel === "aureus" ? "Aureus" : "Fox"} · ۲-ply</span>
        ) : (
          <label title="GNUbg: صفر-ply = شبکهٔ عصبی ثابت؛ ۱ و ۲-ply با نگاه به حرکت‌های بعدی همراه‌اند">
            عمق:
            <select value={lookaheadRolls} onChange={(e) => onLookaheadChange(Number(e.target.value))} disabled={isAnalyzing || engineBusy}>
              <option value={0}>۰-ply (شبکهٔ عصبی ثابت)</option>
              <option value={1}>۱-ply</option>
              <option value={2}>۲-ply</option>
              <option value={3}>۳-ply</option>
            </select>
          </label>
        )}

        {!isAnalyzing ? (
          <button
            className="btn-primary"
            disabled={!canAnalyze || engineBusy}
            onClick={onAnalyze}
          >
            تحلیل حرکت
          </button>
        ) : (
          <button className="btn-danger" onClick={onCancel}>
            لغو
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
              <strong>عمق:</strong> {hintResult.native_ply_label}
            </span>
            <span>
              <strong>زمان:</strong> {hintResult.elapsed_ms} ms
            </span>
          </div>

          {hintResult.engine_id !== "heuristic-internal" &&
            hintResult.moves[0]?.equity_kind !== "Heuristic" &&
            (() => {
              const active = hintResult.moves[selectedMoveIdx] ?? hintResult.moves[0];
              if (!active) return null;
              return (
              <div className="hh-prob-grid">
                <div><span>برد</span><strong>{(active.probabilities.p0_win * 100).toFixed(1)}%</strong></div>
                <div><span>برد گامون</span><strong>{(active.probabilities.p1_win_gammon * 100).toFixed(1)}%</strong></div>
                <div><span>برد بک‌گامون</span><strong>{(active.probabilities.p2_win_bg * 100).toFixed(1)}%</strong></div>
                <div><span>باخت گامون</span><strong>{(active.probabilities.p3_lose_gammon * 100).toFixed(1)}%</strong></div>
                <div><span>باخت بک‌گامون</span><strong>{(active.probabilities.p4_lose_bg * 100).toFixed(1)}%</strong></div>
              </div>
              );
            })()}

          <div className="hint-table-wrap">
            <table className={`hint-table hint-table-${moveListDensity}`}>
              <thead>
                <tr>
                  <th>#</th>
                  <th>حرکت</th>
                  <th>
                    {hintResult.moves[0]?.equity_kind === "Heuristic"
                      ? "رتبهٔ حرکت"
                      : hintResult.moves[0]?.equity_kind === "MWC"
                        ? "MWC / اختلاف"
                        : hintResult.moves[0]?.equity_kind === "Cubeless"
                          ? "بدون کیوب / اختلاف"
                          : "Equity / اختلاف"}
                  </th>
                </tr>
              </thead>
              <tbody>
                {hintResult.moves.map((m, idx) => (
                  <tr
                    key={m.rank}
                    className={`hint-row-click ${idx === selectedMoveIdx ? "hint-row-active" : ""}`}
                    onClick={() => onSelectMoveIdx?.(idx)}
                    onKeyDown={(event) => {
                      if (onSelectMoveIdx && (event.key === "Enter" || event.key === " ")) {
                        event.preventDefault();
                        onSelectMoveIdx(idx);
                      }
                    }}
                    tabIndex={onSelectMoveIdx ? 0 : undefined}
                    aria-label={onSelectMoveIdx ? `پیش‌نمایش حرکت ${idx + 1}` : undefined}
                    title="برای پیش‌نمایش فلش حرکت روی صفحه کلیک کنید"
                  >
                    <td>{m.rank}</td>
                    <td className="mono">{m.move_notation}</td>
                    <td className="mono">
                      {m.equity_kind === "Heuristic"
                        ? "—"
                        : m.equity_kind === "MWC"
                          ? idx === 0 || m.equity_diff == null
                            ? `${m.engine_equity.toFixed(equityPrecision ?? 2)}%`
                            : `(-${m.equity_diff.toFixed(equityPrecision ?? 2)}%)`
                          : idx === 0 || m.equity_diff == null
                            ? `${(m.engine_equity >= 0 ? "+" : "") + m.engine_equity.toFixed(equityPrecision ?? 3)}`
                            : `(-${m.equity_diff.toFixed(equityPrecision ?? 3)})`}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </div>
      )}

      {uiMode === "expert" && (
        <details className="hint-advanced-settings">
          <summary>شبیه‌سازی و تحلیل پیشرفته</summary>
          <div className="rollout-box">
          <div className="rollout-actions">
            <strong title="شبیه‌سازی مونت‌کارلو با heuristic-playout-v1 (نه شبکهٔ عصبی آموزش‌دیده)">
              شبیه‌سازی (موتور ابتکاری):
            </strong>
            {!isRollingOut ? (
              <>
                <button className="btn-small" onClick={() => onRunRollout("NativeFast")}>
                  {canResumeRollout && rolloutLastProfile === "NativeFast" ? "ادامهٔ سریع" : "سریع"} (42)
                </button>
                <button className="btn-small" onClick={() => onRunRollout("NativeStandard")}>
                  {canResumeRollout && rolloutLastProfile === "NativeStandard" ? "ادامهٔ استاندارد" : "استاندارد"} (180–360)
                </button>
                <button className="btn-small" onClick={() => onRunRollout("NativeDeep")}>
                  {canResumeRollout && rolloutLastProfile === "NativeDeep" ? "ادامهٔ عمیق" : "عمیق"} (216–576)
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
                توقف و ذخیره
              </button>
            )}
          </div>
          {rolloutResult && (
            <div className="rollout-stats muted">
              <div className="rollout-result-actions">
                <strong>{rolloutResult.stopped_reason.includes("Paused / Cancelled") ? "نقطهٔ بازیابی ذخیره شد؛ برای ادامه دوباره اجرا کنید" : "نتیجهٔ شبیه‌سازی"}</strong>
                <button type="button" className="btn-small" onClick={onResetRollout}>شروع دوباره از ابتدا</button>
              </div>
              <div>
                <strong>سیاست بازی:</strong> {rolloutResult.policy_name}
              </div>
              <div>
                <strong>ارزیابی با کیوب:</strong>{" "}
                {rolloutResult.cubeful_supported ? "پشتیبانی می‌شود" : "پشتیبانی نمی‌شود (فقط بدون کیوب)"}
              </div>
              <div>
                تعداد شبیه‌سازی: <strong>{rolloutResult.completed_trials}</strong> (ناتمام:{" "}
                {rolloutResult.unfinished_games}) | میانگین Equity:{" "}
                <strong>{rolloutResult.mean_equity.toFixed(3)}</strong>
              </div>
              <div>
                <strong>{rolloutResult.ci_status}:</strong> نیمه‌عرض{" "}
                <strong>±{rolloutResult.ci_95_half_width.toFixed(3)}</strong> | عرض کامل{" "}
                {rolloutResult.ci_95_full_width.toFixed(3)}
              </div>
              <div>
                برد: {(rolloutResult.win_rate * 100).toFixed(1)}% | G:{" "}
                {(rolloutResult.gammon_rate * 100).toFixed(1)}% | {rolloutResult.stopped_reason}
              </div>
            </div>
          )}
          </div>
        </details>
      )}
    </div>
  );
};
