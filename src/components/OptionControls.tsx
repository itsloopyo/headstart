// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState, type ReactNode, type SelectHTMLAttributes } from "react";
import { ChevronDown, TriangleAlert } from "lucide-react";
import { Said, num, numTyped, parseNumber, t, type Key, type Told } from "@/lib/i18n";
import type { Outcome } from "@/lib/ipc";
import { LiveWriter } from "@/lib/liveWrite";
import { Failed } from "./Failed";

/** `lead` is the sentence that says what could not be done, where `text` only says why. */
export type Notice = { tone: "done" | "problem"; text: Told; lead?: Key };

/** What to tell the player after a write to Defaults.ini or a game's own settings file. */
export function outcomeNotice(outcome: Outcome, file: "defaults" | "game"): Notice {
  switch (outcome.kind) {
    case "written":
      return { tone: "done", text: { key: `control.saved.${file}` } };
    case "changed":
      return { tone: "problem", text: { key: `control.changed.${file}` } };
    case "refused":
    case "failed":
      return { tone: "problem", lead: `control.not_saved.${file}`, text: outcome.message };
  }
}

export function NoticeLine({ notice }: { notice: Notice }) {
  return notice.tone === "problem" ? (
    <Problem>{notice.lead ? <Failed lead={notice.lead} why={notice.text} /> : <Said msg={notice.text} />}</Problem>
  ) : (
    <p role="status" className="text-sm text-good">
      <Said msg={notice.text} />
    </p>
  );
}

export function Problem({ children }: { children: ReactNode }) {
  return (
    <div role="alert" className="selectable flex gap-3 rounded-xl border border-fault/40 bg-fault/10 px-4 py-3 text-sm text-ink">
      <TriangleAlert className="mt-0.5 h-4 w-4 flex-none text-fault" aria-hidden />
      <div className="min-w-0 space-y-2">{children}</div>
    </div>
  );
}

/** Removes a setting the player set, so it takes its default again. */
export function ResetButton({ label, disabled, onReset }: { label: string; disabled?: boolean; onReset: () => void }) {
  return (
    <button type="button" disabled={disabled} onClick={onReset} aria-label={t("control.reset_named", { label })} className="whitespace-nowrap rounded-lg px-2 py-1 text-xs text-muted transition-colors hover:bg-raised hover:text-ink disabled:opacity-50">
      {t("control.reset")}
    </button>
  );
}

/** An on and off switch, drawn like Windows' own toggles. */
export function Switch({
  on,
  onChange,
  label,
  labelledBy,
  describedBy,
  disabled = false,
}: {
  on: boolean;
  onChange: (on: boolean) => void;
  label?: string;
  labelledBy?: string;
  describedBy?: string;
  disabled?: boolean;
}) {
  return (
    <button
      type="button"
      role="switch"
      aria-checked={on}
      aria-label={label}
      aria-labelledby={labelledBy}
      aria-describedby={describedBy}
      disabled={disabled}
      onClick={() => onChange(!on)}
      className={`relative h-5 w-9 flex-none rounded-full transition-colors disabled:opacity-50 ${on ? "bg-action" : "bg-line"}`}
    >
      <span
        className={`absolute left-0.5 top-0.5 h-4 w-4 rounded-full bg-white shadow transition-transform ${on ? "translate-x-4" : ""}`}
        aria-hidden
      />
    </button>
  );
}

