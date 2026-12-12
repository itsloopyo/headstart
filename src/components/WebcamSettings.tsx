// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, type ReactNode } from "react";
import { Webcam as WebcamIcon } from "lucide-react";
import { num, problemOf, t } from "@/lib/i18n";
import { ipc, type MoveFilter, type Setting, type SettingKey, type SmoothingEngine, type WebcamSession, type WebcamView } from "@/lib/ipc";
import { changeSetting } from "@/lib/settings";
import { Problem, ResetButton, Segmented, Slider, Switch } from "./OptionControls";
import { percent } from "./Connection";
import { Failed } from "./Failed";
import { Card } from "./SourceCard";
import { smallButton } from "./buttons";
import { useWebcamAct } from "./WebcamCard";

const ENGINES: SmoothingEngine[] = ["steady", "headlock", "accela", "one_euro", "off"];

const MOVE_FILTERS: MoveFilter[] = ["one_euro", "accela", "off"];

const FOV_MIN = 30;
const FOV_MAX = 120;

/** The webcam's field of view and smoothing, and what the running session reports. */
export const WebcamSettings = memo(function WebcamSettings({
  webcam,
  onWebcam,
  busy,
  setBusy,
}: {
  webcam: WebcamView;
  onWebcam: (view: WebcamView) => void;
  busy: boolean;
  setBusy: (busy: boolean) => void;
}) {
  const { error, setError, act } = useWebcamAct(onWebcam, setBusy);
  const session = webcam.session;
  const tune = (setting: Setting) =>
    void act("control.not_saved.setting", async () => {
      await changeSetting({ kind: "set", setting });
      return ipc.webcamState();
    });
  // A slider's step: the running session takes it at once, while the slider is still held, so
  // the form is not disabled for it. The promise holds the slider's next write back.
  const tuneLive = async (setting: Setting) => {
    setError(null);
    try {
      await changeSetting({ kind: "set", setting });
      onWebcam(await ipc.webcamState());
    } catch (e) {
      setError({ lead: "control.not_saved.setting", why: problemOf(e) });
    }
  };
  const reset = (key: SettingKey) =>
    void act("control.not_saved.setting", async () => {
      await changeSetting({ kind: "reset", key });
      return ipc.webcamState();
    });
  const set = webcam.settings.set;
  const measured = !set.fov_deg && !!session?.running && session.fov_measured;

  return (
    <Card icon={<WebcamIcon className="h-4 w-4" aria-hidden />} title={t("webcam.settings.title")}>
      {session?.running && <Readout session={session} />}
      <fieldset disabled={busy} className="space-y-3 border-t border-line/70 pt-3">
        <legend className="sr-only">{t("webcam.settings.legend")}</legend>
        {(webcam.settings.engine === "steady" || webcam.settings.engine === "headlock") && (
          <p className="text-xs text-muted">{t("webcam.settings.steady", { headlock: webcam.settings.headlock_label })}</p>
        )}
        <Fov
          value={measured ? Math.round(session.fov_deg) : webcam.settings.fov_deg}
          measured={measured}
          listed={webcam.settings.fov_listed}
          onSet={(value) => tuneLive({ key: "webcam_fov", value })}
          onReset={set.fov_deg ? () => reset({ key: "webcam_fov" }) : undefined}
        />
        <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
          <span className="min-w-36 max-w-56 text-sm text-ink">{t("webcam.engine.label")}</span>
          <Segmented
            label={t("webcam.engine.filter")}
            options={ENGINES.map((mode) => ({ mode, label: mode === "headlock" ? webcam.settings.headlock_label : t(`webcam.engine.${mode}`) }))}
            current={webcam.settings.engine}
            onPick={(value) => tune({ key: "webcam_smoothing_engine", value })}
          />
          {set.engine && <ResetButton label={t("webcam.engine.filter")} onReset={() => reset({ key: "webcam_smoothing_engine" })} />}
        </div>
        {webcam.settings.engine !== "off" && webcam.settings.engine !== "steady" && (
          <LabelledSlider
            setting="amount"
            min={0}
            max={1}
            step={0.05}
            value={webcam.settings.smoothing}
            text={percent}
            help={webcam.settings.engine === "headlock" ? t("webcam.amount.help_hold") : t("webcam.amount.help")}
            onSet={(value) => tuneLive({ key: "webcam_smoothing_amount", value })}
            onReset={set.smoothing ? () => reset({ key: "webcam_smoothing_amount" }) : undefined}
          />
        )}
        {webcam.settings.engine === "headlock" && (
          <div className="space-y-1">
            <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
              <span className="min-w-36 max-w-56 text-sm text-ink">{t("webcam.move_filter.label")}</span>
              <Segmented
                label={t("webcam.move_filter.label")}
                options={MOVE_FILTERS.map((mode) => ({ mode, label: t(`webcam.engine.${mode}`) }))}
                current={webcam.settings.move_filter}
                onPick={(value) => tune({ key: "webcam_smoothing_move_filter", value })}
              />
              {set.move_filter && <ResetButton label={t("webcam.move_filter.label")} onReset={() => reset({ key: "webcam_smoothing_move_filter" })} />}
            </div>
            <p className="max-w-3xl text-xs text-muted">{t("webcam.move_filter.help", { headlock: webcam.settings.headlock_label })}</p>
          </div>
        )}
        {webcam.settings.engine === "headlock" && webcam.settings.move_filter !== "off" && (
          <LabelledSlider
            setting="move_amount"
            min={0}
            max={1}
            step={0.05}
            value={webcam.settings.move_amount}
            text={percent}
            help={t("webcam.amount.help")}
            onSet={(value) => tuneLive({ key: "webcam_smoothing_move_amount", value })}
            onReset={set.move_amount ? () => reset({ key: "webcam_smoothing_move_amount" }) : undefined}
          />
        )}
        {webcam.settings.engine === "headlock" && (
          <LabelledSlider
            setting="moves"
            min={0}
            max={1}
            step={0.05}
            value={webcam.settings.moves}
            text={percent}
            help={t("webcam.moves.help")}
            onSet={(value) => tuneLive({ key: "webcam_smoothing_moves", value })}
            onReset={set.moves ? () => reset({ key: "webcam_smoothing_moves" }) : undefined}
          />
        )}
        <div className="space-y-1">
          <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
            <span id="webcam-camera-tilt-label" className="min-w-36 max-w-56 text-sm text-ink">
              {t("webcam.tilt.label")}
            </span>
            <Switch
              on={webcam.settings.camera_tilt}
              labelledBy="webcam-camera-tilt-label"
              describedBy="webcam-camera-tilt-help"
              onChange={(on) => (on ? reset({ key: "webcam_camera_tilt" }) : tune({ key: "webcam_camera_tilt", value: false }))}
            />
          </div>
          <p id="webcam-camera-tilt-help" className="max-w-3xl text-xs text-muted">
            {t("webcam.tilt.help")}
          </p>
        </div>
        <Share
          on={webcam.settings.share}
          share={webcam.share}
          onChange={(on) =>
            on
              ? void act("webcam.share.failed", async () => {
                  await ipc.setUpSharedCamera();
                  await changeSetting({ kind: "set", setting: { key: "webcam_share", value: true } });
                  return ipc.webcamState();
                })
              : reset({ key: "webcam_share" })
          }
          onRetry={() => void act("webcam.share.failed", () => ipc.setUpSharedCamera())}
        />
      </fieldset>
      {error && (
        <Problem>
          <Failed {...error} />
        </Problem>
      )}
    </Card>
  );
});

