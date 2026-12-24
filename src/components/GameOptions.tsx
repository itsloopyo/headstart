// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState, type ReactNode } from "react";
import { problemOf, Said, T, t, type Told } from "@/lib/i18n";
import { ipc, type GameEdit, type GameOptionRow, type GameOptions as Options, type KeyInfo, type OptionGroup, type SettingsView, type Value } from "@/lib/ipc";
import {
  AIM_MODE_KEY,
  AIM_ROWS,
  FIRST_PERSON_KEY,
  FRAME_RATE_UNLOCK,
  FXAA,
  MIRRORS_ENABLED,
  WIDESCREEN,
  CUTSCENE_TRACKING,
  GAME_FOV,
  FREE_LOOK_MARKER,
  MODE_ROWS,
  POSITION,
  ROTATION,
  STOCK_SIGHTS,
  TRUE_FREE_LOOK,
  aimModes,
  anySetHere,
  followsText,
  groups,
  optionHelp,
  optionLabel,
  trackingModes,
  gameAimMode,
  gameRow,
  gameTrackingMode,
  rowState,
  bindingText,
  useDefaultEdits,
  gameValue,
  resetLabel,
  rowsByGroup,
} from "@/lib/options";
import { clashText, findClash, parseKeyText } from "@/lib/recenter";
import { useSettings } from "@/lib/settings";
import { onWindows } from "@/lib/system";
import { Failed } from "./Failed";
import { NoticeLine, Problem, Segmented, outcomeNotice, type Notice } from "./OptionControls";
import { OptionValue } from "./OptionValue";
import { smallButton } from "./buttons";

/** Rows that only mean something in a game whose profile has [ads]. */
const ADS_ROWS = new Set<string>([...AIM_ROWS, AIM_MODE_KEY]);
const COMBINED = new Set<string>([...MODE_ROWS, ...AIM_ROWS]);
/** Whether a row has a line of its own: the tracking mode and the aim mode are each listed at their first row. */
const listedItself = (id: string) => !COMBINED.has(id) || id === ROTATION || id === TRUE_FREE_LOOK;
/** The rows the line at `id` stands for. */
const standsFor = (id: string): readonly string[] => (id === ROTATION ? MODE_ROWS : id === TRUE_FREE_LOOK ? AIM_ROWS : [id]);

/** Which game's file: a running game's process, or a game the catalog lists by its key, for
 * before it runs. */
type OptionsGame = { pid: number } | { key: string };

/** A game's own settings file: what each row uses, and where that comes from. `everything` lists
 * every row from the start, Advanced not folded, with no button to show more or fewer. */
