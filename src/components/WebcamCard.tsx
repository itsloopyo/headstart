// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, useEffect, useRef, useState } from "react";
import { LoaderCircle, Play, RefreshCw, Square, Webcam as WebcamIcon } from "lucide-react";
import { listCameras, useCameras } from "@/lib/cameras";
import { parseNumber, problemOf, Said, t, type Key, type Told } from "@/lib/i18n";
import { ipc, type WebcamSession, type WebcamView } from "@/lib/ipc";
import { changeSetting } from "@/lib/settings";
import { useWindowShown } from "@/lib/windowShown";
import { palette } from "@/lib/palette";
import { centreLine, mirroredBox, mirroredRgba, parsePreview, sessionLabel, sessionState } from "@/lib/webcam";
import { Problem, ResetButton, Select, Switch } from "./OptionControls";
import { Failed, type Failure } from "./Failed";
import { Card } from "./SourceCard";
import { smallButton } from "./buttons";

/** Runs a webcam action and takes the view it answers with. `busy` is shared by the webcam's
 * card and its settings, so one action runs at a time and a stale view cannot land last. */
export function useWebcamAct(onWebcam: (view: WebcamView) => void, setBusy: (busy: boolean) => void) {
  const [error, setError] = useState<Failure | null>(null);
  const act = async (lead: Key, f: () => Promise<WebcamView | void>) => {
    setBusy(true);
    setError(null);
    try {
      const v = await f();
      if (v) onWebcam(v);
    } catch (e) {
      setError({ lead, why: problemOf(e) });
    } finally {
      setBusy(false);
    }
  };
  return { error, setError, act };
}

