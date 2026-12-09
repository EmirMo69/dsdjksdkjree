import type { MoveDecisionEvaluation } from "../types/game";

interface TutorFeedbackDetailsProps {
  feedback: MoveDecisionEvaluation;
  uiMode: "simple" | "expert";
}

function formatEquity(value: number, unit: string): string {
  return Number.isFinite(value) ? `${value.toFixed(3)} ${unit}` : "—";
}

function FeedbackMetrics({ feedback }: { feedback: MoveDecisionEvaluation }) {
  const unit = feedback.score_label.toLowerCase().includes("mwc") ? "MWC" : "EMG";
  return (
    <>
      <dl className="tutor-feedback-metrics">
        <div className="tutor-feedback-metric">
          <dt>ارزش حرکت ثبت‌شده</dt>
          <dd className="mono">{formatEquity(feedback.played_equity, unit)}</dd>
        </div>
        <div className="tutor-feedback-metric">
          <dt>ارزش بهترین حرکت</dt>
          <dd className="mono">{formatEquity(feedback.best_equity, unit)}</dd>
        </div>
        <div className="tutor-feedback-metric">
          <dt>میزان افت ارزش</dt>
          <dd className="mono">{formatEquity(feedback.equity_loss, unit)}</dd>
        </div>
        {unit === "MWC" && Number.isFinite(feedback.error_loss_emg) && (
          <div className="tutor-feedback-metric">
            <dt>خطای نرمال‌شده برای درجه‌بندی</dt>
            <dd className="mono">{formatEquity(feedback.error_loss_emg as number, "EMG")}</dd>
          </div>
        )}
        <div className="tutor-feedback-metric">
          <dt>موتور ارزیابی</dt>
          <dd>{feedback.engine_id}</dd>
        </div>
        <div className="tutor-feedback-metric">
          <dt>عمق تحلیل</dt>
          <dd>{feedback.depth_label}</dd>
        </div>
        <div className="tutor-feedback-metric">
          <dt>شمارهٔ بازی / نوبت</dt>
          <dd className="mono">{feedback.game_number} / {feedback.turn_index}</dd>
        </div>
      </dl>
      <p className="tutor-feedback-explanation">{feedback.explanation_fa}</p>
    </>
  );
}

export function TutorFeedbackDetails({ feedback, uiMode }: TutorFeedbackDetailsProps) {
  if (uiMode === "expert") {
    return (
      <section className="tutor-feedback-detail-content" aria-label="جزئیات ارزیابی حرکت">
        <h4>جزئیات ارزیابی</h4>
        <FeedbackMetrics feedback={feedback} />
      </section>
    );
  }

  return (
    <details className="tutor-feedback-details">
      <summary>جزئیات ارزش و توضیح آموزشی</summary>
      <div className="tutor-feedback-detail-content">
        <FeedbackMetrics feedback={feedback} />
      </div>
    </details>
  );
}
