// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState, type ReactNode } from "react";
import { loadDefaults, useDefaults } from "@/lib/defaults";
import { listText, problemOf, t, type Told } from "@/lib/i18n";
import { ipc, type DefaultsRow, type SettingsEdit, type SettingsView, type StartupView, type TrackerView, type Value, type WebcamView } from "@/lib/ipc";
import { bindingText, hotkeyRows } from "@/lib/options";
import { clashText, findClash, keyText, parseKeyText } from "@/lib/recenter";
import { changeSetting } from "@/lib/settings";
import { onWindows } from "@/lib/system";
import { useTip, type TipState } from "@/lib/tips";
import type { CameraAsk } from "@/lib/webcam";
import { Bubble } from "./Bubble";
import { Failed } from "./Failed";
import { Problem, ResetButton, Switch } from "./OptionControls";
import { HotkeyRecorder } from "./OptionValue";
import { RailCurves, RailPorts, RailWebcam } from "./RailControls";

/** The recenter key's first-start bubble, for the key's canonical text ("" is none). */
export function recenterTip(key: string): string {
  if (key === "") return t("tip.recenter_none");
  return t("tip.recenter", { keys: listText(key.split(", "), "disjunction") });
}

/** The VR switch's first-start bubble, for the VR key's canonical text ("" is none). */
export function vrTip(key: string): string {
  if (key === "") return t("tip.vr_none");
  return t("tip.vr", { keys: listText(key.split(", "), "disjunction") });
}

/** The controls at the top of the rail, on every page: Auto head tracking, Auto webcam, 3D display, VR headset, Auto update
 * and Start with Windows, then the recenter key, the webcam to use, the ports and whose curves to use.
 * Auto head tracking, Auto webcam, 3D display, VR headset and the recenter key have a speech bubble beside each the first time
 * Headstart opens. Once those bubbles are read and the question about the webcam is settled, the
 * send-off shows, until it is read. */
export function AutoSwitches({
  settings,
  port,
  tracker,
  webcam,
  onWebcam,
  askCamera,
  sendOffNow,
}: {
  settings: SettingsView;
  port: number;
  tracker: TrackerView | null;
  webcam: WebcamView | null;
  onWebcam: (view: WebcamView) => void;
  /** Whether the window wants the player asked to pick a webcam where there is one to pick. */
  askCamera: CameraAsk;
  /** The send-off may show: the window is on screen and nothing stops Headstart tracking. */
  sendOffNow: boolean;
}) {
  const [error, setError] = useState<Told | null>(null);
  const tour = useTip();
  const change = async (edit: SettingsEdit) => {
    try {
      await changeSetting(edit);
      setError(null);
    } catch (e) {
      setError(problemOf(e));
    }
  };
  const sendPort = settings.webcam.send_port;
  const webcamHeld =
    settings.webcam.auto_start && sendPort !== null && sendPort !== port
      ? t("auto.switch.webcam.held", { port: String(sendPort) })
      : null;
  const sendOff =
    tour.sendOff && sendOffNow ? { autoInject: settings.auto_mode, autoWebcam: settings.webcam.auto_start && webcamHeld === null, onRead: tour.readSendOff } : null;
  return (
    <div className="mx-3 mb-2 flex-none">
      <div className="relative rounded-xl border border-line/80 bg-panel/60">
        <div className="py-1">
          <AutoSwitch
            id="rail-auto"
            label={t("auto.switch.inject.label")}
            description={t("auto.switch.inject.help")}
            on={settings.auto_mode}
            onChange={(on) => void change({ kind: "set", setting: { key: "auto_mode", value: on } })}
            bubble={
              tour.tip === "inject" && (
                <Bubble id="rail-auto-tip" tour={tour}>
                  {t("tip.inject")}
                </Bubble>
              )
            }
          />
          <AutoSwitch
            id="rail-auto-webcam"
            label={t("auto.switch.webcam.label")}
            description={t("auto.switch.webcam.help")}
            note={webcamHeld}
            on={settings.webcam.auto_start}
            onChange={(on) =>
              void change(on ? { kind: "reset", key: { key: "webcam_auto_start" } } : { kind: "set", setting: { key: "webcam_auto_start", value: false } })
            }
            bubble={
              tour.tip === "webcam" && (
                <Bubble id="rail-auto-webcam-tip" tour={tour}>
                  {t("tip.webcam")}
                </Bubble>
              )
            }
          />
          <AutoSwitch
            id="rail-stereo"
            label={t("auto.switch.stereo.label")}
            description={t("auto.switch.stereo.help")}
            on={settings.stereo.enabled}
            onChange={(on) =>
              void change(on ? { kind: "set", setting: { key: "stereo_enabled", value: true } } : { kind: "reset", key: { key: "stereo_enabled" } })
            }
            bubble={
              tour.tip === "stereo" && (
                <Bubble id="rail-stereo-tip" tour={tour}>
                  {t("tip.stereo")}
                </Bubble>
              )
            }
          />
          {onWindows() && (
            <AutoSwitch
              id="rail-vr"
              label={t("auto.switch.vr.label")}
              description={t("auto.switch.vr.help")}
              on={settings.vr.enabled}
              onChange={(on) => void change({ kind: "set", setting: { key: "vr_enabled", value: on } })}
              bubble={
                tour.tip === "vr" && (
                  <Bubble id="rail-vr-tip" tour={tour}>
                    {vrTip(settings.vr.key)}
                  </Bubble>
                )
              }
            />
          )}
          {settings.stereo.unwritten && (
            <p role="alert" className="selectable px-3 pb-1 text-xs text-fault">
              <Failed lead="auto.switch.stereo.unwritten" why={settings.stereo.unwritten} />
            </p>
          )}
          <AutoSwitch
            id="rail-auto-update"
            label={t("auto.switch.update.label")}
            description={t("update.help")}
            on={settings.update_automatically}
            onChange={(on) =>
              void change(on ? { kind: "reset", key: { key: "update_automatically" } } : { kind: "set", setting: { key: "update_automatically", value: false } })
            }
          />
          <StartupSwitch />
        </div>
        <div className="mx-3 border-t border-line/60" />
        <RecenterKey settings={settings} tour={tour} />
        <RailWebcam saved={settings.webcam.camera} webcam={webcam} onWebcam={onWebcam} ask={tour.tip === null ? askCamera : "later"} sendOff={sendOff} />
        <div className="mx-3 border-t border-line/60" />
        <RailPorts settings={settings} tracker={tracker} webcam={webcam?.feeds_headstart ?? false} />
        <div className="mx-3 border-t border-line/60" />
        <RailCurves headstart={settings.tracker_response} onPick={(value) => void change({ kind: "set", setting: { key: "tracker_response", value } })} />
      </div>
      {error && (
        <p role="alert" className="selectable px-2 pt-2 text-xs text-fault">
          <Failed lead="control.not_saved.setting" why={error} />
        </p>
      )}
    </div>
  );
}

