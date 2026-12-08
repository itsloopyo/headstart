// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import { recordKey, virtualKey } from "./hotkeys";

const keys = [
  { name: "Y", vk: 0x59 },
  { name: "End", vk: 0x23 },
];
const press = (keyCode: number, mods: Partial<{ ctrlKey: boolean; shiftKey: boolean; altKey: boolean; code: string; numLock: boolean }> = {}) => ({
  ctrlKey: false,
  shiftKey: false,
  altKey: false,
  keyCode,
  code: "",
  getModifierState: (key: string) => key === "NumLock" && (mods.numLock ?? true),
  ...mods,
});

describe("recordKey", () => {
  it("records Ctrl+Shift with Y as Ctrl+Shift+Y", () => {
    expect(recordKey(press(0x59, { ctrlKey: true, shiftKey: true }), keys)).toEqual({
      kind: "binding",
      binding: { modifiers: ["Ctrl", "Shift"], key: "Y" },
    });
  });

  it("records a bare key with no modifiers", () => {
    expect(recordKey(press(0x23), keys)).toEqual({ kind: "binding", binding: { modifiers: [], key: "End" } });
  });

  it("puts the modifiers in Ctrl, Shift, Alt order", () => {
    const got = recordKey(press(0x23, { altKey: true, ctrlKey: true }), keys);
    expect(got).toEqual({ kind: "binding", binding: { modifiers: ["Ctrl", "Alt"], key: "End" } });
  });

  it("refuses a key with no name", () => {
    expect(recordKey(press(0xba), keys)).toEqual({ kind: "unnamed" });
  });

  it("waits while only a modifier is down", () => {
    for (const vk of [0x10, 0x11, 0x12, 0xa0, 0xa5]) {
      expect(recordKey(press(vk, { ctrlKey: vk === 0x11 }), keys)).toEqual({ kind: "modifier" });
    }
  });

  // Chromium's keyCode is Windows' virtual-key code, which Cyrillic and Thai layouts leave A to Z
  // on the letter keys and 0 to 9 on the digits, and a Latin layout moves with its letters.
  it("takes the virtual key over where the key sits on the keyboard", () => {
    expect(recordKey(press(0x59, { code: "KeyY" }), keys)).toMatchObject({ kind: "binding", binding: { key: "Y" } });
    expect(virtualKey(press(0x46, { code: "KeyF" }))).toBe(0x46);
    expect(virtualKey(press(0x41, { code: "KeyQ" })), "A on AZERTY").toBe(0x41);
    expect(virtualKey(press(0x59, { code: "KeyZ" })), "Y on QWERTZ").toBe(0x59);
  });

  it("works out the key from where it sits while an input method has it", () => {
    const ime = (code: string, numLock = true) => virtualKey(press(229, { code, numLock }));
    expect(ime("KeyK")).toBe(0x4b);
    expect(ime("Digit1")).toBe(0x31);
    expect(ime("F9")).toBe(0x78);
    expect(ime("F24")).toBe(0x87);
    expect(ime("Numpad7")).toBe(0x67);
    expect(ime("NumpadDecimal")).toBe(0x6e);
    expect([ime("Numpad7", false), ime("Numpad1", false), ime("NumpadDecimal", false)]).toEqual([0x24, 0x23, 0x2e]);
    expect(ime("Space")).toBe(0x20);
    expect(ime("ArrowUp")).toBe(0x26);
    expect([ime("Semicolon"), ime("Backquote"), ime("Quote")]).toEqual([0xba, 0xc0, 0xde]);
    expect(recordKey(press(229, { code: "KeyY", ctrlKey: true }), keys)).toEqual({ kind: "binding", binding: { modifiers: ["Ctrl"], key: "Y" } });
    expect(recordKey(press(229, { code: "ShiftLeft", shiftKey: true }), keys)).toEqual({ kind: "modifier" });
  });

  it("records nothing for the keys that work an input method", () => {
    for (const code of ["Lang1", "Lang2", "KanaMode", "Convert", "NonConvert", "Unidentified", ""]) {
      expect(recordKey(press(229, { code }), keys), code).toEqual({ kind: "unnamed" });
    }
    for (const vk of [0x15, 0x19, 0x1c, 0x1d, 0xf3, 0xf4]) expect(recordKey(press(vk), keys)).toEqual({ kind: "unnamed" });
  });
});
