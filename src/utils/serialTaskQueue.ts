export function createSerialTaskQueue() {
  let tail: Promise<void> = Promise.resolve();

  return function enqueue<T>(task: () => Promise<T>): Promise<T> {
    const result = tail.then(task, task);
    // A failed task must not prevent later saves from running.
    tail = result.then(() => undefined, () => undefined);
    return result;
  };
}
