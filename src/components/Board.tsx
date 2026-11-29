import React, { useMemo, useState } from "react";
import { Board as BoardType, CheckerStep, DiceRoll, MoveSequence, Player } from "../types/game";
import { BoardDice } from "./BoardDice";

interface BoardProps {
  board: BoardType;
  turn: Player;
  dice: DiceRoll | null;
  legalMoves: MoveSequence[];
  canInteract: boolean;
  onPlayMove: (steps: CheckerStep[]) => void;
  onChangeDice: (d1: number, d2: number) => void;
}

// Convert player-relative point (25=bar, 1..24, 0=off) to canonical point index (0..23)
function relToCanonical(player: Player, relPt: number): number {
  if (player === "White") return relPt - 1;
  return 24 - relPt;
}

function canonicalToRel(player: Player, idx: number): number {
  if (player === "White") return idx + 1;
  return 24 - idx;
}

export const Board: React.FC<BoardProps> = ({
  board,
  turn,
  dice,
  legalMoves,
  canInteract,
  onPlayMove,
  onChangeDice,
}) => {
  const [selectedFrom, setSelectedFrom] = useState<number | null>(null);
  const [pendingSteps, setPendingSteps] = useState<CheckerStep[]>([]);

  // Reset local step selection when board/turn/legalMoves change
  const boardKey = useMemo(
    () => `${turn}-${board.points.join(",")}-${board.bar.join(",")}-${legalMoves.length}`,
    [turn, board, legalMoves.length]
  );

  React.useEffect(() => {
    setSelectedFrom(null);
    setPendingSteps([]);
  }, [boardKey]);

  // Filter legalMoves that start with `pendingSteps`
  const matchingMoves = useMemo(() => {
    return legalMoves.filter((m) =>
      pendingSteps.every(
        (ps, i) =>
          m.steps[i] &&
          m.steps[i].from === ps.from &&
          m.steps[i].to === ps.to
      )
    );
  }, [legalMoves, pendingSteps]);

  const nextStepIndex = pendingSteps.length;

  const availableSources = useMemo(() => {
    const s = new Set<number>();
    for (const m of matchingMoves) {
      if (m.steps[nextStepIndex]) {
        s.add(m.steps[nextStepIndex].from);
      }
    }
    return s;
  }, [matchingMoves, nextStepIndex]);

  const availableTargets = useMemo(() => {
    const t = new Set<number>();
    if (selectedFrom === null) return t;
    for (const m of matchingMoves) {
      const st = m.steps[nextStepIndex];
      if (st && st.from === selectedFrom) {
        t.add(st.to);
      }
    }
    return t;
  }, [matchingMoves, nextStepIndex, selectedFrom]);

  const handleSelectTarget = (relTo: number) => {
    if (selectedFrom === null) return;
    const candidate = matchingMoves.find(
      (m) =>
        m.steps[nextStepIndex] &&
        m.steps[nextStepIndex].from === selectedFrom &&
        m.steps[nextStepIndex].to === relTo
    );
    if (!candidate) return;

    const updated = [...pendingSteps, candidate.steps[nextStepIndex]];
    if (updated.length === candidate.steps.length) {
      onPlayMove(updated);
      setPendingSteps([]);
      setSelectedFrom(null);
    } else {
      setPendingSteps(updated);
      setSelectedFrom(null);
    }
  };

  const handlePointClick = (canonicalIdx: number) => {
    if (!canInteract) return;
    const relPt = canonicalToRel(turn, canonicalIdx);
    if (selectedFrom !== null && availableTargets.has(relPt)) {
      handleSelectTarget(relPt);
      return;
    }
    if (availableSources.has(relPt)) {
      setSelectedFrom(relPt === selectedFrom ? null : relPt);
    }
  };

  const handleBarClick = () => {
    if (!canInteract) return;
    if (availableSources.has(25)) {
      setSelectedFrom(selectedFrom === 25 ? null : 25);
    }
  };

  const handleBearOffClick = () => {
    if (!canInteract) return;
    if (selectedFrom !== null && availableTargets.has(0)) {
      handleSelectTarget(0);
    }
  };

  // Top row: canonical indices 12..23 (left to right: 12,13,14,15,16,17 | BAR | 18,19,20,21,22,23)
  // Bottom row: canonical indices 11..0 (left to right: 11,10,9,8,7,6 | BAR | 5,4,3,2,1,0)
  const topLeft = [12, 13, 14, 15, 16, 17];
  const topRight = [18, 19, 20, 21, 22, 23];
  const bottomLeft = [11, 10, 9, 8, 7, 6];
  const bottomRight = [5, 4, 3, 2, 1, 0];

  const renderPoint = (idx: number, isTop: boolean) => {
    const val = board.points[idx];
    const count = Math.abs(val);
    const owner: Player | null = val > 0 ? "White" : val < 0 ? "Black" : null;
    const relPt = canonicalToRel(turn, idx);
    const isSource = canInteract && availableSources.has(relPt);
    const isSelected = selectedFrom !== null && relToCanonical(turn, selectedFrom) === idx;
    const isTarget = canInteract && availableTargets.has(relPt);
    const isDark = idx % 2 === 0;

    return (
      <div
        key={idx}
        onClick={() => handlePointClick(idx)}
        className={`point ${isTop ? "point-top" : "point-bottom"} ${isDark ? "point-dark" : "point-light"} ${
          isSource ? "point-source" : ""
        } ${isSelected ? "point-selected" : ""} ${isTarget ? "point-target" : ""}`}
        title={`Point ${idx + 1}`}
      >
        <div className="point-label">{idx + 1}</div>
        <div className={`checkers-stack ${isTop ? "stack-top" : "stack-bottom"}`}>
          {Array.from({ length: Math.min(count, 5) }).map((_, i) => (
            <div
              key={i}
              className={`checker ${owner === "White" ? "checker-white" : "checker-black"}`}
            >
              {i === 4 && count > 5 ? count : ""}
            </div>
          ))}
        </div>
      </div>
    );
  };

  return (
    <div className="board-wrapper">
      {pendingSteps.length > 0 && (
        <div className="pending-banner">
          <span>Pending steps: {pendingSteps.map((s) => `${s.from}/${s.to}`).join(" ")}</span>
          <button
            className="btn-small"
            onClick={() => {
              setPendingSteps([]);
              setSelectedFrom(null);
            }}
          >
            Reset Steps
          </button>
        </div>
      )}
      <div className="board-frame">
        <div className="board-half">
          <div className="board-row">{topLeft.map((i) => renderPoint(i, true))}</div>
          <div className="board-row">{bottomLeft.map((i) => renderPoint(i, false))}</div>
        </div>

        <div
          className={`board-bar ${canInteract && availableSources.has(25) ? "point-source" : ""} ${
            selectedFrom === 25 ? "point-selected" : ""
          }`}
          onClick={handleBarClick}
          title="Bar"
        >
          <div className="bar-label">BAR</div>
          {board.bar[1] > 0 && <div className="checker checker-black">{board.bar[1]}</div>}
          {board.bar[0] > 0 && <div className="checker checker-white">{board.bar[0]}</div>}
        </div>

        <div className="board-half">
          <div className="board-row">{topRight.map((i) => renderPoint(i, true))}</div>
          <div className="board-row">{bottomRight.map((i) => renderPoint(i, false))}</div>
        </div>

        <BoardDice dice={dice} canEdit={canInteract} onChangeDice={onChangeDice} />

        <div
          className={`bearoff-tray ${canInteract && availableTargets.has(0) ? "point-target" : ""}`}
          onClick={handleBearOffClick}
          title="Bear Off Tray"
        >
          <div className="tray-box">
            <span className="tray-title">Black Off</span>
            <strong>{board.off[1]}</strong>
          </div>
          <div className="tray-box">
            <span className="tray-title">White Off</span>
            <strong>{board.off[0]}</strong>
          </div>
        </div>
      </div>
    </div>
  );
};
