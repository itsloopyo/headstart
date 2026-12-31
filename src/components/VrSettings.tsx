// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useRef, useState } from "react";
import { useDefaults } from "@/lib/defaults";
import { gameTitle } from "@/lib/game";
import { problemOf, t, type Told } from "@/lib/i18n";
import type { GameRow, HeadsetView, SettingsEdit, Value, VrMode } from "@/lib/ipc";
import { bindingText, hotkeyRows } from "@/lib/options";
import { findClash, keyText, parseKeyText } from "@/lib/recenter";
import { changeSetting, useSettings } from "@/lib/settings";
import { onWindows } from "@/lib/system";
import { useHeadset } from "@/lib/useHeadset";
import { useWindowShown } from "@/lib/windowShown";
import { Failed } from "./Failed";
import { Problem, Select, Slider, Switch } from "./OptionControls";
import { HotkeyRecorder } from "./OptionValue";
import { SettingRow } from "./StereoSettings";

const MODES: VrMode[] = ["inside", "screen"];
// The ranges src-tauri/src/vr.rs takes.
const RESOLUTION = { min: 50, max: 100, step: 5 };
const TURN_AT = { min: 0, max: 60, step: 5 };
const HEIGHT = { min: 0, max: 30, step: 1 };

/** How games come into a VR headset. The switch that turns it on is on the rail. */
export function VrGroup({ games }: { games: GameRow[] }) {
  const settings = useSettings().state;
  const [problem, setProblem] = useState<Told | null>(null);
  if (settings?.state !== "ready") return null;
  const { vr, recenter_key } = settings.view;
  const change = async (edit: SettingsEdit) => {
    setProblem(null);
    try {
      await changeSetting(edit);
    } catch (e) {
      setProblem(problemOf(e));
    }
  };
  const title = <h2 className="text-xs font-medium uppercase tracking-wide text-muted">{t("settings.vr.title")}</h2>;
  if (!onWindows()) {
    return (
      <div className="space-y-2">
        {title}
        <p className="max-w-3xl text-xs text-muted">{t("settings.vr.headset.windows_only")}</p>
      </div>
    );
  }
  return (
    <div className="space-y-2">
      {title}
      <p className="max-w-3xl text-xs text-muted">{t("settings.vr.help")}</p>
      <div className="divide-y divide-line/60 rounded-xl border border-line/80 bg-panel/60">
        {vr.enabled && <Headset games={games} />}
        <SettingRow
          id="vr-mode"
          label={t("settings.vr.mode.label")}
          help={t(`settings.vr.mode.${vr.mode}.help`)}
          onReset={vr.set.mode ? () => void change({ kind: "reset", key: { key: "vr_mode" } }) : undefined}
        >
          <Select
            id="vr-mode"
            aria-describedby="vr-mode-help"
            value={vr.mode}
            onChange={(e) => void change({ kind: "set", setting: { key: "vr_mode", value: e.target.value as VrMode } })}
          >
            {MODES.map((m) => (
              <option key={m} value={m}>
                {t(`settings.vr.mode.${m}.label`)}
              </option>
            ))}
          </Select>
        </SettingRow>
        {vr.mode === "inside" && (
          <>
            <SettingRow
              id="vr-resolution"
              label={t("settings.vr.resolution.label")}
              help={t("settings.vr.resolution.help")}
              onReset={vr.set.resolution ? () => void change({ kind: "reset", key: { key: "vr_resolution" } }) : undefined}
            >
              <Slider
                id="vr-resolution"
                label={t("settings.vr.resolution.label")}
                {...RESOLUTION}
                value={vr.resolution}
                text={(value) => t("tracker.percent", { value })}
                disabled={vr.automatic_resolution}
                onRelease
                onSet={(value) => change({ kind: "set", setting: { key: "vr_resolution", value } })}
              />
            </SettingRow>
            <SettingRow id="vr-automatic_resolution" label={t("settings.vr.automatic_resolution.label")} help={t("settings.vr.automatic_resolution.help")} labelsById>
              <Switch
                on={vr.automatic_resolution}
                labelledBy="vr-automatic_resolution-label"
                describedBy="vr-automatic_resolution-help"
                onChange={(on) =>
                  void change(on ? { kind: "reset", key: { key: "vr_automatic_resolution" } } : { kind: "set", setting: { key: "vr_automatic_resolution", value: false } })
                }
              />
            </SettingRow>
            <SettingRow
              id="vr-turn_at"
              label={t("settings.vr.turn_at.label")}
              help={t("settings.vr.turn_at.help")}
              onReset={vr.set.turn_at ? () => void change({ kind: "reset", key: { key: "vr_turn_at" } }) : undefined}
            >
              <Slider
                id="vr-turn_at"
                label={t("settings.vr.turn_at.label")}
                {...TURN_AT}
                value={vr.turn_at}
                text={(value) => t("settings.vr.turn_at.value", { value })}
                onRelease
                onSet={(value) => change({ kind: "set", setting: { key: "vr_turn_at", value } })}
              />
            </SettingRow>
            <SettingRow
              id="vr-height"
              label={t("settings.vr.height.label")}
              help={t("settings.vr.height.help")}
              onReset={vr.set.height ? () => void change({ kind: "reset", key: { key: "vr_height" } }) : undefined}
            >
              <Slider
                id="vr-height"
                label={t("settings.vr.height.label")}
                {...HEIGHT}
                value={vr.height}
                text={(value) => t("settings.vr.height.value", { value })}
                onRelease
                onSet={(value) => change({ kind: "set", setting: { key: "vr_height", value } })}
              />
            </SettingRow>
          </>
        )}
        {vr.mode === "screen" && (
          <SettingRow id="vr-headset_tracking" label={t("settings.vr.headset_tracking.label")} help={t("settings.vr.headset_tracking.help")} labelsById>
            <Switch
              on={vr.headset_tracking}
              labelledBy="vr-headset_tracking-label"
              describedBy="vr-headset_tracking-help"
              onChange={(on) =>
                void change(on ? { kind: "reset", key: { key: "vr_headset_tracking" } } : { kind: "set", setting: { key: "vr_headset_tracking", value: false } })
              }
            />
          </SettingRow>
        )}
        <Key text={vr.key} set={vr.set.key} recenter={recenter_key} onChange={change} />
      </div>
      {problem && (
        <Problem>
          <Failed lead="control.not_saved.setting" why={problem} />
        </Problem>
      )}
    </div>
  );
}

