import { useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Board } from "./components/Board";
import { CheckerStep, GameMode, MatchSnapshot, SavedMatchSummary } from "./types/game";
import "./styles/app.css";

export function App() {
  const [snapshot, setSnapshot] = useState<MatchSnapshot | null>(null);
  const [savedList, setSavedList] = useState<SavedMatchSummary[]>([]);
  const [xgidInput, setXgidInput] = useState("");
  const [errorMsg, setErrorMsg] = useState<string | null>(null);
  const [statusMsg, setStatusMsg] = useState<string | null>(null);
  const [matchLength, setMatchLength] = useState(5);

  const refresh = async () => {
    try {
      const snap = await invoke<MatchSnapshot>("get_match_snapshot");
      setSnapshot(snap);
      const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
      setSavedList(list);
      setErrorMsg(null);
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  useEffect(() => {
    refresh();
  }, []);

  const runAction = async (cmd: string, args?: Record<string, unknown>, msg?: string) => {
    try {
      const snap = await invoke<MatchSnapshot>(cmd, args);
      setSnapshot(snap);
      setErrorMsg(null);
      if (msg) setStatusMsg(msg);
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  const handleSave = async () => {
    try {
      const id = await invoke<string>("save_current_match");
      setStatusMsg(`Match saved to SQLite (ID: ${id.slice(0, 8)}...)`);
      const list = await invoke<SavedMatchSummary[]>("list_saved_matches");
      setSavedList(list);
      setErrorMsg(null);
    } catch (e) {
      setErrorMsg(String(e));
    }
  };

  if (!snapshot) {
    return <div className="loading">Loading Backgammon Studio (Phase 1)...</div>;
  }

  const { state, xgid, pip_white, pip_black, can_double, legal_moves } = snapshot;

  return (
    <div className="app-shell">
      <header className="topbar">
        <div className="brand">
          <h1>Backgammon Studio</h1>
          <span className="badge">Phase 1: Core Rules & Board</span>
        </div>
        <div className="mode-controls">
          <button onClick={() => runAction("new_match", { mode: "FreePlay" as GameMode, targetScore: 0, jacoby: false, beaver: false }, "Started Free Play")}>
            New Free Play
          </button>
          <div className="match-group">
            <select value={matchLength} onChange={(e) => setMatchLength(Number(e.target.value))}>
              <option value={3}>3 pt</option>
              <option value={5}>5 pt</option>
              <option value={7}>7 pt</option>
              <option value={11}>11 pt</option>
            </select>
            <button onClick={() => runAction("new_match", { mode: "MatchPlay" as GameMode, targetScore: matchLength, jacoby: false, beaver: false }, `Started ${matchLength}-pt Match`)}>
              New Match
            </button>
          </div>
          <button onClick={() => runAction("new_match", { mode: "MoneyGame" as GameMode, targetScore: 0, jacoby: true, beaver: true }, "Started Money Game (Jacoby + Beaver)")}>
            New Money Game
          </button>
          <button className="btn-accent" onClick={handleSave}>Save Game</button>
        </div>
      </header>

      {errorMsg && <div className="alert alert-error">{errorMsg}</div>}
      {statusMsg && <div className="alert alert-info">{statusMsg}</div>}

      <main className="main-grid">
        <section className="board-section">
          <div className="hud-bar">
            <div>
              <strong>Turn:</strong> {state.turn} | <strong>Phase:</strong> {state.phase}
              {state.is_crawford && <span className="crawford-tag">CRAWFORD</span>}
            </div>
            <div>
              <strong>Score:</strong> White {state.score[0]} – {state.score[1]} Black
              {state.target_score > 0 ? ` (to ${state.target_score})` : " (Unlimited)"}
            </div>
            <div>
              <strong>Cube:</strong> {state.cube.value}
              {state.cube.owner ? ` (${state.cube.owner})` : " (Center)"}
            </div>
            <div>
              <strong>Pips:</strong> W {pip_white} / B {pip_black}
            </div>
          </div>

          <Board
            board={state.board}
            turn={state.turn}
            legalMoves={legal_moves}
            canInteract={state.phase === "NeedMove"}
            onPlayMove={(steps: CheckerStep[]) => runAction("apply_move", { steps })}
          />

          <div className="action-bar">
            {state.phase === "NeedRollOrDouble" && (
              <>
                <button className="btn-primary" onClick={() => runAction("roll_dice", { d1: null, d2: null })}>
                  Roll Dice
                </button>
                {can_double && (
                  <button className="btn-warn" onClick={() => runAction("offer_double")}>
                    Double ({state.cube.value * 2})
                  </button>
                )}
              </>
            )}

            {state.phase === "CubeOffered" && (
              <>
                <button className="btn-primary" onClick={() => runAction("respond_double", { take: true, isBeaver: false })}>
                  Take
                </button>
                <button className="btn-danger" onClick={() => runAction("respond_double", { take: false, isBeaver: false })}>
                  Pass
                </button>
                {state.beaver && state.cube.value < 32 && (
                  <button className="btn-warn" onClick={() => runAction("respond_double", { take: true, isBeaver: true })}>
                    Beaver ({state.cube.value * 4})
                  </button>
                )}
              </>
            )}

            {state.phase === "NeedMove" && state.dice && (
              <div className="dice-display">
                Rolled: <strong>{state.dice.d1}</strong> &amp; <strong>{state.dice.d2}</strong> — Click checker &amp; destination or pick a legal move →
              </div>
            )}

            {state.phase === "GameOver" && (
              <button className="btn-primary" onClick={() => runAction("start_next_game")}>
                Start Next Game
              </button>
            )}
          </div>
        </section>

        <aside className="sidebar">
          <div className="panel">
            <h3>Engine Adapter Status</h3>
            <p className="muted">
              Phase 1 active: Core Rules &amp; SQLite verified. Analysis Engine (GNU Backgammon External Process / Native NN) is scheduled for Phase 2+. No mock equities are displayed.
            </p>
          </div>

          <div className="panel">
            <h3>Legal Moves ({legal_moves.length})</h3>
            <div className="scroll-list">
              {legal_moves.map((m, idx) => (
                <button
                  key={idx}
                  className="move-option"
                  onClick={() => runAction("apply_move", { steps: m.steps })}
                >
                  {m.steps.map((s) => `${s.from === 25 ? "bar" : s.from}/${s.to === 0 ? "off" : s.to}${s.hit ? "*" : ""}`).join(" ")}
                </button>
              ))}
            </div>
          </div>

          <div className="panel">
            <h3>XGID</h3>
            <code className="xgid-box">{xgid}</code>
            <div className="xgid-load">
              <input
                type="text"
                placeholder="Paste XGID=..."
                value={xgidInput}
                onChange={(e) => setXgidInput(e.target.value)}
              />
              <button onClick={() => runAction("load_xgid_position", { xgid: xgidInput }, "Loaded XGID position")}>
                Load
              </button>
            </div>
          </div>

          <div className="panel">
            <h3>Saved Matches ({savedList.length})</h3>
            <div className="scroll-list">
              {savedList.map((item) => (
                <button
                  key={item.id}
                  className="move-option"
                  onClick={() => runAction("load_saved_match", { id: item.id }, "Loaded saved match")}
                >
                  {item.mode} ({item.score_white}-{item.score_black}) • G{item.game_number}
                </button>
              ))}
            </div>
          </div>
        </aside>
      </main>
    </div>
  );
}

export default App;
