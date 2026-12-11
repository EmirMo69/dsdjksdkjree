import type { GameSummary } from "../types/game";
import { formatTutorErrorClass } from "../engine/tutorMoves";

type GameSummaryDecision = GameSummary["decisions"][number];

interface GameSummaryDecisionListProps {
  decisions: GameSummaryDecision[];
  onReviewDecision: (decision: GameSummaryDecision) => void;
}

export function GameSummaryDecisionList({
  decisions,
  onReviewDecision,
}: GameSummaryDecisionListProps) {
  return (
    <div className="scroll-list" style={{ maxHeight: 240, marginTop: 8 }}>
      {decisions.map((decision) => (
        <button
          type="button"
          key={`${decision.turn_index}-${decision.player}-${decision.is_cube_decision ? "cube" : "checker"}`}
          className="move-option game-summary-decision"
          aria-label={`نمایش موقعیت نوبت ${decision.turn_index}`}
          onClick={() => onReviewDecision(decision)}
        >
          <span style={{ display: "flex", justifyContent: "space-between", gap: 8 }}>
            <strong>نوبت {decision.turn_index} · {decision.player === "White" ? "سفید" : "سیاه"}</strong>
            <span className="muted-inline">{formatTutorErrorClass(decision.error_class)}</span>
          </span>
          <span className="mono">شما: {decision.played_move} · برتر: {decision.best_move}</span>
          <span className="muted-inline">
            افت Equity: {Number.isFinite(decision.equity_loss_emg) ? decision.equity_loss_emg.toFixed(3) : "—"}
          </span>
          <span className="game-summary-review-action">
            {decision.best_steps?.length ? "نمایش موقعیت و حرکت پیشنهادی" : decision.is_cube_decision ? "نمایش موقعیت تصمیم مکعب" : "نمایش موقعیت تصمیم"}
          </span>
        </button>
      ))}
    </div>
  );
}
