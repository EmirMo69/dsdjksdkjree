import React, { useMemo, useState } from "react";
import {
  Board as BoardType,
  CheckerStep,
  CubeState,
  DiceRoll,
  MoveSequence,
  Player,
  TurnPhase,
} from "../types/game";
import { BoardDice } from "./BoardDice";

interface BoardProps {
  board: BoardType;
  turn: Player;
  phase: TurnPhase;
  dice: DiceRoll | null;
  cube: CubeState;
  canDouble: boolean;
  beaverAllowed: boolean;
  pipWhite: number;
  pipBlack: number;
  legalMoves: MoveSequence[];
  bestArrowSteps?: CheckerStep[] | null;
  onPlayMove: (steps: CheckerStep[]) => void;
  onChangeDice: (d1: number, d2: number) => void;
  onRollDice: () => void;
  onOfferDouble: () => void;
  onRespondDouble: (take: boolean, isBeaver: boolean) => void;
}

function relToCanonical(player: Player, relPt: number): number {
  if (player === "White") return relPt - 1;
  return 24 - relPt;
}

function canonicalToRel(player: Player, idx: number): number {
  if (player === "White") return idx + 1;
  return 24 - idx;
}

function applyStepsPreview(board: BoardType, turn: Player, steps: CheckerStep[]): BoardType {
  if (steps.length === 0) return board;
  const next: BoardType = {
    points: [...board.points],
    bar: [...board.bar] as [number, number],
    off: [...board.off] as [number, number],
  };
  const pIdx = turn === "White" ? 0 : 1;
  const oppIdx = 1 - pIdx;
  const sign = turn === "White" ? 1 : -1;

  for (const st of steps) {
    if (st.from === 25) {
      if (next.bar[pIdx] > 0) next.bar[pIdx] -= 1;
    } else {
      const idx = relToCanonical(turn, st.from);
      next.points[idx] -= sign;
    }

    if (st.to === 0) {
      next.off[pIdx] += 1;
    } else {
      const idx = relToCanonical(turn, st.to);
      if (st.hit) {
        next.points[idx] = sign;
        next.bar[oppIdx] += 1;
      } else {
        next.points[idx] += sign;
      }
    }
  }
  return next;
}

// Compute SVG center coordinates (in 0..1000 x 0..640 viewBox) for arrow endpoints
function getPointArrowXY(player: Player, relPt: number, isEnd: boolean): { x: number; y: number } {
  if (relPt === 25) {
    return { x: 464, y: player === "White" ? 210 : 430 };
  }
  if (relPt === 0) {
    return { x: 964, y: player === "White" ? 500 : 140 };
  }
  const cIdx = relToCanonical(player, relPt);
  const isTop = cIdx >= 12;
  let col = 0;
  if (isTop) {
    // 12..17 -> left half (0..5), 18..23 -> right half (6..11)
    col = cIdx - 12;
  } else {
    // 11..6 -> left half (0..5), 5..0 -> right half (6..11)
    col = 11 - cIdx;
  }
  const x = col < 6 ? 38 + col * 68 : 494 + (col - 6) * 68;
  const y = isTop ? (isEnd ? 155 : 105) : isEnd ? 485 : 535;
  return { x, y };
}

