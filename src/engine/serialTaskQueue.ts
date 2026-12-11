/** Serializes access to a stateful engine that can run only one model at a time. */
export class SerialTaskQueue {
  private tail: Promise<void> = Promise.resolve();

  run<T>(task: () => Promise<T>): Promise<T> {
    const result = this.tail.then(task);
    // A failed task rejects its own caller but must not poison later work.
    this.tail = result.then(() => undefined, () => undefined);
    return result;
  }
}
