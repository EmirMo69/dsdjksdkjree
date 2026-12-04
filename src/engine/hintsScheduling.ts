export function shouldDeferHintsUntilAiIdle(
  vsComputer: boolean,
  aiRunning: boolean,
  isAiThinking: boolean,
): boolean {
  return vsComputer && (aiRunning || isAiThinking);
}
