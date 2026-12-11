import React, { useState } from "react";
import { createRoot } from "react-dom/client";
import { Board } from "../src/components/Board";
import type { Board as BoardType, CheckerStep, MoveSequence } from "../src/types/game";
import "../src/styles/app.css";

const board: BoardType = {
  points: Array.from({ length: 24 }, (_, index) => index === 7 || index === 5 ? 1 : index === 23 ? -1 : 0),
  bar: [0, 0],
  // Keep the browser fixture a complete legal position for the shared move validator.
  off: [13, 14],
};
const steps: CheckerStep[] = [
  { from: 8, to: 5, hit: false },
  { from: 6, to: 5, hit: false },
];
const resultingBoard: BoardType = {
  points: board.points.map((count, index) => index === 7 || index === 5 ? 0 : index === 4 ? 2 : count),
  bar: [0, 0],
  off: [13, 14],
};
const legalMoves: MoveSequence[] = [{ steps, resulting_board: resultingBoard }];

function AnimationFixture() {
  const [aiPendingSteps, setAiPendingSteps] = useState<CheckerStep[]>([]);
  const handlePlayerMove = (moveSteps: CheckerStep[]) => {
    (window as Window & { __playerMoveConfirmed?: CheckerStep[] }).__playerMoveConfirmed = moveSteps;
    return true;
  };
  return (
    <div style={{ maxWidth: 1000, margin: "24px auto", padding: 16 }}>
      <h1>Board animation smoke</h1>
      <p>Click point 8 to animate a player move, or trigger the external AI move.</p>
      <Board
        board={board}
        turn="White"
        phase="NeedMove"
        dice={{ d1: 3, d2: 1 }}
        cube={{ value: 1, owner: null, offered_by: null }}
        canDouble={false}
        beaverAllowed={false}
        pipWhite={14}
        pipBlack={1}
        legalMoves={legalMoves}
        checkerAnimationDurationMs={145}
        onPlayMove={handlePlayerMove}
        onRollDice={() => {}}
        onOfferDouble={() => {}}
        onRespondDouble={() => {}}
        onRespondBeaver={() => {}}
      />
      <button
        id="trigger-ai-move"
        type="button"
        onClick={() => {
          // Mirror App.tsx: the live AI reveals and animates each checker step
          // incrementally rather than publishing the whole sequence at once.
          setAiPendingSteps(steps.slice(0, 1));
          window.setTimeout(() => setAiPendingSteps(steps), 200);
        }}
      >
        Trigger AI move
      </button>
      <Board
        board={board}
        turn="White"
        phase="NeedMove"
        dice={{ d1: 3, d2: 1 }}
        cube={{ value: 1, owner: null, offered_by: null }}
        canDouble={false}
        beaverAllowed={false}
        pipWhite={14}
        pipBlack={1}
        legalMoves={legalMoves}
        externalPendingSteps={aiPendingSteps}
        interactiveTurn={false}
        checkerAnimationDurationMs={145}
        onPlayMove={() => true}
        onRollDice={() => {}}
        onOfferDouble={() => {}}
        onRespondDouble={() => {}}
        onRespondBeaver={() => {}}
      />
    </div>
  );
}

createRoot(document.getElementById("root")!).render(<AnimationFixture />);
