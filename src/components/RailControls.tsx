// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { LoaderCircle, Play, RefreshCw, Square } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { listCameras, relistCameras, useCameras } from "@/lib/cameras";
import { problemOf, t, type Told } from "@/lib/i18n";
import { ipc, type SettingsView, type TrackerView, type WebcamView } from "@/lib/ipc";
import { changeSetting } from "@/lib/settings";
import { listenLabel } from "@/lib/tracker";
import { cameraChoiceLine, sendOffLine, webcamToUse, type CameraAsk } from "@/lib/webcam";
import { setWebcamBusy, useWebcamBusy } from "@/lib/webcamBusy";
import { BubbleShell, SendOff } from "./Bubble";
import { primaryButton, smallButton } from "./buttons";
import { MAX_TRACKER_PORT } from "./Connection";
import { Failed, type Failure } from "./Failed";
import { Segmented, Select } from "./OptionControls";
import { ownPlayer } from "./WebcamCard";

/** Start and Stop for the webcam on the rail's Tracker row, whose note says what the webcam is
 * doing. Start uses the camera Auto webcam would: the one chosen, or the first listed when none
 * was. With none to start (the chosen one unplugged, or none plugged in) only Stop shows, while
 * one runs: the picker above asks for another, and the Tracker page says what to plug in. */
export function RailWebcamStart({ webcam, onWebcam }: { webcam: WebcamView; onWebcam: (view: WebcamView) => void }) {
  const { cameras } = useCameras();
  const busy = useWebcamBusy();
  const [problem, setProblem] = useState<Failure | null>(null);
  const running = webcam.session?.running ?? false;
  // A failed press is stale once the webcam starts or stops some other way.
  useEffect(() => setProblem(null), [running]);
  const use = cameras && webcamToUse(cameras, webcam.settings.camera);
  const camera = !use || use.is === "none" || use.is === "unplugged" ? null : (webcam.settings.camera ?? cameras![0].id);
  const act = async (lead: Failure["lead"], f: () => Promise<WebcamView>) => {
    setWebcamBusy(true);
    setProblem(null);
    try {
      onWebcam(await f());
    } catch (e) {
      setProblem({ lead, why: problemOf(e) });
    } finally {
      setWebcamBusy(false);
    }
  };
  if (!running && camera === null && !problem) return null;
  const Icon = busy ? LoaderCircle : running ? Square : Play;
  return (
    <>
      <button
        type="button"
        disabled={busy || (!running && camera === null)}
        aria-label={t(running ? "railctl.webcam.stop" : "railctl.webcam.start")}
        onClick={() =>
          running ? void act("webcam.stop_failed", () => ipc.stopWebcam()) : camera !== null && void act("webcam.start_failed", () => ipc.startWebcam(camera))
        }
        className={`absolute right-2 top-1/2 -translate-y-1/2 ${running ? `inline-flex items-center gap-1.5 ${smallButton}` : `${primaryButton} px-2 py-1 text-xs`}`}
      >
        <Icon className={`h-3.5 w-3.5 flex-none ${busy ? "animate-spin" : ""}`} aria-hidden />
        {t(running ? "webcam.stop" : "webcam.start")}
      </button>
      {problem && (
        <p role="alert" className="selectable px-3 pb-1 text-xs text-fault">
          <Failed {...problem} />
        </p>
      )}
    </>
  );
}

/** How often the cameras are listed again while the question waits on one being plugged in. */
export const RELIST_MS = 3000;

/** The webcam to track with, and a button that looks for webcams again, for one plugged in while
 * the window is in front. There is a picker only while there is one to pick: more than one is
 * plugged in, or the one chosen is not. Otherwise the row names the only webcam, or says there is
 * none. The picker shows the camera a running webcam is on, which Auto webcam may have picked, and
 * choosing another moves the tracking to it. When `ask` is now, a bubble beside it asks for the
 * pick until one is made or the player puts it off. The send-off, while one is owed, shows beside
 * the row once no question is left to ask. */
