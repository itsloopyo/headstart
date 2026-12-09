// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act, useRef } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { OldModOffer } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  oldmodUninstall: vi.fn(),
  oldmodKeep: vi.fn(),
  openPath: vi.fn(),
  settingsState: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { OldModDialog } from "./OldModDialog";
import { useDialogFocus } from "./useDialogFocus";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  ipcMock.settingsState.mockResolvedValue({ state: "missing" });
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const offer = (cannot_remove: string | null = null): OldModOffer => ({
  game_key: "unreal/BioShock Infinite",
  game_name: "BioShock Infinite",
  pid: 4321,
  mod_name: "BioShockInfiniteHeadTracking",
  files: ["Binaries/Win32/dinput8.dll", "Binaries/Win32/HeadTracking.ini"],
  place: "the game's folder",
  cannot_remove,
  both_loaded_note: "With both in the game, two mods turn one camera.",
});

function button(name: string): HTMLButtonElement {
  const b = [...container.querySelectorAll("button")].find((x) => x.textContent === name);
  if (!b) throw new Error(`no button "${name}"`);
  return b;
}
const names = () => [...container.querySelectorAll("button")].map((b) => b.textContent);

async function show(o: OldModOffer, onClose = vi.fn()) {
  await act(async () => root.render(<OldModDialog offer={o} onClose={onClose} />));
  return onClose;
}

