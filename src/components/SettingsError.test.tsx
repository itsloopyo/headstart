// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { evenResponse } from "@/lib/testResponse";
import { stereoOff, vrOff } from "@/lib/testStereo";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { SettingsState, SettingsView } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  openPath: vi.fn(),
  settingsState: vi.fn(),
  changeSettings: vi.fn(),
  reloadSettings: vi.fn(),
  settingsStartWithDefaults: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { SettingsChangedOutside, SettingsError } from "./SettingsError";
import { AutoSwitch } from "./AutoSwitch";
import { Connection } from "./Connection";
import { changeSetting, resetSettingsStore, useSettings } from "@/lib/settings";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  ipcMock.settingsState.mockResolvedValue(ready);
  resetSettingsStore();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const PATH = "C:\\Users\\you\\AppData\\Roaming\\com.cameraunlock.desktop\\settings.toml";

const view: SettingsView = {
  language: "en",
  language_set: false,
  system_language: "en",
  auto_mode: true,
  recenter_key: "Home",
  recenter_key_set: false,
  one_game_list: false,
  newest_first: false,
  favourite_games: [],
  quiet_games: [],
  close_to_tray: true,
  update_automatically: true,
  test_updates: false,
  firewall_warning: true,
  tracker_port: 4242,
  tracker_port_set: false,
  tracker_smoothing: { players: [], amount: 0.15, set: { players: false, amount: false } },
  tracker_response: false,
  webcam: { camera: null, fov_deg: 56, fov_listed: null, smoothing: 0.75, moves: 0, move_filter: "one_euro", move_amount: 0.35, engine: "headlock", headlock_label: "Headlock", ask_camera: true, auto_start: true, send_port: null, camera_tilt: true, share: false, response: evenResponse(), set: { fov_deg: false, smoothing: false, moves: false, move_filter: false, move_amount: false, engine: false, ask_camera: false } },
  kept_old_mods: [],
  box_art: { ask: true, ask_set: false, offered: [] },
  stereo: stereoOff(),
  vr: vrOff(),
  path: PATH,
};
const ready: SettingsState = { state: "ready", view };

function render(node: React.ReactNode) {
  act(() => root.render(node));
}

function button(name: string): HTMLButtonElement {
  const b = [...container.querySelectorAll("button")].find((x) => x.textContent?.trim() === name || x.getAttribute("aria-label") === name);
  if (!b) throw new Error(`no button ${name}`);
  return b;
}

const buttons = () => [...container.querySelectorAll("button")].map((b) => b.textContent?.trim());

async function click(b: HTMLElement) {
  await act(async () => {
    b.click();
  });
}

describe("the settings error screen", () => {
  const broken = { kind: "unreadable" as const, path: PATH, message: "TOML parse error at line 4, column 1\nunknown field `prot`" };

  it("shows the path and the error, and offers all three ways on", () => {
    render(<SettingsError problem={broken} />);
    expect(container.textContent).toContain("HeadStart could not read its settings");
    expect(container.textContent).toContain(PATH);
    expect(container.querySelector("[role=alert]")?.textContent).toContain("line 4");
    expect(buttons()).toEqual(["Show the file", "Try again", "Start with defaults"]);
  });

  it("reveals the file, and loads it again on Try again", async () => {
    ipcMock.openPath.mockResolvedValue(undefined);
    ipcMock.reloadSettings.mockResolvedValue(ready);
    let seen: string | undefined;
    function Probe() {
      seen = useSettings().state?.state;
      return <SettingsError problem={broken} />;
    }
    render(<Probe />);
    await click(button("Show the file"));
    expect(ipcMock.openPath).toHaveBeenCalledWith(PATH);
    await click(button("Try again"));
    expect(ipcMock.reloadSettings).toHaveBeenCalledTimes(1);
    expect(seen).toBe("ready");
  });

  it("moves the file aside on Start with defaults, and says why when that fails", async () => {
    ipcMock.settingsStartWithDefaults.mockRejectedValue("HeadStart could not rename settings.toml: access denied");
    render(<SettingsError problem={broken} />);
    await click(button("Start with defaults"));
    expect(ipcMock.settingsStartWithDefaults).toHaveBeenCalledTimes(1);
    expect(container.textContent).toContain("access denied");
  });

  it("offers no Start with defaults for a newer HeadStart's file", () => {
    render(<SettingsError problem={{ kind: "newer", path: PATH, version: 2 }} />);
    expect(container.textContent).toContain("written by a newer version of HeadStart");
    expect(buttons()).toEqual(["Show the file", "Try again"]);
  });
});

