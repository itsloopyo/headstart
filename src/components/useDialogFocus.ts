// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, type RefObject } from "react";

/** What Tab moves between inside a dialog. */
const STOPS = "button:not([disabled]), summary, input:not([disabled]), select:not([disabled])";

/**
 * The dialogs on screen, in the order they opened. One takes the keys: the last that paints
 * over the others (`over`), else the last.
 */
const openDialogs: { over: boolean }[] = [];

/**
 * Keyboard focus for a modal dialog: it starts on `first` (or the dialog while `first` is
 * disabled or missing) and again whenever `step` changes, Tab stays inside the dialog, Escape
 * calls `onEscape` unless it is null, and focus goes back where it was when the dialog closes.
 * While another dialog has opened over this one, the keys are that dialog's. `over` says this
 * dialog paints above the others, whichever opened last.
 */
export function useDialogFocus(
  dialog: RefObject<HTMLElement | null>,
  first: RefObject<HTMLElement | null>,
  step: unknown,
  onEscape: (() => void) | null,
  over = false,
) {
  const escape = useRef(onEscape);
  escape.current = onEscape;

  useEffect(() => {
    const before = document.activeElement;
    return () => {
      if (before instanceof HTMLElement) before.focus();
    };
  }, []);

  useEffect(() => {
    const f = first.current;
    (f && !(f instanceof HTMLButtonElement && f.disabled) ? f : dialog.current)?.focus();
  }, [step, dialog, first]);

  useEffect(() => {
    const me = { over };
    openDialogs.push(me);
    const key = (e: KeyboardEvent) => {
      const top = [...openDialogs].reverse();
      if ((top.find((d) => d.over) ?? top[0]) !== me) return;
      if (e.key === "Escape" && escape.current) escape.current();
      if (e.key === "Tab" && dialog.current) {
        const stops = [...dialog.current.querySelectorAll<HTMLElement>(STOPS)];
        if (stops.length === 0) return e.preventDefault();
        const at = stops.indexOf(document.activeElement as HTMLElement);
        const next = e.shiftKey ? (at <= 0 ? stops.length - 1 : at - 1) : at === stops.length - 1 ? 0 : at + 1;
        stops[next].focus();
        e.preventDefault();
      }
    };
    window.addEventListener("keydown", key);
    return () => {
      window.removeEventListener("keydown", key);
      openDialogs.splice(openDialogs.indexOf(me), 1);
    };
  }, [dialog, over]);
}