/** Whether signing in to the PC starts Headstart. The system keeps this rather than settings.toml,
 * and Task Manager or the desktop's own startup settings change it too, so it is read again each
 * time the window comes to the front. */
function StartupSwitch() {
  const [startup, setStartup] = useState<StartupView | null>(null);
  const [readProblem, setReadProblem] = useState<Told | null>(null);
  // Why the last change failed, kept until the next one: the window coming back to the front reads
  // the setting again, and that read working says nothing about the change.
  const [changeProblem, setChangeProblem] = useState<Told | null>(null);
  // The click that brings the window to the front can also press the switch, so a read and a
  // change can be on their way together. Only the answer to the last one asked for is shown.
  const asked = useRef(0);
  const take = (n: number, view: StartupView) => {
    if (n !== asked.current) return;
    setStartup(view);
    setReadProblem(null);
  };
  useEffect(() => {
    const read = () => {
      const n = ++asked.current;
      ipc.startWithWindows().then(
        (view) => take(n, view),
        (e) => n === asked.current && setReadProblem(problemOf(e)),
      );
    };
    read();
    window.addEventListener("focus", read);
    return () => window.removeEventListener("focus", read);
  }, []);
  const change = async (on: boolean) => {
    const n = ++asked.current;
    setChangeProblem(null);
    try {
      take(n, await ipc.setStartWithWindows(on));
    } catch (e) {
      setChangeProblem(problemOf(e));
    }
  };
  return (
    <>
      <AutoSwitch
        id="rail-startup"
        label={t(onWindows() ? "auto.switch.startup.windows" : "auto.switch.startup.linux")}
        description={t("settings.startup.help")}
        note={startup?.other ? t("settings.startup.other", { path: startup.other }) : null}
        on={startup?.on ?? false}
        disabled={startup === null}
        onChange={(on) => void change(on)}
      />
      {readProblem && (
        <p role="alert" className="selectable px-3 pb-1 text-xs text-fault">
          <Failed lead="settings.startup.read_failed" why={readProblem} />
        </p>
      )}
      {changeProblem && (
        <p role="alert" className="selectable px-3 pb-1 text-xs text-fault">
          <Failed lead="settings.startup.change_failed" why={changeProblem} />
        </p>
      )}
    </>
  );
}

/** Where the recenter key and a key in Defaults.ini fire on one press. */
function defaultsClash(rows: DefaultsRow[], recenterKey: string): string | null {
  const clash = findClash(parseKeyText(recenterKey), hotkeyRows(rows));
  return clash && clashText(clash, "defaults");
}

/** The recenter key, set here rather than in Settings so a player sees it exists. Recording a key
 * needs Defaults.ini's key names; while it can't be read the keys only show as text. */