/** One choice of a few, side by side. The arrow keys move the choice, as in a radio group. */
export function Segmented<T extends string>({
  label,
  describedBy,
  options,
  current,
  onPick,
  disabled = false,
}: {
  label: string;
  describedBy?: string;
  options: { mode: T; label: string }[];
  current: T | null;
  onPick: (mode: T) => void;
  disabled?: boolean;
}) {
  const refs = useRef<(HTMLButtonElement | null)[]>([]);
  const at = options.findIndex((o) => o.mode === current);
  // From the focused choice, not `current`, which only changes once the write returns.
  const move = (to: number) => {
    const i = (to + options.length) % options.length;
    refs.current[i]?.focus();
    if (options[i].mode !== current) onPick(options[i].mode);
  };
  return (
    <div
      role="radiogroup"
      aria-label={label}
      aria-describedby={describedBy}
      className="inline-flex flex-wrap gap-0.5 rounded-lg border border-line bg-base p-0.5"
      onKeyDown={(e) => {
        const step = ({ ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 } as Record<string, number>)[e.key];
        if (step === undefined || disabled) return;
        e.preventDefault();
        const focused = refs.current.indexOf(e.target as HTMLButtonElement);
        move((focused >= 0 ? focused : Math.max(at, 0)) + step);
      }}
    >
      {options.map((o, i) => {
        const chosen = o.mode === current;
        return (
          <button
            key={o.mode}
            ref={(el) => {
              refs.current[i] = el;
            }}
            type="button"
            role="radio"
            aria-checked={chosen}
            tabIndex={chosen || (at < 0 && i === 0) ? 0 : -1}
            disabled={disabled}
            onClick={() => !chosen && onPick(o.mode)}
            className={`rounded-md px-2.5 py-1 text-sm transition-colors disabled:opacity-50 ${
              chosen ? "bg-raised text-ink shadow-sm" : "text-muted hover:text-ink"
            }`}
          >
            {o.label}
          </button>
        );
      })}
    </div>
  );
}

/**
 * A range that writes as it moves, so a game shows each step while the handle is dragged: at
 * most about 30 writes a second, one at a time, and the value it is let go at always written
 * (`LiveWriter`). `onSet` may return the write's promise, which holds the next write back until
 * it settles. While the handle is held or a write is on its way the handle stays where the
 * player put it; after that it shows `value`. A value outside the range sits the handle at that
 * end and is left alone until the handle moves. With `box`, a number box beside it takes the
 * box's own range, which may be wider.
 */
export function Slider({
  id,
  label,
  min,
  max,
  step,
  value,
  text,
  box,
  revision = 0,
  disabled = false,
  onRelease = false,
  onSet,
}: {
  /** Set when a visible label names the slider with htmlFor. */
  id?: string;
  label: string;
  min: number;
  max: number;
  step: number;
  value: number;
  /** The value as shown beside a slider without a box. */
  text?: (v: number) => string;
  box?: { min: number; max: number; unit: string; whole?: boolean; decimals?: number };
  /** Changes after every write, so a write that did not change the value still puts the handle back. */
  revision?: number;
  disabled?: boolean;
  /** A drag is sent once, when it is let go of, for a value that is costly to change. */
  onRelease?: boolean;
  onSet: (v: number) => unknown;
}) {
  const [draft, setDraft] = useState<number | null>(null);
  // The pointer or a key is down on the handle.
  const held = useRef(false);
  // Where a drag that is sent on release has come to.
  const kept = useRef<number | null>(null);
  const onSetNow = useRef(onSet);
  onSetNow.current = onSet;
  const writer = useRef<LiveWriter<number> | null>(null);
  if (writer.current === null) {
    writer.current = new LiveWriter<number>((v) => onSetNow.current(v));
    writer.current.holds(value);
  }
  // The last step of a drag still reaches the game where the control goes away just after it, or in the middle of it.
  useEffect(
    () => () => {
      if (kept.current !== null) writer.current?.push(kept.current);
      writer.current?.finish();
    },
    [],
  );
  const valueNow = useRef(value);
  valueNow.current = value;
  useEffect(() => {
    // An answer to a write made while dragging would pull the handle back a step.
    if (held.current || writer.current!.busy) return;
    setDraft(null);
    writer.current!.holds(value);
  }, [value, revision]);
  const release = () => {
    held.current = false;
    if (kept.current !== null) writer.current!.push(kept.current);
    kept.current = null;
    writer.current!.whenIdle(() => {
      if (held.current) return;
      setDraft(null);
      // What the file holds is what the owner of the control says, not what was last sent: a
      // write that failed leaves the old value, and picking the sent value again sends it again.
      writer.current!.holds(valueNow.current);
    });
  };
  const shown = draft ?? Math.min(max, Math.max(min, value));
  return (
    <div className="flex items-center gap-3">
      <input
        id={id}
        type="range"
        aria-label={id ? undefined : label}
        min={min}
        max={max}
        step={step}
        value={shown}
        disabled={disabled}
        onChange={(e) => {
          const v = Number(e.target.value);
          setDraft(v);
          if (onRelease && held.current) kept.current = v;
          else writer.current!.push(v);
        }}
        onPointerDown={() => {
          held.current = true;
        }}
        onKeyDown={() => {
          held.current = true;
        }}
        onPointerUp={release}
        onPointerCancel={release}
        onKeyUp={release}
        onBlur={release}
        className="slider w-48"
      />
      {box ? (
        <NumberBox
          label={label}
          min={box.min}
          max={box.max}
          whole={box.whole ?? false}
          decimals={box.decimals}
          value={draft ?? value}
          unit={box.unit}
          revision={revision}
          disabled={disabled}
          onSet={onSet}
        />
      ) : (
        text && <span className="tabular min-w-12 text-sm text-ink">{text(draft ?? value)}</span>
      )}
    </div>
  );
}

