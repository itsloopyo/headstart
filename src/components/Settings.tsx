// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, useEffect, useRef, useState, type ReactNode } from "react";
import {
  ipc,
  type CatalogBackend,
  type DefaultsEdit,
  type DefaultsReport,
  type DefaultsRow,
  type DefaultsState,
  type GameRow,
  type KeyInfo,
  type OptionGroup,
  type Value,
} from "@/lib/ipc";
import {
  AIM_ROWS,
  FREE_LOOK_MARKER,
  POSITION,
  ROTATION,
  STOCK_SIGHTS,
  TRUE_FREE_LOOK,
  aimModes,
  builtInValue,
  groups,
  optionHelp,
  optionLabel,
  rowsByGroup,
  defaultsAimMode,
  defaultsRow,
  defaultsTrackingMode,
  defaultsValue,
  trackingModes,
} from "@/lib/options";
import { Said, T, problemOf, t, type Told } from "@/lib/i18n";
import { publishDefaults } from "@/lib/defaults";
import { Failed } from "./Failed";
import { HeadstartGroup } from "./HeadstartSettings";
import { StereoGroup } from "./StereoSettings";
import { VrGroup } from "./VrSettings";
import { NoticeLine, Problem, Segmented, outcomeNotice, type Notice } from "./OptionControls";
import { OptionValue } from "./OptionValue";
import { smallButton } from "./buttons";

/** Rows the tracking mode and aim mode controls stand for, beside the row each is listed at. */
const FOLDED = new Set([POSITION, FREE_LOOK_MARKER, STOCK_SIGHTS]);

/** The notice of the last write and the row it came from. "Saved" shows by that row; a problem
 * is about the whole file, so it shows above the list, and stays when the list cannot be shown. */
type RowNotice = { at: string; notice: Notice };

/** The Defaults.ini editor: the values every game takes unless its own file or profile says otherwise.
 * `catalog` is every backend's games, for finding the ones with no box art; null until read.
 * `games` are the ones running. */
export const Settings = memo(function Settings({ catalog, games }: { catalog: CatalogBackend[] | null; games: GameRow[] }) {
  const [state, setState] = useState<DefaultsState | null>(null);
  const [error, setError] = useState<Told | null>(null);
  const [revision, setRevision] = useState(0);
  const [notice, setNotice] = useState<RowNotice | null>(null);
  const [fileProblem, setFileProblem] = useState<Told | null>(null);

  useEffect(() => {
    let live = true;
    ipc.defaultsState().then(
      (s) => live && setState(s),
      (e) => live && setError(problemOf(e)),
    );
    return () => {
      live = false;
    };
  }, []);

  useEffect(() => {
    if (state) publishDefaults(state);
  }, [state]);

  // Defaults.ini as the last write or read left it, for the next write's check.
  const identity = useRef<string | null>(null);
  // Writes queued or on their way. While there are any, the identity is the last write's, not
  // that of a read started before it.
  const writing = useRef(0);
  useEffect(() => {
    if (writing.current === 0) identity.current = state?.kind === "present" ? state.identity : null;
  }, [state]);
  // Writes go one at a time, each against the file the one before it left, so a slider dragged
  // while the games read each step never trips over its own last write, and the page stays
  // usable while a write is on its way.
  const queue = useRef<Promise<void>>(Promise.resolve());

  const write = (at: string, edits: DefaultsEdit[]): Promise<void> => {
    writing.current++;
    const run = queue.current.then(async () => {
      try {
        const report: DefaultsReport = await ipc.defaultsSetRows(identity.current, edits);
        identity.current = report.state.kind === "present" ? report.state.identity : null;
        setState(report.state);
        setNotice({ at, notice: outcomeNotice(report.outcome, "defaults") });
      } catch (e) {
        setNotice({ at, notice: { tone: "problem", lead: "control.not_saved.defaults", text: problemOf(e) } });
      } finally {
        writing.current--;
        setRevision((r) => r + 1);
      }
    });
    queue.current = run;
    return run;
  };

  return (
    <section className="enter-panel flex flex-col gap-5" aria-labelledby="settings-title">
      <header>
        <h1 id="settings-title" className="font-display text-2xl font-semibold text-ink">
          {t("settings.title")}
        </h1>
        <p className="mt-1 max-w-3xl text-sm text-muted">
          {t("settings.intro")}
        </p>
        {state?.kind === "present" && (
          <button
            type="button"
            className={`${smallButton} mt-2`}
            title={state.path}
            onClick={() => {
              setFileProblem(null);
              ipc.openPath(state.path).catch((e) => setFileProblem(problemOf(e)));
            }}
          >
            {t("settings.defaults.show_file")}
          </button>
        )}
      </header>

      {fileProblem && (
        <Problem>
          <Failed lead="settings.defaults.show_failed" why={fileProblem} />
        </Problem>
      )}

      <HeadstartGroup catalog={catalog} />

      <StereoGroup />

      <VrGroup games={games} />

      {error && (
        <Problem>
          <Failed lead="settings.defaults.read_failed" why={error} />
        </Problem>
      )}

      {state?.kind === "unopenable" && (
        <Problem>
          <Failed lead="settings.defaults.unopenable" args={{ path: state.path }} why={state.reason} />
        </Problem>
      )}

      {state?.kind === "absent" && (
        <p className="text-sm text-muted">
          <T k="settings.defaults.absent" args={{ path: <span className="selectable">{state.path}</span> }} />
        </p>
      )}

      {state?.kind === "present" && state.notEdited !== null && (
        <Problem>
          <Failed lead="settings.defaults.not_edited" why={state.notEdited} />
        </Problem>
      )}

      {notice?.notice.tone === "problem" && <NoticeLine notice={notice.notice} />}

      {(state?.kind === "absent" || (state?.kind === "present" && state.notEdited === null)) && (
        <Controls
          rows={state.rows}
          keys={state.keys}
          revision={revision}
          saved={notice?.notice.tone === "done" ? notice : null}
          onWrite={write}
        />
      )}
    </section>
  );
});