/** The quickest start: the camera picked for you, one button, the picture to show it sees you, and the port its poses go to. */
export const WebcamCard = memo(function WebcamCard({
  port,
  webcam,
  onWebcam,
  busy,
  setBusy,
}: {
  port: number;
  webcam: WebcamView;
  onWebcam: (view: WebcamView) => void;
  busy: boolean;
  setBusy: (busy: boolean) => void;
}) {
  const { cameras, error: listError } = useCameras();
  const [picked, setPicked] = useState<string | null>(webcam.settings.camera);
  const { error, act } = useWebcamAct(onWebcam, setBusy);
  // The saved camera can change while the card shows.
  const saved = webcam.settings.camera;
  useEffect(() => {
    if (saved !== null) setPicked(saved);
  }, [saved]);
  const chosen = cameras === null || cameras.some((c) => c.id === picked) ? picked : (cameras[0]?.id ?? null);
  const session = webcam.session;
  const running = session?.running ?? false;
  const centre = centreLine(session);

  return (
    <Card
      icon={<WebcamIcon className="h-4 w-4" aria-hidden />}
      title={t("webcam.title")}
      badge={running ? sessionLabel(session) : undefined}
      badgeGood={sessionState(session) === "tracking"}
    >
      <p className="max-w-3xl text-sm text-muted">{t("webcam.about")}</p>

      <AutoStart
        on={webcam.settings.auto_start}
        port={port}
        sendPort={webcam.settings.send_port}
        busy={busy}
        onChange={(on) =>
          void act("control.not_saved.setting", async () => {
            await changeSetting(on ? { kind: "reset", key: { key: "webcam_auto_start" } } : { kind: "set", setting: { key: "webcam_auto_start", value: false } });
            return ipc.webcamState();
          })
        }
      />

      <Passthrough
        on={webcam.settings.share}
        share={webcam.share}
        busy={busy}
        onChange={(on) =>
          on
            ? void act("webcam.share.failed", async () => {
                await ipc.setUpSharedCamera();
                await changeSetting({ kind: "set", setting: { key: "webcam_share", value: true } });
                return ipc.webcamState();
              })
            : void act("control.not_saved.setting", async () => {
                await changeSetting({ kind: "reset", key: { key: "webcam_share" } });
                return ipc.webcamState();
              })
        }
        onRetry={() => void act("webcam.share.failed", () => ipc.setUpSharedCamera())}
      />

      {listError && (
        <Problem>
          <Failed lead="webcam.list_failed" why={listError} />
        </Problem>
      )}
      {cameras && cameras.length === 0 && (
        <p className="text-sm text-muted">{t("webcam.none")}</p>
      )}

      <div className="flex flex-wrap items-center gap-2">
        {running ? (
          <button
            type="button"
            disabled={busy}
            onClick={() => void act("webcam.stop_failed", () => ipc.stopWebcam())}
            className="inline-flex items-center gap-2 rounded-lg border border-line px-4 py-2 text-sm text-ink transition-colors hover:bg-raised disabled:opacity-50"
          >
            {busy ? <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden /> : <Square className="h-4 w-4" aria-hidden />}
            {t("webcam.stop")}
          </button>
        ) : (
          <button
            type="button"
            disabled={busy || !chosen}
            onClick={() =>
              chosen &&
              void act("webcam.start_failed", async () => {
                await changeSetting({ kind: "set", setting: { key: "webcam_camera", value: chosen } });
                return ipc.startWebcam(chosen);
              })
            }
            className="inline-flex items-center gap-2 rounded-lg bg-action px-4 py-2 text-sm font-medium text-white transition-colors hover:bg-action/85 disabled:opacity-50"
          >
            {busy ? <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden /> : <Play className="h-4 w-4" aria-hidden />}
            {t("webcam.start")}
          </button>
        )}
        {cameras && cameras.length > 1 ? (
          <>
            <label className="sr-only" htmlFor="webcam-camera">
              {t("webcam.camera")}
            </label>
            <Select
              id="webcam-camera"
              value={chosen ?? ""}
              disabled={busy || running}
              onChange={(e) => setPicked(e.target.value)}
              className="min-w-[16rem]"
            >
              {cameras.map((c) => (
                <option key={c.id} value={c.id}>
                  {c.name}
                </option>
              ))}
            </Select>
          </>
        ) : (
          <span className="text-sm text-muted">{cameras ? (cameras[0]?.name ?? "") : listError ? "" : t("webcam.listing")}</span>
        )}
        {!running && (
          <button type="button" onClick={listCameras} disabled={busy} className={`${smallButton} inline-flex items-center gap-1.5`}>
            <RefreshCw className="h-3.5 w-3.5" aria-hidden />
            {t("webcam.look_again")}
          </button>
        )}
      </div>

      <SendPort
        port={port}
        sendPort={webcam.settings.send_port}
        busy={busy}
        onSet={async (value) => {
          let saved = false;
          await act("control.not_saved.setting", async () => {
            await changeSetting({ kind: "set", setting: { key: "webcam_send_port", value } });
            saved = true;
            return ipc.webcamState();
          });
          return saved;
        }}
        onReset={async () => {
          let saved = false;
          await act("control.not_saved.setting", async () => {
            await changeSetting({ kind: "reset", key: { key: "webcam_send_port" } });
            saved = true;
            return ipc.webcamState();
          });
          return saved;
        }}
      />

      {webcam.auto && (
        <p className="text-sm text-muted">
          <Said msg={webcam.auto} />
        </p>
      )}
      {error && (
        <Problem>
          <Failed {...error} />
        </Problem>
      )}
      {session?.error && (
        <Problem>
          <Failed lead="webcam.stopped" why={session.error} />
        </Problem>
      )}
      {running && session?.no_picture_s != null && (
        <Problem>
          {session.camera
            ? t("webcam.no_picture.camera", { camera: session.camera, count: Math.round(session.no_picture_s) })
            : t("webcam.no_picture.unnamed", { count: Math.round(session.no_picture_s) })}
        </Problem>
      )}
      {centre && (
        <p role="status" className="text-sm text-caution">
          {centre}
        </p>
      )}
      {running && session && <Preview session={session} />}
    </Card>
  );
});

