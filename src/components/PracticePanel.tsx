import React, { useEffect, useMemo, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { Board } from "./Board";
import { getPracticeChoices, getPracticeErrorLabel, type PracticeAnswer, type PracticeCard } from "../engine/practice";
import type { CheckerStep, CubeState, MatchSnapshot, TurnPhase } from "../types/game";

interface PracticePanelProps {
  cards: PracticeCard[];
  onAnswer: (card: PracticeCard, selectedAction: string) => PracticeAnswer;
  onReplayPosition: (card: PracticeCard) => void;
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

function sameBoard(a: MatchSnapshot["state"]["board"], b: MatchSnapshot["state"]["board"]): boolean {
  return a.points.length === b.points.length &&
    a.points.every((value, index) => value === b.points[index]) &&
    a.bar[0] === b.bar[0] && a.bar[1] === b.bar[1] &&
    a.off[0] === b.off[0] && a.off[1] === b.off[1];
}

export const PracticePanel: React.FC<PracticePanelProps> = ({ cards, onAnswer, onReplayPosition, onClose }) => {
  const [index, setIndex] = useState(0);
  const [answer, setAnswer] = useState<PracticeAnswer | null>(null);
  const [results, setResults] = useState<boolean[]>([]);
  const [practiceSnapshot, setPracticeSnapshot] = useState<MatchSnapshot | null>(null);
  const [loadingPosition, setLoadingPosition] = useState(false);
  const [practiceError, setPracticeError] = useState<string | null>(null);
  const [applyingMove, setApplyingMove] = useState(false);
  const card = cards[index];

  const options = useMemo(() => {
    if (!card) return [];
    return getPracticeChoices(card);
  }, [card]);

  useEffect(() => {
    let cancelled = false;
    setPracticeSnapshot(null);
    setPracticeError(null);
    if (!card || card.kind !== "checker" || !card.positionState || !card.bestSteps?.length) {
      setLoadingPosition(false);
      return () => { cancelled = true; };
    }
    setLoadingPosition(true);
    invoke<MatchSnapshot>("get_practice_snapshot", { position: card.positionState })
      .then((snapshot) => { if (!cancelled) setPracticeSnapshot(snapshot); })
      .catch((error) => { if (!cancelled) setPracticeError(String(error)); })
      .finally(() => { if (!cancelled) setLoadingPosition(false); });
    return () => { cancelled = true; };
  }, [card?.id]);

  const choose = (selected: string) => {
    if (answer || !card) return;
    const result = onAnswer(card, selected);
    setAnswer(result);
    setResults((current) => [...current, result.correct]);
  };

  const applyPracticeMove = async (steps: CheckerStep[]): Promise<boolean> => {
    if (!card?.positionState || !practiceSnapshot || answer || applyingMove) return false;
    setApplyingMove(true);
    setPracticeError(null);
    try {
      // Resolve both sequences independently against the same immutable starting
      // position. This accepts equivalent legal step orders (notably doubles)
      // while grading the resulting board, never the move notation.
      const [nextSnapshot, bestSnapshot] = await Promise.all([
        invoke<MatchSnapshot>("apply_transcribe_move", {
          positionBefore: practiceSnapshot.state,
          steps,
        }),
        invoke<MatchSnapshot>("apply_transcribe_move", {
          positionBefore: card.positionState,
          steps: card.bestSteps!,
        }),
      ]);
      const isBestMove = sameBoard(bestSnapshot.state.board, nextSnapshot.state.board);
      setPracticeSnapshot(nextSnapshot);
      choose(isBestMove ? card.bestAction : card.playedAction);
      return true;
    } catch (error) {
      setPracticeError(String(error));
      return false;
    } finally {
      setApplyingMove(false);
    }
  };

  const next = () => {
    setAnswer(null);
    setPracticeSnapshot(null);
    setPracticeError(null);
    setIndex((current) => current + 1);
  };

  if (index >= cards.length) {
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
          <p>پاسخ‌های اشتباه برای مرور بعدی در صف تمرین باقی می‌مانند.</p>
          <button type="button" className="btn-primary" onClick={onClose}>تمام</button>
        </section>
      </div>
    );
  }

  if (!card) {
    return (
      <div className="settings-backdrop" role="dialog" aria-modal="true" dir="rtl">
        <section className="settings-modal panel study-practice-modal">
          <div className="settings-modal-header">
            <h2>تمرین اشتباهات</h2>
            <button type="button" className="btn-small" onClick={onClose}>بستن</button>
          </div>
          <p>برای این نشست، سؤال آماده‌ای وجود ندارد. ابتدا یک دست را تحلیل کن و سؤال‌های اشتباهاتش را بساز.</p>
        </section>
      </div>
    );
  }

  const phase: TurnPhase = card.kind === "checker" ? "NeedMove" : "NeedRollOrDouble";
  const score: [number, number] = card.cubeContext?.score ?? [0, 0];
  const targetScore = card.cubeContext?.target_score ?? 0;
  const hasInteractivePosition = card.kind === "checker" && Boolean(card.positionState && card.bestSteps?.length);

  return (
    <div className="settings-backdrop" role="dialog" aria-modal="true" aria-label="Practice session" dir="rtl">
      <section className="settings-modal panel study-practice-modal">
        <div className="settings-modal-header">
          <div>
            <h2>تمرین اشتباهات</h2>
            <small>سؤال {index + 1} از {cards.length} · {card.kind === "checker" ? "حرکت مهره" : "تصمیم مکعب"}</small>
          </div>
          <button type="button" className="btn-small" onClick={onClose}>پایان نشست</button>
        </div>

        <div className="practice-progress"><span style={{ width: `${((index + 1) / cards.length) * 100}%` }} /></div>
        <div className="practice-question-meta">
          <span>{card.player === "White" ? "نوبت سفید" : "نوبت سیاه"}</span>
          <span>دست {card.gameNumber} · نوبت {card.turnIndex}</span>
          {card.dice && <strong>تاس: {card.dice.d1}–{card.dice.d2}</strong>}
        </div>

        <div className="practice-board">
          {hasInteractivePosition && loadingPosition && !practiceSnapshot ? (
            <p>در حال آماده‌سازی موقعیت مستقل تمرین…</p>
          ) : hasInteractivePosition && practiceSnapshot ? (
              <Board
                matchId={`practice-${card.id}`}
                board={practiceSnapshot.state.board}
                turn={practiceSnapshot.state.turn}
                phase={practiceSnapshot.state.phase}
                dice={practiceSnapshot.state.dice}
                cube={practiceSnapshot.state.cube}
                canDouble={false}
                beaverAllowed={false}
                pipWhite={practiceSnapshot.pip_white}
                pipBlack={practiceSnapshot.pip_black}
                legalMoves={practiceSnapshot.legal_moves}
                bestArrowSteps={null}
                interactiveTurn={!answer && !applyingMove && practiceSnapshot.state.phase === "NeedMove"}
                score={practiceSnapshot.state.score}
                targetScore={practiceSnapshot.state.target_score}
                vsComputer={false}
                onPlayMove={applyPracticeMove}
                onRollDice={() => {}}
                onOfferDouble={() => {}}
                onRespondDouble={() => {}}
                onRespondBeaver={() => {}}
              />
          ) : (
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
              bestArrowSteps={answer && card.kind === "checker" ? card.bestSteps ?? null : null}
              interactiveTurn={false}
              score={score}
              targetScore={targetScore}
              vsComputer={false}
              onPlayMove={() => false}
              onRollDice={() => {}}
              onOfferDouble={() => {}}
              onRespondDouble={() => {}}
              onRespondBeaver={() => {}}
            />
          )}
        </div>

        {practiceError && <p className="alert alert-warn" role="alert">{practiceError}</p>}
        <h3 className="practice-prompt">
          {hasInteractivePosition && (loadingPosition || practiceSnapshot)
            ? "حرکت درست را مستقیماً روی تخته انجام بده."
            : card.kind === "checker" ? "بهترین حرکت کدام است؟" : "کدام تصمیم دربارهٔ مکعب درست‌تر است؟"}
        </h3>
        {hasInteractivePosition && (loadingPosition || practiceSnapshot) ? (
          practiceSnapshot && !answer ? (
            <p className="practice-instruction">مهره‌ها را جابه‌جا کن و حرکت کامل را ثبت کن؛ این تخته از بازی اصلی مستقل است.</p>
          ) : null
        ) : (
          <div className="practice-options">
            {options.map((option, optionIndex) => (
              <button
                type="button"
                key={option.action}
                disabled={Boolean(answer)}
                className={answer && option.action === card.bestAction ? "practice-option practice-option-correct" : "practice-option"}
                onClick={() => choose(option.action)}
              >
                <span>{optionIndex + 1}</span><bdi dir="ltr">{option.action}</bdi>
              </button>
            ))}
          </div>
        )}

        {answer && (
          <div
            className={answer.correct ? "practice-feedback practice-feedback-correct" : "practice-feedback practice-feedback-wrong"}
            role="status"
            aria-live="polite"
          >
            <strong>{answer.correct ? "انتخاب درست بود" : "این حرکت بهترین انتخاب نبود"}</strong>
            <span className={`practice-error-label practice-error-${card.errorClass.toLowerCase()}`}>
              {getPracticeErrorLabel(card.errorClass)}
            </span>
            <p className="practice-explanation">
              {card.explanationFa || `این تصمیم در تحلیل موتور در دستهٔ «${getPracticeErrorLabel(card.errorClass)}» قرار گرفته است. حرکت برتر را با انتخاب ثبت‌شده مقایسه کن.`}
            </p>
            <div><strong>حرکت برتر:</strong> <bdi dir="ltr">{card.bestAction}</bdi></div>
            <div className="practice-answer-options"><strong>هزینهٔ همهٔ گزینه‌ها:</strong>{options.map((option) => (
              <div key={option.action}>
                <bdi dir="ltr">{option.action}</bdi>
                <span>{option.action === card.bestAction ? "بهترین" : `افت Equity: ${option.equityLoss.toFixed(3)}`}</span>
                {option.action === card.playedAction && <small>حرکت ثبت‌شده در بازی</small>}
              </div>
            ))}</div>
            {card.kind === "checker" && card.bestSteps?.length ? (
              <div>مسیر حرکت برتر روی تختهٔ تمرین قابل مشاهده است.</div>
            ) : null}
            <details className="practice-technical-details">
              <summary>جزئیات فنی تحلیل</summary>
              <div><strong>انتخاب ثبت‌شده در بازی:</strong> <bdi dir="ltr">{card.playedAction}</bdi></div>
              <div><strong>افت Equity:</strong> <bdi dir="ltr">{card.equityLoss.toFixed(3)}</bdi></div>
            </details>
            <div>{answer.masteredNow ? "این کارت به مرحلهٔ تسلط رسید." : `مرور بعدی: ${new Date(answer.nextDueAt).toLocaleDateString("fa-IR")}`}</div>
            <button type="button" className="btn-small" onClick={() => onReplayPosition(card)}>
              نمایش موقعیت در صفحهٔ بازی
            </button>
          </div>
        )}

        <div className="practice-footer">
          <span>پاسخ درست در این نشست: {results.filter(Boolean).length} / {results.length}</span>
          {answer && (
            <button type="button" className="btn-primary" onClick={next}>
              {index + 1 === cards.length ? "دیدن نتیجه" : "سؤال بعدی"}
            </button>
          )}
        </div>
      </section>
    </div>
  );
};
