// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState, type KeyboardEvent } from "react";
import { Plus, X } from "lucide-react";
import { num, numTyped, parseNumber, t } from "@/lib/i18n";
import type { Binding, Codec, KeyInfo, OptionGroup, Value } from "@/lib/ipc";
import { recordKey, virtualKey } from "@/lib/hotkeys";
import { GAME_FOV, GAME_FOV_MAX, GAME_FOV_MIN, GAME_FOV_OWN, GAME_FOV_START, bindingText, horizontalFov, leanCm, leanMetres } from "@/lib/options";
import { Slider, Switch } from "./OptionControls";
import { smallButton } from "./buttons";

/**
 * The control for one row's value, whichever file it came from: leans as centimetres on a
 * 0 to 100 slider whose box takes the row's whole range, the light as a multiple, the rest by kind.
 */
export function OptionValue({
  row,
  label,
  value,
  keys,
  revision,
  onSet,
}: {
  row: { id: string; group: OptionGroup; codec: Codec };
  label: string;
  value: Value;
  keys: KeyInfo[];
  revision: number;
  /** May return the write's promise, which a slider waits on before its next write. */
  onSet: (value: Value) => unknown;
}) {
  const codec = row.codec;
  if (row.id === GAME_FOV && codec.kind === "float" && value.kind === "float") {
    return <FovControl label={label} value={value.value} revision={revision} onSet={(v) => onSet({ kind: "float", value: v })} />;
  }
  if (row.group === "leaning" && codec.kind === "float" && value.kind === "float") {
    return (
      <Slider
        label={label}
        min={0}
        max={100}
        step={1}
        value={leanCm(value.value)}
        box={{ min: leanCm(codec.min), max: leanCm(codec.max), unit: t("option.unit.cm"), decimals: 1 }}
        revision={revision}
        onSet={(cm) => onSet({ kind: "float", value: leanMetres(cm) })}
      />
    );
  }
  if (row.group === "light" && codec.kind === "float" && value.kind === "float") {
    return (
      <Slider
        label={label}
        min={codec.min}
        max={codec.max}
        step={0.05}
        value={value.value}
        box={{ min: codec.min, max: codec.max, unit: t("option.unit.times") }}
        revision={revision}
        onSet={(v) => onSet({ kind: "float", value: v })}
      />
    );
  }
  return <ValueControl label={label} codec={codec} value={value} keys={keys} revision={revision} onSet={onSet} />;
}

/**
 * The control for one value, whichever file it came from, so a setting gets the same control
 * in Defaults.ini and in a game's own file.
 */
function ValueControl({
  label,
  codec,
  value,
  keys,
  revision,
  onSet,
}: {
  label: string;
  codec: Codec;
  value: Value;
  keys: KeyInfo[];
  revision: number;
  onSet: (value: Value) => void;
}) {
  if (value.kind === "bool") {
    return (
      <span className="flex items-center gap-2 text-sm text-ink">
        {value.value ? t("option.on") : t("option.off")}
        <Switch label={label} on={value.value} onChange={(on) => onSet({ kind: "bool", value: on })} />
      </span>
    );
  }
  if (value.kind === "hotkeys") {
    return <HotkeyRecorder label={label} bindings={value.value} keys={keys} onSet={onSet} />;
  }
  if (value.kind === "players") throw new Error(`${label} is written by HeadStart from its Tracker page, not edited here`);
  if (codec.kind !== "int" && codec.kind !== "float") throw new Error(`${label} holds a number but is not a number row`);
  return <NumberInput label={label} codec={codec} value={value.value} revision={revision} onSet={onSet} />;
}

function NumberInput({
  label,
  codec,
  value,
  revision,
  onSet,
}: {
  label: string;
  codec: Extract<Codec, { kind: "int" | "float" }>;
  value: number;
  revision: number;
  onSet: (value: Value) => void;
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
    const whole = codec.kind === "int";
    if (n === null || (whole && !Number.isInteger(n)) || n < codec.min || n > codec.max) {
      setProblem(t(whole ? "control.number.whole" : "control.number.any", { min: num(codec.min), max: num(codec.max) }));
      return;
    }
    setProblem(null);
    if (n === sent.current) return;
    sent.current = n;
    onSet({ kind: codec.kind, value: n });
  };

  return (
    <div className="flex flex-col items-end gap-1">
      <input
        type="text"
        inputMode={codec.kind === "int" ? "numeric" : "decimal"}
        aria-label={label}
        aria-invalid={problem !== null}
        value={draft}
        onChange={(e) => setDraft(e.target.value)}
        onBlur={commit}
        onKeyDown={(e) => {
          // Enter and Escape also end an input method's composing.
          if (e.nativeEvent.isComposing) return;
          if (e.key === "Enter") commit();
          if (e.key === "Escape") {
            e.stopPropagation();
            setDraft(numTyped(value));
            setProblem(null);
          }
        }}
        className="tabular h-8 w-24 rounded-lg border border-line bg-base px-2 text-right text-sm text-ink"
      />
      {problem && (
        <span role="alert" className="text-xs text-fault">
          {problem}
        </span>
      )}
    </div>
  );
}

const VK_ESCAPE = 0x1b;

