import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it } from "vitest";
import type { MoveDecisionEvaluation } from "../../types/game";
import { TutorFeedbackDetails } from "../TutorFeedbackDetails";

const feedback: MoveDecisionEvaluation = {
  match_id: "match-1",
  game_number: 2,
  turn_index: 17,
  player: "White",
  engine_id: "HedgeHog Fox v1.0",
  depth_label: "2-ply",
  played_move: "13/8",
  best_move: "13/10 8/5",
  played_equity: -0.125,
  best_equity: 0.045,
  equity_loss: 0.17,
  score_label: "افت Equity",
  error_class: "Blunder",
  explanation_fa: "حرکت بهتر مهره‌ها را در موقعیت امن‌تری قرار می‌دهد.",
};

describe("TutorFeedbackDetails", () => {
  it("keeps simple mode compact and reveals full values on demand", () => {
    render(<TutorFeedbackDetails feedback={feedback} uiMode="simple" />);
    const details = screen.getByText("جزئیات ارزش و توضیح آموزشی").closest("details");
    expect(details).not.toBeNull();
    expect((details as HTMLDetailsElement).open).toBe(false);

    fireEvent.click(screen.getByText("جزئیات ارزش و توضیح آموزشی"));
    expect((details as HTMLDetailsElement).open).toBe(true);
    expect(screen.getByText("ارزش حرکت ثبت‌شده")).toBeTruthy();
    expect(screen.getByText("-0.125 EMG")).toBeTruthy();
    expect(screen.getByText("0.045 EMG")).toBeTruthy();
    expect(screen.getByText("HedgeHog Fox v1.0")).toBeTruthy();
  });

  it("shows detailed Match Play values in expert mode using MWC units", () => {
    render(
      <TutorFeedbackDetails
        feedback={{ ...feedback, score_label: "افت MWC", played_equity: 0.412, best_equity: 0.438, equity_loss: 0.026, error_loss_emg: 0.061 }}
        uiMode="expert"
      />
    );
    expect(screen.getByLabelText("جزئیات ارزیابی حرکت")).toBeTruthy();
    expect(screen.getByText("0.412 MWC")).toBeTruthy();
    expect(screen.getByText("0.438 MWC")).toBeTruthy();
    expect(screen.getByText("0.026 MWC")).toBeTruthy();
    expect(screen.getByText("0.061 EMG")).toBeTruthy();
    expect(screen.getByText("2-ply")).toBeTruthy();
  });
});
