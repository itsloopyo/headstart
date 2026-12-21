// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

const ipc = vi.hoisted(() => ({ pluginState: vi.fn(), pluginSetUp: vi.fn(), pluginTakeOut: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc }));

import { PluginSetup } from "./PluginSetup";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

const KEY = "prism3d/Euro Truck Simulator 2";
let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipc)) f.mockReset();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const show = () => act(async () => root.render(<PluginSetup gameKey={KEY} />));
const button = () => container.querySelector("button")!;
const press = () => act(async () => button().click());

describe("PluginSetup", () => {
  it("shows nothing for a game that takes no plugin", async () => {
    ipc.pluginState.mockResolvedValue(null);
    await show();
    expect(container.innerHTML).toBe("");
  });

  it("sets the game up and takes the plugin out again", async () => {
    ipc.pluginState.mockResolvedValue({ set_up: false, profiles: null, skipped: [] });
    ipc.pluginSetUp.mockResolvedValue({ set_up: true, profiles: 2, skipped: [] });
    ipc.pluginTakeOut.mockResolvedValue({ set_up: false, profiles: null, skipped: [] });
    await show();
    expect(container.textContent).toContain("The plugin is not set up");
    expect(container.textContent).toContain("Do not use TruckersMP with it");
    expect(button().textContent).toBe("Set up");
    await press();
    expect(ipc.pluginSetUp).toHaveBeenCalledWith(KEY);
    expect(container.textContent).toContain("The plugin is set up.");
    expect(container.textContent).not.toContain("no profile in the game yet");
    expect(button().textContent).toBe("Remove");
    await press();
    expect(ipc.pluginTakeOut).toHaveBeenCalledWith(KEY);
    expect(button().textContent).toBe("Set up");
  });

  it("says so when the player has no game profile to add HeadStart to", async () => {
    ipc.pluginState.mockResolvedValue({ set_up: false, profiles: null, skipped: [] });
    ipc.pluginSetUp.mockResolvedValue({ set_up: true, profiles: 0, skipped: [] });
    await show();
    await press();
    expect(container.textContent).toContain("You have no profile in the game yet");
  });

  it("names the controls it could not add HeadStart to", async () => {
    ipc.pluginState.mockResolvedValue({ set_up: false, profiles: null, skipped: [] });
    ipc.pluginSetUp.mockResolvedValue({ set_up: true, profiles: 0, skipped: ["C:\\old\\controls.sii"] });
    await show();
    await press();
    expect(container.textContent).toContain("HeadStart could not add itself to the game's controls in C:\\old\\controls.sii");
    expect(container.textContent).not.toContain("no profile in the game yet");
  });

  it("says why the game was not set up and keeps the button", async () => {
    ipc.pluginState.mockResolvedValue({ set_up: false, profiles: null, skipped: [] });
    ipc.pluginSetUp.mockRejectedValue({ key: "plugin.close_game", args: { game: "Euro Truck Simulator 2" } });
    await show();
    await press();
    expect(container.textContent).toContain("Close Euro Truck Simulator 2 first");
    expect(button().textContent).toBe("Set up");
    expect(button().disabled).toBe(false);
  });
});