function RecenterKey({ settings, tour }: { settings: SettingsView; tour: TipState }) {
  const [problem, setProblem] = useState<Told | null>(null);
  const defaults = useDefaults();
  useEffect(() => {
    loadDefaults();
    window.addEventListener("focus", loadDefaults);
    return () => window.removeEventListener("focus", loadDefaults);
  }, []);
  const readable = defaults.state && defaults.state.kind !== "unopenable" ? defaults.state : null;
  const bindings = parseKeyText(settings.recenter_key);
  const run = async (edit: SettingsEdit) => {
    setProblem(null);
    try {
      await changeSetting(edit);
    } catch (e) {
      setProblem(problemOf(e));
    }
  };
  const set = (value: Value) => {
    if (value.kind !== "hotkeys") throw new Error("the recenter key records hotkeys");
    void run({ kind: "set", setting: { key: "recenter_key", value: keyText(value.value) } });
  };
  const clash = readable && defaultsClash(readable.rows, settings.recenter_key);
  const vrClash = onWindows() ? findClash(bindings, [{ id: "vr_key", bindings: parseKeyText(settings.vr.key) }]) : null;
  const bubble = tour.tip === "recenter";
  return (
    <div
      role="group"
      aria-labelledby="rail-recenter-label"
      aria-describedby={["rail-recenter-desc", bubble && "rail-recenter-tip"].filter(Boolean).join(" ")}
      className={`relative space-y-2 rounded-xl px-3 py-2.5 ${bubble ? "ring-2 ring-action/70" : ""}`}
    >
      <div className="flex items-start justify-between gap-3">
        <div className="min-w-0 flex-1" title={t("recenter.help")}>
          <div id="rail-recenter-label" className="text-sm text-ink">
            {t("recenter.label")}
          </div>
          <p id="rail-recenter-desc" className="sr-only">
            {t("recenter.help")}
          </p>
        </div>
        <div className="max-w-[60%]">
          {readable ? (
            <HotkeyRecorder label={t("recenter.recorder")} bindings={bindings} keys={readable.keys} onSet={set} />
          ) : (
            <span className="text-xs text-ink">{settings.recenter_key || t("hotkey.none")}</span>
          )}
        </div>
      </div>
      {settings.recenter_key_set && (
        <div className="-ml-2">
          <ResetButton label={t("recenter.label")} onReset={() => void run({ kind: "reset", key: { key: "recenter_key" } })} />
        </div>
      )}
      {bindings.length === 0 && <p className="text-xs text-caution">{t("recenter.none")}</p>}
      {defaults.state?.kind === "unopenable" && (
        <p className="selectable text-xs text-fault">
          <Failed lead="recenter.unopenable" why={defaults.state.reason} />
        </p>
      )}
      {clash && (
        <p role="status" className="text-xs text-caution">
          {clash}
        </p>
      )}
      {vrClash && (
        <p role="status" className="text-xs text-caution">
          {t("settings.vr.key.clash.recenter", { key: bindingText(vrClash.binding) })}
        </p>
      )}
      {defaults.error && (
        <p className="selectable text-xs text-fault">
          <Failed lead="recenter.read_failed" why={defaults.error} />
        </p>
      )}
      {problem && (
        <Problem>
          <Failed lead="control.not_saved.setting" why={problem} />
        </Problem>
      )}
      {bubble && (
        <Bubble id="rail-recenter-tip" tour={tour}>
          {recenterTip(settings.recenter_key)}
        </Bubble>
      )}
    </div>
  );
}

/** One switch on one line. The rail is short of room, so `description` shows on hover and is read
 * out, and is not drawn. A `note` is drawn, below the label. */
export function AutoSwitch({
  id,
  label,
  description,
  note = null,
  on,
  disabled = false,
  onChange,
  bubble = null,
}: {
  id: string;
  label: string;
  description: string;
  note?: string | null;
  on: boolean;
  disabled?: boolean;
  onChange: (on: boolean) => void;
  bubble?: ReactNode;
}) {
  return (
    <div className={`relative rounded-xl px-3 py-1 ${bubble ? "ring-2 ring-action/70" : ""}`}>
      <div title={description} className="flex items-start gap-3">
        <Switch
          on={on}
          disabled={disabled}
          labelledBy={`${id}-label`}
          describedBy={[`${id}-desc`, note && `${id}-note`, bubble && `${id}-tip`].filter(Boolean).join(" ")}
          onChange={onChange}
        />
        <div className="min-w-0">
          <div id={`${id}-label`} className="text-sm text-ink">
            {label}
          </div>
          <p id={`${id}-desc`} className="sr-only">
            {description}
          </p>
          {note && (
            <p id={`${id}-note`} className="selectable mt-1 text-xs text-caution [overflow-wrap:anywhere]">
              {note}
            </p>
          )}
        </div>
      </div>
      {bubble}
    </div>
  );
}