function Controls({
  rows,
  keys,
  revision,
  saved,
  onWrite,
}: {
  rows: DefaultsRow[];
  keys: KeyInfo[];
  revision: number;
  saved: RowNotice | null;
  onWrite: (at: string, edits: DefaultsEdit[]) => Promise<void>;
}) {
  const noticeAt = (id: string) => (saved?.at === id ? saved.notice : null);
  const line = (row: DefaultsRow) =>
    row.id === ROTATION ? (
      <ModeControl key="mode" rows={rows} notice={noticeAt(ROTATION)} onWrite={(e) => onWrite(ROTATION, e)} />
    ) : row.id === TRUE_FREE_LOOK ? (
      <AimModeControl key="aim" rows={rows} notice={noticeAt(TRUE_FREE_LOOK)} onWrite={(e) => onWrite(TRUE_FREE_LOOK, e)} />
    ) : (
      <RowControl key={row.id} row={row} keys={keys} revision={revision} notice={noticeAt(row.id)} onWrite={(e) => onWrite(row.id, e)} />
    );
  const byGroup = rowsByGroup(rows.filter((r) => !FOLDED.has(r.id)));
  const listed = (group: OptionGroup) => byGroup.get(group) ?? [];
  const advanced = listed("advanced");
  return (
    <fieldset className="space-y-6">
      <legend className="sr-only">{t("settings.defaults.legend")}</legend>
      {groups().filter((g) => g.group !== "advanced").map(({ group, title }) => {
        const shown = listed(group);
        return (
          shown.length > 0 && (
            <div key={group} className="space-y-2">
              <h2 className="text-xs font-medium uppercase tracking-wide text-muted">{title}</h2>
              <RowList>{shown.map(line)}</RowList>
            </div>
          )
        );
      })}
      {advanced.length > 0 && (
        <details className="space-y-2">
          <summary className="cursor-pointer text-xs font-medium uppercase tracking-wide text-muted hover:text-ink">
            {t("option.group.advanced")}
          </summary>
          <RowList>{advanced.map(line)}</RowList>
        </details>
      )}
    </fieldset>
  );
}

function RowList({ children }: { children: ReactNode }) {
  return <div className="divide-y divide-line/60 rounded-xl border border-line/80 bg-panel/60">{children}</div>;
}