/** The switch for HeadStart Camera, and how it is doing while on. */
function Share({
  on,
  share,
  onChange,
  onRetry,
}: {
  on: boolean;
  share: WebcamView["share"];
  onChange: (on: boolean) => void;
  onRetry: () => void;
}) {
  return (
    <div className="space-y-1">
      <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
        <span id="webcam-share-label" className="min-w-36 max-w-56 text-sm text-ink">
          {t("webcam.share.label")}
        </span>
        <Switch on={on} labelledBy="webcam-share-label" describedBy="webcam-share-help" onChange={onChange} />
      </div>
      <p id="webcam-share-help" className="max-w-3xl text-xs text-muted">
        {on ? t("webcam.share.help") : t("text.sentences", { first: t("webcam.share.help"), second: t("webcam.share.first") })}
      </p>
      {(share.state === "waiting" || share.state === "ready" || share.state === "viewing") && (
        <p role="status" className="text-sm text-muted">
          {t(`webcam.share.${share.state}`)}
        </p>
      )}
      {share.state === "failed" && (
        <Problem>
          <Failed lead="webcam.share.failed" why={share.reason} />
          <button type="button" className={`${smallButton} mt-2`} onClick={onRetry}>
            {t("webcam.share.retry")}
          </button>
        </Problem>
      )}
    </div>
  );
}