export const Board: React.FC<BoardProps> = ({
  board,
  turn,
  phase,
  dice,
  cube,
  canDouble,
  beaverAllowed,
  pipWhite,
  pipBlack,
  legalMoves,
  bestArrowSteps,
  onPlayMove,
  onChangeDice,
  onRollDice,
  onOfferDouble,
  onRespondDouble,
}) => {
  const [selectedFrom, setSelectedFrom] = useState<number | null>(null);
  const [pendingSteps, setPendingSteps] = useState<CheckerStep[]>([]);

  const canInteract = phase === "NeedMove";

  const boardKey = useMemo(
    () =>
      `${turn}-${phase}-${dice?.d1 ?? 0}-${dice?.d2 ?? 0}-${board.points.join(",")}-${board.bar.join(",")}-${legalMoves.length}`,
    [turn, phase, dice, board, legalMoves.length]
  );

  React.useEffect(() => {
    setSelectedFrom(null);
    setPendingSteps([]);
  }, [boardKey]);

  const previewBoard = useMemo(
    () => applyStepsPreview(board, turn, pendingSteps),
    [board, turn, pendingSteps]
  );

  const matchingMoves = useMemo(() => {
    return legalMoves.filter((m) =>
      pendingSteps.every(
        (ps, i) => m.steps[i] && m.steps[i].from === ps.from && m.steps[i].to === ps.to
      )
    );
  }, [legalMoves, pendingSteps]);

  const nextStepIndex = pendingSteps.length;

  const matchedCompleteMove = useMemo(() => {
    if (pendingSteps.length === 0) return null;
    return matchingMoves.find((m) => m.steps.length === pendingSteps.length) ?? null;
  }, [matchingMoves, pendingSteps.length]);

  const availableSources = useMemo(() => {
    const s = new Set<number>();
    if (!canInteract || matchedCompleteMove) return s;
    for (const m of matchingMoves) {
      if (m.steps[nextStepIndex]) {
        s.add(m.steps[nextStepIndex].from);
      }
    }
    return s;
  }, [canInteract, matchedCompleteMove, matchingMoves, nextStepIndex]);

  const availableTargets = useMemo(() => {
    const t = new Set<number>();
    if (!canInteract || selectedFrom === null) return t;
    for (const m of matchingMoves) {
      const st = m.steps[nextStepIndex];
      if (st && st.from === selectedFrom) {
        t.add(st.to);
      }
    }
    return t;
  }, [canInteract, matchingMoves, nextStepIndex, selectedFrom]);

  const usedDiceIndices = useMemo(() => {
    if (!dice || pendingSteps.length === 0) return [];
    if (dice.d1 === dice.d2) {
      return pendingSteps.map((_, i) => i);
    }
    const used: number[] = [];
    for (const st of pendingSteps) {
      const dist = st.from - st.to;
      if (!used.includes(0) && (dist === dice.d1 || (st.to === 0 && st.from <= dice.d1))) {
        used.push(0);
      } else if (!used.includes(1) && (dist === dice.d2 || (st.to === 0 && st.from <= dice.d2))) {
        used.push(1);
      } else if (!used.includes(0)) {
        used.push(0);
      } else {
        used.push(1);
      }
    }
    return used;
  }, [dice, pendingSteps]);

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
    setPendingSteps(updated);
    setSelectedFrom(null);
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
    } else {
      setSelectedFrom(null);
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

  const handleUndoStep = () => {
    if (pendingSteps.length === 0) return;
    setPendingSteps((prev) => prev.slice(0, -1));
    setSelectedFrom(null);
  };

  const handleConfirmPendingMove = () => {
    if (!matchedCompleteMove) return;
    onPlayMove(matchedCompleteMove.steps);
    setPendingSteps([]);
    setSelectedFrom(null);
  };

  const topLeft = [12, 13, 14, 15, 16, 17];
  const topRight = [18, 19, 20, 21, 22, 23];
  const bottomLeft = [11, 10, 9, 8, 7, 6];
  const bottomRight = [5, 4, 3, 2, 1, 0];

  const renderPoint = (idx: number, isTop: boolean) => {
    const val = previewBoard.points[idx];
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
        className={`point ${isTop ? "point-top" : "point-bottom"} ${
          isDark ? "point-dark" : "point-light"
        } ${isSource ? "point-source" : ""} ${isSelected ? "point-selected" : ""} ${
          isTarget ? "point-target" : ""
        }`}
        title={`Point ${idx + 1}`}
      >
        <svg className="point-triangle" viewBox="0 0 100 220" preserveAspectRatio="none" aria-hidden="true">
          {isTop ? (
            <polygon points="4,0 96,0 50,210" className={isDark ? "tri-dark" : "tri-light"} />
          ) : (
            <polygon points="4,220 96,220 50,10" className={isDark ? "tri-dark" : "tri-light"} />
          )}
        </svg>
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
        {isTarget && <div className="target-dot" />}
      </div>
    );
  };

  const cubeDisplay = cube.value === 1 ? 64 : cube.value;

  return (
    <div className="board-wrapper">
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
          <div className="bar-pip">{pipBlack}</div>
          <div className="bar-checkers-top">
            {previewBoard.bar[1] > 0 && <div className="checker checker-black">{previewBoard.bar[1]}</div>}
          </div>
          <div
            className={`cube-badge ${
              cube.owner === "Black" ? "cube-top" : cube.owner === "White" ? "cube-bottom" : ""
            }`}
            title={`Doubling Cube: ${cube.value}${cube.owner ? ` (${cube.owner})` : " (Centered)"}`}
          >
            {cubeDisplay}
          </div>
          <div className="bar-checkers-bottom">
            {previewBoard.bar[0] > 0 && <div className="checker checker-white">{previewBoard.bar[0]}</div>}
          </div>
          <div className="bar-pip">{pipWhite}</div>
        </div>

        <div className="board-half">
          <div className="board-row">{topRight.map((i) => renderPoint(i, true))}</div>
          <div className="board-row">{bottomRight.map((i) => renderPoint(i, false))}</div>
        </div>

        <div
          className={`bearoff-tray ${canInteract && availableTargets.has(0) ? "point-target" : ""}`}
          onClick={handleBearOffClick}
          title="Bear Off Tray"
        >
          <div className="tray-box">
            <span className="tray-title">Black</span>
            <strong>{previewBoard.off[1]}</strong>
          </div>
          <div className="tray-box">
            <span className="tray-title">White</span>
            <strong>{previewBoard.off[0]}</strong>
          </div>
        </div>

        {/* Best-move SVG arrows when Tutor/Hint is active */}
        {bestArrowSteps && bestArrowSteps.length > 0 && (
          <svg className="board-arrows-svg" viewBox="0 0 1000 640" preserveAspectRatio="none" aria-hidden="true">
            <defs>
              <marker id="hh-arrow" markerWidth="8" markerHeight="8" refX="6" refY="4" orient="auto">
                <path d="M0,0 L8,4 L0,8 Z" fill="rgba(210, 158, 120, 0.85)" />
              </marker>
            </defs>
            {bestArrowSteps.map((st, idx) => {
              const p1 = getPointArrowXY(turn, st.from, false);
              const p2 = getPointArrowXY(turn, st.to, true);
              const mx = (p1.x + p2.x) / 2;
              const my = (p1.y + p2.y) / 2 + (p1.y < 320 ? 36 : -36);
              return (
                <path
                  key={idx}
                  d={`M ${p1.x} ${p1.y} Q ${mx} ${my} ${p2.x} ${p2.y}`}
                  fill="none"
                  stroke="rgba(210, 158, 120, 0.72)"
                  strokeWidth="6"
                  strokeLinecap="round"
                  markerEnd="url(#hh-arrow)"
                />
              );
            })}
          </svg>
        )}

        {/* On-board center action controls (Roll / Double / Take / Pass / Undo) */}
        {phase === "NeedRollOrDouble" && (
          <>
            {canDouble && (
              <div className="board-center-btn center-left">
                <button type="button" className="btn-board-action" onClick={onOfferDouble}>
                  Double
                </button>
              </div>
            )}
            <div className="board-center-btn center-right">
              <button type="button" className="btn-board-action btn-board-primary" onClick={onRollDice}>
                Roll
              </button>
            </div>
          </>
        )}

        {phase === "CubeOffered" && (
          <div className="board-center-btn center-right cube-response-group">
            <button
              type="button"
              className="btn-board-action btn-board-primary"
              onClick={() => onRespondDouble(true, false)}
            >
              Take
            </button>
            <button
              type="button"
              className="btn-board-action btn-board-danger"
              onClick={() => onRespondDouble(false, false)}
            >
              Pass
            </button>
            {beaverAllowed && (
              <button
                type="button"
                className="btn-board-action"
                onClick={() => onRespondDouble(true, true)}
              >
                Beaver
              </button>
            )}
          </div>
        )}

        {phase === "NeedMove" && pendingSteps.length > 0 && (
          <div className={`board-center-btn ${turn === "White" ? "center-left" : "center-right"}`}>
            <button type="button" className="btn-board-action" onClick={handleUndoStep}>
              Undo
            </button>
          </div>
        )}

        <BoardDice
          dice={dice}
          turn={turn}
          usedDiceIndices={usedDiceIndices}
          canEdit={canInteract && pendingSteps.length === 0}
          canConfirm={canInteract && matchedCompleteMove !== null}
          onChangeDice={onChangeDice}
          onConfirmMove={handleConfirmPendingMove}
        />
      </div>
    </div>
  );
};
