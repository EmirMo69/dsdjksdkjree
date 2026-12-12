export function isCurrentAiCancellation(requestId: number, currentRequestId: number): boolean {
  return requestId === currentRequestId;
}
