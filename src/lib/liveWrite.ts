// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

/** The shortest time between two writes while a control is dragged: about 30 a second. */
export const LIVE_WRITE_MS = 33;

/**
 * Hands a value that changes many times a second (a slider being dragged) to `send` as it
 * changes, so the game shows each step, without writing the file once per pixel: at most one
 * send every `LIVE_WRITE_MS`, never two at once, and the last value given is always sent once
 * the one before it has finished. A value equal to the last one sent is not sent again.
 */
export class LiveWriter<T> {
  private pending: { value: T } | null = null;
  private sent: { value: T } | null = null;
  private inFlight = false;
  private lastAt = -Infinity;
  private timer: ReturnType<typeof setTimeout> | null = null;
  private idle: (() => void)[] = [];

  constructor(
    private readonly send: (value: T) => unknown,
    private readonly now: () => number = () => Date.now(),
  ) {}

  /** A new value: sent now if the last send was long enough ago and has finished, else later. */
  push(value: T) {
    this.pending = { value };
    this.pump();
  }

  /** Whether a value is waiting or on its way. */
  get busy(): boolean {
    return this.inFlight || this.timer !== null || (this.pending !== null && !this.same(this.pending.value));
  }

  /** Runs `then` once nothing is waiting or on its way: at once if nothing is. */
  whenIdle(then: () => void) {
    if (!this.busy) then();
    else this.idle.push(then);
  }

  /** What the file holds now, as the control was told it from outside: a value equal to it is
   * not sent. */
  holds(value: T) {
    this.sent = { value };
  }

  /** For a control going away: the waiting value is sent at once, not after the usual gap (or as
   * soon as the send on its way finishes), and nothing waits on it any more. */
  finish() {
    if (this.timer !== null) clearTimeout(this.timer);
    this.timer = null;
    this.idle = [];
    this.lastAt = -Infinity;
    this.pump();
  }

  private same(value: T): boolean {
    return this.sent !== null && Object.is(this.sent.value, value);
  }

  private pump() {
    if (this.inFlight || this.timer !== null) return;
    if (this.pending === null || this.same(this.pending.value)) {
      this.pending = null;
      this.settle();
      return;
    }
    const wait = this.lastAt + LIVE_WRITE_MS - this.now();
    if (wait > 0) {
      this.timer = setTimeout(() => {
        this.timer = null;
        this.pump();
      }, wait);
      return;
    }
    const { value } = this.pending;
    this.pending = null;
    this.sent = { value };
    this.inFlight = true;
    this.lastAt = this.now();
    let result: unknown;
    try {
      result = this.send(value);
    } catch (e) {
      this.inFlight = false;
      this.sent = null;
      throw e;
    }
    void Promise.resolve(result)
      .catch(() => {
        // The caller shows its own failure; what was sent is not known to be in the file.
        this.sent = null;
      })
      .finally(() => {
        this.inFlight = false;
        this.pump();
      });
  }

  private settle() {
    const waiting = this.idle;
    this.idle = [];
    waiting.forEach((f) => f());
  }
}