function NumberBox({
  label,
  min,
  max,
  whole,
  decimals,
  value,
  unit,
  revision,
  disabled,
  onSet,
}: {
  label: string;
  min: number;
  max: number;
  whole: boolean;
  /** The most decimal places the box takes, where the value is kept to that precision. */
  decimals: number | undefined;
  value: number;
  unit: string;
  revision: number;
  disabled: boolean;
  onSet: (v: number) => void;
}) {
  const [draft, setDraft] = useState(numTyped(value));
  const [problem, setProblem] = useState<string | null>(null);
  // What was last sent, so Enter and then leaving the box sends it once.
  const sent = useRef(value);
  useEffect(() => {
    setDraft(numTyped(value));
    setProblem(null);
    sent.current = value;
  }, [value, revision]);
  const commit = () => {
    const n = parseNumber(draft);
    const range = { min: num(min), max: num(max) };
    if (n === null || (whole && !Number.isInteger(n)) || n < min || n > max) {
      setProblem(t(whole ? "control.number.whole" : "control.number.any", range));
      return;
    }
    if (decimals !== undefined) {
      const scaled = n * 10 ** decimals;
      if (Math.abs(scaled - Math.round(scaled)) > 1e-6) {
        setProblem(t("control.number.decimals", { ...range, count: decimals }));
        return;
      }
    }
    setProblem(null);
    if (n === sent.current) return;
    sent.current = n;
    onSet(n);
  };
  return (
    <span className="flex flex-col gap-1">
      <span className="flex items-center gap-1.5">
        <input
          type="text"
          inputMode={whole ? "numeric" : "decimal"}
          aria-label={t("control.number.unit", { label, unit })}
          aria-invalid={problem !== null}
          value={draft}
          disabled={disabled}
          onChange={(e) => setDraft(e.target.value)}
          onBlur={commit}
          onKeyDown={(e) => {
            // Enter and Escape also end an input method's composing.
            if (e.nativeEvent.isComposing) return;
            if (e.key === "Enter") commit();
            if (e.key === "Escape") {
              // Undoes the typing only, not the dialog the field may sit in.
              e.stopPropagation();
              setDraft(numTyped(value));
              setProblem(null);
            }
          }}
          className="tabular h-8 w-16 rounded-lg border border-line bg-base px-2 text-right text-sm text-ink disabled:opacity-50"
        />
        <span className="whitespace-nowrap text-xs text-muted">{unit}</span>
      </span>
      {problem && (
        <span role="alert" className="text-xs text-fault">
          {problem}
        </span>
      )}
    </span>
  );
}

/** The browser's own select, drawn to match the other controls. */
export function Select({ className = "", children, ...props }: SelectHTMLAttributes<HTMLSelectElement>) {
  return (
    <span className={`relative inline-flex ${className}`}>
      <select
        {...props}
        className="w-full appearance-none rounded-lg border border-line bg-base py-1.5 pl-2.5 pr-8 text-sm text-ink outline-none focus:border-action/60 disabled:opacity-50"
      >
        {children}
      </select>
      <ChevronDown className="pointer-events-none absolute right-2 top-1/2 h-4 w-4 -translate-y-1/2 text-muted" aria-hidden />
    </span>
  );
}
