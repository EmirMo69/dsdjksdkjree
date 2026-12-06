import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { StudyPanel } from "./StudyPanel";
import { HintAnalysisResult, MatchSnapshot, MatchState } from "../types/game";

describe("StudyPanel history", () => {
  afterEach(() => vi.restoreAllMocks());

  beforeEach(() => {
    window.localStorage.clear();
    vi.spyOn(window, "confirm").mockReturnValue(true);
  });

  it("undoes and redoes study creation and deletion", () => {
    const onPreviewOgid = vi.fn();
    render(
      <StudyPanel
        currentOgid="study-test-position"
        currentDice={null}
        previewSnapshot={null}
        onPreviewOgid={onPreviewOgid}
        onPreviewState={vi.fn(async () => { throw new Error("not used"); })}
        onAnalyzePosition={vi.fn(async () => { throw new Error("not used"); })}
        onEvaluateMove={vi.fn(async () => { throw new Error("not used"); })}
        onAppendStudyMove={vi.fn(async () => "unused")}
        onClose={vi.fn()}
      />,
    );

    fireEvent.change(screen.getByPlaceholderText("نام مطالعهٔ جدید"), { target: { value: "Undo test" } });
    fireEvent.click(screen.getByRole("button", { name: "ساخت از موقعیت فعلی" }));
    expect(screen.getByText("Undo test")).toBeTruthy();

    fireEvent.click(screen.getByRole("button", { name: "حذف مطالعه" }));
    expect(screen.queryByText("Undo test")).toBeNull();

    fireEvent.click(screen.getByRole("button", { name: "واگرد تغییر مطالعه" }));
    expect(screen.getByText("Undo test")).toBeTruthy();

    fireEvent.click(screen.getByRole("button", { name: "ازنو تغییر مطالعه" }));
    expect(screen.queryByText("Undo test")).toBeNull();
    expect(onPreviewOgid).toHaveBeenCalled();
  });

  it("discards analysis that resolves after the selected study node changes", async () => {
    let resolveAnalysis!: (result: HintAnalysisResult) => void;
    const onAnalyzePosition = vi.fn(() => new Promise<HintAnalysisResult>((resolve) => {
      resolveAnalysis = resolve;
    }));
    const previewSnapshot = {
      ogid: "study-test-position",
      xgid: "test-xgid",
      pip_white: 15,
      pip_black: 15,
      can_double: false,
      state: { id: "study-test", mode: "FreePlay", target_score: 0, score: [0, 0], is_crawford: false, crawford_used: false, jacoby: false, beaver: false, phase: "NeedMove", turn: "White", dice: { d1: 1, d2: 2 }, board: { points: Array.from({ length: 24 }, () => 0), bar: [0, 0], off: [0, 0] }, cube: { value: 1, owner: null, offered_by: null }, game_number: 1, turn_index: 0, move_history: [], last_game_winner: null, resignation_offer: null } as MatchState,
      legal_moves: [],
    } as MatchSnapshot;
    render(
      <StudyPanel
        currentOgid="study-test-position"
        currentDice={null}
        previewSnapshot={previewSnapshot}
        onPreviewOgid={vi.fn()}
        onPreviewState={vi.fn(async () => previewSnapshot)}
        onAnalyzePosition={onAnalyzePosition}
        onEvaluateMove={vi.fn(async () => { throw new Error("not used"); })}
        onAppendStudyMove={vi.fn(async () => "unused")}
        onClose={vi.fn()}
      />,
    );

    fireEvent.change(screen.getByPlaceholderText("نام مطالعهٔ جدید"), { target: { value: "Async guard" } });
    fireEvent.click(screen.getByRole("button", { name: "ساخت از موقعیت فعلی" }));
    fireEvent.click(await screen.findByRole("button", { name: "تحلیل این موقعیت" }));
    await waitFor(() => expect(onAnalyzePosition).toHaveBeenCalledTimes(1));

    fireEvent.click(screen.getByRole("button", { name: "افزودن موقعیت آغازین" }));
    resolveAnalysis({
      engine_id: "test",
      native_ply_label: "test",
      elapsed_ms: 1,
      moves: [{ rank: 1, move_notation: "STALE_RESULT" }],
    } as unknown as HintAnalysisResult);

    await waitFor(() => expect(screen.getByText("Position 2")).toBeTruthy());
    expect(screen.queryByText("STALE_RESULT")).toBeNull();
  });


  it("closes a pending position editor when the selected study node changes", async () => {
    let resolvePreview!: (snapshot: MatchSnapshot) => void;
    const onPreviewState = vi.fn(() => new Promise<MatchSnapshot>((resolve) => {
      resolvePreview = resolve;
    }));
    const previewSnapshot = {
      ogid: "study-test-position",
      xgid: "test-xgid",
      pip_white: 15,
      pip_black: 15,
      can_double: false,
      state: {
        id: "study-test",
        mode: "FreePlay",
        target_score: 0,
        score: [0, 0],
        is_crawford: false,
        crawford_used: false,
        jacoby: false,
        beaver: false,
        phase: "NeedMove",
        turn: "White",
        dice: { d1: 1, d2: 2 },
        board: { points: Array.from({ length: 24 }, () => 0), bar: [0, 0], off: [0, 0] },
        cube: { value: 1, owner: null, offered_by: null },
        game_number: 1,
        turn_index: 0,
        move_history: [],
        last_game_winner: null,
        resignation_offer: null,
      } as MatchState,
      legal_moves: [],
    } as MatchSnapshot;
    render(
      <StudyPanel
        currentOgid="study-test-position"
        currentDice={null}
        previewSnapshot={previewSnapshot}
        onPreviewOgid={vi.fn()}
        onPreviewState={onPreviewState}
        onAnalyzePosition={vi.fn(async () => { throw new Error("not used"); })}
        onEvaluateMove={vi.fn(async () => { throw new Error("not used"); })}
        onAppendStudyMove={vi.fn(async () => "unused")}
        onClose={vi.fn()}
      />,
    );

    fireEvent.click(screen.getByRole("button", { name: "ساخت از موقعیت فعلی" }));
    fireEvent.click(await screen.findByRole("button", { name: "ویرایش و ساخت موقعیت آموزشی" }));
    fireEvent.click(screen.getByRole("button", { name: "اعتبارسنجی موقعیت" }));
    await waitFor(() => expect(onPreviewState).toHaveBeenCalledTimes(1));

    fireEvent.click(screen.getByRole("button", { name: "افزودن موقعیت آغازین" }));
    expect(screen.queryByRole("button", { name: "ذخیره به‌عنوان موقعیت مطالعه" })).toBeNull();

    resolvePreview(previewSnapshot);
    await waitFor(() => expect(screen.queryByRole("button", { name: "ذخیره به‌عنوان موقعیت مطالعه" })).toBeNull());
  });

});