export function RailWebcam({
  saved,
  webcam,
  onWebcam,
  ask,
  sendOff,
}: {
  saved: string | null;
  webcam: WebcamView | null;
  onWebcam: (view: WebcamView) => void;
  ask: CameraAsk;
  /** What the send-off's line is written from and what marks it read, null when none is owed. */
  sendOff: { autoInject: boolean; autoWebcam: boolean; onRead: () => void } | null;
}) {
  const { cameras, error } = useCameras();
  const busy = useWebcamBusy();
  const [problem, setProblem] = useState<Failure | null>(null);
  const [moved, setMoved] = useState(false);
  // Not now holds until Headstart next starts.
  const [putOff, setPutOff] = useState(false);
  const missing = saved !== null && cameras !== null && !cameras.some((c) => c.id === saved);
  const pick = cameras !== null && (cameras.length > 1 || (missing && cameras.length > 0));
  const question = pick && !putOff ? cameraChoiceLine(cameras, saved) : null;
  const line = ask === "now" ? question : null;
  const use = cameras && webcamToUse(cameras, saved);
  // The send-off is the last word, so it waits for a question that is still to be asked.
  const bye =
    sendOff !== null && use !== null && (ask === "no" || !question)
      ? { line: sendOffLine({ ...sendOff, webcamRunning: webcam?.session?.running ?? false, webcam: use }), onRead: sendOff.onRead }
      : null;
  // Plugging the camera in takes the question away, and changes a send-off about a webcam that
  // is not there, without the window being left.
  const waiting = (ask === "now" && !putOff && missing) || (bye !== null && (use?.is === "none" || use?.is === "unplugged"));
  useEffect(() => {
    if (!waiting) return;
    const timer = setInterval(relistCameras, RELIST_MS);
    return () => clearInterval(timer);
  }, [waiting]);
  // Auto webcam lists the cameras itself, and can start one plugged in since this list was made.
  const tracking = webcam?.camera ?? null;
  const unlisted = tracking !== null && cameras !== null && !cameras.some((c) => c.id === tracking);
  useEffect(() => {
    if (unlisted) relistCameras();
  }, [unlisted, tracking]);
  // Each press turns the button's icon once: a listing is over too soon to see, and may find
  // nothing new.
  const [presses, setPresses] = useState(0);
  const choose = async (id: string) => {
    setWebcamBusy(true);
    setProblem(null);
    setMoved(false);
    try {
      await changeSetting({ kind: "set", setting: { key: "webcam_camera", value: id } });
      const view = await ipc.moveWebcam(id);
      onWebcam(view);
      setMoved(view.camera === id);
    } catch (e) {
      setProblem({ lead: "railctl.webcam.switch_failed", why: problemOf(e) });
    } finally {
      setWebcamBusy(false);
    }
  };
  const never = async () => {
    setProblem(null);
    try {
      await changeSetting({ kind: "set", setting: { key: "webcam_ask_camera", value: false } });
    } catch (e) {
      setProblem({ lead: "control.not_saved.setting", why: problemOf(e) });
    }
  };
  const on = webcam?.camera ?? saved;
  const known = pick && cameras.some((c) => c.id === on);
  // A camera that will not open stops the session after the move has answered. A session that
  // had stopped before the choice was not moved, and its error is not about this camera.
  const stopped = moved && webcam?.session && !webcam.session.running ? webcam.session.error : null;
  return (
    <>
      <div className="mx-3 border-t border-line/60" />
      <div
        // Focus is not moved into the question's bubble, so Escape puts it off from the picker
        // too, and reads a send-off that shows after a pick.
        onKeyDown={(e) => {
          if (e.key !== "Escape") return;
          if (line) setPutOff(true);
          else if (bye) bye.onRead();
        }}
        className={`relative space-y-1.5 rounded-xl px-3 py-2.5 ${line ? "ring-2 ring-action/70" : ""}`}
      >
        {pick ? (
          <label htmlFor="rail-webcam" className="block text-sm text-ink">
            {t("railctl.webcam.label")}
          </label>
        ) : (
          <p className="text-sm text-ink">{t("railctl.webcam.label")}</p>
        )}
        <div className="flex items-center gap-2">
          {pick ? (
            <Select
              id="rail-webcam"
              value={known && on !== null ? on : ""}
              disabled={busy}
              aria-describedby={line ? "rail-webcam-tip" : undefined}
              onChange={(e) => void choose(e.target.value)}
              className="min-w-0 flex-1"
            >
              {!known && (
                <option value="" disabled>
                  {t("railctl.webcam.choose")}
                </option>
              )}
              {cameras.map((c) => (
                <option key={c.id} value={c.id}>
                  {c.name}
                </option>
              ))}
            </Select>
          ) : (
            <p role="status" className="min-w-0 flex-1 truncate text-sm text-muted" title={cameras?.[0]?.name}>
              {cameras?.[0]?.name ?? (error ? "" : t(cameras ? "railctl.webcam.none" : "webcam.listing"))}
            </p>
          )}
          <button
            type="button"
            disabled={busy}
            onClick={() => {
              setPresses((n) => n + 1);
              listCameras();
            }}
            aria-label={t("webcam.look_again")}
            title={t("webcam.look_again")}
            className="flex-none rounded-lg border border-line p-2 text-ink transition-colors hover:bg-raised disabled:opacity-50"
          >
            <RefreshCw className="h-3.5 w-3.5 transition-transform duration-500 motion-reduce:transition-none" style={{ transform: `rotate(${presses * 360}deg)` }} aria-hidden />
          </button>
        </div>
        {error && (
          <p className="selectable text-xs text-fault">
            <Failed lead="railctl.webcam.list_failed" why={error} />
          </p>
        )}
        {problem && (
          <p role="alert" className="selectable text-xs text-fault">
            <Failed {...problem} />
          </p>
        )}
        {stopped && (
          <p role="alert" className="selectable text-xs text-fault">
            <Failed lead="railctl.webcam.stopped" why={stopped} />
          </p>
        )}
        {line && (
          <BubbleShell onEscape={() => setPutOff(true)}>
            <p id="rail-webcam-tip" className="text-sm text-ink">
              {line}
            </p>
            <div className="mt-3 flex flex-wrap items-center justify-end gap-2">
              <button type="button" onClick={() => void never()} className="rounded-lg px-2 py-1 text-xs text-muted transition-colors hover:text-ink">
                {t("railctl.webcam.never")}
              </button>
              <button type="button" onClick={() => setPutOff(true)} className={primaryButton}>
                {t("railctl.webcam.not_now")}
              </button>
            </div>
          </BubbleShell>
        )}
        {bye && <SendOff {...bye} />}
      </div>
    </>
  );
}

