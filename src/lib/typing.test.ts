// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";

const setTyping = vi.fn(() => Promise.resolve());
vi.mock("./ipc", () => ({ ipc: { setTyping } }));

const { isTyping, watchTyping } = await import("./typing");

const make = (html: string) => {
  document.body.innerHTML = html;
  return document.body.firstElementChild as HTMLElement;
};

let stop = () => {};

afterEach(() => {
  stop();
  document.body.innerHTML = "";
  setTyping.mockClear();
});

describe("where the recenter key is typed rather than pressed", () => {
  it("is a text field or a key recorder, not a button, checkbox or slider", () => {
    expect(isTyping(make('<input type="text">'))).toBe(true);
    expect(isTyping(make('<input type="search">'))).toBe(true);
    expect(isTyping(make('<input type="number">'))).toBe(true);
    expect(isTyping(make("<textarea></textarea>"))).toBe(true);
    expect(isTyping(make('<button type="button" data-records-keys>Press</button>'))).toBe(true);
    expect(isTyping(make('<button type="button">Play</button>'))).toBe(false);
    expect(isTyping(make('<input type="checkbox">'))).toBe(false);
    expect(isTyping(make('<input type="range">'))).toBe(false);
    expect(isTyping(null)).toBe(false);
  });

  it("tells HeadStart where focus starts and each time it moves into a field or out of one", () => {
    document.body.innerHTML = '<input type="search"><input type="text"><button type="button">Play</button>';
    const [search, text] = document.querySelectorAll("input");
    const button = document.querySelector("button")!;
    stop = watchTyping();
    search.focus();
    text.focus();
    button.focus();
    button.blur();
    expect(setTyping.mock.calls).toEqual([[false], [true], [false]]);
  });

  it("reads the field afresh when the window comes back, after one went while it was away", () => {
    document.body.innerHTML = '<button type="button" data-records-keys>Press</button>';
    stop = watchTyping();
    document.querySelector("button")!.focus();
    document.body.innerHTML = "";
    window.dispatchEvent(new FocusEvent("focus"));
    expect(setTyping.mock.calls).toEqual([[false], [true], [false]]);
  });
});