describe("the old mod dialog", () => {
  it("says what was found and what having both does, and offers to take it out, keep it, or decide later", async () => {
    await show(offer());
    const dialog = container.querySelector('[role="dialog"]')!;
    expect(dialog.getAttribute("aria-modal")).toBe("true");
    expect(dialog.textContent).toContain("BioShock Infinite has an old head tracking mod");
    expect(dialog.textContent).toContain("BioShockInfiniteHeadTracking is installed in BioShock Infinite.");
    expect(dialog.textContent).toContain("With both in the game, two mods turn one camera.");
    expect(dialog.textContent).toContain("Binaries/Win32/dinput8.dll");
    expect(names()).toEqual(["Decide later", "Keep it", "Take it out"]);
    expect(document.activeElement).toBe(button("Take it out"));
  });

  it("offers only to keep a mod HeadStart cannot take out, and says why", async () => {
    await show(offer("It patches the game's own assemblies, so only its installer can take it out."));
    expect(container.textContent).toContain("only its installer can take it out");
    expect(names()).toEqual(["Decide later", "Keep it"]);
  });

  it("keeps the mod and closes as settled", async () => {
    ipcMock.oldmodKeep.mockResolvedValue(undefined);
    const onClose = await show(offer());
    await act(async () => button("Keep it").click());
    expect(ipcMock.oldmodKeep).toHaveBeenCalledWith("unreal/BioShock Infinite");
    expect(onClose).toHaveBeenCalledWith(true);
  });

  it("shows progress, then offers to end a game that did not close, and reports what was done", async () => {
    let finish!: (v: unknown) => void;
    ipcMock.oldmodUninstall.mockImplementationOnce(() => Promise.reject({ step: "close", still_running: true, reason: "still_open", message: "BioShock Infinite is still running." }));
    await show(offer());
    await act(async () => button("Take it out").click());
    expect(ipcMock.oldmodUninstall).toHaveBeenLastCalledWith("unreal/BioShock Infinite", 4321, false);
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("BioShock Infinite is still running.");
    expect(names()).toEqual(["Decide later", "Try again", "End the game"]);

    ipcMock.oldmodUninstall.mockReturnValueOnce(new Promise((r) => (finish = r)));
    await act(async () => button("End the game").click());
    expect(ipcMock.oldmodUninstall).toHaveBeenLastCalledWith("unreal/BioShock Infinite", 4321, true);
    expect(container.querySelector('[role="status"]')!.textContent).toContain("Ending BioShock Infinite");
    expect(button("Keep it").disabled).toBe(true);

    await act(async () => finish({ kept: "C:\\kept\\bioshock", log: "C:\\kept\\bioshock\\log.txt", files: 2, started: "HeadStart started the game again through Steam." }));
    expect(container.textContent).toContain(
      "BioShockInfiniteHeadTracking is out of BioShock Infinite. HeadStart kept its 2 files in C:\\kept\\bioshock.HeadStart started the game again through Steam.",
    );
    ipcMock.openPath.mockResolvedValue(undefined);
    await act(async () => button("Show the kept files").click());
    expect(ipcMock.openPath).toHaveBeenCalledWith("C:\\kept\\bioshock");
  });

  it("shows a removal that failed as final", async () => {
    ipcMock.oldmodUninstall.mockRejectedValue({ step: "remove", still_running: false, reason: "other", message: "A file is in use." });
    const onClose = await show(offer());
    await act(async () => button("Take it out").click());
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("A file is in use.");
    expect(names()).toEqual(["Close"]);
    await act(async () => button("Close").click());
    expect(onClose).toHaveBeenCalledWith(false);
  });

  it("closes on Escape, but not while it is working", async () => {
    let finish!: (v: unknown) => void;
    ipcMock.oldmodUninstall.mockReturnValue(new Promise((r) => (finish = r)));
    const onClose = await show(offer());
    await act(async () => button("Take it out").click());
    await act(async () => window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(onClose).not.toHaveBeenCalled();
    await act(async () => finish({ kept: "C:\kept", log: "C:\kept\log.txt", files: 1, started: "HeadStart started the game again through Steam." }));
    await act(async () => window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(onClose).toHaveBeenCalledWith(true);
  });

  it("lets Escape close only the dialog that opened last, then the one under it", async () => {
    const under = vi.fn();
    const over = vi.fn();
    await act(async () => root.render(<OldModDialog key="under" offer={offer()} onClose={under} />));
    await act(async () =>
      root.render(
        <>
          <OldModDialog key="under" offer={offer()} onClose={under} />
          <OldModDialog key="over" offer={offer()} onClose={over} />
        </>,
      ),
    );
    await act(async () => window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(over).toHaveBeenCalledWith(false);
    expect(under).not.toHaveBeenCalled();
    await act(async () => root.render(<OldModDialog key="under" offer={offer()} onClose={under} />));
    await act(async () => window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(over).toHaveBeenCalledTimes(1);
    expect(under).toHaveBeenCalledWith(false);
  });

  it("keeps Escape from a dialog that opens after it and paints under it", async () => {
    function Under({ onEscape }: { onEscape: () => void }) {
      const dialog = useRef<HTMLDivElement>(null);
      useDialogFocus(dialog, dialog, 0, onEscape);
      return <div ref={dialog} tabIndex={-1} />;
    }
    const mod = vi.fn();
    const under = vi.fn();
    await act(async () => root.render(<OldModDialog key="mod" offer={offer()} onClose={mod} />));
    await act(async () =>
      root.render(
        <>
          <OldModDialog key="mod" offer={offer()} onClose={mod} />
          <Under key="under" onEscape={under} />
        </>,
      ),
    );
    await act(async () => window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(mod).toHaveBeenCalledWith(false);
    expect(under).not.toHaveBeenCalled();
  });

  it("takes no other choice while keeping, and says when keeping failed", async () => {
    let fail!: (e: unknown) => void;
    ipcMock.oldmodKeep.mockReturnValue(new Promise((_, j) => (fail = j)));
    const onClose = await show(offer());
    await act(async () => button("Keep it").click());
    expect(names()).toEqual(["Decide later", "Keep it", "Take it out"]);
    expect([...container.querySelectorAll("button")].every((b) => b.disabled)).toBe(true);
    await act(async () => fail("settings.toml was changed outside HeadStart"));
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not keep it.settings.toml was changed outside HeadStart");
    expect(button("Take it out").disabled).toBe(false);
    expect(onClose).not.toHaveBeenCalled();
  });

  it("offers no Try again for a game with no window to ask, only to end it", async () => {
    ipcMock.oldmodUninstall.mockRejectedValue({
      step: "close",
      still_running: true,
      reason: "no_window",
      message: "BioShock Infinite has no window HeadStart can ask to close. Close it yourself, or let HeadStart end it (anything not saved is lost).",
    });
    await show(offer());
    await act(async () => button("Take it out").click());
    expect(names()).toEqual(["Decide later", "End the game"]);
  });

  it("asks again with Try again", async () => {
    ipcMock.oldmodUninstall.mockImplementation(() => Promise.reject({ step: "close", still_running: true, reason: "still_open", message: "Still running." }));
    await show(offer());
    await act(async () => button("Take it out").click());
    await act(async () => button("Try again").click());
    expect(ipcMock.oldmodUninstall).toHaveBeenCalledTimes(2);
    expect(ipcMock.oldmodUninstall).toHaveBeenLastCalledWith("unreal/BioShock Infinite", 4321, false);
  });

  it("shows an error that is not one of the take-out steps as final, so the dialog can close", async () => {
    ipcMock.oldmodUninstall.mockRejectedValue("invalid args `gameKey` for command `oldmod_uninstall`");
    const onClose = await show(offer());
    await act(async () => button("Take it out").click());
    expect(container.querySelector('[role="alert"]')!.textContent).toBe(
      "HeadStart could not take the old mod out.invalid args `gameKey` for command `oldmod_uninstall`",
    );
    await act(async () => button("Close").click());
    expect(onClose).toHaveBeenCalledWith(false);
  });

  it("keeps the result when the kept files cannot be shown, and claims no kept files when there were none", async () => {
    ipcMock.oldmodUninstall.mockResolvedValue({ kept: "C:\kept", log: "C:\kept\log.txt", files: 2, started: "HeadStart started the game again through Steam." });
    ipcMock.openPath.mockRejectedValue("no such folder");
    await show(offer());
    await act(async () => button("Take it out").click());
    await act(async () => button("Show the kept files").click());
    expect(container.textContent).toContain("is out of BioShock Infinite");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not show the folder.no such folder");

    act(() => root.unmount());
    root = createRoot(container);
    ipcMock.oldmodUninstall.mockResolvedValue({ kept: "C:\kept", log: "C:\kept\log.txt", files: 0, started: "HeadStart started the game again through Steam." });
    await show(offer());
    await act(async () => button("Take it out").click());
    expect(container.querySelector("#oldmod-what")!.textContent).toBe(
      "BioShock Infinite had nothing left to take out.HeadStart started the game again through Steam.",
    );
    expect(names()).toEqual(["Done"]);
  });
});