function RowShell({
  label,
  keys,
  help,
  notice,
  children,
  below,
}: {
  label: string;
  /** The INI keys behind the row, for people who edit the file. */
  keys: string;
  help: string;
  notice: Notice | null;
  children: ReactNode;
  below?: ReactNode;
}) {
  return (
    <div className="space-y-1.5 px-4 py-3">
      <div className="flex flex-wrap items-start justify-between gap-3">
        <div className="min-w-0 pt-1">
          <div className="text-sm font-medium text-ink">{label}</div>
          <div className="selectable font-mono text-[11px] text-muted">{keys}</div>
        </div>
        <div className="flex flex-wrap items-center justify-end gap-2">{children}</div>
      </div>
      <p className="max-w-3xl text-xs text-muted">{help}</p>
      {below}
      {notice && <NoticeLine notice={notice} />}
    </div>
  );
}

function Refusal({ row, onUseBuiltIn }: { row: DefaultsRow; onUseBuiltIn: () => void }) {
  if (row.read?.state !== "refused") return null;
  const read = row.read;
  return (
    <Problem>
      <p>{t("settings.defaults.refused", { line: String(read.line), setting: `${row.key}=${read.text}`, key: row.key, value: read.builtIn })}</p>
      <p>
        <Said msg={read.reason} />
      </p>
      <button type="button" onClick={onUseBuiltIn} className={smallButton}>
        {t("settings.defaults.write_built_in", { value: read.builtIn })}
      </button>
    </Problem>
  );
}

function ModeControl({ rows, notice, onWrite }: { rows: DefaultsRow[]; notice: Notice | null; onWrite: (edits: DefaultsEdit[]) => void }) {
  const pair = [defaultsRow(rows, ROTATION), defaultsRow(rows, POSITION)];
  return (
    <RowShell
      label={t("option.tracking_mode.label")}
      keys={`${ROTATION}, ${POSITION}`}
      help={t("option.tracking_mode.help")}
      notice={notice}
      below={pair.map((row) => (
        <Refusal key={row.id} row={row} onUseBuiltIn={() => onWrite([{ kind: "set", id: row.id, value: builtInValue(row) }])} />
      ))}
    >
      <Segmented
        label={t("option.tracking_mode.label")}
        options={trackingModes()}
        current={defaultsTrackingMode(rows)}
        onPick={(mode) => onWrite([{ kind: "trackingMode", mode }])}
      />
    </RowShell>
  );
}

function AimModeControl({ rows, notice, onWrite }: { rows: DefaultsRow[]; notice: Notice | null; onWrite: (edits: DefaultsEdit[]) => void }) {
  return (
    <RowShell
      label={t("option.aim_mode.label")}
      keys={`${TRUE_FREE_LOOK}, ${FREE_LOOK_MARKER}, ${STOCK_SIGHTS}`}
      help={t("option.aim_mode.help")}
      notice={notice}
      below={
        <>
          <ul className="space-y-0.5 text-xs text-muted">
            {aimModes().map(({ mode, label, help }) => (
              <li key={mode}>
                <T k="option.aim_mode.explained" args={{ mode: label, help }} tags={{ mode: (inside) => <span className="text-ink">{inside}</span> }} />
              </li>
            ))}
          </ul>
          {AIM_ROWS.map((id) => {
            const row = defaultsRow(rows, id);
            return (
              <Refusal key={id} row={row} onUseBuiltIn={() => onWrite([{ kind: "set", id, value: builtInValue(row) }])} />
            );
          })}
        </>
      }
    >
      <Segmented
        label={t("option.aim_mode.label")}
        options={aimModes()}
        current={defaultsAimMode(rows)}
        onPick={(mode) => onWrite([{ kind: "aimMode", mode }])}
      />
    </RowShell>
  );
}

function RowControl({
  row,
  keys,
  revision,
  notice,
  onWrite,
}: {
  row: DefaultsRow;
  keys: KeyInfo[];
  revision: number;
  notice: Notice | null;
  onWrite: (edits: DefaultsEdit[]) => Promise<void>;
}) {
  const set = (value: Value) => onWrite([{ kind: "set", id: row.id, value }]);
  return (
    <RowShell label={optionLabel(row)} keys={row.key} help={optionHelp(row)} notice={notice} below={<Refusal row={row} onUseBuiltIn={() => set(builtInValue(row))} />}>
      <OptionValue row={row} label={optionLabel(row)} value={defaultsValue(row)} keys={keys} revision={revision} onSet={set} />
    </RowShell>
  );
}
