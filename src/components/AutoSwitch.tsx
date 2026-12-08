// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useState, type ReactNode } from "react";
import { loadDefaults, useDefaults } from "@/lib/defaults";
import { listText, problemOf, t, type Told } from "@/lib/i18n";
import type { DefaultsRow, SettingsEdit, SettingsView, Value, WebcamView } from "@/lib/ipc";
import { defaultsValue } from "@/lib/options";
import { clashText, findClash, keyText, parseKeyText } from "@/lib/recenter";
import { changeSetting } from "@/lib/settings";
import { useTip, type TipState } from "@/lib/tips";
import type { CameraAsk } from "@/lib/webcam";
import { Bubble } from "./Bubble";
import { Failed } from "./Failed";
import { Problem, ResetButton, Switch } from "./OptionControls";
import { HotkeyRecorder } from "./OptionValue";
import { RailPorts, RailWebcam } from "./RailControls";

/** The recenter key's first-start bubble, for the key's canonical text ("" is none). */
export function recenterTip(key: string): string {
  if (key === "") return t("tip.recenter_none");
  return t("tip.recenter", { keys: listText(key.split(", "), "disjunction") });
}

/** The controls at the top of the rail, on every page: Auto inject, Auto webcam and the recenter
 * key, with a speech bubble beside each the first time Headstart opens, then the webcam to use
 * and the ports. Once those bubbles are read and the question about the webcam is settled, the
 * send-off shows, until it is read. */
export function AutoSwitches({
  settings,
  port,
  webcam,
  onWebcam,
  askCamera,
  sendOffNow,
}: {
  settings: SettingsView;
  port: number;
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
        <div className="mx-3 border-t border-line/60" />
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
        <div className="mx-3 border-t border-line/60" />
        <RecenterKey settings={settings} tour={tour} />
        <RailWebcam saved={settings.webcam.camera} webcam={webcam} onWebcam={onWebcam} ask={tour.tip === null ? askCamera : "later"} sendOff={sendOff} />
        <div className="mx-3 border-t border-line/60" />
        <RailPorts settings={settings} />
      </div>
      {error && (
        <p className="selectable px-2 pt-2 text-xs text-fault">
          <Failed lead="control.not_saved.setting" why={error} />
        </p>
      )}
    </div>
  );
}

/** Where the recenter key and a key in Defaults.ini fire on one press. */
function defaultsClash(rows: DefaultsRow[], recenterKey: string): string | null {
  const keys = rows
    .filter((r) => r.codec.kind === "hotkeys")
    .flatMap((r) => {
      const value = defaultsValue(r);
      return value.kind === "hotkeys" ? [{ id: r.id, bindings: value.value }] : [];
    });
  const clash = findClash(parseKeyText(recenterKey), keys);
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
  const bubble = tour.tip === "recenter";
  return (
    <div
      role="group"
      aria-labelledby="rail-recenter-label"
      aria-describedby={["rail-recenter-desc", bubble && "rail-recenter-tip"].filter(Boolean).join(" ")}
      className={`relative space-y-2 rounded-xl px-3 py-2.5 ${bubble ? "ring-2 ring-action/70" : ""}`}
    >
      <div>
        <div id="rail-recenter-label" className="text-sm text-ink">
          {t("recenter.label")}
        </div>
        <p id="rail-recenter-desc" className="text-xs text-muted">
          {t("recenter.help")}
        </p>
      </div>
      <div className="flex flex-col items-start gap-2">
        {readable ? (
          <HotkeyRecorder label={t("recenter.recorder")} bindings={bindings} keys={readable.keys} align="start" onSet={set} />
        ) : (
          <span className="text-xs text-ink">{settings.recenter_key || t("hotkey.none")}</span>
        )}
        {settings.recenter_key_set && <ResetButton label={t("recenter.label")} onReset={() => void run({ kind: "reset", key: { key: "recenter_key" } })} />}
      </div>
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

export function AutoSwitch({
  id,
  label,
  description,
  note = null,
  on,
  onChange,
  bubble = null,
}: {
  id: string;
  label: string;
  description: string;
  note?: string | null;
  on: boolean;
  onChange: (on: boolean) => void;
  bubble?: ReactNode;
}) {
  return (
    <div className={`relative flex items-start gap-3 rounded-xl px-3 py-2.5 ${bubble ? "ring-2 ring-action/70" : ""}`}>
      <div className="mt-0.5 flex">
        <Switch
          on={on}
          labelledBy={`${id}-label`}
          describedBy={[`${id}-desc`, note && `${id}-note`, bubble && `${id}-tip`].filter(Boolean).join(" ")}
          onChange={onChange}
        />
      </div>
      <div className="min-w-0">
        <div id={`${id}-label`} className="text-sm text-ink">
          {label}
        </div>
        <p id={`${id}-desc`} className="text-xs text-muted">
          {description}
        </p>
        {note && (
          <p id={`${id}-note`} className="mt-1 text-xs text-caution">
            {note}
          </p>
        )}
      </div>
      {bubble}
    </div>
  );
}
