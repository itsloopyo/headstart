// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState } from "react";
import { LoaderCircle } from "lucide-react";
import { num, parseNumber, problemOf, Said, T, t, type Told } from "@/lib/i18n";
import { ipc, type KeyInfo, type PackageRow, type PackageRowEdit, type PackageSettings as Settings, type PackageView } from "@/lib/ipc";
import { keyText, parseKeyText } from "@/lib/recenter";
import { smallButton } from "./buttons";
import { Problem, ResetButton, Select, Switch } from "./OptionControls";
import { HotkeyRecorder } from "./OptionValue";

const rowId = (row: { section: string; key: string }) => `${row.section}/${row.key}`;

/** The settings a package lists for itself, by the sections of its settings file, each row
 * changed in that file as it is set. Shown for the version of the package on this PC. */
export function PackageSettings({ pkg }: { pkg: PackageView }) {
  // undefined until read; null for a version that lists no settings.
  const [settings, setSettings] = useState<Settings | null | undefined>(undefined);
  const [error, setError] = useState<Told | null>(null);
  // Why the last change to a row was refused, by the row.
  const [problem, setProblem] = useState<{ row: string; why: Told } | null>(null);
  // Counts refused changes: a box whose refused text is not what the file holds goes back to the file's.
  const [refusals, setRefusals] = useState(0);
  // The file as last read or written, which the next write is checked against, and the writes
  // in turn: one asked for while another is on its way waits for the file that one leaves.
  const latest = useRef<Settings | null>(null);
  const writes = useRef<Promise<void>>(Promise.resolve());
  // Moves on when the version shown changes or the dialog closes: an answer to a read or a
  // write asked for before then is not shown.
  const generation = useRef(0);

  useEffect(() => {
    const mine = generation.current;
    const current = () => generation.current === mine;
    setSettings(undefined);
    setError(null);
    ipc.packageSettings(pkg.id, pkg.dev).then(
      (s) => {
        if (!current()) return;
        latest.current = s;
        setSettings(s);
      },
      (e) => current() && setError(problemOf(e)),
    );
    return () => {
      generation.current += 1;
    };
  }, [pkg.id, pkg.dev, pkg.here]);

  if (error) {
    return (
      <Problem>
        <p>{t("games.settings.error")}</p>
        <p>
          <Said msg={error} />
        </p>
      </Problem>
    );
  }
  if (settings === undefined) {
    return (
      <p className="flex items-center gap-2 text-sm text-muted">
        <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden />
        {t("games.settings.loading")}
      </p>
    );
  }
  if (settings === null) {
    return <p className="text-sm text-muted">{t("package.settings.none", { package: pkg.name })}</p>;
  }

  const change = (edit: PackageRowEdit) => {
    const mine = generation.current;
    const live = () => generation.current === mine;
    const shown = (s: Settings) => {
      if (!live()) return;
      latest.current = s;
      setSettings(s);
    };
    writes.current = writes.current.then(async () => {
      if (!live() || latest.current === null) return;
      setProblem(null);
      try {
        shown(await ipc.packageSetSettings(pkg.id, pkg.dev, latest.current.identity, [edit]));
      } catch (e) {
        if (live()) {
          setProblem({ row: rowId(edit), why: problemOf(e) });
          setRefusals((n) => n + 1);
        }
        // The file may be another than the one shown: what is shown next is what it holds.
        try {
          const again = await ipc.packageSettings(pkg.id, pkg.dev);
          if (again) shown(again);
        } catch (unread) {
          if (live()) setError(problemOf(unread));
        }
      }
    });
  };
  const sections = [...new Set(settings.rows.map((r) => r.section))];

  return (
    <div className="space-y-4">
      <p className="selectable text-xs text-muted">
        <T k="package.settings.what" args={{ package: pkg.name, path: <span className="[overflow-wrap:anywhere]">{settings.path}</span> }} />
      </p>
      {settings.notEdited && (
        <Problem>
          <p>{t("package.notEdited")}</p>
          <p>
            <Said msg={settings.notEdited} />
          </p>
        </Problem>
      )}
      {sections.map((section) => (
        <section key={section} className="space-y-2" aria-label={section}>
          <h3 className="text-xs font-medium uppercase tracking-wide text-muted">{section}</h3>
          {settings.rows
            .filter((r) => r.section === section)
            .map((row) => (
              <Row
                key={row.key}
                row={row}
                keys={settings.keys}
                disabled={settings.notEdited !== null}
                refusals={refusals}
                problem={problem?.row === rowId(row) ? problem.why : null}
                onChange={(value) => change({ section: row.section, key: row.key, value })}
              />
            ))}
        </section>
      ))}
    </div>
  );
}

