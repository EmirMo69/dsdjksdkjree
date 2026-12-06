import { fireEvent, render, screen, waitFor, within } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { StudyPositionEditor } from "./StudyPositionEditor";
import { MatchSnapshot, MatchState } from "../types/game";

function makeState(): MatchState {
  const points = Array.from({ length: 24 }, () => 0);
  points[0] = 15;
  points[23] = -15;
  return {
    id: "study-test",
    mode: "FreePlay",
    target_score: 0,
    score: [0, 0],
    is_crawford: false,
    crawford_used: false,
    jacoby: false,
    beaver: false,
    turn: "White",
    phase: "NeedMove",
    dice: { d1: 1, d2: 2 },
    board: { points, bar: [0, 0], off: [0, 0] },
    cube: { value: 1, owner: null, offered_by: null },
    game_number: 1,
    turn_index: 0,
    move_history: [],
    last_game_winner: null,
    resignation_offer: null,
  };
}

function makeSnapshot(state: MatchState): MatchSnapshot {
  return {
    state,
    xgid: "test-xgid",
    ogid: "test-ogid",
    pip_white: 15,
    pip_black: 15,
    can_double: false,
    legal_moves: [],
  };
}

describe("StudyPositionEditor", () => {
  it("edits all board locations and saves only a backend-validated snapshot", async () => {
    const onSave = vi.fn();
    const state = makeState();
    const onPreview = vi.fn(async (position: MatchState) => makeSnapshot(position));
    render(
      <StudyPositionEditor
        initialState={state}
        onCancel={vi.fn()}
        onPreview={onPreview}
        onSave={onSave}
      />,
    );

    expect(screen.getByText("۲۴ خانهٔ تخته")).toBeTruthy();
    fireEvent.change(screen.getByRole("spinbutton", { name: /^تعداد مهره در خانهٔ 1؛ مثبت سفید و منفی سیاه$/ }), { target: { value: "14" } });
    fireEvent.change(screen.getAllByRole("spinbutton")[0], {
      target: { value: "1" },
    });

    fireEvent.click(screen.getByRole("button", { name: "اعتبارسنجی موقعیت" }));
    await waitFor(() => expect(onPreview).toHaveBeenCalledTimes(1));
    expect(onPreview.mock.calls[0][0].board.points[0]).toBe(14);
    expect(onPreview.mock.calls[0][0].board.bar[0]).toBe(1);
    expect(screen.getByText(/موقعیت معتبر است/)).toBeTruthy();

    fireEvent.click(screen.getByRole("button", { name: "ذخیره به‌عنوان موقعیت مطالعه" }));
    expect(onSave).toHaveBeenCalledWith(expect.objectContaining({ ogid: "test-ogid" }));
  });

  it("switches between a pre-roll position and a dice-specific move position", async () => {
    const onPreview = vi.fn(async (position: MatchState) => makeSnapshot(position));
    render(
      <StudyPositionEditor
        initialState={makeState()}
        onCancel={vi.fn()}
        onPreview={onPreview}
        onSave={vi.fn()}
      />,
    );

    fireEvent.click(screen.getByLabelText("تاس برای این موقعیت تعیین شده است"));
    fireEvent.click(screen.getByRole("button", { name: "اعتبارسنجی موقعیت" }));
    await waitFor(() => expect(onPreview).toHaveBeenCalledTimes(1));
    expect(onPreview.mock.calls[0][0].phase).toBe("NeedRollOrDouble");
    expect(onPreview.mock.calls[0][0].dice).toBeNull();
  });

  it("shows backend validation errors and does not enable saving", async () => {
    const onPreview = vi.fn(async () => { throw new Error("هر بازیکن باید دقیقاً ۱۵ مهره داشته باشد."); });
    render(
      <StudyPositionEditor
        initialState={makeState()}
        onCancel={vi.fn()}
        onPreview={onPreview}
        onSave={vi.fn()}
      />,
    );

    fireEvent.click(screen.getByRole("button", { name: "اعتبارسنجی موقعیت" }));
    expect(await screen.findByRole("alert")).toBeTruthy();
    expect(screen.getByRole("button", { name: "ذخیره به‌عنوان موقعیت مطالعه" })).toHaveProperty("disabled", true);
  });
  it("supports undo and redo for board edits", () => {
    render(
      <StudyPositionEditor
        initialState={makeState()}
        onCancel={vi.fn()}
        onPreview={vi.fn(async (position: MatchState) => makeSnapshot(position))}
        onSave={vi.fn()}
      />,
    );
    const point = screen.getByRole("spinbutton", { name: /^تعداد مهره در خانهٔ 1؛ مثبت سفید و منفی سیاه$/ }) as HTMLInputElement;
    fireEvent.change(point, { target: { value: "14" } });
    expect(point.value).toBe("14");
    fireEvent.click(screen.getByRole("button", { name: "واگرد تغییر موقعیت" }));
    expect(point.value).toBe("15");
    fireEvent.click(screen.getByRole("button", { name: "ازنو تغییر موقعیت" }));
    expect(point.value).toBe("14");
  });

  it("locks position inputs while backend validation is pending", async () => {
    let resolvePreview!: (snapshot: MatchSnapshot) => void;
    const onPreview = vi.fn(() => new Promise<MatchSnapshot>((resolve) => {
      resolvePreview = resolve;
    }));
    render(
      <StudyPositionEditor
        initialState={makeState()}
        onCancel={vi.fn()}
        onPreview={onPreview}
        onSave={vi.fn()}
      />,
    );

    fireEvent.click(screen.getByRole("button", { name: "اعتبارسنجی موقعیت" }));
    await waitFor(() => expect(onPreview).toHaveBeenCalledTimes(1));

    expect(screen.getByLabelText("نوبت حرکت")).toHaveProperty("disabled", true);
    expect(screen.getByLabelText("تاس برای این موقعیت تعیین شده است")).toHaveProperty("disabled", true);
    expect(screen.getByRole("spinbutton", { name: /^تعداد مهره در خانهٔ 1؛ مثبت سفید و منفی سیاه$/ })).toHaveProperty("disabled", true);
    expect(screen.getByRole("button", { name: "ذخیره به‌عنوان موقعیت مطالعه" })).toHaveProperty("disabled", true);

    resolvePreview(makeSnapshot(makeState()));
    await screen.findByText(/موقعیت معتبر است/);
    expect(screen.getByLabelText("نوبت حرکت")).toHaveProperty("disabled", false);
  });

  it("undoes and redoes the complete editable position snapshot atomically", () => {
    render(
      <StudyPositionEditor
        initialState={makeState()}
        onCancel={vi.fn()}
        onPreview={vi.fn(async (position: MatchState) => makeSnapshot(position))}
        onSave={vi.fn()}
      />,
    );

    const turn = screen.getByLabelText("نوبت حرکت") as HTMLSelectElement;
    const cubeValue = screen.getByLabelText("مقدار Cube") as HTMLSelectElement;
    const cubeOwner = screen.getByLabelText("مالک Cube") as HTMLSelectElement;
    const diceToggle = screen.getByLabelText("تاس برای این موقعیت تعیین شده است") as HTMLInputElement;
    const point = screen.getByRole("spinbutton", { name: /^تعداد مهره در خانهٔ 1؛ مثبت سفید و منفی سیاه$/ }) as HTMLInputElement;
    const bar = within(screen.getByRole("group", { name: "مهره‌های بار" }))
      .getByRole("spinbutton", { name: "سفید" }) as HTMLInputElement;

    fireEvent.change(turn, { target: { value: "Black" } });
    fireEvent.change(cubeValue, { target: { value: "2" } });
    fireEvent.change(cubeOwner, { target: { value: "White" } });
    fireEvent.click(diceToggle);
    fireEvent.change(point, { target: { value: "14" } });
    fireEvent.change(bar, { target: { value: "1" } });

    expect(turn.value).toBe("Black");
    expect(cubeValue.value).toBe("2");
    expect(cubeOwner.value).toBe("White");
    expect(diceToggle.checked).toBe(false);
    expect(point.value).toBe("14");
    expect(bar.value).toBe("1");

    for (let index = 0; index < 6; index += 1) {
      fireEvent.click(screen.getByRole("button", { name: "واگرد تغییر موقعیت" }));
    }

    expect(turn.value).toBe("White");
    expect(cubeValue.value).toBe("1");
    expect(cubeOwner.value).toBe("center");
    expect(diceToggle.checked).toBe(true);
    expect(point.value).toBe("15");
    expect(bar.value).toBe("0");
    expect(screen.getByLabelText("تاس اول")).toHaveProperty("value", "1");
    expect(screen.getByLabelText("تاس دوم")).toHaveProperty("value", "2");

    for (let index = 0; index < 6; index += 1) {
      fireEvent.click(screen.getByRole("button", { name: "ازنو تغییر موقعیت" }));
    }

    expect(turn.value).toBe("Black");
    expect(cubeValue.value).toBe("2");
    expect(cubeOwner.value).toBe("White");
    expect(diceToggle.checked).toBe(false);
    expect(point.value).toBe("14");
    expect(bar.value).toBe("1");
  });

});