/** The UDP port this PC listens on for a tracker, with whether one is sending, and the port the webcam
 * sends to when that is another app's. */
export function RailPorts({ settings, tracker, webcam }: { settings: SettingsView; tracker: TrackerView | null; webcam: boolean }) {
  const port = settings.tracker_port;
  const sendPort = settings.webcam.send_port;
  const player = sendPort === null ? null : ownPlayer(port, sendPort);
  // The webcam can also come back in as a player after the first, on a port of its own.
  const webcamHere = webcam && (player === null || player === 1);
  return (
    <div role="group" aria-labelledby="rail-ports-label" className="space-y-2 px-3 py-2.5">
      <p id="rail-ports-label" className="text-xs font-medium text-muted">
        {t("railctl.ports.title")}
      </p>
      <div className="grid grid-cols-2 items-end gap-3">
        <RailPort
          id="rail-input-port"
          label={t("railctl.input.label")}
          saveLabel={t("railctl.input.save")}
          resetLabel={t("railctl.input.reset")}
          description={t("railctl.input.help")}
          statusId={tracker ? "rail-listen-state" : undefined}
          value={port}
          max={MAX_TRACKER_PORT}
          isSet={settings.tracker_port_set}
          onSet={(value) => changeSetting({ kind: "set", setting: { key: "tracker_port", value } })}
          onReset={() => changeSetting({ kind: "reset", key: { key: "tracker_port" } })}
        />
        <RailPort
          id="rail-output-port"
          label={t("railctl.output.label")}
          saveLabel={t("railctl.output.save")}
          resetLabel={t("railctl.output.reset")}
          description={t("railctl.output.help")}
          value={sendPort}
          placeholder="HeadStart"
          max={65535}
          isSet={sendPort !== null}
          onSet={(value) => changeSetting({ kind: "set", setting: { key: "webcam_send_port", value } })}
          onReset={() => changeSetting({ kind: "reset", key: { key: "webcam_send_port" } })}
        />
      </div>
      {tracker && (
        <p id="rail-listen-state" className={`text-xs ${!tracker.stopped && !tracker.idle && tracker.error ? "text-fault" : "text-muted"}`}>
          {listenLabel(tracker, webcamHere)}
        </p>
      )}
      {player !== null && sendPort !== null && (
        <p role="status" className="text-xs text-caution">
          {t("railctl.port.own", { port: String(sendPort), player })}
        </p>
      )}
    </div>
  );
}

/** Whose response curves shape player 1's trackers other than the webcam: each tracker's own, or
 * the Tracking response card's. A tracker shapes a pose before it sends it, which HeadStart cannot
 * undo, so its own curves are to be left even under HeadStart's. */
export function RailCurves({ headstart, onPick }: { headstart: boolean; onPick: (headstart: boolean) => void }) {
  const label = t("railctl.curves.label");
  return (
    <div className="space-y-1.5 px-3 py-2.5">
      <div title={t("railctl.curves.help")} className="flex flex-wrap items-center justify-between gap-x-3 gap-y-1.5">
        <span className="text-sm text-ink">{label}</span>
        <Segmented
          label={label}
          describedBy={headstart ? "rail-curves-desc rail-curves-even" : "rail-curves-desc"}
          options={[
            { mode: "tracker", label: t("railctl.curves.tracker") },
            { mode: "headstart", label: "HeadStart" },
          ]}
          current={headstart ? "headstart" : "tracker"}
          onPick={(mode) => onPick(mode === "headstart")}
        />
      </div>
      <p id="rail-curves-desc" className="sr-only">
        {t("railctl.curves.help")}
      </p>
      {headstart && (
        <p id="rail-curves-even" className="text-xs text-muted">
          {t("railctl.curves.even")}
        </p>
      )}
    </div>
  );
}

