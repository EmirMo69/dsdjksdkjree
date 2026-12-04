import React, { useMemo, useState } from "react";
import { Board } from "./Board";
import { getPracticeSessionCards } from "../engine/practice";
import type { PracticeAnswer, PracticeCard } from "../engine/practice";
import type { CubeState, TurnPhase } from "../types/game";

interface PracticePanelProps {
  cards: PracticeCard[];
  onAnswer: (card: PracticeCard, selectedAction: string) => PracticeAnswer;
  onClose: () => void;
}

function pipCount(board: PracticeCard["board"], player: "White" | "Black"): number {
  const index = player === "White" ? 0 : 1;
  let total = board.bar[index] * 25;
  for (let point = 1; point <= 24; point++) {
    const boardIndex = player === "White" ? point - 1 : 24 - point;
    const count = player === "White" ? board.points[boardIndex] : -board.points[boardIndex];
    if (count > 0) total += count * point;
  }
  return total;
}

function getCube(card: PracticeCard): CubeState {
  return card.cubeContext?.cube ?? { value: 1, owner: null, offered_by: null };
}

export const PracticePanel: React.FC<PracticePanelProps> = ({ cards, onAnswer, onClose }) => {
  const [index, setIndex] = useState(0);
  const [answer, setAnswer] = useState<PracticeAnswer | null>(null);
  const [results, setResults] = useState<boolean[]>([]);
  const [sessionSize, setSessionSize] = useState<5 | 10 | 25 | 50>(10);
  const [kindFilter, setKindFilter] = useState<"all" | "checker" | "cube">("all");
  const sessionCards = useMemo(
    () => getPracticeSessionCards(cards, kindFilter, sessionSize),
    [cards, kindFilter, sessionSize],
  );
  const card = sessionCards[index];
  const options = useMemo(() => {
    if (!card) return [];
    return [...new Set([card.bestAction, card.playedAction])].sort((a, b) => {
      const hash = (value: string) => value.split("").reduce((sum, char) => sum + char.charCodeAt(0), 0);
      return hash(a) - hash(b);
    });
  }, [card]);

  if (sessionCards.length > 0 && index >= sessionCards.length) {
    return (
      <div className="settings-backdrop" role="dialog" aria-modal="true" dir="rtl">
        <section className="settings-modal panel study-practice-modal">
          <div className="settings-modal-header">
            <h2>نتیجهٔ تمرین</h2>
            <button type="button" className="btn-small" onClick={onClose}>بستن</button>
          </div>
          <div className="practice-score">
            <strong>{results.filter(Boolean).length} از {results.length}</strong>
            <span>پاسخ درست</span>
          </div>
          <p>پاسخ‌های اشتباه برای مرور فردا به صف تمرین بازمی‌گردند.</p>
          <button type="button" className="btn-primary" onClick={onClose}>تمام</button>
        </section>
      </div>
    );
  }
  if (sessionCards.length === 0 || !card) {
    return (
      <div className="settings-backdrop" role="dialog" aria-modal="true" dir="rtl">
        <section className="settings-modal panel study-practice-modal">
          <div className="settings-modal-header">
            <h2>تمرین اشتباهات</h2>
            <button type="button" className="btn-small" onClick={onClose}>بستن</button>
          </div>
          <p>برای این دسته سؤال سررسیدشده‌ای وجود ندارد. دستهٔ دیگری را انتخاب کن یا پس از تحلیل یک دست، سؤال تازه بساز.</p>
          <div className="practice-session-controls">
            <label><span>تعداد سؤال</span>
              <select value={sessionSize} onChange={(event) => setSessionSize(Number(event.target.value) as 5 | 10 | 25 | 50)}>
                <option value={5}>۵ سؤال</option><option value={10}>۱۰ سؤال</option>
                <option value={25}>۲۵ سؤال</option><option value={50}>۵۰ سؤال</option>
              </select>
            </label>
            <label><span>نوع تمرین</span>
              <select value={kindFilter} onChange={(event) => setKindFilter(event.target.value as "all" | "checker" | "cube")}>
                <option value="all">همهٔ اشتباهات</option><option value="checker">حرکت مهره</option>
                <option value="cube">تصمیم مکعب</option>
              </select>
            </label>
          </div>
        </section>
      </div>
    );
  }

  const phase: TurnPhase = card.kind === "checker" ? "NeedMove" : "NeedRollOrDouble";
  const score: [number, number] = card.cubeContext?.score ?? [0, 0];
  const targetScore = card.cubeContext?.target_score ?? 0;

  const choose = (selected: string) => {
    if (answer) return;
    const result = onAnswer(card, selected);
    setAnswer(result);
    setResults((current) => [...current, result.correct]);
  };

  const next = () => {
    setAnswer(null);
    setIndex((current) => current + 1);
  };

  return (
    <div className="settings-backdrop" role="dialog" aria-modal="true" aria-label="Practice session" dir="rtl">
      <section className="settings-modal panel study-practice-modal">
        <div className="settings-modal-header">
          <div>
            <h2>تمرین اشتباهات</h2>
            <small>سؤال {index + 1} از {sessionCards.length} · {card.kind === "checker" ? "حرکت مهره" : "تصمیم مکعب"}</small>
          </div>
          <button type="button" className="btn-small" onClick={onClose}>پایان نشست</button>
        </div>

        <div className="practice-session-controls">
          <label>
            <span>تعداد سؤال</span>
            <select value={sessionSize} onChange={(event) => {
              setSessionSize(Number(event.target.value) as 5 | 10 | 25 | 50);
              setIndex(0); setAnswer(null); setResults([]);
            }}>
              <option value={5}>۵ سؤال</option><option value={10}>۱۰ سؤال</option>
              <option value={25}>۲۵ سؤال</option><option value={50}>۵۰ سؤال</option>
            </select>
          </label>
          <label>
            <span>نوع تمرین</span>
            <select value={kindFilter} onChange={(event) => {
              setKindFilter(event.target.value as "all" | "checker" | "cube");
              setIndex(0); setAnswer(null); setResults([]);
            }}>
              <option value="all">همهٔ اشتباهات</option>
              <option value="checker">حرکت مهره</option>
              <option value="cube">تصمیم مکعب</option>
            </select>
          </label>
        </div>
        <div className="practice-progress"><span style={{ width: `${((index + 1) / sessionCards.length) * 100}%` }} /></div>
        <div className="practice-question-meta">
          <span>{card.player === "White" ? "نوبت سفید" : "نوبت سیاه"}</span>
          <span>دست {card.gameNumber} · نوبت {card.turnIndex}</span>
          {card.dice && <strong>تاس: {card.dice.d1}–{card.dice.d2}</strong>}
        </div>

        <div className="practice-board">
          <Board
            matchId={card.sourceMatchId}
            board={card.board}
            turn={card.player}
            phase={phase}
            dice={card.dice}
            cube={getCube(card)}
            canDouble={false}
            beaverAllowed={false}
            pipWhite={pipCount(card.board, "White")}
            pipBlack={pipCount(card.board, "Black")}
            legalMoves={[]}
            interactiveTurn={false}
            score={score}
            targetScore={targetScore}
            vsComputer={false}
            onPlayMove={() => false}
            onChangeDice={() => {}}
            onRollDice={() => {}}
            onOfferDouble={() => {}}
            onRespondDouble={() => {}}
            onRespondBeaver={() => {}}
          />
        </div>

        <h3 className="practice-prompt">
          {card.kind === "checker" ? "در این موقعیت کدام حرکت را انتخاب می‌کنی؟" : "کدام تصمیم دربارهٔ مکعب درست‌تر است؟"}
        </h3>
        <div className="practice-options">
          {options.map((option, optionIndex) => (
            <button
              type="button"
              key={option}
              disabled={Boolean(answer)}
              className={answer && option === card.bestAction ? "practice-option practice-option-correct" : "practice-option"}
              onClick={() => choose(option)}
            >
              <span>{optionIndex + 1}</span>{option}
            </button>
          ))}
        </div>

        {answer && (
          <div className={answer.correct ? "practice-feedback practice-feedback-correct" : "practice-feedback practice-feedback-wrong"}>
            <strong>{answer.correct ? "درست بود" : "این انتخاب بهترین پاسخ نبود"}</strong>
            <div>حرکت برتر: {card.bestAction}</div>
            <div>انتخاب ثبت‌شده در بازی: {card.playedAction}</div>
            <div>هزینهٔ تصمیم در تحلیل: {card.equityLoss.toFixed(3)} · {card.errorClass}</div>
            <div>{answer.masteredNow ? "این کارت به مرحلهٔ تسلط رسید." : `مرور بعدی: ${new Date(answer.nextDueAt).toLocaleDateString("fa-IR")}`}</div>
          </div>
        )}

        <div className="practice-footer">
          <span>پاسخ درست در این نشست: {results.filter(Boolean).length} / {results.length}</span>
          {answer && (
            <button type="button" className="btn-primary" onClick={next}>
              {index + 1 === sessionCards.length ? "دیدن نتیجه" : "سؤال بعدی"}
            </button>
          )}
          {index >= sessionCards.length && <button type="button" onClick={onClose}>بستن</button>}
        </div>
      </section>
    </div>
  );
};
