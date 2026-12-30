// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState } from "react";
import { Cable, Play, Square } from "lucide-react";
import { parseNumber, problemOf, Said, T, t, type Key, type Told } from "@/lib/i18n";
import { ipc, type SettingsEdit, type TrackerSmoothing, type TrackerView } from "@/lib/ipc";
import { changeSetting } from "@/lib/settings";
import { arrivalText, portErrorText, trackerLabel } from "@/lib/tracker";
import { Failed, type Failure } from "./Failed";
import { ResetButton, Slider, Switch } from "./OptionControls";
import { primaryButton, secondaryButton, smallButton } from "./buttons";

export const MAX_TRACKER_PORT = 65528;

export const percent = (v: number) => t("tracker.percent", { value: Math.round(v * 100) });

/** The Tracker page's top section: the tracker's UDP port, Stop and Start, smoothing for
 * trackers that send a raw signal, and the ports players two to eight send to. */
export function Connection({
  tracker,
  rate,
  webcam,
  portSet,
  smoothing,
  onPort,
  onResetPort,
  onTracking,
}: {
  tracker: TrackerView;
  /** Packets a second on player one's port since the page last counted, null until it has counted twice. */
  rate: number | null;
  webcam: boolean;
  portSet: boolean;
  smoothing: TrackerSmoothing;
  onPort: (port: number) => Promise<void>;
  onResetPort: () => Promise<void>;
  onTracking: (on: boolean) => Promise<void>;
}) {
  const [error, setError] = useState<Failure | null>(null);
  const [busy, setBusy] = useState(false);

  const act = async (lead: Key, f: () => Promise<void>) => {
    setBusy(true);
    setError(null);
    try {
      await f();
    } catch (e) {
      setError({ lead, why: problemOf(e) });
    } finally {
      setBusy(false);
    }
  };

  const port = String(tracker.port);
  return (
    <section className="space-y-3 rounded-xl border border-line/80 bg-panel/60 px-4 py-4" aria-labelledby="connection-title">
      <h2 id="connection-title" className="flex items-center gap-2 text-sm font-medium text-ink">
        <Cable className="h-4 w-4 text-muted" aria-hidden />
        {t("connection.title")}
      </h2>
      <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
        <p className={`text-sm ${tracker.error ? "text-fault" : "text-ink"}`}>{trackerLabel(tracker, webcam)}</p>
        {tracker.stopped ? (
          <button
            type="button"
            disabled={busy}
            onClick={() => void act("tracker.start_failed", () => onTracking(true))}
            className={primaryButton}
          >
            <Play className="h-4 w-4" aria-hidden />
            {t("tracker.start")}
          </button>
        ) : (
          <button
            type="button"
            disabled={busy}
            onClick={() => void act("tracker.stop_failed", () => onTracking(false))}
            className={`inline-flex items-center gap-1.5 ${secondaryButton}`}
          >
            <Square className="h-4 w-4" aria-hidden />
            {t("tracker.stop")}
          </button>
        )}
      </div>
      {tracker.state && (
        <p role="status" className="selectable tabular text-sm text-ink">
          {arrivalText(tracker.state, rate)}
        </p>
      )}
      {tracker.for_page && !tracker.error && (
        <p className="max-w-3xl text-xs text-muted">{t("connection.for_page", { port })}</p>
      )}
      <p className="max-w-3xl text-xs text-muted">
        {tracker.stopped ? t("connection.stopped", { port }) : t("connection.stop_frees", { port })}
      </p>
      {(tracker.error || tracker.players.some((p) => p.error)) && (
        <div className="space-y-1">
          {tracker.error && (
            <>
              <p role="alert" className="selectable text-sm text-fault">
                {portErrorText(tracker.error, "here")}
              </p>
              <p className="selectable text-xs text-muted">
                <T k="port.windows_said" args={{ detail: <span lang="en">{tracker.error.detail}</span> }} />
              </p>
            </>
          )}
          <button type="button" disabled={busy} onClick={() => void act("tracker.retry_failed", async () => void (await ipc.retryTracker()))} className={smallButton}>
            {t("tracker.retry")}
          </button>
        </div>
      )}
      {(tracker.state?.short_datagrams ?? 0) > 0 && (
        <p className="text-xs text-muted">{t("connection.short", { count: tracker.state?.short_datagrams ?? 0 })}</p>
      )}

      {error && (
        <p role="alert" className="selectable text-sm text-fault">
          <Failed {...error} />
        </p>
      )}

      <PortField id="tracker-port" port={tracker.port} portSet={portSet} onPort={onPort} onResetPort={onResetPort} />

      <Smoothing smoothing={smoothing} webcam={webcam} error={tracker.smoothing_error} />

      <div>
        <h3 className="text-sm text-ink">{t("connection.players.title")}</h3>
        <p className="max-w-3xl text-xs text-muted">{t("connection.players.about")}</p>
        <div className="mt-2 grid max-w-xl grid-cols-[minmax(5rem,auto)_minmax(5.5rem,auto)_minmax(3.5rem,auto)_minmax(0,1fr)] gap-x-4 gap-y-1">
          <div className="col-span-4 grid grid-cols-subgrid text-xs text-muted" aria-hidden>
            <span>{t("connection.players.player")}</span>
            <span>{t("connection.players.port")}</span>
            <span>{t("connection.players.smooth")}</span>
            <span>{t("connection.players.status")}</span>
          </div>
          <ul className="col-span-4 grid grid-cols-subgrid gap-y-1 text-sm">
            {tracker.players.map((p) => (
              <li key={p.player} className="col-span-4 grid grid-cols-subgrid items-center">
                <span className="text-muted">{t("connection.players.name", { player: String(p.player) })}</span>
                <span className="tabular text-ink">{t("connection.players.udp", { port: String(p.port) })}</span>
                <PlayerSwitch player={p.player} smoothing={smoothing} />
                <span
                  className={p.error ? "selectable text-fault" : p.live ? "text-good" : "text-muted"}
                  title={p.error ? t("port.windows_said", { detail: p.error.detail }) : undefined}
                >
                  <span className="block">{p.error ? portErrorText(p.error, "here") : p.live ? t("connection.players.live") : playerIdle(tracker)}</span>
                  {p.short_datagrams > 0 && <span className="block text-muted">{t("connection.player_short", { count: p.short_datagrams })}</span>}
                </span>
              </li>
            ))}
          </ul>
        </div>
      </div>
    </section>
  );
}

