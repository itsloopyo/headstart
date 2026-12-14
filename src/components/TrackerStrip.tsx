// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { HeadView } from "@/components/HeadView";
import { num, Said, t } from "@/lib/i18n";
import type { TrackerView, WebcamSession } from "@/lib/ipc";
import type { PoseFeed } from "@/lib/pose";
import { portErrorText, trackerLabel } from "@/lib/tracker";
import { centreLine } from "@/lib/webcam";

const GLOW = "radial-gradient(55% 65% at 50% 50%, rgba(61,139,234,0.10), transparent 70%)";

/** The tracker's state in one line: the error, the webcam's centre, or what is arriving. */
export function TrackerStatus({
  tracker,
  session,
  onTracker,
}: {
  tracker: TrackerView | null;
  session: WebcamSession | null;
  /** Shown as a link while nothing arrives, to the page where a tracker is set up. Left out on that page. */
  onTracker?: () => void;
}) {
  if (!tracker) return null;
  const webcamRunning = session?.running ?? false;
  const centre = centreLine(session);
  const port = String(tracker.port);
  // Off the Tracker page, TrackerWarning above the page says the rest, with a button to try again.
  if (tracker.error && onTracker) return <p className="text-sm text-fault">{trackerLabel(tracker, webcamRunning)}</p>;
  if (tracker.error)
    return (
      <p role="alert" className="selectable pointer-events-auto text-sm text-fault">
        {portErrorText(tracker.error, "here")}
        {tracker.error.kind === "other" && (
          <span lang="en" className="mt-0.5 block text-xs opacity-80">
            {tracker.error.detail}
          </span>
        )}
      </p>
    );
  let text: string;
  let tone = "text-muted";
  if (centre) {
    text = centre;
    tone = "text-caution";
  } else if (tracker.stopped) text = t("strip.stopped", { port });
  else if (tracker.idle) text = t("strip.idle", { port });
  else if (tracker.state?.live) {
    text = webcamRunning ? t("strip.webcam_live") : t("strip.tracker_live", { port });
    tone = "text-ink";
  } else {
    return (
      <p role="status" className="text-sm text-muted">
        {webcamRunning ? t("strip.waiting_webcam") : t("strip.waiting_tracker", { port })}{" "}
        {onTracker && (
          <button type="button" onClick={onTracker} className="pointer-events-auto text-left text-action underline-offset-4 hover:underline">
            {webcamRunning ? t("strip.see_webcam") : t("strip.get_tracker")}
          </button>
        )}
      </p>
    );
  }
  return (
    <p role="status" className={`text-sm ${tone}`}>
      {text}
    </p>
  );
}

function Readouts({ tracker }: { tracker: TrackerView | null }) {
  const p = tracker?.state?.pose;
  const live = tracker?.state?.live ?? false;
  const fmt = (v: number | undefined) => (v === undefined ? "--" : (v >= 0 ? "+" : "") + num(v, 1));
  const cells = (["yaw", "pitch", "roll", "x", "y", "z"] as const).map((axis, i) => ({
    axis,
    value: fmt(p?.[axis]),
    unit: i < 3 ? "°" : t("strip.cm"),
  }));
  // A 3 by 2 grid until the window is wide enough for one row.
  return (
    <dl
      className={`grid flex-none grid-cols-3 gap-x-3 gap-y-1 transition-opacity min-[1100px]:grid-cols-6 ${live ? "opacity-100" : "opacity-40"}`}
    >
      {cells.map(({ axis, value, unit }) => (
        <div key={axis} className="flex min-w-[60px] flex-col">
          <dt className="text-[11px] text-muted">{t(`strip.${axis}`)}</dt>
          {/* The label sizes the cell, so a longer number does not move the cells beside it. */}
          <dd className="tabular w-0 min-w-full whitespace-nowrap font-display text-base leading-snug text-ink">
            {value}
            <span className="ml-0.5 text-xs text-muted">{unit}</span>
          </dd>
        </div>
      ))}
    </dl>
  );
}

/** The head, its status and readouts in a strip across the top of every page. Off the Tracker
 * page, while nothing arrives, the status links to that page. */
export function TrackerStrip({
  tracker,
  session,
  pose,
  onTracker,
}: {
  tracker: TrackerView | null;
  session: WebcamSession | null;
  pose: PoseFeed;
  onTracker?: () => void;
}) {
  const live = tracker?.state?.live ?? false;
  return (
    <div className="flex min-h-[104px] flex-none items-center gap-5 border-b border-line/70 py-1 pl-4 pr-6">
      <div className="relative h-[96px] w-[110px] flex-none">
        <div className="absolute inset-0" style={{ background: GLOW }} aria-hidden />
        <HeadView pose={pose} live={live} />
      </div>
      <div className="min-w-0 flex-1">
        <TrackerStatus tracker={tracker} session={session} onTracker={onTracker} />
        {tracker?.smoothing_error && (
          <p role="alert" className="mt-1 text-xs text-fault">
            <Said msg={tracker.smoothing_error} />
          </p>
        )}
      </div>
      <div>
        <Readouts tracker={tracker} />
      </div>
    </div>
  );
}
