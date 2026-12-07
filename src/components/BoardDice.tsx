import React from "react";
import { DiceRoll, Player, TurnPhase } from "../types/game";
interface BoardDiceProps {
  dice: DiceRoll | null; turn: Player; phase?: TurnPhase;
  diceOrder: [number, number]; dieStates: [number, number];
  canSwap: boolean; canConfirm: boolean;
  onSwapDice: () => void; onConfirmMove: () => void;
}
const PIP_MAP: Record<number, number[]> = {
  1: [4], 2: [2, 6], 3: [2, 4, 6], 4: [0, 2, 6, 8],
  5: [0, 2, 4, 6, 8], 6: [0, 2, 3, 5, 6, 8],
};
const DieFace = React.memo(({ value }: { value: number }) => {
  const active = PIP_MAP[value] ?? [];
  return <span className="die-grid" aria-hidden="true">
    {Array.from({ length: 9 }).map((_, idx) => <span key={idx} className={active.includes(idx) ? "die-pip" : "die-pip-empty"} />)}
  </span>;
});
export const BoardDice: React.FC<BoardDiceProps> = React.memo(({
  dice, turn, phase, diceOrder, dieStates, canSwap, canConfirm, onSwapDice, onConfirmMove,
}) => {
  const handleDieClick = React.useCallback(() => { if (canConfirm) onConfirmMove(); else if (canSwap) onSwapDice(); }, [canConfirm, canSwap, onConfirmMove, onSwapDice]);
  const handleDieContextMenu = React.useCallback((event: React.MouseEvent<HTMLButtonElement>) => {
    event.preventDefault();
    if (!canSwap) return;
    event.stopPropagation();
    onSwapDice();
  }, [canSwap, onSwapDice]);
  if (!dice) return null;
  if (phase === "OpeningRoll") return <>
    <div className="board-dice-overlay dice-side-left"><div className="board-dice-group">
      <button type="button" className="die-btn die-btn-black" disabled aria-label={`Black opening die ${dice.d2}`}><DieFace value={dice.d2} /></button>
    </div></div>
    <div className="board-dice-overlay dice-side-right"><div className="board-dice-group">
      <button type="button" className="die-btn die-btn-white" disabled aria-label={`White opening die ${dice.d1}`}><DieFace value={dice.d1} /></button>
    </div></div>
  </>;
  const [leftVal, rightVal] = diceOrder;
  const [leftState, rightState] = dieStates;
  const ownerDieClass = turn === "White" ? "die-btn-white" : "die-btn-black";
  const dieClass = (state: number, idx: 0 | 1) => [
    "die-btn", ownerDieClass,
    state === 1 ? "die-btn-used" : state === 0.5 ? "die-btn-half" : idx === 0 ? "die-btn-priority" : "",
    canConfirm ? "die-btn-confirm" : "",
  ].filter(Boolean).join(" ");
  return <div className={`board-dice-overlay ${turn === "White" ? "dice-side-right" : "dice-side-left"}`}>
    <div className="board-dice-group">
      <button type="button" className={dieClass(leftState, 0)} disabled={!canSwap && !canConfirm}
        onClick={handleDieClick}
        onContextMenu={handleDieContextMenu}
        title={canConfirm ? "Click dice to confirm move" : "Left die (priority) — Click or right-click to swap"}
        aria-label={`Left die value ${leftVal}`}><DieFace value={leftVal} /></button>
      <button type="button" className={dieClass(rightState, 1)} disabled={!canSwap && !canConfirm}
        onClick={handleDieClick}
        onContextMenu={handleDieContextMenu}
        title={canConfirm ? "Click dice to confirm move" : "Right die — Click or right-click to swap"}
        aria-label={`Right die value ${rightVal}`}><DieFace value={rightVal} /></button>
    </div>
  </div>;
});