/** Whether Headstart starts the webcam by itself, and what keeps it from doing so while the switch is on. */
function AutoStart({
  on,
  port,
  sendPort,
  busy,
  onChange,
}: {
  on: boolean;
  port: number;
  sendPort: number | null;
  busy: boolean;
  onChange: (on: boolean) => void;
}) {
  const held = on && sendPort !== null && sendPort !== port ? t("webcam.auto_start.held", { port: String(sendPort) }) : null;
  return (
    <div className="max-w-3xl rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
      <div className="flex items-start justify-between gap-3">
        <div className="min-w-0">
          <div id="webcam-auto-start-label" className="text-sm font-medium text-ink">
            {t("webcam.auto_start.label")}
          </div>
          <p id="webcam-auto-start-help" className="text-xs text-muted">
            {t("webcam.auto_start.help")}
          </p>
        </div>
        <Switch
          on={on}
          disabled={busy}
          labelledBy="webcam-auto-start-label"
          describedBy={held ? "webcam-auto-start-help webcam-auto-start-held" : "webcam-auto-start-help"}
          onChange={onChange}
        />
      </div>
      {held && (
        <p id="webcam-auto-start-held" role="status" className="mt-2 text-sm text-caution">
          {held}
        </p>
      )}
    </div>
  );
}

/** The switch that lets other apps show the webcam, as HeadStart Camera, and how that is doing while on. */
function Passthrough({
  on,
  share,
  busy,
  onChange,
  onRetry,
}: {
  on: boolean;
  share: WebcamView["share"];
  busy: boolean;
  onChange: (on: boolean) => void;
  onRetry: () => void;
}) {
  return (
    <div className="max-w-3xl space-y-2 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
      <div className="flex items-start justify-between gap-3">
        <div className="min-w-0">
          <div id="webcam-share-label" className="text-sm font-medium text-ink">
            {t("webcam.share.label")}
          </div>
          <p id="webcam-share-help" className="text-xs text-muted">
            {on ? t("webcam.share.help") : t("text.sentences", { first: t("webcam.share.help"), second: t("webcam.share.first") })}
          </p>
        </div>
        <Switch on={on} disabled={busy} labelledBy="webcam-share-label" describedBy="webcam-share-help" onChange={onChange} />
      </div>
      {(share.state === "waiting" || share.state === "ready" || share.state === "viewing") && (
        <p role="status" className="text-sm text-muted">
          {t(`webcam.share.${share.state}`)}
        </p>
      )}
      {share.state === "failed" && (
        <Problem>
          <Failed lead="webcam.share.failed" why={share.reason} />
          <button type="button" disabled={busy} className={`${smallButton} mt-2`} onClick={onRetry}>
            {t("webcam.share.retry")}
          </button>
        </Problem>
      )}
    </div>
  );
}

/** The player whose port Headstart listens on is `sendPort`, or null when it is not one of Headstart's. */
export function ownPlayer(port: number, sendPort: number): number | null {
  return sendPort >= port && sendPort <= port + 7 ? sendPort - port + 1 : null;
}

/** The UDP port the webcam's poses go to instead of straight into Headstart. */
function SendPort({
  port,
  sendPort,
  busy,
  onSet,
  onReset,
}: {
  port: number;
  sendPort: number | null;
  busy: boolean;
  onSet: (port: number) => Promise<boolean>;
  onReset: () => Promise<boolean>;
}) {
  const [draft, setDraft] = useState<string | null>(null);
  const [badPort, setBadPort] = useState(false);
  const shown = draft ?? (sendPort === null ? "" : String(sendPort));
  const changed = draft !== null && draft !== (sendPort === null ? "" : String(sendPort));
  // What was typed stays in the box until the setting is saved, so a refused one can be fixed.
  const save = async () => {
    if (draft === null || !changed) return;
    setBadPort(false);
    if (draft.trim() === "") {
      if (await onReset()) setDraft(null);
      return;
    }
    const value = parseNumber(draft);
    if (value === null || !Number.isInteger(value) || value < 1 || value > 65535) {
      setBadPort(true);
      return;
    }
    if (await onSet(value)) setDraft(null);
  };
  return (
    <div className="space-y-1">
      <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
        <label className="text-sm text-ink" htmlFor="webcam-send-port">
          {t("webcam.send_port.label")}
        </label>
        <input
          id="webcam-send-port"
          inputMode="numeric"
          disabled={busy}
          placeholder={t("webcam.send_port.placeholder", { port: String(port) })}
          aria-invalid={badPort}
          value={shown}
          onChange={(e) => setDraft(e.target.value)}
          onKeyDown={(e) => {
            if (e.key === "Enter") void save();
            if (e.key === "Escape") {
              setDraft(null);
              setBadPort(false);
            }
          }}
          className="tabular w-40 rounded-lg border border-line bg-base px-2 py-1.5 text-sm text-ink outline-none focus:border-action/70"
        />
        <button type="button" disabled={busy || !changed} className={smallButton} onClick={() => void save()}>
          {t("tracker.save")}
        </button>
        {sendPort !== null && <ResetButton label={t("webcam.send_port.label")} disabled={busy} onReset={() => void onReset()} />}
      </div>
      {badPort && <p role="alert" className="selectable text-sm text-fault">{t("webcam.send_port.range")}</p>}
      <SendPortNote port={port} sendPort={sendPort} />
    </div>
  );
}

