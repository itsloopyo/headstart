// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useState, type ReactNode } from "react";
import { num, problemOf, t, type Told } from "@/lib/i18n";
import type { SettingKey, SettingsEdit, StereoOutput, StereoSettings } from "@/lib/ipc";
import { changeSetting, useSettings } from "@/lib/settings";
import { Failed } from "./Failed";
import { Problem, ResetButton, Select, Slider, Switch } from "./OptionControls";

const OUTPUTS: StereoOutput[] = ["half-side-by-side", "full-side-by-side", "top-bottom", "row-interleaved", "red-cyan", "steamvr"];

// The ranges src-tauri/src/stereo.rs takes.
const SLIDERS = {
  depth: { min: 0.2, max: 6 },
  pop_out: { min: 0.2, max: 4 },
  hud_depth: { min: -2, max: 2 },
} as const;
type SliderName = keyof typeof SLIDERS;

const ofWidth = (v: number) => t("tracker.percent", { value: num(v, 1) });
const ofUsual = (v: number) => t("tracker.percent", { value: Math.round(v * 100) });

/** How games are drawn in 3D. The switch that turns it on is on the rail. */
export function StereoGroup() {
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
        {slider("depth", ofWidth)}
        {slider("pop_out", ofUsual)}
        {slider("hud_depth", ofWidth)}
        <Row name="swap_eyes" help={t("settings.stereo.swap_eyes.help")}>
          <Switch
            on={stereo.swap_eyes}
            labelledBy="stereo-swap_eyes-label"
            describedBy="stereo-swap_eyes-help"
            onChange={(on) => (on ? void change({ kind: "set", setting: { key: "stereo_swap_eyes", value: true } }) : reset({ key: "stereo_swap_eyes" }))}
          />
        </Row>
      </div>
      {problem && (
        <Problem>
          <Failed lead="control.not_saved.setting" why={problem} />
        </Problem>
      )}
    </div>
  );
}

function Row({
  name,
  help,
  onReset,
  children,
}: {
  name: "output" | SliderName | "swap_eyes";
  help: string;
  /** Shown while the player has set this one. */
  onReset?: () => void;
  children: ReactNode;
}) {
  const label = t(`settings.stereo.${name}.label`);
  // A switch is a button, which names itself by the label's id.
  const Label = name === "swap_eyes" ? "div" : "label";
  return (
    <div className="space-y-1.5 px-4 py-3">
      <div className="flex flex-wrap items-center justify-between gap-3">
        <Label id={`stereo-${name}-label`} htmlFor={name === "swap_eyes" ? undefined : `stereo-${name}`} className="text-sm font-medium text-ink">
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