function Row({
  row,
  keys,
  disabled,
  refusals,
  problem,
  onChange,
}: {
  row: PackageRow;
  keys: KeyInfo[];
  disabled: boolean;
  refusals: number;
  problem: Told | null;
  onChange: (value: string | null) => void;
}) {
  const id = `package-${row.section}-${row.key}`;
  const set = row.held.state === "set";
  // A row that follows Defaults.ini has no value of its own until one is set here.
  const follows = row.followsDefaults && !set && row.held.state !== "invalid";
  // Putting back a row that follows nothing writes its default, so there is nothing to put back once it holds that.
  const resettable = row.held.state === "invalid" || (row.held.state === "set" && (row.followsDefaults || row.held.text !== row.default));
  return (
    <div className="space-y-1 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
      <div className="flex items-start justify-between gap-3">
        <div className="min-w-0">
          <div id={`${id}-label`} className="text-sm font-medium text-ink">
            <span lang="en">{row.label}</span>
            {!row.live && <span className="ml-2 text-xs font-normal text-muted">{t("package.row.nextStart")}</span>}
          </div>
          <p id={`${id}-help`} lang="en" className="whitespace-pre-line text-xs text-muted">
            {row.help}
          </p>
        </div>
        <div className="flex flex-none flex-col items-end gap-2">
          {follows ? (
            <button
              type="button"
              disabled={disabled}
              onClick={() => onChange(row.fallback)}
              aria-label={t("package.row.set.label", { row: row.label })}
              aria-describedby={`${id}-follows`}
              className={smallButton}
            >
              {t("package.row.set")}
            </button>
          ) : (
            <Control id={id} row={row} value={row.held.state === "set" ? row.held.text : row.fallback} keys={keys} disabled={disabled} refusals={refusals} onChange={onChange} />
          )}
          {resettable && <ResetButton label={row.label} disabled={disabled} onReset={() => onChange(null)} />}
        </div>
      </div>
      {follows && (
        <p id={`${id}-follows`} className="text-xs text-muted">
          {t("package.row.follows", { value: row.fallback })}
        </p>
      )}
      {row.held.state === "invalid" && (
        <div role="status" className="selectable text-xs text-caution">
          <p>{t("package.row.invalid", { text: row.held.text, value: row.fallback })}</p>
          <p>
            <Said msg={row.held.reason} />
          </p>
        </div>
      )}
      {problem && (
        <Problem>
          <p>{t("package.row.change.error")}</p>
          <p>
            <Said msg={problem} />
          </p>
        </Problem>
      )}
    </div>
  );
}

