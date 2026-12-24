// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useRef, useState, type ReactNode } from "react";
import { num, problemOf, t, type Told } from "@/lib/i18n";
import { gameTitle } from "@/lib/game";
import type { GameRow, HeadsetView, SettingKey, SettingsEdit, StereoOutput, StereoSettings } from "@/lib/ipc";
import { changeSetting, useSettings } from "@/lib/settings";
import { useHeadset } from "@/lib/useHeadset";
import { useWindowShown } from "@/lib/windowShown";
import { Failed } from "./Failed";
import { Problem, ResetButton, Select, Slider, Switch } from "./OptionControls";

const OUTPUTS: StereoOutput[] = ["half-side-by-side", "full-side-by-side", "top-bottom", "row-interleaved", "red-cyan", "openxr", "steamvr"];

// The ranges src-tauri/src/stereo.rs takes.
const SLIDERS = {
  depth: { min: 0.2, max: 6 },
  pop_out: { min: 0.2, max: 4 },
  hud_depth: { min: -2, max: 2 },
} as const;
type SliderName = keyof typeof SLIDERS;
type SwitchName = "swap_eyes" | "headset_tracking";

const ofWidth = (v: number) => t("tracker.percent", { value: num(v, 1) });
const ofUsual = (v: number) => t("tracker.percent", { value: Math.round(v * 100) });

/** How games are drawn in 3D. The switch that turns it on is on the rail. */
export function StereoGroup({ games }: { games: GameRow[] }) {
  const settings = useSettings().state;
  const [problem, setProblem] = useState<Told | null>(null);
  if (settings?.state !== "ready") return null;
  const stereo: StereoSettings = settings.view.stereo;
  const change = async (edit: SettingsEdit) => {
    setProblem(null);
    try {
      await changeSetting(edit);
    } catch (e) {
      setProblem(problemOf(e));
    }
  };
  const reset = (key: SettingKey) => void change({ kind: "reset", key });
  const slider = (name: SliderName, text: (v: number) => string) => (
    <Row
      name={name}
      help={t(`settings.stereo.${name}.help`)}
      onReset={stereo.set[name] ? () => reset({ key: `stereo_${name}` }) : undefined}
    >
      <Slider
        id={`stereo-${name}`}
        label={t(`settings.stereo.${name}.label`)}
        {...SLIDERS[name]}
        step={0.1}
        value={stereo[name]}
        text={text}
        onSet={(value) => change({ kind: "set", setting: { key: `stereo_${name}`, value } })}
      />
    </Row>
  );
  const toggle = (name: SwitchName) => {
    const key = `stereo_${name}` as const;
    // Turned back to the default is not set: a reset, as neither switch has one beside it.
    const usual = name === "headset_tracking";
    return (
      <Row name={name} help={t(`settings.stereo.${name}.help`)}>
        <Switch
          on={stereo[name]}
          labelledBy={`stereo-${name}-label`}
          describedBy={`stereo-${name}-help`}
          onChange={(on) => (on === usual ? reset({ key }) : void change({ kind: "set", setting: { key, value: on } }))}
        />
      </Row>
    );
  };
  return (
    <div className="space-y-2">
      <h2 className="text-xs font-medium uppercase tracking-wide text-muted">{t("settings.stereo.title")}</h2>
      <p className="max-w-3xl text-xs text-muted">{t("settings.stereo.help")}</p>
      <div className="divide-y divide-line/60 rounded-xl border border-line/80 bg-panel/60">
        <Row
          name="output"
          help={t(`settings.stereo.output.${stereo.output}.help`)}
          onReset={stereo.set.output ? () => reset({ key: "stereo_output" }) : undefined}
        >
          <Select
            id="stereo-output"
            aria-describedby="stereo-output-help"
            value={stereo.output}
            onChange={(e) => void change({ kind: "set", setting: { key: "stereo_output", value: e.target.value as StereoOutput } })}
          >
            {OUTPUTS.map((o) => (
              <option key={o} value={o}>
                {t(`settings.stereo.output.${o}.label`)}
              </option>
            ))}
          </Select>
        </Row>
        {(stereo.output === "openxr" || stereo.output === "steamvr") && <Headset games={games} />}
        {stereo.output === "steamvr" && toggle("headset_tracking")}
        {slider("depth", ofWidth)}
        {slider("pop_out", ofUsual)}
        {slider("hud_depth", ofWidth)}
        {toggle("swap_eyes")}
      </div>
      {problem && (
        <Problem>
          <Failed lead="control.not_saved.setting" why={problem} />
        </Problem>
      )}
    </div>
  );
}

/** What the headset shows now, or what stands in the way. */
function Headset({ games }: { games: GameRow[] }) {
  const { headset, error } = useHeadset(useWindowShown().shown);
  // A game can have no window for a while as it loads, and is in no list then.
  const named = useRef<{ pid: number; title: string } | null>(null);
  const pid = headset && "pid" in headset ? headset.pid : null;
  const listed = games.find((g) => g.pid === pid);
  if (listed) named.current = { pid: listed.pid, title: gameTitle(listed) };
  if (error) {
    return (
      <div className="px-4 py-3">
        <Problem>
          <Failed lead="alert.read_failed" why={error} />
        </Problem>
      </div>
    );
  }
  const said = headset && saidOf(headset, named.current);
  if (!said) return null;
  return (
    <div className="px-4 py-3">
      <p role="status" className={`selectable max-w-3xl text-sm ${["failed", "other_version", "not_answering", "runtime_not_answering"].includes(headset.kind) ? "text-fault" : "text-ink"}`}>
        {said}
        {"reason" in headset && (
          <span lang="en" className="block text-xs">
            {headset.reason}
          </span>
        )}
      </p>
    </div>
  );
}

function saidOf(headset: HeadsetView, named: { pid: number; title: string } | null): string | null {
  if (!("pid" in headset)) return t(`settings.stereo.headset.${headset.kind}`);
  // The list of games is read on a timer of its own, so a game can be in the headset before it.
  if (named?.pid !== headset.pid) return null;
  const other = headset.kind === "showing" && headset.other_tracker;
  return t(other ? "settings.stereo.headset.showing_other_tracker" : `settings.stereo.headset.${headset.kind}`, { game: named.title });
}

function Row({
  name,
  help,
  onReset,
  children,
}: {
  name: "output" | SliderName | SwitchName;
  help: string;
  /** Shown while the player has set this one. */
  onReset?: () => void;
  children: ReactNode;
}) {
  const label = t(`settings.stereo.${name}.label`);
  // A switch is a button, which names itself by the label's id.
  const isSwitch = name === "swap_eyes" || name === "headset_tracking";
  const Label = isSwitch ? "div" : "label";
  return (
    <div className="space-y-1.5 px-4 py-3">
      <div className="flex flex-wrap items-center justify-between gap-3">
        <Label id={`stereo-${name}-label`} htmlFor={isSwitch ? undefined : `stereo-${name}`} className="text-sm font-medium text-ink">
          {label}
        </Label>
        <div className="flex flex-wrap items-center justify-end gap-2">
          {children}
          {onReset && <ResetButton label={label} onReset={onReset} />}
        </div>
      </div>
      <p id={`stereo-${name}-help`} className="max-w-3xl text-xs text-muted">
        {help}
      </p>
    </div>
  );
}