const railPortButton = "rounded px-1 text-xs transition-colors disabled:opacity-50";

/** A port to type over. Enter or Save saves it, and Escape puts back what was there. Leaving
 * the box saves nothing, as the window going behind another leaves it too, half typed. With a
 * `placeholder` the port may be left empty, which resets it. The rail is short of room, so
 * `description` shows on hover and is read out, and is not drawn. */
function RailPort({
  id,
  label,
  saveLabel,
  resetLabel,
  description,
  statusId,
  value,
  placeholder,
  max,
  isSet,
  onSet,
  onReset,
}: {
  id: string;
  label: string;
  /** What a screen reader calls the Save and Reset buttons. */
  saveLabel: string;
  resetLabel: string;
  description: string;
  /** The line that says how the port is doing. */
  statusId?: string;
  value: number | null;
  placeholder?: string;
  max: number;
  isSet: boolean;
  onSet: (port: number) => Promise<unknown>;
  onReset: () => Promise<unknown>;
}) {
  const [draft, setDraft] = useState<string | null>(null);
  const [error, setError] = useState<"range" | { why: Told } | null>(null);
  const [busy, setBusy] = useState(false);
  const input = useRef<HTMLInputElement>(null);
  // The Tracker page sets these ports too: what was typed here was about the port before.
  useEffect(() => {
    setDraft(null);
    setError(null);
  }, [value]);

  const text = draft === null ? null : draft.normalize("NFKC").trim();
  const typed = text !== null && /^\d+$/.test(text) ? Number(text) : null;
  const changed = text !== null && text !== (value === null ? "" : String(value)) && (typed === null || typed !== value);

  const run = async (f: () => Promise<unknown>) => {
    setBusy(true);
    setError(null);
    try {
      await f();
      setDraft(null);
      // A box left focused counts as typing, which holds the recenter key off.
      input.current?.blur();
    } catch (e) {
      setError({ why: problemOf(e) });
    } finally {
      setBusy(false);
    }
  };
  const save = () => {
    if (busy) return;
    if (!changed) {
      setDraft(null);
      setError(null);
      return;
    }
    if (text === "" && placeholder !== undefined) {
      void run(onReset);
      return;
    }
    if (typed === null || typed < 1 || typed > max) {
      setError("range");
      return;
    }
    void run(() => onSet(typed));
  };

  return (
    <div className="min-w-0 space-y-1" title={description}>
      <div className="flex flex-wrap items-baseline justify-between gap-x-1">
        <label htmlFor={id} className="text-sm text-ink">
          {label}
        </label>
        {changed ? (
          <button type="button" disabled={busy} onClick={save} aria-label={saveLabel} className={`${railPortButton} text-action hover:text-ink`}>
            {t("railctl.port.save")}
          </button>
        ) : (
          isSet && (
            <button
              type="button"
              disabled={busy}
              onClick={() => void run(onReset)}
              aria-label={resetLabel}
              className={`${railPortButton} text-muted hover:text-ink`}
            >
              {t("railctl.port.reset")}
            </button>
          )
        )}
      </div>
      <input
        id={id}
        ref={input}
        inputMode="numeric"
        readOnly={busy}
        placeholder={placeholder}
        aria-invalid={error !== null}
        aria-describedby={[`${id}-desc`, statusId, error && `${id}-error`].filter(Boolean).join(" ")}
        value={draft ?? (value === null ? "" : String(value))}
        onChange={(e) => {
          setDraft(e.target.value);
          setError(null);
        }}
        onKeyDown={(e) => {
          // Enter and Escape also end an input method's composing.
          if (e.nativeEvent.isComposing) return;
          if (e.key === "Enter") save();
          if (e.key === "Escape") {
            setDraft(null);
            setError(null);
          }
        }}
        className="tabular w-full rounded-lg border border-line bg-base px-2 py-1.5 text-sm text-ink outline-none focus:border-action/70"
      />
      <p id={`${id}-desc`} className="sr-only">
        {description}
      </p>
      {error && (
        <p id={`${id}-error`} role="alert" className="selectable text-xs text-fault">
          {error === "range" ? t("railctl.port.range", { max: String(max) }) : <Failed lead="railctl.port.not_saved" why={error.why} />}
        </p>
      )}
    </div>
  );
}
