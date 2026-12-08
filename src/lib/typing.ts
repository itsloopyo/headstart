// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { ipc } from "./ipc";

/** Input types a key typed into is text, so Delete there edits rather than recenters. */
const TEXT_INPUTS = new Set(["text", "search", "number", "email", "password", "tel", "url"]);

/** Whether a key pressed with `el` focused is typed into it: a text field or a key recorder. */
export function isTyping(el: Element | null): boolean {
  if (!el) return false;
  if (el instanceof HTMLTextAreaElement) return true;
  if (el instanceof HTMLInputElement) return TEXT_INPUTS.has(el.type);
  return el.hasAttribute("data-records-keys");
}

/**
 * Tells Headstart whenever focus moves into or out of a field the recenter key is typed in. A
 * focusout names where focus goes next, so a move from one field to another sends nothing.
 * The window's focus reads the field afresh, since one removed while the window was away
 * leaves no focusout behind.
 */
export function watchTyping() {
  let last = isTyping(document.activeElement);
  void ipc.setTyping(last);
  const send = (now: boolean) => {
    if (now === last) return;
    last = now;
    void ipc.setTyping(now);
  };
  const focusin = (e: FocusEvent) => send(isTyping(e.target as Element));
  const focusout = (e: FocusEvent) => send(isTyping(e.relatedTarget as Element | null));
  const back = () => send(isTyping(document.activeElement));
  document.addEventListener("focusin", focusin);
  document.addEventListener("focusout", focusout);
  window.addEventListener("focus", back);
  return () => {
    document.removeEventListener("focusin", focusin);
    document.removeEventListener("focusout", focusout);
    window.removeEventListener("focus", back);
  };
}