export function GameOptions({
  game,
  options,
  onOptions,
  everything = false,
}: {
  game: OptionsGame;
  options: Options;
  onOptions: (options: Options) => void;
  everything?: boolean;
}) {
  const [revision, setRevision] = useState(0);
  const [notice, setNotice] = useState<Notice | null>(null);
  const [showAll, setShowAll] = useState(false);
  const all = everything || showAll;
  // The file as the last write or read left it, for the next write's check.
  const identity = useRef(options.identity);
  // Writes queued or on their way. While there are any, the identity is the last write's: a read
  // of the file started before it (the page reads again on focus) would bring back an older one.
  const writing = useRef(0);
  useEffect(() => {
    if (writing.current === 0) identity.current = options.identity;
  }, [options]);
  // Edits go one at a time, each against the file the one before it left, so a slider dragged
  // while the game reads each step never trips over its own last write, and the form stays
  // usable while a write is on its way.
  const queue = useRef<Promise<void>>(Promise.resolve());

  const edit = (edits: GameEdit[]): Promise<void> => {
    writing.current++;
    const run = queue.current.then(async () => {
      try {
        const report =
          "pid" in game
            ? await ipc.gameSetRows(game.pid, identity.current, edits)
            : await ipc.catalogGameSetRows(game.key, identity.current, edits);
        identity.current = report.options.identity;
        onOptions(report.options);
        setNotice(outcomeNotice(report.outcome, "game"));
      } catch (e) {
        setNotice({ tone: "problem", lead: "gameoptions.error.save", text: problemOf(e) });
      } finally {
        writing.current--;
        setRevision((r) => r + 1);
      }
    });
    queue.current = run;
    return run;
  };

  const settings = useSettings().state;
  const clashes = settings?.state === "ready" ? ownClashes(options, settings.view) : [];

  const shown = options.rows.filter(
    (r) =>
      (options.ads || !ADS_ROWS.has(r.id)) &&
      (options.firstPerson || r.id !== FIRST_PERSON_KEY) &&
      (options.frameRateUnlock || r.id !== FRAME_RATE_UNLOCK) &&
      (options.fxaa || r.id !== FXAA) &&
      (options.mirrors || r.id !== MIRRORS_ENABLED) &&
      (options.widescreen || r.id !== WIDESCREEN) &&
      (options.cutscenes || r.id !== CUTSCENE_TRACKING),
  );
  const byGroup = rowsByGroup(shown.filter((row) => listedItself(row.id)));
  const counts = differs(options, shown);
  const total = [...byGroup.values()].reduce((n, rows) => n + rows.length, 0);
  const listed = (group: OptionGroup) => (byGroup.get(group) ?? []).filter((row) => all || rowDiffers(options, row));
  const line = (row: GameOptionRow) =>
    row.id === ROTATION ? (
      <TrackingModeRow key="mode" options={options} onEdit={edit} />
    ) : row.id === TRUE_FREE_LOOK ? (
      <AimModeRow key="aim" options={options} onEdit={edit} />
    ) : row.id === GAME_FOV && options.gameFovOwnOnly !== null ? (
      <Line key={row.id} label={optionLabel(row)} iniKey={row.key} help={optionHelp(row)} mark={false}>
        <span className="text-right text-xs text-muted">
          <Failed lead="gameoptions.fov_own" why={options.gameFovOwnOnly} />
        </span>
      </Line>
    ) : (
      <Line key={row.id} label={optionLabel(row)} iniKey={row.key} help={optionHelp(row)} mark={rowState(row).kind !== "follows"}>
        <RowControl row={row} keys={options.keys} revision={revision} onEdit={edit} />
      </Line>
    );
  const advanced = listed("advanced");
  const show = (path: string) => {
    setNotice(null);
    ipc.openPath(path).catch((e) => setNotice({ tone: "problem", lead: "gameoptions.error.show", text: problemOf(e) }));
  };

  return (
    <section aria-labelledby="game-options-title" className="space-y-3">
      <div>
        <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
          <h2 id="game-options-title" className="font-display text-[15px] font-semibold text-ink">
            {t("gameoptions.title")}
          </h2>
          <div className="flex gap-2">
            {options.identity !== null && (
              <button type="button" className={smallButton} title={options.path} onClick={() => show(options.path)}>
                {t("gameoptions.show_file")}
              </button>
            )}
            {options.profile && (
              <button type="button" className={smallButton} title={options.profile} onClick={() => show(options.profile!)}>
                {t("gameoptions.show_profile")}
              </button>
            )}
          </div>
        </div>
        <p className="mt-0.5 text-xs text-muted">{summaryText(counts, total)}</p>
        {options.identity === null && (
          <p className="mt-0.5 text-xs text-muted">
            <T k="gameoptions.unwritten" args={{ path: <span className="selectable">{options.path}</span> }} />
          </p>
        )}
      </div>

      {notice && <NoticeLine notice={notice} />}
      {options.notEdited !== null ? (
        <Problem>
          <Said msg={options.notEdited} />
        </Problem>
      ) : (
        <>
          {clashes.map((clash) => (
            <p key={clash} role="status" className="text-sm text-caution">
              {clash}
            </p>
          ))}
          <fieldset className="space-y-4">
            <legend className="sr-only">{t("gameoptions.legend")}</legend>
            {groups().filter((g) => g.group !== "advanced").map(({ group, title }) => {
              const rows = listed(group);
              return (
                rows.length > 0 && (
                  <div key={group} className="space-y-1">
                    <h3 className="text-xs font-medium uppercase tracking-wide text-muted">{title}</h3>
                    <dl className="divide-y divide-line/60">{rows.map(line)}</dl>
                  </div>
                )
              );
            })}
            {advanced.length > 0 &&
              (all && !everything ? (
                <details className="space-y-1" open={advanced.some((r) => rowDiffers(options, r))}>
                  <summary className="cursor-pointer text-xs font-medium uppercase tracking-wide text-muted hover:text-ink">
                    {t("gameoptions.advanced")}
                  </summary>
                  <dl className="divide-y divide-line/60">{advanced.map(line)}</dl>
                </details>
              ) : (
                <div className="space-y-1">
                  <h3 className="text-xs font-medium uppercase tracking-wide text-muted">{t("gameoptions.advanced")}</h3>
                  <dl className="divide-y divide-line/60">{advanced.map(line)}</dl>
                </div>
              ))}
          </fieldset>
          {!everything && (
            <button type="button" className={smallButton} onClick={() => setShowAll((a) => !a)}>
              {t(all ? "gameoptions.show_fewer" : "gameoptions.show_all")}
            </button>
          )}
        </>
      )}
    </section>
  );
}