function Control({
  id,
  row,
  value,
  keys,
  disabled,
  refusals,
  onChange,
}: {
  id: string;
  row: PackageRow;
  /** What the game runs with: what the file sets when the row takes it, else what it falls back to. */
  value: string;
  keys: KeyInfo[];
  disabled: boolean;
  refusals: number;
  onChange: (value: string) => void;
}) {
  switch (row.kind) {
    case "bool":
      return <Switch on={value === "true"} labelledBy={`${id}-label`} describedBy={`${id}-help`} disabled={disabled} onChange={(on) => onChange(on ? "true" : "false")} />;
    case "enum":
      return (
        <Select value={value} disabled={disabled} aria-labelledby={`${id}-label`} aria-describedby={`${id}-help`} onChange={(e) => onChange(e.target.value)}>
          {row.choices.map((c) => (
            <option key={c} value={c}>
              {c}
            </option>
          ))}
        </Select>
      );
    case "hotkeys":
      // The recorder has no off state, so a file Headstart does not change shows its keys as text.
      return disabled ? (
        <span className="text-sm text-ink">{value || t("package.row.noKeys")}</span>
      ) : (
        <HotkeyRecorder
          label={row.label}
          bindings={parseKeyText(value)}
          keys={keys}
          onSet={(v) => {
            if (v.kind !== "hotkeys") throw new Error("a hotkey row records hotkeys");
            onChange(keyText(v.value));
          }}
        />
      );
    case "int":
    case "float":
      return (
        <TextBox
          value={value}
          number={t(row.kind === "int" ? "control.number.whole" : "control.number.any", { min: row.min, max: row.max })}
          refusals={refusals}
          disabled={disabled}
          labelledBy={`${id}-label`}
          describedBy={`${id}-help`}
          onSet={onChange}
          title={t("package.range", { min: row.min, max: row.max })}
        />
      );
    case "text":
      return <TextBox value={value} refusals={refusals} disabled={disabled} labelledBy={`${id}-label`} describedBy={`${id}-help`} onSet={onChange} />;
  }
}

/** A number from the file as the language writes it, with the file's decimals. */
function shownNumber(text: string): string {
  return text.replace(".", num(0.5)[1]);
}

/** A box whose text is set when the player leaves it or presses Enter; Escape puts the value back. */
function TextBox({
  value,
  number,
  refusals,
  disabled,
  labelledBy,
  describedBy,
  title,
  onSet,
}: {
  value: string;
  /** What to say of what is not a number, for a box that takes one. */
  number?: string;
  refusals: number;
  disabled: boolean;
  labelledBy: string;
  describedBy: string;
  title?: string;
  onSet: (value: string) => void;
}) {
  const numeric = number !== undefined;
  const [wrong, setWrong] = useState(false);
  const shown = numeric ? shownNumber(value) : value;
  const [text, setText] = useState(shown);
  // What was last sent, so Enter and then leaving the box sends it once.
  const sent = useRef(shown);
  useEffect(() => {
    setText(shown);
    sent.current = shown;
  }, [shown, refusals]);
  const commit = () => {
    const typed = text.trim();
    const n = numeric && typed !== sent.current ? parseNumber(typed) : null;
    setWrong(numeric && typed !== sent.current && n === null);
    if (typed === sent.current || (numeric && n === null)) return;
    sent.current = typed;
    onSet(n === null ? typed : String(n));
  };
  return (
    <span className="flex flex-col items-end gap-1">
      <input
        type="text"
        inputMode={numeric ? "decimal" : undefined}
        value={text}
        disabled={disabled}
        title={title}
        aria-labelledby={labelledBy}
        aria-describedby={describedBy}
        onChange={(e) => setText(e.target.value)}
        onBlur={commit}
        onKeyDown={(e) => {
          // Enter and Escape also end an input method's composing.
          if (e.nativeEvent.isComposing) return;
          if (e.key === "Enter") commit();
          if (e.key === "Escape") {
            e.stopPropagation();
            setText(shown);
            setWrong(false);
            sent.current = shown;
          }
        }}
        className={`${numeric ? "w-24 text-right" : "w-48"} rounded-lg border border-line bg-base px-2.5 py-1.5 text-sm text-ink outline-none focus:border-action/60 disabled:opacity-50`}
      />
      {wrong && (
        <span role="alert" className="text-xs text-fault">
          {number}
        </span>
      )}
    </span>
  );
}