/** The tracker's UDP port, to type over and save, or put back to the default once it has been
 * set. The Tracker page shows it twice, so each takes an `id` of its own. */
export function PortField({
  id,
  port,
  portSet,
  onPort,
  onResetPort,
}: {
  id: string;
  port: number;
  portSet: boolean;
  onPort: (port: number) => Promise<void>;
  onResetPort: () => Promise<void>;
}) {
  const [draft, setDraft] = useState<string | null>(null);
  const [error, setError] = useState<"range" | { why: Told } | null>(null);
  const [busy, setBusy] = useState(false);
  const input = useRef<HTMLInputElement>(null);
  // The page's other port field may be the one that changed the port: what was typed here, and
  // what was wrong with it, were about the port before.
  useEffect(() => {
    setDraft(null);
    setError(null);
  }, [port]);

  /** The typed draft is done with once the port has changed. */
  const act = async (f: () => Promise<void>) => {
    setBusy(true);
    setError(null);
    try {
      await f();
      setDraft(null);
      input.current?.focus();
    } catch (e) {
      setError({ why: problemOf(e) });
    } finally {
      setBusy(false);
    }
  };

  const changed = draft !== null && draft !== String(port);
  const save = () => {
    if (!changed) return;
    const typed = parseNumber(draft);
    if (typed === null || !Number.isInteger(typed) || typed < 1 || typed > MAX_TRACKER_PORT) {
      setError("range");
      return;
    }
    void act(() => onPort(typed));
  };

  return (
    <>
      <form
        className="flex flex-wrap items-center gap-2"
        onSubmit={(e) => {
          e.preventDefault();
          save();
        }}
      >
        <label htmlFor={id} className="min-w-36 max-w-56 text-sm text-ink">
          {t("connection.port.label")}
        </label>
        <input
          id={id}
          ref={input}
          inputMode="numeric"
          aria-invalid={error !== null}
          aria-describedby={error ? `${id}-error` : undefined}
          value={draft ?? String(port)}
          onChange={(e) => setDraft(e.target.value)}
          onKeyDown={(e) => {
            if (e.key === "Escape") {
              setDraft(null);
              setError(null);
            }
          }}
          className="tabular w-24 rounded-lg border border-line bg-base px-2 py-1.5 text-sm text-ink outline-none focus:border-action/70"
        />
        <button type="submit" disabled={busy || !changed} className={smallButton}>
          {t("tracker.save")}
        </button>
        {portSet && <ResetButton label={t("connection.port.label")} disabled={busy} onReset={() => void act(onResetPort)} />}
      </form>
      {error && (
        <p id={`${id}-error`} role="alert" className="selectable text-sm text-fault">
          {error === "range" ? t("connection.port.range", { max: String(MAX_TRACKER_PORT) }) : <Failed lead="control.not_saved.setting" why={error.why} />}
        </p>
      )}
    </>
  );
}

