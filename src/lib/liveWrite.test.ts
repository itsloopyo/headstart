// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { LIVE_WRITE_MS, LiveWriter } from "./liveWrite";

beforeEach(() => {
  vi.useFakeTimers();
});
afterEach(() => {
  vi.useRealTimers();
});

describe("LiveWriter", () => {
  it("sends a drag of 300 steps a second about 30 times a second, ending on the last step", async () => {
    const sent: number[] = [];
    const w = new LiveWriter<number>((v) => {
      sent.push(v);
      return Promise.resolve();
    });
    for (let i = 1; i <= 300; i++) {
      w.push(i);
      await vi.advanceTimersByTimeAsync(1000 / 300);
    }
    await vi.advanceTimersByTimeAsync(LIVE_WRITE_MS);
    expect(sent.at(-1)).toBe(300);
    expect(sent.length).toBeGreaterThanOrEqual(25);
    expect(sent.length).toBeLessThanOrEqual(32);
    expect(w.busy).toBe(false);
  });

  it("holds the next value back until the send before it has finished, then sends only the newest", async () => {
    const finishers: (() => void)[] = [];
    const sent: number[] = [];
    const w = new LiveWriter<number>((v) => {
      sent.push(v);
      return new Promise<void>((resolve) => finishers.push(resolve));
    });
    w.push(1);
    await vi.advanceTimersByTimeAsync(200);
    w.push(2);
    w.push(3);
    await vi.advanceTimersByTimeAsync(200);
    expect(sent).toEqual([1]);
    finishers[0]();
    await vi.advanceTimersByTimeAsync(0);
    expect(sent).toEqual([1, 3]);
  });

  it("does not send a value equal to the one the file holds, and tells when it is idle", async () => {
    const sent: number[] = [];
    const w = new LiveWriter<number>((v) => void sent.push(v));
    w.holds(5);
    w.push(5);
    const idle = vi.fn();
    w.whenIdle(idle);
    expect(idle).toHaveBeenCalledTimes(1);
    w.push(6);
    w.push(7);
    const later = vi.fn();
    w.whenIdle(later);
    expect(later).not.toHaveBeenCalled();
    await vi.advanceTimersByTimeAsync(LIVE_WRITE_MS + 1);
    expect(sent).toEqual([6, 7]);
    expect(later).toHaveBeenCalledTimes(1);
  });

  it("sends a value again after a send that failed", async () => {
    const sent: number[] = [];
    const w = new LiveWriter<number>((v) => {
      sent.push(v);
      return Promise.reject(new Error("refused"));
    });
    w.push(4);
    await vi.advanceTimersByTimeAsync(LIVE_WRITE_MS + 1);
    w.push(4);
    await vi.advanceTimersByTimeAsync(LIVE_WRITE_MS + 1);
    expect(sent).toEqual([4, 4]);
  });

  it("sends the value still waiting at once when the control goes away, without waiting the gap", async () => {
    const sent: number[] = [];
    const w = new LiveWriter<number>((v) => {
      sent.push(v);
      return Promise.resolve();
    });
    const later = vi.fn();
    w.push(1);
    await vi.advanceTimersByTimeAsync(5);
    w.push(2);
    w.whenIdle(later);
    w.finish();
    await vi.advanceTimersByTimeAsync(0);
    expect(sent).toEqual([1, 2]);
    expect(later).not.toHaveBeenCalled();
  });

  it("sends the value still waiting once the send on its way finishes, when the control goes away", async () => {
    const finishers: (() => void)[] = [];
    const sent: number[] = [];
    const w = new LiveWriter<number>((v) => {
      sent.push(v);
      return new Promise<void>((resolve) => finishers.push(resolve));
    });
    w.push(1);
    w.push(2);
    w.finish();
    expect(sent).toEqual([1]);
    finishers[0]();
    await vi.advanceTimersByTimeAsync(0);
    expect(sent).toEqual([1, 2]);
  });
});
