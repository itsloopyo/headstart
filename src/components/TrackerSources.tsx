// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useMemo, useRef, useState } from "react";
import { Copy, ExternalLink, Radio } from "lucide-react";
import { encode } from "uqr";
import { problemOf, T, t, type Told } from "@/lib/i18n";
import { ipc, type TrackerSmoothing, type TrackerView, type WebcamView } from "@/lib/ipc";
import { useWindowShown } from "@/lib/windowShown";
import { Problem } from "./OptionControls";
import { primaryButton, smallButton } from "./buttons";
import { Connection, PortField } from "./Connection";
import { Failed } from "./Failed";
import { Firewall } from "./Firewall";
import { Card } from "./SourceCard";
import { WebcamCard } from "./WebcamCard";
import { WebcamResponse } from "./WebcamResponse";
import { WebcamSettings } from "./WebcamSettings";
import { setWebcamBusy, useWebcamBusy } from "@/lib/webcamBusy";

/** How often the page asks to keep the port open; the backend's lease lasts 5 s. */
const HOLD_EVERY_MS = 2000;
/** How often the page counts the packets that arrived, for the packets a second. */
const COUNT_EVERY_MS = 1000;
/** How long the copy button says Copied. */
const COPIED_SHOWN_MS = 2000;

/** Keeps the tracker port open while the page shows, so a tracker can be checked with Auto head tracking
 * on. Not asked while the window is hidden: the backend holds the port only for a focused window. */
function useHoldPort(shown: boolean): Told | null {
  const [error, setError] = useState<Told | null>(null);
  useEffect(() => {
    if (!shown) return;
    const hold = () =>
      ipc.holdTrackerPort().then(
        () => setError(null),
        (e) => setError(problemOf(e)),
      );
    void hold();
    const id = setInterval(() => void hold(), HOLD_EVERY_MS);
    return () => clearInterval(id);
  }, [shown]);
  return error;
}

/** Packets a second on player one's port, counted every second; null until counted twice, and
 * again after the port reopens, which starts its count from nothing. */
function usePacketRate(tracker: TrackerView | null): number | null {
  const latest = useRef(tracker);
  latest.current = tracker;
  const last = useRef<{ at: number; packets: number; port: number } | null>(null);
  const counted = useRef<TrackerView | null>(null);
  const [rate, setRate] = useState<number | null>(null);
  useEffect(() => {
    const count = () => {
      const view = latest.current;
      const state = view?.state ?? null;
      const prev = last.current;
      const at = performance.now();
      // Two counts a moment apart, as a remount gives, say nothing about the rate.
      if (state && prev && prev.port === state.port && at - prev.at < COUNT_EVERY_MS / 2) return;
      // The view counted last time is one nothing has replaced, as while the window is off
      // screen: its packets are old, and the ones that came since belong to no one second.
      const fresh = view !== counted.current;
      counted.current = view;
      last.current = fresh ? state && { at, packets: state.packets, port: state.port } : null;
      setRate(fresh && state && prev && prev.port === state.port && state.packets >= prev.packets ? ((state.packets - prev.packets) * 1000) / (at - prev.at) : null);
    };
    count();
    const id = setInterval(count, COUNT_EVERY_MS);
    return () => clearInterval(id);
  }, []);
  return rate;
}

/** Where head tracking comes from: the webcam on this PC, or any OpenTrack compatible tracker,
 * Headcam among them. The connection, the players and smoothing wait under Advanced settings. */
