// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { Msg } from "@/lib/i18n";
import type { AlertShown } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  alertState: vi.fn(),
  alertAnswer: vi.fn(),
  alertFit: vi.fn(),
  onAlertChanged: vi.fn(),
  enableGame: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { AlertWindow } from "./AlertWindow";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

class NoResize {
  observe() {}
  disconnect() {}
}

let container: HTMLDivElement;
let root: Root;
let changed: () => void;

beforeEach(() => {
  vi.stubGlobal("ResizeObserver", NoResize);
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  ipcMock.onAlertChanged.mockImplementation((f: () => void) => {
    changed = f;
    return Promise.resolve(() => undefined);
  });
  ipcMock.alertFit.mockResolvedValue(undefined);
  ipcMock.alertAnswer.mockResolvedValue(undefined);
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
  vi.unstubAllGlobals();
});

const shown = (s: Partial<AlertShown> & Pick<AlertShown, "said">): AlertShown => ({ id: 3, game: "F.E.A.R.", quiet: true, minimised: false, ...s });
const open = async (alert: AlertShown | null) => {
  ipcMock.alertState.mockResolvedValue({ language: "en", shown: alert });
  await act(async () => root.render(<AlertWindow />));
};
const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;
const text = () => container.textContent ?? "";

describe("HeadStart's window in front of a game", () => {
  it("tells a PunkBuster game's player why tracking is off, that Play starts it with tracking, and turns it on only after the warning", async () => {
    await open(shown({ said: { kind: "manual", pid: 4321, anticheat: "PunkBuster" } }));
    expect(text()).toContain("HeadStart left F.E.A.R. alone");
    expect(text()).toContain("F.E.A.R. runs PunkBuster, so Auto inject does not turn head tracking on in it.");
    expect(text()).toContain("PunkBuster may detect HeadStart.");
    expect(text()).toContain("Do not join an online server until you close the game.");
    expect(text()).toContain("start F.E.A.R. with Play in HeadStart");
    expect(text()).toContain("the game starts with head tracking on");
    expect(text()).not.toMatch(/—|–/);
    expect(document.activeElement).toBe(button("Leave it off"));
    expect(ipcMock.alertFit).toHaveBeenCalledWith(3, expect.any(Number));

    ipcMock.enableGame.mockResolvedValue({ pid: 4321, relay_port: 5000, log: "l" });
    await act(async () => button("Turn it on").click());
    expect(ipcMock.enableGame).toHaveBeenCalledWith(4321, false, true);
    expect(ipcMock.alertAnswer).toHaveBeenCalledWith(3, true, false);
    expect(container.querySelector("button")).toBeNull();
  });

  it("stays up and says why when the game could not be turned on", async () => {
    ipcMock.enableGame.mockRejectedValue("the game closed");
    await open(shown({ said: { kind: "manual", pid: 4321, anticheat: "PunkBuster" } }));
    await act(async () => button("Turn it on").click());
    expect(container.querySelector('[role="alert"]')?.textContent).toBe("HeadStart could not turn it on.the game closed");
    expect(ipcMock.alertAnswer).not.toHaveBeenCalled();
    expect(button("Turn it on").disabled).toBe(false);
  });

  it("leaves the game alone on Leave it off or Escape, and passes on Don't tell me again", async () => {
    await open(shown({ said: { kind: "manual", pid: 4321, anticheat: "PunkBuster" } }));
    const quiet = container.querySelector<HTMLInputElement>('input[type="checkbox"]')!;
    expect(quiet.closest("label")?.textContent).toBe("Don't tell me again for F.E.A.R.");
    await act(async () => quiet.click());
    await act(async () => button("Leave it off").click());
    expect(ipcMock.alertAnswer).toHaveBeenCalledWith(3, false, true);
    expect(ipcMock.enableGame).not.toHaveBeenCalled();

    ipcMock.alertAnswer.mockClear();
    ipcMock.alertState.mockResolvedValue({ language: "en", shown: shown({ id: 4, said: { kind: "only_play" } }) });
    await act(async () => changed());
    await act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(ipcMock.alertAnswer).toHaveBeenCalledWith(4, false, false);
  });

  it("tells the player of a game that needs Play to close it and start it with Play", async () => {
    await open(shown({ game: "Thief", said: { kind: "only_play" } }));
    expect(text()).toContain("Head tracking is off in Thief");
    expect(text()).toContain("This run of Thief was started some other way.");
    expect(text()).toContain("close Thief and start it with Play in HeadStart. It starts with head tracking on.");
    expect([...container.querySelectorAll("button")].map((b) => b.textContent)).toEqual(["OK"]);
  });

  it("tells the player of a game running its Linux build how to have Steam run its Windows build instead", async () => {
    await open(shown({ game: "Amnesia: The Dark Descent", said: { kind: "linux_build" } }));
    expect(text()).toContain("Amnesia: The Dark Descent is running its Linux version");
    expect(text()).toContain("Steam started the game's Linux version, so head tracking is off.");
    expect(text()).toContain("“Force the use of a specific Steam Play compatibility tool”");
    expect(text()).toContain("Don't tell me again for Amnesia: The Dark Descent");
    expect([...container.querySelectorAll("button")].map((b) => b.textContent)).toEqual(["OK"]);
    await act(async () => button("OK").click());
    expect(ipcMock.alertAnswer).toHaveBeenCalledWith(3, false, false);
  });

  it("shows the online warning with its buttons, no Don't tell me again, and says the game was minimised", async () => {
    const paragraphs: Msg[] = [
      { key: "online.risk", args: { game: "Sonic" } },
      { key: "online.to_cancel", args: { cancel: "Cancel" } },
      { key: "online.to_accept", args: { ok: "OK" } },
    ];
    await open(shown({ game: "Sonic", quiet: false, minimised: true, said: { kind: "online", paragraphs } }));
    expect(text()).toContain("Before you play Sonic online");
    expect(text()).toContain("Sonic may ban players who use outside tools online.");
    expect(text()).toContain("HeadStart put Sonic in the background so you can read this. It comes back when you answer.");
    expect(container.querySelector("input")).toBeNull();
    expect(document.activeElement).toBe(button("Cancel"));
    await act(async () => button("OK").click());
    expect(ipcMock.alertAnswer).toHaveBeenCalledWith(3, true, false);
  });

  it("keeps the alert and says why when the answer was not taken", async () => {
    ipcMock.alertAnswer.mockRejectedValue("settings.toml was changed outside HeadStart");
    await open(shown({ said: { kind: "only_play" } }));
    await act(async () => button("OK").click());
    expect(container.querySelector('[role="alert"]')?.textContent).toBe("HeadStart could not take your answer.settings.toml was changed outside HeadStart");
    expect(button("OK").disabled).toBe(false);
  });

  it("shows the next alert when Rust says what changed", async () => {
    await open(null);
    expect(container.querySelector("button")).toBeNull();
    ipcMock.alertState.mockResolvedValue({ language: "en", shown: shown({ id: 9, game: "Thief", said: { kind: "only_play" } }) });
    await act(async () => changed());
    expect(text()).toContain("Head tracking is off in Thief");
  });
});