/** A list of key combinations, each with a remove button. "Add a key" records the next press. */
export function HotkeyRecorder({
  label,
  bindings,
  keys,
  align = "end",
  onSet,
}: {
  label: string;
  bindings: Binding[];
  keys: KeyInfo[];
  /** Which side the keys and the button line up on: the end beside a row's text, the start under it. */
  align?: "start" | "end";
  onSet: (value: Value) => void;
}) {
  const [recording, setRecording] = useState(false);
  const [problem, setProblem] = useState<string | null>(null);
  const field = useRef<HTMLButtonElement>(null);
  const add = useRef<HTMLButtonElement>(null);
  // Focus goes back to "Add a key" when recording ends by a key, not when the player clicked away.
  const refocus = useRef(false);
  const setList = (list: Binding[]) => onSet({ kind: "hotkeys", value: list });
  useEffect(() => {
    if (recording) field.current?.focus();
    else if (refocus.current) {
      refocus.current = false;
      add.current?.focus();
    }
  }, [recording]);
  const stop = () => {
    refocus.current = true;
    setRecording(false);
  };

  const press = (e: KeyboardEvent<HTMLButtonElement>) => {
    // Keeps F5, Alt and the like from the page while a key is being recorded.
    e.preventDefault();
    e.stopPropagation();
    // The held Enter or Space that pressed "Add a key" repeats into this field.
    if (e.repeat) return;
    if ((e.key === "Escape" || virtualKey(e.nativeEvent) === VK_ESCAPE) && !e.ctrlKey && !e.shiftKey && !e.altKey) {
      stop();
      setProblem(null);
      return;
    }
    const got = recordKey(e.nativeEvent, keys);
    if (got.kind === "modifier") return;
    if (got.kind === "unnamed") {
      setProblem(t("hotkey.unnamed"));
      return;
    }
    stop();
    if (bindings.some((b) => bindingText(b) === bindingText(got.binding))) {
      setProblem(t("hotkey.already", { key: bindingText(got.binding) }));
      return;
    }
    setProblem(null);
    setList([...bindings, got.binding]);
  };

  return (
    <div className={`flex flex-col gap-2 ${align === "start" ? "items-start" : "items-end"}`}>
      <ul aria-label={t("hotkey.list", { label })} className={`flex flex-wrap gap-1.5 ${align === "start" ? "justify-start" : "justify-end"}`}>
        {bindings.length === 0 && <li className="text-xs text-muted">{t("hotkey.none")}</li>}
        {bindings.map((binding) => (
          <li
            key={bindingText(binding)}
            className="inline-flex items-center gap-1 rounded-lg border border-line bg-raised/60 py-0.5 pl-2 pr-1 text-xs text-ink"
          >
            {bindingText(binding)}
            <button
              type="button"
              aria-label={t("hotkey.remove", { key: bindingText(binding), label })}
              onClick={() => setList(bindings.filter((b) => b !== binding))}
              className="rounded p-0.5 text-muted hover:bg-raised hover:text-ink"
            >
              <X className="h-3 w-3" aria-hidden />
            </button>
          </li>
        ))}
      </ul>
      {recording ? (
        <button
          ref={field}
          type="button"
          aria-label={t("hotkey.press_for", { label })}
          data-records-keys
          onKeyDown={press}
          onBlur={() => setRecording(false)}
          className="rounded-lg border border-action/70 bg-action/10 px-2 py-1 text-xs text-ink"
        >
          {t("hotkey.press")}
        </button>
      ) : (
        <button
          ref={add}
          type="button"
          aria-label={t("hotkey.add_to", { label })}
          onClick={() => {
            setProblem(null);
            setRecording(true);
          }}
          className={`flex items-center gap-1 ${smallButton}`}
        >
          <Plus className="h-3 w-3" aria-hidden />
          {t("hotkey.add")}
        </button>
      )}
      {problem && (
        <span role="alert" className="text-xs text-fault">
          {problem}
        </span>
      )}
    </div>
  );
}

/**
 * GameFov: the game's own field of view, or one of the player's in vertical degrees, the axis
 * that stays the same at every screen shape, with what that comes to horizontally at 16:9.
 */
function FovControl({
  label,
  value,
  revision,
  onSet,
}: {
  label: string;
  value: number;
  revision: number;
  onSet: (v: number) => unknown;
}) {
  const own = value === GAME_FOV_OWN;
  return (
    <div className="flex flex-wrap items-center justify-end gap-3">
      <span className="flex items-center gap-2 text-xs text-muted">
        <Switch on={!own} label={t("option.fov.switch", { label })} onChange={(on) => onSet(on ? GAME_FOV_START : GAME_FOV_OWN)} />
        {own ? t("option.fov.game") : t("option.fov.own")}
      </span>
      {!own && (
        <>
          <Slider
            label={label}
            min={GAME_FOV_MIN}
            max={GAME_FOV_MAX}
            step={1}
            value={value}
            box={{ min: GAME_FOV_MIN, max: GAME_FOV_MAX, unit: t("option.fov.unit"), decimals: 1 }}
            revision={revision}
            onSet={onSet}
          />
          <span className="text-xs text-muted">{t("option.fov.horizontal", { degrees: num(horizontalFov(value, 16 / 9), 0) })}</span>
        </>
      )}
    </div>
  );
}