function Fov({
  value,
  measured,
  listed,
  onSet,
  onReset,
}: {
  value: number;
  measured: boolean;
  listed: WebcamView["settings"]["fov_listed"];
  onSet: (v: number) => unknown;
  onReset?: () => void;
}) {
  const help = t("webcam.fov.help");
  const from = listed
    ? t("webcam.fov.listed", { product: listed.product, fov: listed.fov_deg })
    : measured
      ? t("webcam.fov.measured", { fov: value })
      : null;
  return (
    <LabelledSlider
      setting="fov"
      min={FOV_MIN}
      max={FOV_MAX}
      step={1}
      value={value}
      text={(v) => `${num(v, Number.isInteger(v) ? 0 : 1)}°`}
      help={from ? t("text.sentences", { first: help, second: from }) : help}
      onSet={onSet}
      onReset={onReset}
    />
  );
}

/** A labelled slider with its help underneath. */
function LabelledSlider({
  setting,
  min,
  max,
  step,
  value,
  text,
  help,
  onSet,
  onReset,
}: {
  setting: "amount" | "moves" | "move_amount" | "fov";
  min: number;
  max: number;
  step: number;
  value: number;
  text: (v: number) => string;
  help: string;
  onSet: (v: number) => unknown;
  /** Shown while the player has set this one. */
  onReset?: () => void;
}) {
  const id = `webcam-slider-${setting}`;
  const label = t(`webcam.${setting}.label`);
  return (
    <div className="space-y-1">
      <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
        <label className="min-w-36 max-w-56 text-sm text-ink" htmlFor={id}>
          {label}
        </label>
        <Slider id={id} label={label} min={min} max={max} step={step} value={value} text={text} onSet={onSet} />
        {onReset && <ResetButton label={label} onReset={onReset} />}
      </div>
      <p className="max-w-3xl text-xs text-muted">{help}</p>
    </div>
  );
}

type Row = "camera" | "picture" | "tracking" | "delay" | "exposure" | "focus" | "tilt" | "sending";

function Readout({ session }: { session: WebcamSession }) {
  const status = session.tracker;
  const rows: [Row, ReactNode][] = [];
  if (session.camera) rows.push(["camera", session.camera]);
  if (session.format) {
    const { width, height, fps } = session.format;
    rows.push(["picture", t("webcam.readout.picture_is", { width, height, fps: num(fps, 0) })]);
  }
  if (status) {
    rows.push(["tracking", t("webcam.readout.tracking_is", { count: Math.round(status.rate_hz) })]);
    rows.push(["delay", t("webcam.readout.delay_is", { typical: num(status.latency_p50_ms, 0), most: num(status.latency_p95_ms, 0) })]);
  }
  const e = session.exposure;
  if (e?.state === "manual") {
    rows.push(["exposure", t("webcam.readout.exposure_is", { shutter: Math.round(1000 / e.shutter_ms), gain: e.gain })]);
  }
  const f = session.focus;
  if (f?.state === "auto") rows.push(["focus", t("webcam.readout.focus_auto")]);
  if (f?.state === "locked") rows.push(["focus", t("webcam.readout.focus_held", { at: f.at })]);
  const tilt = session.camera_tilt;
  if (tilt?.state === "measuring") rows.push(["tilt", t("webcam.readout.tilt_measuring")]);
  if (tilt?.state === "measured") rows.push(["tilt", t("webcam.readout.tilt_is", { pitch: num(tilt.pitch_deg, 0), roll: num(tilt.roll_deg, 0) })]);
  if (tilt?.state === "failed") rows.push(["tilt", <Failed lead="webcam.readout.tilt_failed" why={tilt.reason} />]);
  if (session.sender?.last_error) {
    rows.push([
      "sending",
      <>
        {t("webcam.readout.sending_failed", { count: session.sender.send_failures })}
        <span lang="en" className="mt-0.5 block">
          {session.sender.last_error}
        </span>
      </>,
    ]);
  }
  return (
    <div className="min-w-0 flex-1 space-y-2">
      <dl className="grid grid-cols-[auto_1fr] gap-x-4 gap-y-1 text-sm">
        {rows.map(([row, value]) => (
          <div key={row} className="contents">
            <dt className="text-muted">{t(`webcam.readout.${row}`)}</dt>
            <dd className="selectable tabular text-ink">{value}</dd>
          </div>
        ))}
      </dl>
      {e?.state === "auto" && (
        <p className="max-w-md text-xs text-muted">
          <Failed lead={e.frame_rate_held ? "webcam.exposure.auto" : "webcam.exposure.auto_slower"} why={e.reason} />
        </p>
      )}
    </div>
  );
}