describe("HeadStart's settings on the page", () => {
  it("lets Auto head tracking be turned back on, and has no Reset for it", async () => {
    const onChange = vi.fn();
    render(<AutoSwitch id="rail-auto" label="Auto head tracking" description="Turns head tracking on in games you switch to." on={false} onChange={onChange} />);
    const sw = container.querySelector<HTMLButtonElement>("[role=switch]")!;
    expect(sw.disabled).toBe(false);
    expect(sw.getAttribute("aria-checked")).toBe("false");
    await click(sw);
    expect(onChange).toHaveBeenCalledWith(true);
    expect(container.textContent).not.toContain("Reset");
  });

  it("offers Reset for a port the player set, and sends a reset for it", async () => {
    const onResetPort = vi.fn().mockResolvedValue(undefined);
    const tracker = { port: 5000, error: null, stopped: false, for_page: false, idle: false, state: null, players: [], smoothing_error: null };
    const connection = (portSet: boolean) => (
      <Connection
        tracker={tracker}
        rate={null}
        webcam={false}
        portSet={portSet}
        smoothing={view.tracker_smoothing}
        onPort={vi.fn()}
        onResetPort={onResetPort}
        onTracking={vi.fn()}
      />
    );
    render(connection(false));
    expect(container.textContent).not.toContain("Reset to default");
    render(connection(true));
    await click(button("Reset “UDP port” to its default"));
    expect(onResetPort).toHaveBeenCalledTimes(1);
  });

  it("raises the changed-outside notice when a change is refused for a hand edit, and Load it loads the file", async () => {
    ipcMock.changeSettings.mockRejectedValue({ changed_outside: true, message: "settings.toml was changed outside HeadStart, so nothing was written" });
    ipcMock.reloadSettings.mockResolvedValue(ready);
    function Notice() {
      const { changedOutside } = useSettings();
      return changedOutside ? <SettingsChangedOutside message={changedOutside} path={PATH} /> : null;
    }
    render(<Notice />);
    await act(async () => {
      await expect(changeSetting({ kind: "set", setting: { key: "auto_mode", value: true } })).rejects.toBe(
        "settings.toml was changed outside HeadStart, so nothing was written",
      );
    });
    expect(container.textContent).toContain("changed outside HeadStart");
    await click(button("Load it"));
    expect(ipcMock.reloadSettings).toHaveBeenCalledTimes(1);
    expect(container.textContent).toBe("");
  });

  it("makes changes one at a time, in order", async () => {
    const order: string[] = [];
    let release!: () => void;
    ipcMock.changeSettings.mockImplementationOnce(
      (edit) =>
        new Promise((resolve) => {
          release = () => {
            order.push(edit.kind);
            resolve(view);
          };
        }),
    );
    ipcMock.changeSettings.mockImplementationOnce(async (edit) => {
      order.push(edit.kind);
      return view;
    });
    await act(async () => {
      const first = changeSetting({ kind: "set", setting: { key: "webcam_fov", value: 70 } });
      const second = changeSetting({ kind: "reset", key: { key: "webcam_fov" } });
      await Promise.resolve();
      expect(ipcMock.changeSettings).toHaveBeenCalledTimes(1);
      release();
      await Promise.all([first, second]);
    });
    expect(order).toEqual(["set", "reset"]);
  });

  it("raises no notice for a change refused for another reason, and asks for the settings again", async () => {
    ipcMock.changeSettings.mockRejectedValue({ changed_outside: false, message: "the tracker port is 0" });
    let seen: ReturnType<typeof useSettings>["changedOutside"] = "unset";
    function Probe() {
      seen = useSettings().changedOutside;
      return null;
    }
    render(<Probe />);
    await act(async () => {
      await expect(changeSetting({ kind: "set", setting: { key: "tracker_port", value: 0 } })).rejects.toBe("the tracker port is 0");
    });
    expect(seen).toBeNull();
    expect(ipcMock.settingsState).toHaveBeenCalledTimes(1);
  });
});
