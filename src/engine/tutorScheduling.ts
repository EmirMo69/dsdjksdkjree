/** Queue Tutor feedback when the next live turn belongs to the computer or its worker is busy. */
export function shouldQueuePostMoveTutorAnalysis(
  nextTurnIsComputer: boolean,
  aiRunning: boolean,
  isAiThinking: boolean,
): boolean {
  return nextTurnIsComputer || aiRunning || isAiThinking;
}
