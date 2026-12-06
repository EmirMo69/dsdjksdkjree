import React, { useMemo, useState } from "react";
import { Board, MatchSnapshot, MatchState, Player } from "../types/game";

interface StudyPositionEditorProps {
  initialState: MatchState;
  onCancel: () => void;
  onPreview: (position: MatchState) => Promise<MatchSnapshot>;
  onSave: (validated: MatchSnapshot) => void;
}

const CUBE_VALUES = [1, 2, 4, 8, 16, 32, 64];

interface PositionDraftSnapshot { draft: MatchState; hasDice: boolean; }

function cloneState(state: MatchState): MatchState {
  return {
    ...state,
    score: [...state.score] as [number, number],
    dice: state.dice ? { ...state.dice } : null,
    board: {
      points: [...state.board.points],
      bar: [...state.board.bar] as [number, number],
      off: [...state.board.off] as [number, number],
    },
    cube: { ...state.cube },
    move_history: [...state.move_history],
  };
}

export const StudyPositionEditor: React.FC<StudyPositionEditorProps> = ({
  initialState,
  onCancel,
  onPreview,
  onSave,
}) => {
  const [draft, setDraft] = useState<MatchState>(() => cloneState(initialState));
  const [hasDice, setHasDice] = useState(Boolean(initialState.dice));
  const [preview, setPreview] = useState<MatchSnapshot | null>(null);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [undoStack, setUndoStack] = useState<PositionDraftSnapshot[]>([]);
  const [redoStack, setRedoStack] = useState<PositionDraftSnapshot[]>([]);

  const commitDraft = (update: (current: MatchState) => MatchState, nextHasDice = hasDice) => {
    const nextDraft = update(draft);
    if (JSON.stringify(nextDraft) === JSON.stringify(draft) && nextHasDice === hasDice) return;
    setUndoStack((stack) => [...stack, { draft: cloneState(draft), hasDice }].slice(-40));
    setRedoStack([]);
    setDraft(nextDraft);
    setHasDice(nextHasDice);
    setPreview(null);
    setError(null);
  };

  const undoDraft = () => {
    const previous = undoStack[undoStack.length - 1];
    if (!previous) return;
    setRedoStack((stack) => [...stack, { draft: cloneState(draft), hasDice }].slice(-40));
    setUndoStack((stack) => stack.slice(0, -1));
    setDraft(cloneState(previous.draft));
    setHasDice(previous.hasDice);
    setPreview(null);
    setError(null);
  };

  const redoDraft = () => {
    const next = redoStack[redoStack.length - 1];
    if (!next) return;
    setUndoStack((stack) => [...stack, { draft: cloneState(draft), hasDice }].slice(-40));
    setRedoStack((stack) => stack.slice(0, -1));
    setDraft(cloneState(next.draft));
    setHasDice(next.hasDice);
    setPreview(null);
    setError(null);
  };

  const totals = useMemo(() => {
    const whiteOnPoints = draft.board.points.reduce((sum, count) => sum + Math.max(0, count), 0);
    const blackOnPoints = draft.board.points.reduce((sum, count) => sum + Math.max(0, -count), 0);
    return {
      white: whiteOnPoints + draft.board.bar[0] + draft.board.off[0],
      black: blackOnPoints + draft.board.bar[1] + draft.board.off[1],
    };
  }, [draft.board]);

  const changeBoard = (update: (board: Board) => Board) => {
    commitDraft((current) => ({ ...current, board: update(current.board) }));
  };

  const updatePoint = (index: number, value: string) => {
    const parsed = value.trim() === "" ? 0 : Number(value);
    if (!Number.isInteger(parsed)) return;
    changeBoard((board) => {
      const points = [...board.points];
      points[index] = Math.max(-15, Math.min(15, parsed));
      return { ...board, points };
    });
  };

  const updateCounter = (kind: "bar" | "off", playerIndex: 0 | 1, value: string) => {
    const parsed = value.trim() === "" ? 0 : Number(value);
    if (!Number.isInteger(parsed)) return;
    changeBoard((board) => {
      const counters = [...board[kind]] as [number, number];
      counters[playerIndex] = Math.max(0, Math.min(15, parsed));
      return { ...board, [kind]: counters };
    });
  };

  const updateDice = (key: "d1" | "d2", value: string) => {
    const die = Number(value);
    if (!Number.isInteger(die) || die < 1 || die > 6) return;
    commitDraft((current) => ({
      ...current,
      dice: { d1: current.dice?.d1 ?? 1, d2: current.dice?.d2 ?? 1, [key]: die },
    }));
  };

  const preparePosition = (): MatchState => ({
    ...cloneState(draft),
    phase: hasDice ? "NeedMove" : "NeedRollOrDouble",
    dice: hasDice ? (draft.dice ?? { d1: 1, d2: 1 }) : null,
    move_history: [],
    turn_index: 0,
    game_number: 1,
    last_game_winner: null,
    resignation_offer: null,
  });

  const validatePosition = async () => {
    setBusy(true);
    setError(null);
    setPreview(null);
    try {
      const validated = await onPreview(preparePosition());
      setPreview(validated);
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : String(reason));
    } finally {
      setBusy(false);
    }
  };

  const setPlayer = (player: Player) => {
    commitDraft((current) => ({ ...current, turn: player }));
  };

  const setCubeOwner = (value: string) => {
    commitDraft((current) => ({
      ...current,
      cube: { ...current.cube, owner: value === "center" ? null : value as Player, offered_by: null },
    }));
  };

  const setCubeValue = (value: string) => {
    const cubeValue = Number(value);
    if (!CUBE_VALUES.includes(cubeValue)) return;
    commitDraft((current) => ({ ...current, cube: { ...current.cube, value: cubeValue, offered_by: null } }));
  };

  const playerLabel = (player: Player) => player === "White" ? "سفید" : "سیاه";

  return (
    <section className="study-position-editor" aria-label="ویرایشگر موقعیت مطالعه">
      <header className="study-position-editor-header">
        <div>
          <h3>ویرایش موقعیت آموزشی</h3>
          <p>مهره‌ها را در خانه‌ها، بار و خانهٔ خارج تنظیم کنید؛ موقعیت زندهٔ مسابقه تغییر نمی‌کند.</p>
        </div>
        <div className="study-position-editor-actions">
          <button type="button" className="btn-small" aria-label="واگرد تغییر موقعیت" onClick={undoDraft} disabled={busy || undoStack.length === 0}>واگرد</button>
          <button type="button" className="btn-small" aria-label="ازنو تغییر موقعیت" onClick={redoDraft} disabled={busy || redoStack.length === 0}>ازنو</button>
          <button type="button" className="btn-small" onClick={onCancel} disabled={busy}>انصراف</button>
        </div>
      </header>

      <div className="study-position-editor-meta">
        <label>
          نوبت حرکت
          <select disabled={busy} value={draft.turn} onChange={(event) => setPlayer(event.target.value as Player)}>
            <option value="White">سفید</option>
            <option value="Black">سیاه</option>
          </select>
        </label>
        <label>
          مقدار Cube
          <select disabled={busy} value={draft.cube.value} onChange={(event) => setCubeValue(event.target.value)}>
            {CUBE_VALUES.map((value) => <option key={value} value={value}>{value}</option>)}
          </select>
        </label>
        <label>
          مالک Cube
          <select disabled={busy} value={draft.cube.owner ?? "center"} onChange={(event) => setCubeOwner(event.target.value)}>
            <option value="center">وسط</option>
            <option value="White">سفید</option>
            <option value="Black">سیاه</option>
          </select>
        </label>
      </div>

      <label className="study-position-dice-toggle">
        <input type="checkbox" disabled={busy} checked={hasDice} onChange={(event) => commitDraft((current) => current, event.target.checked)} />
        تاس برای این موقعیت تعیین شده است
      </label>
      {hasDice && (
        <div className="study-position-editor-meta">
          <label>تاس اول
            <select disabled={busy} value={draft.dice?.d1 ?? 1} onChange={(event) => updateDice("d1", event.target.value)}>
              {[1, 2, 3, 4, 5, 6].map((value) => <option key={value}>{value}</option>)}
            </select>
          </label>
          <label>تاس دوم
            <select disabled={busy} value={draft.dice?.d2 ?? 1} onChange={(event) => updateDice("d2", event.target.value)}>
              {[1, 2, 3, 4, 5, 6].map((value) => <option key={value}>{value}</option>)}
            </select>
          </label>
        </div>
      )}

      <div className="study-position-counts">
        <span>مهره‌های سفید: <strong>{totals.white}/15</strong></span>
        <span>مهره‌های سیاه: <strong>{totals.black}/15</strong></span>
        <small>عدد مثبت = سفید؛ عدد منفی = سیاه</small>
      </div>

      <div className="study-position-counters">
        {(["bar", "off"] as const).map((kind) => (
          <fieldset key={kind} disabled={busy}>
            <legend>{kind === "bar" ? "مهره‌های بار" : "مهره‌های خارج‌شده"}</legend>
            {([0, 1] as const).map((playerIndex) => (
              <label key={playerIndex}>
                {playerLabel(playerIndex === 0 ? "White" : "Black")}
                <input
                  type="number"
                  disabled={busy}
                  min={0}
                  max={15}
                  step={1}
                  value={draft.board[kind][playerIndex]}
                  onChange={(event) => updateCounter(kind, playerIndex, event.target.value)}
                />
              </label>
            ))}
          </fieldset>
        ))}
      </div>

      <fieldset className="study-position-points" disabled={busy}>
        <legend>۲۴ خانهٔ تخته</legend>
        <div className="study-position-points-grid">
          {draft.board.points.map((count, index) => (
            <label key={index}>
              <span>خانهٔ {index + 1}</span>
              <input
                type="number"
                disabled={busy}
                min={-15}
                max={15}
                step={1}
                value={count}
                onChange={(event) => updatePoint(index, event.target.value)}
                aria-label={`تعداد مهره در خانهٔ ${index + 1}؛ مثبت سفید و منفی سیاه`}
              />
            </label>
          ))}
        </div>
      </fieldset>

      {error && <div className="alert alert-error" role="alert">{error}</div>}
      {preview && (
        <div className="study-position-valid" role="status">
          موقعیت معتبر است؛ هر دو بازیکن ۱۵ مهره دارند.
          {hasDice ? ` تعداد حرکت‌های قانونی: ${preview.legal_moves.length}` : " موقعیت برای شروع نوبت آماده است."}
        </div>
      )}

      <footer className="study-position-editor-actions">
        <button type="button" className="btn-primary" onClick={() => void validatePosition()} disabled={busy}>
          {busy ? "در حال اعتبارسنجی…" : "اعتبارسنجی موقعیت"}
        </button>
        <button type="button" className="btn-primary" onClick={() => preview && onSave(preview)} disabled={!preview || busy}>
          ذخیره به‌عنوان موقعیت مطالعه
        </button>
      </footer>
    </section>
  );
};