/** How many listed rows this game sets in its own file, and how many more its profile gives a value. */
export function differs(options: Options, shown: GameOptionRow[]): { setHere: number; profile: number } {
  const counted = shown.filter((r) => listedItself(r.id));
  let setHere = 0;
  let profile = 0;
  for (const row of counted) {
    const rows = standsFor(row.id).map((id) => gameRow(options, id));
    if (rows.some((r) => rowState(r).kind !== "follows")) setHere++;
    else if (rows.some((r) => r.own)) profile++;
  }
  return { setHere, profile };
}

/** The list's summary, `total` being how many rows it lists in all. */
function summaryText({ setHere, profile }: { setHere: number; profile: number }, total: number): string {
  if (setHere === 0 && profile === 0) return t("gameoptions.summary.none");
  const every = setHere + profile >= total;
  if (profile === 0) return t(every ? "gameoptions.summary.set_all" : "gameoptions.summary.set", { count: setHere });
  if (setHere === 0) return t(every ? "gameoptions.summary.profile_all" : "gameoptions.summary.profile", { count: profile });
  return t(every ? "gameoptions.summary.both_all" : "gameoptions.summary.both", { count: setHere, profile });
}

/** A row this game sets, holds a value the backend refuses, or takes from its profile. */
function rowDiffers(options: Options, row: GameOptionRow): boolean {
  return standsFor(row.id).map((id) => gameRow(options, id)).some((r) => rowState(r).kind !== "follows" || r.own);
}

/**
 * Where a key of HeadStart's own, the recenter key or the VR key, and a key this game's own file or
 * profile sets fire on one press. A key the game takes from Defaults.ini is warned about beside the
 * recenter key and the VR key instead.
 */
function ownClashes(options: Options, { recenter_key, vr }: SettingsView): string[] {
  // Only keys the backend binds in this game: no aim key without aim modes, no first person
  // key without first person.
  const bound = (id: string) => (options.ads || id !== AIM_MODE_KEY) && (options.firstPerson || id !== FIRST_PERSON_KEY);
  const own = options.rows
    .filter((r) => r.codec.kind === "hotkeys" && (r.held.state === "set" || r.own) && bound(r.id))
    .flatMap((r) => {
      const value = gameValue(r);
      return value?.kind === "hotkeys" ? [{ id: r.id, bindings: value.value }] : [];
    });
  const recenters = findClash(parseKeyText(recenter_key), own);
  const jumps = onWindows() ? findClash(parseKeyText(vr.key), own) : null;
  return [
    ...(recenters ? [clashText(recenters, "game")] : []),
    ...(jumps ? [t("settings.vr.key.clash.in_game", { key: bindingText(jumps.binding) })] : []),
  ];
}

function Line({
  label,
  iniKey,
  help,
  mark,
  children,
}: {
  label: string;
  iniKey: string;
  help: string;
  /** This game's file sets the row. */
  mark: boolean;
  children: ReactNode;
}) {
  return (
    <div className="grid grid-cols-[minmax(0,13rem)_1fr] gap-3 py-2">
      <dt className="pt-1 text-sm text-ink" title={help}>
        <span className="flex items-center gap-1.5">
          {label}
          {mark && <span className="h-1.5 w-1.5 flex-none rounded-full bg-action" role="img" aria-label={t("gameoptions.set_here")} />}
        </span>
        <div className="selectable font-mono text-[11px] text-muted">{iniKey}</div>
      </dt>
      <dd className="flex flex-wrap items-center justify-end gap-2 text-sm">{children}</dd>
    </div>
  );
}

/** Hands rows back to what they follow: the profile's value where it gives one, else your defaults. */
function ResetRows({ own, onReset }: { own: boolean; onReset: () => void }) {
  return (
    <button type="button" onClick={onReset} className={smallButton}>
      {resetLabel(own)}
    </button>
  );
}