export function TrackerSources({
  tracker,
  portSet,
  smoothing,
  trackerResponse,
  onPort,
  onResetPort,
  onTracking,
  webcam,
  onWebcam,
}: {
  tracker: TrackerView | null;
  portSet: boolean;
  smoothing: TrackerSmoothing;
  trackerResponse: boolean;
  onPort: (port: number) => Promise<void>;
  onResetPort: () => Promise<void>;
  onTracking: (on: boolean) => Promise<void>;
  webcam: WebcamView | null;
  onWebcam: (view: WebcamView) => void;
}) {
  const port = tracker?.port ?? 4242;
  const holdError = useHoldPort(useWindowShown().shown);
  const rate = usePacketRate(tracker);
  const [address, setAddress] = useState<string | null>(null);
  const [addressError, setAddressError] = useState<Told | null>(null);
  const [advanced, setAdvanced] = useState(false);
  useEffect(() => {
    ipc.lanAddress().then(setAddress, (e) => setAddressError(problemOf(e)));
  }, []);
  // What went wrong with the port, and Try again, are in the Connection section under Advanced settings.
  const portFailed = tracker?.error != null;
  useEffect(() => {
    if (portFailed) setAdvanced(true);
  }, [portFailed]);
  const webcamBusy = useWebcamBusy();
  const [headcamError, setHeadcamError] = useState<Told | null>(null);
  const openHeadcam = () => {
    setHeadcamError(null);
    ipc.openHeadcamSite().catch((e) => setHeadcamError(problemOf(e)));
  };

  return (
    <section className="enter-panel flex flex-col gap-5" aria-labelledby="tracker-title">
      <header>
        <h1 id="tracker-title" className="font-display text-2xl font-semibold text-ink">
          {t("tracker.title")}
        </h1>
        <p className="mt-1 max-w-3xl text-sm text-muted">{t("tracker.intro")}</p>
      </header>

      {holdError && (
        <Problem>
          <Failed lead="tracker.hold_failed" why={holdError} />
        </Problem>
      )}
      {tracker && <Blocked tracker={tracker} onTracking={onTracking} />}

      {webcam && <WebcamCard port={port} webcam={webcam} onWebcam={onWebcam} busy={webcamBusy} setBusy={setWebcamBusy} />}

      <Card icon={<Radio className="h-4 w-4" aria-hidden />} title={t("tracker.opentrack.title")}>
        <p className="max-w-3xl text-sm text-muted">{t("tracker.opentrack.about", { port: String(port) })}</p>
        <Target address={address} addressError={addressError} port={port} />
        {tracker && <PortField id="opentrack-port" port={port} portSet={portSet} onPort={onPort} onResetPort={onResetPort} />}
        {tracker && <Firewall tracker={tracker} />}
        <p className="max-w-3xl text-xs text-muted">
          {t("tracker.opentrack.players", { first: String(port + 1), last: String(port + 7), port: String(port) })}
        </p>
        <div className="flex flex-wrap items-center gap-4">
          {address && tracker && <HeadcamCode address={address} port={tracker.port} />}
          <div className="min-w-60 max-w-xl flex-1 space-y-3">
            <p className="text-sm text-muted">{t("tracker.headcam.about")}</p>
            {address && tracker && <p className="text-sm text-muted">{t("tracker.headcam.scan")}</p>}
            <button type="button" onClick={openHeadcam} className={`${smallButton} inline-flex items-center gap-1.5`}>
              <ExternalLink className="h-3.5 w-3.5" aria-hidden />
              {t("tracker.headcam.open")}
            </button>
          </div>
        </div>
        {headcamError && (
          <p role="alert" className="selectable text-sm text-fault">
            <Failed lead="tracker.headcam.failed" why={headcamError} />
          </p>
        )}
      </Card>

      <details open={advanced} onToggle={(e) => setAdvanced(e.currentTarget.open)}>
        <summary className="cursor-pointer text-sm text-muted hover:text-ink">{t("tracker.advanced")}</summary>
        <div className="mt-3 space-y-5">
          {webcam && <WebcamSettings webcam={webcam} onWebcam={onWebcam} busy={webcamBusy} setBusy={setWebcamBusy} />}
          {webcam && <WebcamResponse webcam={webcam} onWebcam={onWebcam} busy={webcamBusy} open={advanced} others={trackerResponse} otherLive={tracker?.state?.live ?? false} />}
          {tracker && (
            <Connection
              tracker={tracker}
              rate={rate}
              webcam={webcam?.feeds_headstart ?? false}
              portSet={portSet}
              smoothing={smoothing}
              onPort={onPort}
              onResetPort={onResetPort}
              onTracking={onTracking}
            />
          )}
        </div>
      </details>
    </section>
  );
}

/** Tracking stopped, or its port could not be opened: nothing reaches a game until this is
 * dealt with, so it shows outside Advanced settings. */
