import React, { useEffect, useRef, useState } from "react";
import { DiceRoll, Player, TurnPhase } from "../types/game";

interface BoardDiceProps {
  dice: DiceRoll | null;
  turn: Player;
  phase?: TurnPhase;
  diceOrder: [number, number];
  dieStates: [number, number]; // 0 = unused, 0.5 = half-used (doubles), 1 = fully used
  canSwap: boolean;
  canEdit: boolean;
  canConfirm: boolean;
  onSwapDice: () => void;
  onChangeDice: (d1: number, d2: number) => void;
  onConfirmMove: () => void;
}

const PIP_MAP: Record<number, number[]> = {
  1: [4],
  2: [2, 6],
  3: [2, 4, 6],
  4: [0, 2, 6, 8],
  5: [0, 2, 4, 6, 8],
  6: [0, 2, 3, 5, 6, 8],
};

const DieFace: React.FC<{ value: number; mini?: boolean }> = ({ value, mini = false }) => {
  const active = PIP_MAP[value] ?? [];
  return (
    <span className={`die-grid ${mini ? "die-grid-mini" : ""}`} aria-hidden="true">
      {Array.from({ length: 9 }).map((_, idx) => (
        <span key={idx} className={active.includes(idx) ? "die-pip" : "die-pip-empty"} />
      ))}
    </span>
  );
};

export const BoardDice: React.FC<BoardDiceProps> = ({
  dice,
  turn,
  phase,
  diceOrder,
  dieStates,
  canSwap,
  canEdit,
  canConfirm,
  onSwapDice,
  onChangeDice,
  onConfirmMove,
}) => {
  const [editingIdx, setEditingIdx] = useState<0 | 1 | null>(null);
  const containerRef = useRef<HTMLDivElement>(null);

  useEffect(() => {
    setEditingIdx(null);
  }, [dice?.d1, dice?.d2, canEdit, canConfirm]);

  useEffect(() => {
    if (editingIdx === null) return;
    const handleOutside = (e: MouseEvent) => {
      if (containerRef.current && !containerRef.current.contains(e.target as Node)) {
        setEditingIdx(null);
      }
    };
    const handleKey = (e: KeyboardEvent) => {
      if (e.key === "Escape") setEditingIdx(null);
    };
    document.addEventListener("mousedown", handleOutside);
    document.addEventListener("keydown", handleKey);
    return () => {
      document.removeEventListener("mousedown", handleOutside);
      document.removeEventListener("keydown", handleKey);
    };
  }, [editingIdx]);

  if (!dice) return null;

  if (phase === "OpeningRoll") {
    return (
      <>
        <div className="board-dice-overlay dice-side-left">
          <div className="board-dice-group">
            <button
              type="button"
              className="die-btn die-btn-black"
              disabled
              aria-label={`Black opening die ${dice.d2}`}
            >
              <DieFace value={dice.d2} />
            </button>
          </div>
        </div>
        <div className="board-dice-overlay dice-side-right">
          <div className="board-dice-group">
            <button
              type="button"
              className="die-btn die-btn-white"
              disabled
              aria-label={`White opening die ${dice.d1}`}
            >
              <DieFace value={dice.d1} />
            </button>
          </div>
        </div>
      </>
    );
  }

  const [leftVal, rightVal] = diceOrder;
  const [leftState, rightState] = dieStates;

  const handleDieClick = () => {
    if (canConfirm) {
      onConfirmMove();
      return;
    }
    if (canSwap) {
      onSwapDice();
    }
  };

  const handleDieContextMenu = (e: React.MouseEvent, idx: 0 | 1) => {
    if (!canEdit) return;
    e.preventDefault();
    setEditingIdx(editingIdx === idx ? null : idx);
  };

  const handlePick = (val: number) => {
    if (editingIdx === 0) {
      onChangeDice(val, rightVal);
    } else if (editingIdx === 1) {
      onChangeDice(leftVal, val);
    }
    setEditingIdx(null);
  };

  // Keep the dice visually tied to their owner: White always uses light dice,
  // Black always uses dark dice, regardless of which side is currently moving.
  const ownerDieClass = turn === "White" ? "die-btn-white" : "die-btn-black";
  const dieClass = (state: number, idx: 0 | 1) =>
    [
      "die-btn",
      ownerDieClass,
      editingIdx === idx ? "die-btn-active" : "",
      state === 1 ? "die-btn-used" : state === 0.5 ? "die-btn-half" : idx === 0 ? "die-btn-priority" : "",
      canConfirm ? "die-btn-confirm" : "",
    ]
      .filter(Boolean)
      .join(" ");

  return (
    <div className={`board-dice-overlay ${turn === "White" ? "dice-side-right" : "dice-side-left"}`}>
      <div className="board-dice-group" ref={containerRef}>
        <button
          type="button"
          className={dieClass(leftState, 0)}
          disabled={!canSwap && !canConfirm}
          onClick={handleDieClick}
          onContextMenu={(e) => handleDieContextMenu(e, 0)}
          title={
            canConfirm
              ? "Click dice to confirm move"
              : "Left die (priority) — Click dice to swap order, right-click to edit"
          }
          aria-label={`Left die value ${leftVal}`}
        >
          <DieFace value={leftVal} />
        </button>

        <button
          type="button"
          className={dieClass(rightState, 1)}
          disabled={!canSwap && !canConfirm}
          onClick={handleDieClick}
          onContextMenu={(e) => handleDieContextMenu(e, 1)}
          title={
            canConfirm
              ? "Click dice to confirm move"
              : "Right die — Click dice to swap order, right-click to edit"
          }
          aria-label={`Right die value ${rightVal}`}
        >
          <DieFace value={rightVal} />
        </button>

        {canEdit && !canConfirm && (
          <button
            type="button"
            className="dice-edit-toggle"
            onClick={() => setEditingIdx(editingIdx === null ? 0 : null)}
            title="Edit dice values (1–6)"
            aria-label="Edit dice values"
          >
            ✎
          </button>
        )}

        {editingIdx !== null && canEdit && !canConfirm && (
          <div className="dice-selector-popover" role="listbox" aria-label="Select die value">
            <div className="dice-edit-tabs">
              <button
                type="button"
                className={`btn-small ${editingIdx === 0 ? "btn-primary" : ""}`}
                onClick={() => setEditingIdx(0)}
              >
                Left ({leftVal})
              </button>
              <button
                type="button"
                className={`btn-small ${editingIdx === 1 ? "btn-primary" : ""}`}
                onClick={() => setEditingIdx(1)}
              >
                Right ({rightVal})
              </button>
            </div>
            <div className="dice-pick-grid">
              {[1, 2, 3, 4, 5, 6].map((v) => {
                const current = editingIdx === 0 ? leftVal : rightVal;
                return (
                  <button
                    key={v}
                    type="button"
                    className={`dice-pick-btn ${ownerDieClass} ${current === v ? "dice-pick-active" : ""}`}
                    onClick={() => handlePick(v)}
                    aria-label={`Set die ${editingIdx + 1} to ${v}`}
                    title={`${v}`}
                  >
                    <DieFace value={v} mini />
                  </button>
                );
              })}
            </div>
          </div>
        )}
      </div>
    </div>
  );
};
