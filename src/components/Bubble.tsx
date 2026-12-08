// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { t } from "@/lib/i18n";
import type { TipState } from "@/lib/tips";
import { primaryButton } from "./buttons";

/** How far a bubble keeps from the window's edges, and its arrow from the bubble's. */
const MARGIN = 12;
const ARROW = 16;

/** A speech bubble out to the right of its parent element, which it points at. It is fixed, since
 * the rail scrolls and would cut it off, and moved up where it would leave the window. */
export function BubbleShell({ onEscape, children }: { onEscape: () => void; children: ReactNode }) {
  const bubble = useRef<HTMLDivElement>(null);
  const [at, setAt] = useState({ left: 0, top: 0, arrow: ARROW });
  useLayoutEffect(() => {
    const el = bubble.current!;
    const target = el.parentElement!;
    target.scrollIntoView?.({ block: "nearest" });
    const place = () => {
      const box = target.getBoundingClientRect();
      const height = el.offsetHeight;
      const top = Math.max(MARGIN, Math.min(box.top, window.innerHeight - MARGIN - height));
      const arrow = Math.max(ARROW, Math.min(box.top + Math.min(box.height / 2, ARROW + 6) - top, height - ARROW));
      setAt((had) => (had.left === box.right + 18 && had.top === top && had.arrow === arrow ? had : { left: box.right + 18, top, arrow }));
    };
    // What is above the target can move it without anything of its own changing.
    let frame = 0;
    const follow = () => {
      place();
      frame = requestAnimationFrame(follow);
    };
    follow();
    return () => cancelAnimationFrame(frame);
  }, []);
  return (
    <div
      ref={bubble}
      role="note"
      style={{ left: at.left, top: at.top }}
      onKeyDown={(e) => {
        if (e.key !== "Escape") return;
        // What the bubble points at may answer Escape too, and one press is one answer.
        e.stopPropagation();
        onEscape();
      }}
      className="enter-panel fixed z-30 !m-0 w-72 rounded-xl border border-action/60 bg-raised px-4 py-3 text-left shadow-xl shadow-black/40"
    >
      <span
        aria-hidden
        style={{ top: at.arrow - 6 }}
        className="absolute -left-[7px] h-3 w-3 rotate-45 border-b border-l border-action/60 bg-raised"
      />
      {children}
    </div>
  );
}

/** One of the bubbles the first time Headstart opens, with its place among them. */
export function Bubble({ id, tour, children }: { id: string; tour: TipState; children: ReactNode }) {
  const last = tour.step === tour.count;
  const primary = useRef<HTMLButtonElement>(null);
  // Next took away the button that had focus, so the bubble after takes it.
  useEffect(() => {
    if (tour.step > 1) primary.current?.focus();
  }, [tour.step]);
  return (
    <BubbleShell onEscape={tour.skip}>
      <p id={id} className="text-sm text-ink">
        {children}
      </p>
      <div className="mt-3 flex flex-wrap items-center justify-between gap-2">
        <span className="text-xs text-muted">
          {t("tip.step", { step: tour.step, total: tour.count })}
        </span>
        <div className="ml-auto flex items-center gap-2">
          {!last && (
            <button type="button" onClick={tour.skip} className="rounded-lg px-2 py-1 text-xs text-muted transition-colors hover:text-ink">
              {t("tip.skip")}
            </button>
          )}
          <button ref={primary} type="button" onClick={tour.next} className={primaryButton}>
            {last ? t("tip.done") : t("tip.next")}
          </button>
        </div>
      </div>
    </BubbleShell>
  );
}

/** The send-off: the bubble after the tour and the webcam question, which says what is left to do
 * before playing. */
export function SendOff({ line, onRead }: { line: string; onRead: () => void }) {
  const button = useRef<HTMLButtonElement>(null);
  // The bubble before it took the focused button away with it, so this one's button takes the
  // focus, but only while nothing else has it.
  useEffect(() => {
    if (document.activeElement === document.body) button.current?.focus();
  }, []);
  return (
    <BubbleShell onEscape={onRead}>
      <p role="status" className="text-sm text-ink">
        {line}
      </p>
      <div className="mt-3 flex justify-end">
        <button ref={button} type="button" onClick={onRead} className={primaryButton}>
          {t("tip.done")}
        </button>
      </div>
    </BubbleShell>
  );
}
