import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { fireEvent, render, screen } from "@testing-library/react";
import { StudyPanel } from "./StudyPanel";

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
});