function Blocked({ tracker, onTracking }: { tracker: TrackerView; onTracking: (on: boolean) => Promise<void> }) {
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<Told | null>(null);
  if (!tracker.stopped && !tracker.error) return null;
  const act = async (f: () => Promise<unknown>) => {
    setBusy(true);
    setError(null);
    try {
      await f();
    } catch (e) {
      setError(problemOf(e));
    } finally {
      setBusy(false);
    }
  };
  return (
    <div className="flex flex-wrap items-center gap-x-4 gap-y-2 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3">
      <p className="text-sm text-ink">
        {tracker.stopped ? t("tracker.blocked.stopped") : t("tracker.blocked.port")}
      </p>
      <button
        type="button"
        disabled={busy}
        onClick={() => void act(tracker.stopped ? () => onTracking(true) : () => ipc.retryTracker())}
        className={primaryButton}
      >
        {tracker.stopped ? t("tracker.start") : t("tracker.retry")}
      </button>
      {error && (
        <p role="alert" className="selectable w-full text-sm text-fault">
          <Failed lead={tracker.stopped ? "tracker.start_failed" : "tracker.retry_failed"} why={error} />
        </p>
      )}
    </div>
  );
}

/** Modules of white around the code, the quiet zone the QR standard asks a scanner be given. */
const QR_QUIET_ZONE = 4;
/** Each module's width on screen, a whole number so every module is drawn the same size. */
const QR_MODULE_PX = 5;

/** The headcam:// link Headcam reads this PC's address and port from, as a QR code. Headcam refuses
 * a link with the port after the address, as in headcam://192.168.1.2:4242. The code is black on
 * white whatever the window's colours, as scanners expect. */
function HeadcamCode({ address, port }: { address: string; port: number }) {
  const link = `headcam://${address}?tracking=${port}`;
  // The page draws again 30 times a second with the tracker's state; the code changes only with the link.
  const { size, dark } = useMemo(() => {
    const { size, data } = encode(link, { ecc: "M", border: QR_QUIET_ZONE });
    return { size, dark: data.flatMap((row, y) => row.flatMap((on, x) => (on ? [`M${x},${y}h1v1h-1z`] : []))).join("") };
  }, [link]);
  return (
    <svg
      role="img"
      aria-label={t("tracker.headcam.code", { link })}
      viewBox={`0 0 ${size} ${size}`}
      width={size * QR_MODULE_PX}
      height={size * QR_MODULE_PX}
      shapeRendering="crispEdges"
      className="shrink-0 rounded-lg"
    >
      <rect width={size} height={size} fill="#fff" />
      <path d={dark} fill="#000" />
    </svg>
  );
}

/** This PC's address and the port, large enough to read across a room and type into a phone. */
function Target({ address, addressError, port }: { address: string | null; addressError: Told | null; port: number }) {
  // "done" with the copy's number, so each copy shows Copied for its own 2 s; or why it failed.
  const [copied, setCopied] = useState<{ done: number } | { failed: Told } | null>(null);
  const done = copied !== null && "done" in copied;
  useEffect(() => {
    if (!done) return;
    const id = setTimeout(() => setCopied(null), COPIED_SHOWN_MS);
    return () => clearTimeout(id);
  }, [copied, done]);
  if (addressError)
    return (
      <p className="selectable text-sm text-fault">
        <Failed lead="tracker.target.failed" why={addressError} />
      </p>
    );
  const copy = (text: string) =>
    navigator.clipboard.writeText(text).then(
      () => setCopied((c) => ({ done: (c !== null && "done" in c ? c.done : 0) + 1 })),
      (e) => setCopied({ failed: problemOf(e) }),
    );
  return (
    <div className="space-y-1">
      <p className="flex flex-wrap items-center gap-x-3 gap-y-2 text-base text-ink">
        <span>
          <T k="tracker.target.address" args={{ address: <code className="selectable tabular rounded bg-raised px-2 py-0.5 text-lg">{address ?? "..."}</code> }} />
        </span>
        <span>
          <T k="tracker.target.port" args={{ port: <code className="selectable tabular rounded bg-raised px-2 py-0.5 text-lg">{port}</code> }} />
        </span>
        {address && (
          <button type="button" className={`${smallButton} inline-flex items-center gap-1.5`} onClick={() => void copy(address)}>
            <Copy className="h-3.5 w-3.5" aria-hidden />
            {done ? t("tracker.target.copied") : t("tracker.target.copy")}
          </button>
        )}
      </p>
      {copied !== null && "failed" in copied && (
        <p className="selectable text-xs text-fault">
          <Failed lead="tracker.target.copy_failed" why={copied.failed} />
        </p>
      )}
    </div>
  );
}