/** The key that jumps between VR and flat. The rail's recenter key has Defaults.ini read, whose key
 * names recording one takes. */
function Key({ text, set, recenter, onChange }: { text: string; set: boolean; recenter: string; onChange: (edit: SettingsEdit) => Promise<void> }) {
  const { state } = useDefaults();
  const readable = state && state.kind !== "unopenable" ? state : null;
  const bindings = parseKeyText(text);
  const record = (value: Value) => {
    if (value.kind !== "hotkeys") throw new Error("the VR key records hotkeys");
    void onChange({ kind: "set", setting: { key: "vr_key", value: keyText(value.value) } });
  };
  const inGame = readable && findClash(bindings, hotkeyRows(readable.rows));
  const recenters = findClash(bindings, [{ id: "recenter_key", bindings: parseKeyText(recenter) }]);
  const warnings: string[] = [];
  if (recenters) warnings.push(t("settings.vr.key.clash.recenter", { key: bindingText(recenters.binding) }));
  if (inGame) warnings.push(t("settings.vr.key.clash.in_game", { key: bindingText(inGame.binding) }));
  return (
    <SettingRow
      id="vr-key"
      label={t("settings.vr.key.label")}
      help={t("settings.vr.key.help")}
      labelsById
      warnings={warnings}
      onReset={set ? () => void onChange({ kind: "reset", key: { key: "vr_key" } }) : undefined}
    >
      {readable ? (
        <HotkeyRecorder label={t("settings.vr.key.label")} bindings={bindings} keys={readable.keys} onSet={record} />
      ) : (
        <span className="text-xs text-ink">{text || t("hotkey.none")}</span>
      )}
    </SettingRow>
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
  if (headset.kind === "off") return null;
  if (!("pid" in headset)) return t(`settings.vr.headset.${headset.kind}`);
  // The list of games is read on a timer of its own, so a game can be in the headset before it.
  if (named?.pid !== headset.pid) return null;
  const other = headset.kind === "showing" && headset.other_tracker;
  return t(other ? "settings.vr.headset.showing_other_tracker" : `settings.vr.headset.${headset.kind}`, { game: named.title });
}