function Note({ text }: { text: Told | null }) {
  if (text === null) return null;
  return (
    <span className="block w-full text-right text-xs text-muted">
      <Said msg={text} />
    </span>
  );
}

function RowControl({
  row,
  keys,
  revision,
  onEdit,
}: {
  row: GameOptionRow;
  keys: KeyInfo[];
  revision: number;
  onEdit: (edits: GameEdit[]) => Promise<void>;
}) {
  const set = (value: Value) => onEdit([{ kind: "set", id: row.id, value }]);
  const reset = <ResetRows own={row.own} onReset={() => onEdit(useDefaultEdits([row.id]))} />;
  const state = rowState(row);
  if (state.kind === "invalid") {
    return (
      <>
        <span role="alert" className="selectable text-right text-xs text-fault">
          <Failed lead="gameoptions.refused" args={{ line: `${row.key}=${state.text}`, value: state.fallback.text }} why={state.reason} />
        </span>
        {reset}
        <Note text={row.note} />
      </>
    );
  }
  const value = gameValue(row);
  return (
    <>
      {value ? (
        <OptionValue row={row} label={t("gameoptions.for_game", { option: optionLabel(row) })} value={value} keys={keys} revision={revision} onSet={set} />
      ) : (
        <span className="selectable text-ink">{state.kind === "setHere" ? state.text : state.fallback.text}</span>
      )}
      {state.kind === "setHere" ? (
        reset
      ) : (
        (row.own || !value) && <span className="text-xs text-muted">{followsText(row.own)}</span>
      )}
      <Note text={row.note} />
    </>
  );
}

function TrackingModeRow({ options, onEdit }: { options: Options; onEdit: (edits: GameEdit[]) => void }) {
  const rows = MODE_ROWS.map((id) => gameRow(options, id));
  const current = gameTrackingMode(options);
  const own = rows.some((r) => r.own);
  return (
    <Line label={t("gameoptions.tracking_mode.label")} mark={anySetHere(options, MODE_ROWS)} iniKey={`${ROTATION}, ${POSITION}`} help={t("gameoptions.tracking_mode.help")}>
      <Segmented
        label={t("gameoptions.tracking_mode.group")}
        options={trackingModes()}
        current={current}
        onPick={(mode) => void onEdit([{ kind: "trackingMode", mode }])}
      />
      {anySetHere(options, MODE_ROWS) ? (
        <ResetRows own={own} onReset={() => onEdit(useDefaultEdits(MODE_ROWS))} />
      ) : (
        own && <span className="text-xs text-muted">{followsText(true)}</span>
      )}
      <Refused rows={rows} />
      <Note text={rows[0].note} />
    </Line>
  );
}

/** The parts of a combined row whose value the backend refuses. */
function Refused({ rows }: { rows: GameOptionRow[] }) {
  return rows.map((row) => {
    const state = rowState(row);
    return (
      state.kind === "invalid" && (
        <span key={row.id} role="alert" className="selectable block w-full text-right text-xs text-fault">
          <Failed lead="gameoptions.refused" args={{ line: `${row.key}=${state.text}`, value: state.fallback.text }} why={state.reason} />
        </span>
      )
    );
  });
}

function AimModeRow({ options, onEdit }: { options: Options; onEdit: (edits: GameEdit[]) => void }) {
  const rows = AIM_ROWS.map((id) => gameRow(options, id));
  const current = gameAimMode(options);
  const modes = aimModes();
  return (
    <Line label={t("gameoptions.aim_mode.label")} mark={anySetHere(options, AIM_ROWS)} iniKey={`${TRUE_FREE_LOOK}, ${FREE_LOOK_MARKER}, ${STOCK_SIGHTS}`} help={modes.map((m) => t("gameoptions.aim_mode.explained", { mode: m.label, help: m.help })).join("\n")}>
      <Segmented
        label={t("gameoptions.aim_mode.group")}
        options={modes}
        current={current}
        onPick={(mode) => void onEdit([{ kind: "aimMode", mode }])}
      />
      {anySetHere(options, AIM_ROWS) && <ResetRows own={false} onReset={() => onEdit(useDefaultEdits(AIM_ROWS))} />}
      <Refused rows={rows} />
    </Line>
  );
}
