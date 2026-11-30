import React, { useEffect, useRef, useState } from "react";
import { DiceRoll, Player } from "../types/game";

interface BoardDiceProps {
  dice: DiceRoll | null;
  turn: Player;
  usedDiceIndices: number[];
  canEdit: boolean;
  canConfirm: boolean;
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
  usedDiceIndices,
  canEdit,
  canConfirm,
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

  const isDoubles = dice.d1 === dice.d2;
  const die1Used = isDoubles ? usedDiceIndices.length >= 2 : usedDiceIndices.includes(0);
  const die2Used = isDoubles ? usedDiceIndices.length >= 4 : usedDiceIndices.includes(1);

  const handleDieClick = (idx: 0 | 1) => {
    if (canConfirm) {
      onConfirmMove();
      return;
    }
    if (!canEdit) return;
    setEditingIdx(editingIdx === idx ? null : idx);
  };

  const handlePick = (val: number) => {
    if (editingIdx === 0) {
      onChangeDice(val, dice.d2);
    } else if (editingIdx === 1) {
      onChangeDice(dice.d1, val);
    }
    setEditingIdx(null);
  };

  return (
    <div className={`board-dice-overlay ${turn === "White" ? "dice-side-right" : "dice-side-left"}`}>
      <div className="board-dice-group" ref={containerRef}>
        <button
          type="button"
          className={`die-btn ${editingIdx === 0 ? "die-btn-active" : ""} ${
            die1Used ? "die-btn-used" : ""
          } ${canConfirm ? "die-btn-confirm" : ""}`}
          disabled={!canEdit && !canConfirm}
          onClick={() => handleDieClick(0)}
          title={
            canConfirm
              ? "Click dice to confirm move"
              : canEdit
              ? `Die 1 (${dice.d1}) — Click to change`
              : `Die 1: ${dice.d1}`
          }
          aria-label={`Die 1 value ${dice.d1}`}
        >
          <DieFace value={dice.d1} />
        </button>

        <button
          type="button"
          className={`die-btn ${editingIdx === 1 ? "die-btn-active" : ""} ${
            die2Used ? "die-btn-used" : ""
          } ${canConfirm ? "die-btn-confirm" : ""}`}
          disabled={!canEdit && !canConfirm}
          onClick={() => handleDieClick(1)}
          title={
            canConfirm
              ? "Click dice to confirm move"
              : canEdit
              ? `Die 2 (${dice.d2}) — Click to change`
              : `Die 2: ${dice.d2}`
          }
          aria-label={`Die 2 value ${dice.d2}`}
        >
          <DieFace value={dice.d2} />
        </button>

        {canConfirm && <span className="dice-confirm-hint">Click to confirm</span>}

        {editingIdx !== null && canEdit && !canConfirm && (
          <div className="dice-selector-popover" role="listbox" aria-label="Select die value">
            {[1, 2, 3, 4, 5, 6].map((v) => {
              const current = editingIdx === 0 ? dice.d1 : dice.d2;
              return (
                <button
                  key={v}
                  type="button"
                  className={`dice-pick-btn ${current === v ? "dice-pick-active" : ""}`}
                  onClick={() => handlePick(v)}
                  aria-label={`Set die ${editingIdx + 1} to ${v}`}
                  title={`${v}`}
                >
                  <DieFace value={v} mini />
                </button>
              );
            })}
          </div>
        )}
      </div>
    </div>
  );
};
