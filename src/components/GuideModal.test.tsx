import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { GuideModal } from "./GuideModal";

describe("GuideModal", () => {
  it("explains MWC in beginner-friendly language and preserves the percentage-point distinction", () => {
    render(<GuideModal onClose={vi.fn()} />);

    expect(screen.getByText(/MWC شانس بردن کل مسابقه را نشان می‌دهد/)).toBeTruthy();
    expect(screen.getByText(/۸٫۴۹ واحد درصد/)).toBeTruthy();
    expect(screen.getByText(/به معنی «۸٫۴۹ درصد احتمال باخت در همین نوبت» نیست/)).toBeTruthy();
  });

  it("describes the currently shipped pre-move Tutor warning accurately", () => {
    render(<GuideModal onClose={vi.fn()} />);

    expect(screen.getByText(/پیش از ثبت حرکت دربارهٔ خطر آن هشدار بدهد/)).toBeTruthy();
    expect(screen.getByText(/هشدار پیش از ثبت حرکت را با ارزیابی کامل پس از حرکت اشتباه نگیرید/)).toBeTruthy();
  });

  it("closes when Escape is pressed", () => {
    const onClose = vi.fn();
    render(<GuideModal onClose={onClose} />);

    fireEvent.keyDown(window, { key: "Escape" });

    expect(onClose).toHaveBeenCalledTimes(1);
  });

  it("closes from the confirmation button", () => {
    const onClose = vi.fn();
    render(<GuideModal onClose={onClose} />);

    fireEvent.click(screen.getByRole("button", { name: "متوجه شدم" }));

    expect(onClose).toHaveBeenCalledTimes(1);
  });
});