/** What the send port does with the webcam's tracking, and a warning when it is one of Headstart's own ports. */
function SendPortNote({ port, sendPort }: { port: number; sendPort: number | null }) {
  if (sendPort === null)
    return <p className="max-w-3xl text-xs text-muted">{t("webcam.send_port.empty", { first: String(port), last: String(port + 7) })}</p>;
  const sent = { port: String(sendPort) };
  const player = ownPlayer(port, sendPort);
  if (player === null)
    return <p className="max-w-3xl text-xs text-muted">{t("webcam.send_port.other", sent)}</p>;
  return (
    <div role="status" className="selectable max-w-3xl space-y-1 text-sm text-caution">
      <p>{t("webcam.send_port.own", { ...sent, player: String(player) })}</p>
      <p>{t("webcam.send_port.own_fix", sent)}</p>
    </div>
  );
}

const PREVIEW_INTERVAL_MS = 66;

function Preview({ session }: { session: WebcamSession }) {
  const { shown } = useWindowShown();
  const canvas = useRef<HTMLCanvasElement>(null);
  const status = useRef(session.tracker);
  status.current = session.tracker;
  const [error, setError] = useState<Told | null>(null);

  useEffect(() => {
    let stopped = false;
    let image: ImageData | null = null;
    const draw = async () => {
      const buffer = await ipc.webcamPreview();
      const frame = parsePreview(buffer);
      const c = canvas.current;
      if (stopped || !frame || !c) return;
      if (c.width !== frame.width || c.height !== frame.height) {
        c.width = frame.width;
        c.height = frame.height;
        image = null;
      }
      const ctx = c.getContext("2d");
      if (!ctx) throw new Error("the preview canvas has no 2D context");
      image ??= ctx.createImageData(frame.width, frame.height);
      mirroredRgba(frame, image.data);
      ctx.putImageData(image, 0, 0);
      const tracked = status.current;
      if (tracked?.roi) {
        const b = mirroredBox(tracked.roi, frame.scale, frame.width);
        ctx.strokeStyle = tracked.tracking ? palette.good : palette.action;
        ctx.lineWidth = 1.5;
        ctx.strokeRect(b.x, b.y, b.w, b.h);
      }
      if (tracked?.tracking && tracked.head) {
        ctx.fillStyle = palette.good;
        ctx.beginPath();
        ctx.arc(frame.width - tracked.head[0] / frame.scale, tracked.head[1] / frame.scale, 2.5, 0, 2 * Math.PI);
        ctx.fill();
      }
    };
    if (!shown) return;
    const id = setInterval(() => draw().catch((e) => setError(problemOf(e))), PREVIEW_INTERVAL_MS);
    return () => {
      stopped = true;
      clearInterval(id);
    };
  }, [shown]);

  return (
    <div className="space-y-1">
      <canvas ref={canvas} className="h-auto w-80 rounded-lg border border-line bg-base" aria-label={t("webcam.preview")} />
      {error && (
        <p className="selectable text-xs text-fault">
          <Failed lead="webcam.preview_failed" why={error} />
        </p>
      )}
    </div>
  );
}
