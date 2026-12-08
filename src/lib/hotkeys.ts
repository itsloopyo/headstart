// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { Binding, KeyInfo } from "./ipc";
import { MODIFIERS } from "./options";

/** Shift, Ctrl and Alt, and their left and right keys. */
const MODIFIER_VKS = new Set([0x10, 0x11, 0x12, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5]);

/** `keyCode` while an input method (Chinese, Japanese, Korean) has the key. */
const VK_PROCESSKEY = 229;

/** Windows virtual-key codes by physical key, the keys that differ between layouts as on the US
 * one. Letters, digits, F keys and the numpad's digits are worked out instead. */
const VK_OF_CODE: Record<string, number> = {
  Backspace: 0x08,
  Tab: 0x09,
  Enter: 0x0d,
  NumpadEnter: 0x0d,
  ShiftLeft: 0x10,
  ShiftRight: 0x10,
  ControlLeft: 0x11,
  ControlRight: 0x11,
  AltLeft: 0x12,
  AltRight: 0x12,
  Pause: 0x13,
  CapsLock: 0x14,
  Escape: 0x1b,
  Space: 0x20,
  PageUp: 0x21,
  PageDown: 0x22,
  End: 0x23,
  Home: 0x24,
  ArrowLeft: 0x25,
  ArrowUp: 0x26,
  ArrowRight: 0x27,
  ArrowDown: 0x28,
  PrintScreen: 0x2c,
  Insert: 0x2d,
  Delete: 0x2e,
  MetaLeft: 0x5b,
  MetaRight: 0x5c,
  ContextMenu: 0x5d,
  NumpadMultiply: 0x6a,
  NumpadAdd: 0x6b,
  NumpadSubtract: 0x6d,
  NumpadDecimal: 0x6e,
  NumpadDivide: 0x6f,
  NumLock: 0x90,
  ScrollLock: 0x91,
  Semicolon: 0xba,
  Equal: 0xbb,
  Comma: 0xbc,
  Minus: 0xbd,
  Period: 0xbe,
  Slash: 0xbf,
  Backquote: 0xc0,
  BracketLeft: 0xdb,
  Backslash: 0xdc,
  BracketRight: 0xdd,
  Quote: 0xde,
  IntlBackslash: 0xe2,
};

/** What the numpad's keys are with Num Lock off, 0 to 9 and then the point. 5 is Clear. */
const NUMPAD_OFF = [0x2d, 0x23, 0x28, 0x22, 0x25, 0x0c, 0x27, 0x24, 0x26, 0x21, 0x2e];

interface Press {
  ctrlKey: boolean;
  shiftKey: boolean;
  altKey: boolean;
  keyCode: number;
  code: string;
  getModifierState(key: string): boolean;
}

/**
 * The Windows virtual-key code of a key press, which is what games read. WebView2 gives it as
 * `keyCode`, on every layout: a Cyrillic or Thai letter key has the Latin letter's code, and AZERTY's A
 * key is A. While an input method has the key, `keyCode` says only that, and the physical key
 * tells instead, as it does where `keyCode` is 0. Null for a key with none, such as the ones that turn an input method on and off.
 */
export function virtualKey(press: Press): number | null {
  const { keyCode, code } = press;
  if (keyCode !== VK_PROCESSKEY && keyCode !== 0) return keyCode;
  const letter = /^Key([A-Z])$/.exec(code) ?? /^Digit(\d)$/.exec(code);
  if (letter) return letter[1].charCodeAt(0);
  const f = /^F(\d+)$/.exec(code);
  if (f) return 0x6f + Number(f[1]);
  const pad = /^Numpad(\d)$/.exec(code);
  if ((pad || code === "NumpadDecimal") && !press.getModifierState("NumLock")) return NUMPAD_OFF[pad ? Number(pad[1]) : 10];
  if (pad) return 0x60 + Number(pad[1]);
  return VK_OF_CODE[code] ?? null;
}

type Recorded = { kind: "binding"; binding: Binding } | { kind: "modifier" } | { kind: "unnamed" };

/** The binding a key press records. A modifier pressed alone records nothing yet. */
export function recordKey(press: Press, keys: KeyInfo[]): Recorded {
  const vk = virtualKey(press);
  if (vk !== null && MODIFIER_VKS.has(vk)) return { kind: "modifier" };
  const key = keys.find((k) => k.vk === vk);
  if (!key) return { kind: "unnamed" };
  const held = { Ctrl: press.ctrlKey, Shift: press.shiftKey, Alt: press.altKey };
  return { kind: "binding", binding: { modifiers: MODIFIERS.filter((m) => held[m]), key: key.name } };
}