/** A player's port with no tracker on it: closed while tracking is stopped or Auto head tracking has
 * no game on, otherwise open and waiting. */
function playerIdle(tracker: TrackerView): string {
  if (tracker.stopped) return t("connection.players.stopped");
  if (tracker.idle) return t("connection.players.idle");
  return t("connection.players.waiting");
}

/** Smoothing for trackers other than the webcam, off unless the player turns it on. Each game's
 * backend runs it after its jump gate. */
function Smoothing({ smoothing, webcam, error }: { smoothing: TrackerSmoothing; webcam: boolean; error: Told | null }) {
  const [problem, setProblem] = useState<Told | null>(null);
  const change = (edit: SettingsEdit) => {
    setProblem(null);
    return changeSetting(edit).then(
      () => undefined,
      (e) => setProblem(problemOf(e)),
    );
  };
  const on = smoothing.players.includes(1);
  return (
    <div className="space-y-2">
      <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
        <span id="smooth-player-1" className="min-w-36 max-w-56 text-sm text-ink">
          {t("connection.smooth.label")}
        </span>
        <Switch
          labelledBy="smooth-player-1"
          describedBy="smooth-note"
          on={on}
          disabled={webcam}
          onChange={(value) => change({ kind: "set", setting: { key: "tracker_smoothing_player", value: { player: 1, on: value } } })}
        />
        {smoothing.set.players && (
          <ResetButton label={t("connection.smooth.reset")} onReset={() => change({ kind: "reset", key: { key: "tracker_smoothing_players" } })} />
        )}
      </div>
      <p id="smooth-note" className="max-w-3xl text-xs text-muted">
        {webcam ? t("connection.smooth.webcam") : t("connection.smooth.about")}
      </p>
      <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
        <label className="min-w-36 max-w-56 text-sm text-ink" htmlFor="tracker-smoothing-amount">
          {t("connection.amount.label")}
        </label>
        <Slider
          id="tracker-smoothing-amount"
          label={t("connection.amount.label")}
          min={0}
          max={1}
          step={0.05}
          value={smoothing.amount}
          text={percent}
          onSet={(value) => change({ kind: "set", setting: { key: "tracker_smoothing_amount", value } })}
        />
        {smoothing.set.amount && (
          <ResetButton label={t("connection.amount.label")} onReset={() => change({ kind: "reset", key: { key: "tracker_smoothing_amount" } })} />
        )}
      </div>
      <p className="max-w-3xl text-xs text-muted">{t("connection.amount.about")}</p>
      {problem && (
        <p role="alert" className="selectable text-sm text-fault">
          <Failed lead="control.not_saved.setting" why={problem} />
        </p>
      )}
      {error && (
        <p role="alert" className="selectable text-sm text-fault">
          <Said msg={error} />
        </p>
      )}
    </div>
  );
}

function PlayerSwitch({ player, smoothing }: { player: number; smoothing: TrackerSmoothing }) {
  const [problem, setProblem] = useState<Told | null>(null);
  return (
    <>
      <Switch
        label={t("connection.players.smooth_label", { player: String(player) })}
        on={smoothing.players.includes(player)}
        onChange={(on) => {
          setProblem(null);
          changeSetting({ kind: "set", setting: { key: "tracker_smoothing_player", value: { player, on } } }).catch((e) =>
            setProblem(problemOf(e)),
          );
        }}
      />
      {problem && (
        // Its own row under the player's, so a long message does not push the columns apart.
        <span role="alert" className="selectable order-last col-span-4 text-xs text-fault">
          <Failed lead="control.not_saved.setting" why={problem} />
        </span>
      )}
    </>
  );
}
