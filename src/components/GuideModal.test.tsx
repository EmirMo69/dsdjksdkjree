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

  it("explains that missing engine candidates must not receive guessed grades", () => {
    render(<GuideModal onClose={vi.fn()} />);

    expect(screen.getByText(/از دادن نمره یا افت حدسی خودداری کند/)).toBeTruthy();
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
