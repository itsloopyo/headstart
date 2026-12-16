// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

const ipcMock = vi.hoisted(() => ({ enableGame: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { AnticheatWarning } from "./AnticheatWarning";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  ipcMock.enableGame.mockReset();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const fear = { pid: 4321, name: "F.E.A.R.", anticheat: "PunkBuster" };
const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;
const show = (onClose: () => void, onFlatpak = vi.fn()) =>
  act(async () => root.render(<AnticheatWarning game={fear} onClose={onClose} onFlatpak={onFlatpak} />));

describe("the PunkBuster warning", () => {
  it("says what turning it on means, in plain words, and starts on Cancel", async () => {
    await show(vi.fn());
    const dialog = container.querySelector('[role="alertdialog"]')!;
    expect(dialog.textContent).toContain("F.E.A.R. runs PunkBuster");
    expect(dialog.textContent).toContain("PunkBuster may detect HeadStart.");
    expect(dialog.textContent).toContain("HeadStart stays loaded in the game until the game closes, even with tracking off.");
    expect(dialog.textContent).toContain("Do not join an online server until you close the game.");
    expect(dialog.textContent).not.toMatch(/—|–/);
    // No way to stop it asking: it asks every time.
    expect(container.querySelector("input")).toBeNull();
    expect(document.activeElement).toBe(button("Cancel"));
  });

  it("turns the game on with the warning accepted only when the player accepts", async () => {
    ipcMock.enableGame.mockResolvedValue({ pid: 4321, relay_port: 5000, log: "l" });
    const onClose = vi.fn();
    await show(onClose);
    await act(async () => button("Turn it on").click());
    expect(ipcMock.enableGame).toHaveBeenCalledWith(4321, false, true);
    expect(onClose).toHaveBeenCalledTimes(1);
  });

  it("does nothing on Cancel or Escape", async () => {
    const onClose = vi.fn();
    await show(onClose);
    await act(async () => button("Cancel").click());
    await act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(onClose).toHaveBeenCalledTimes(2);
    expect(ipcMock.enableGame).not.toHaveBeenCalled();
  });

  it("makes way for the window to ask about a Flatpak app that hides HeadStart's folders", async () => {
    const closed = { key: "enable.flatpak_closed", args: { app: "Steam" } };
    ipcMock.enableGame.mockRejectedValue(closed);
    const onClose = vi.fn();
    const onFlatpak = vi.fn();
    await show(onClose, onFlatpak);
    await act(async () => button("Turn it on").click());
    expect(onFlatpak).toHaveBeenCalledWith({ pid: 4321, closed });
    expect(onClose).toHaveBeenCalledTimes(1);
  });

  it("stays open and says why when the game could not be turned on", async () => {
    ipcMock.enableGame.mockRejectedValue("the game closed");
    const onClose = vi.fn();
    await show(onClose);
    await act(async () => button("Turn it on").click());
    expect(container.querySelector('[role="alert"]')?.textContent).toBe("HeadStart could not turn it on.the game closed");
    expect(onClose).not.toHaveBeenCalled();
    expect(button("Turn it on").disabled).toBe(false);
  });
});
