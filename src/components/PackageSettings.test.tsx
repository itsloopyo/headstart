// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { PackageRow, PackageSettings as Settings, PackageView } from "@/lib/ipc";

const ipc = vi.hoisted(() => ({ packageSettings: vi.fn(), packageSetSettings: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc }));

import { PackageSettings } from "./PackageSettings";
import { setLanguage } from "@/lib/i18n";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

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
  setLanguage("en");
});

const pkg: PackageView = { id: "zomboid", name: "Zomboid Head Tracking", game: "Project Zomboid", latest: "0.7.0", dev: false, here: "0.7.0", here_prerelease: false, prereleases: false, prerelease: null, downloading: null, error: null };

const base = { help: "", followsDefaults: false, live: true, held: { state: "missing" } } as const;
const rows: PackageRow[] = [
  { ...base, section: "Network", key: "UdpPort", label: "Udp port", kind: "int", min: 1, max: 65535, default: "4242", fallback: "5000", followsDefaults: true, live: false, held: { state: "default" } },
  { ...base, section: "General", key: "FieldOfView", label: "Field of view", help: "Degrees: 40 to 110.", kind: "float", min: 40, max: 110, default: "70.0", fallback: "70.0", held: { state: "set", text: "80.0" } },
  { ...base, section: "General", key: "Quality", label: "Quality", kind: "enum", choices: ["Automatic", "Low", "High"], default: "Automatic", fallback: "Automatic" },
  { ...base, section: "General", key: "Crosshair", label: "Crosshair", kind: "bool", default: "true", fallback: "true", held: { state: "invalid", text: "maybe", reason: "expected true or false" } },
  { ...base, section: "Hotkeys", key: "CycleStyleKey", label: "Cycle style key", kind: "hotkeys", default: "F8", fallback: "F8", live: false },
  { ...base, section: "Voice", key: "Microphone", label: "Microphone", kind: "text", default: "Default", fallback: "Default" },
];
const settings = (changed: Partial<Settings> = {}): Settings => ({
  path: "C:\\games\\ProjectZomboid64\\CameraUnlock.ini",
  identity: "f00d",
  notEdited: null,
  rows,
  keys: [{ name: "F8", vk: 0x77 }],
  ...changed,
});

const show = () => act(async () => root.render(<PackageSettings pkg={pkg} />));
const row = (label: string) => [...container.querySelectorAll("div")].find((d) => d.id.endsWith("-label") && d.textContent!.startsWith(label))!.parentElement!.parentElement!.parentElement!;
const button = (within: Element, text: string) => [...within.querySelectorAll("button")].find((b) => b.textContent === text)!;

describe("a package's settings", () => {
  it.each(["en", "de"])("keeps numeric precision and exponents in %s", async (language) => {
    setLanguage(language);
    const values = ["8e-05", "8.05e-05", "1e-21", "80.0"];
    const numericRows = values.map((text, i): PackageRow => ({
      ...base, section: "General", key: `Number${i}`, label: `Number ${i}`, kind: "float",
      min: 0, max: 100, default: text, fallback: text, held: { state: "set", text },
    }));
    ipc.packageSettings.mockResolvedValue(settings({ rows: numericRows }));
    await show();
    for (const [i, value] of values.entries()) {
      const box = row(`Number ${i}`).querySelector("input")!;
      expect(box.value).toBe(language === "de" ? value.replace(".", ",") : value);
      await act(async () => box.dispatchEvent(new FocusEvent("focusout", { bubbles: true })));
    }
    expect(ipc.packageSetSettings).not.toHaveBeenCalled();
  });

  it("keeps the newer version's file when the older version's read answers last", async () => {
    let oldAnswer: (s: Settings) => void = () => {};
    ipc.packageSettings.mockReturnValueOnce(new Promise<Settings>((r) => (oldAnswer = r)));
    await act(async () => root.render(<PackageSettings pkg={{ ...pkg, here: "0.6.0" }} />));
    ipc.packageSettings.mockResolvedValueOnce(settings({ identity: "new", path: "new-version.ini" }));
    await show();
    expect(container.textContent).toContain("new-version.ini");
    await act(async () => oldAnswer(settings({ identity: "old", path: "old-version.ini" })));
    expect(container.textContent).toContain("new-version.ini");
    expect(container.textContent).not.toContain("old-version.ini");
  });

  it("keeps the newer version's file when a change written to the older one answers last", async () => {
    ipc.packageSettings.mockResolvedValueOnce(settings({ path: "old-version.ini" }));
    await act(async () => root.render(<PackageSettings pkg={{ ...pkg, here: "0.6.0" }} />));
    let written: (s: Settings) => void = () => {};
    ipc.packageSetSettings.mockReturnValueOnce(new Promise<Settings>((r) => (written = r)));
    const select = row("Quality").querySelector("select")!;
    await act(async () => {
      select.value = "Low";
      select.dispatchEvent(new Event("change", { bubbles: true }));
    });
    ipc.packageSettings.mockResolvedValueOnce(settings({ identity: "new", path: "new-version.ini" }));
    await show();
    await act(async () => written(settings({ identity: "old", path: "old-version.ini" })));
    expect(container.textContent).toContain("new-version.ini");
    expect(container.textContent).not.toContain("old-version.ini");
  });

  it("lists the rows by section with each one's value, and says which wait for the next start", async () => {
    ipc.packageSettings.mockResolvedValue(settings());
    await show();
    expect(ipc.packageSettings).toHaveBeenCalledWith("zomboid", false);
    expect([...container.querySelectorAll("h3")].map((h) => h.textContent)).toEqual(["Network", "General", "Hotkeys", "Voice"]);
    expect(container.textContent).toContain("kept in C:\\games\\ProjectZomboid64\\CameraUnlock.ini");
    expect(row("Udp port").textContent).toContain("next start");
    expect(row("Field of view").textContent).not.toContain("next start");
    expect(row("Field of view").querySelector("input")!.value).toBe("80.0");
    expect(row("Quality").querySelector("select")!.value).toBe("Automatic");
    // A value the row refuses leaves the game its default, and the row says so.
    expect(row("Crosshair").querySelector('[role="switch"]')!.getAttribute("aria-checked")).toBe("true");
    expect(row("Crosshair").textContent).toContain('The file holds "maybe", which this setting does not take, so the game uses true.expected true or false');
    // Only a row the file sets, or sets wrongly, can be put back.
    expect(button(row("Field of view"), "Reset to default")).toBeDefined();
    expect(button(row("Crosshair"), "Reset to default")).toBeDefined();
    expect(button(row("Quality"), "Reset to default")).toBeUndefined();
  });

  it("writes each change to the file it read, and shows what the file then holds", async () => {
    ipc.packageSettings.mockResolvedValue(settings());
    await show();
    const written = settings({ identity: "beef", rows: rows.map((r) => (r.key === "Quality" ? { ...r, held: { state: "set", text: "Low" } } : r)) });
    ipc.packageSetSettings.mockResolvedValue(written);
    const select = row("Quality").querySelector("select")!;
    await act(async () => {
      select.value = "Low";
      select.dispatchEvent(new Event("change", { bubbles: true }));
    });
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "f00d", [{ section: "General", key: "Quality", value: "Low" }]);
    expect(row("Quality").querySelector("select")!.value).toBe("Low");

    await act(async () => row("Crosshair").querySelector<HTMLButtonElement>('[role="switch"]')!.click());
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "beef", [{ section: "General", key: "Crosshair", value: "false" }]);
    await act(async () => button(row("Field of view"), "Reset to default").click());
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "beef", [{ section: "General", key: "FieldOfView", value: null }]);

    const box = row("Field of view").querySelector("input")!;
    const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!;
    await act(async () => {
      setter.call(box, " 95 ");
      box.dispatchEvent(new Event("input", { bubbles: true }));
    });
    expect(ipc.packageSetSettings).toHaveBeenCalledTimes(3);
    await act(async () => box.dispatchEvent(new FocusEvent("focusout", { bubbles: true })));
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "beef", [{ section: "General", key: "FieldOfView", value: "95" }]);
  });

  it("shows no value for a row that follows the Settings page until one is set for this game", async () => {
    ipc.packageSettings.mockResolvedValue(settings());
    await show();
    const port = row("Udp port");
    expect(port.querySelector("input")).toBeNull();
    expect(port.textContent).toContain("Uses the value on HeadStart's Settings page, now 5000.");
    ipc.packageSetSettings.mockResolvedValue(settings({ rows: rows.map((r) => (r.key === "UdpPort" ? { ...r, held: { state: "set", text: "5000" } } : r)) }));
    // Setting it for this game starts from the value it has, so the game does not change.
    await act(async () => button(port, "Set for this game").click());
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "f00d", [{ section: "Network", key: "UdpPort", value: "5000" }]);
    expect(row("Udp port").querySelector("input")!.value).toBe("5000");
    expect(row("Udp port").textContent).not.toContain("Uses the value on HeadStart's Settings page");
    // Set to what the Settings page gives, it can still be put back to following it.
    expect(button(row("Udp port"), "Reset to default")).toBeDefined();
  });

  it("says why a change was refused and reads the file again", async () => {
    ipc.packageSettings.mockResolvedValue(settings());
    await show();
    ipc.packageSetSettings.mockRejectedValue("CameraUnlock.ini changed since HeadStart read it, so nothing was written");
    ipc.packageSettings.mockResolvedValue(settings({ identity: "cafe" }));
    await act(async () => row("Crosshair").querySelector<HTMLButtonElement>('[role="switch"]')!.click());
    expect(row("Crosshair").querySelector('[role="alert"]')!.textContent).toContain("changed since HeadStart read it");
    expect(ipc.packageSettings).toHaveBeenCalledTimes(2);
    ipc.packageSetSettings.mockResolvedValue(settings({ identity: "cafe" }));
    await act(async () => row("Crosshair").querySelector<HTMLButtonElement>('[role="switch"]')!.click());
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "cafe", [{ section: "General", key: "Crosshair", value: "false" }]);
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });

  it("puts a box back to what the file holds when its change is refused", async () => {
    ipc.packageSettings.mockResolvedValue(settings());
    await show();
    const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!;
    const box = row("Field of view").querySelector("input")!;
    const held = box.value;
    ipc.packageSetSettings.mockRejectedValue('Field of view does not take "120": expected a number from 40 to 110');
    await act(async () => {
      setter.call(box, "120");
      box.dispatchEvent(new Event("input", { bubbles: true }));
    });
    await act(async () => box.dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true })));
    expect(row("Field of view").querySelector('[role="alert"]')!.textContent).toContain("does not take");
    expect(row("Field of view").querySelector("input")!.value).toBe(held);
    // The same text typed again is sent again, not taken for the one already sent.
    await act(async () => {
      setter.call(box, "120");
      box.dispatchEvent(new Event("input", { bubbles: true }));
    });
    await act(async () => box.dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true })));
    expect(ipc.packageSetSettings).toHaveBeenCalledTimes(2);
  });

  it("takes a decimal comma for the point the file has", async () => {
    ipc.packageSettings.mockResolvedValue(settings());
    await show();
    const box = row("Field of view").querySelector("input")!;
    ipc.packageSetSettings.mockResolvedValue(settings());
    await act(async () => {
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(box, "95,5");
      box.dispatchEvent(new Event("input", { bubbles: true }));
    });
    await act(async () => box.dispatchEvent(new FocusEvent("focusout", { bubbles: true })));
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "f00d", [{ section: "General", key: "FieldOfView", value: "95.5" }]);
  });

  it("sends a change made while another is on its way against the file that one leaves", async () => {
    ipc.packageSettings.mockResolvedValue(settings());
    await show();
    let answer!: (s: Settings) => void;
    ipc.packageSetSettings.mockReturnValueOnce(new Promise<Settings>((r) => (answer = r)));
    ipc.packageSetSettings.mockResolvedValueOnce(settings({ identity: "cafe" }));
    await act(async () => row("Crosshair").querySelector<HTMLButtonElement>('[role="switch"]')!.click());
    await act(async () => button(row("Field of view"), "Reset to default").click());
    expect(ipc.packageSetSettings).toHaveBeenCalledTimes(1);
    await act(async () => answer(settings({ identity: "beef" })));
    expect(ipc.packageSetSettings).toHaveBeenCalledTimes(2);
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "beef", [{ section: "General", key: "FieldOfView", value: null }]);
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });

  it("sets a box on Enter once, keeps the keyboard in it, and puts it back on Escape", async () => {
    ipc.packageSettings.mockResolvedValue(settings());
    await show();
    const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!;
    const type = (box: HTMLInputElement, text: string) =>
      act(async () => {
        setter.call(box, text);
        box.dispatchEvent(new Event("input", { bubbles: true }));
      });
    const key = (box: HTMLInputElement, k: string) => act(async () => box.dispatchEvent(new KeyboardEvent("keydown", { key: k, bubbles: true })));
    const box = row("Microphone").querySelector("input")!;
    box.focus();
    ipc.packageSetSettings.mockResolvedValue(settings({ rows: rows.map((r) => (r.key === "Microphone" ? { ...r, held: { state: "set", text: "USB Mic" } } : r)) }));
    await type(box, "USB Mic");
    await key(box, "Enter");
    await act(async () => box.dispatchEvent(new FocusEvent("focusout", { bubbles: true })));
    expect(ipc.packageSetSettings).toHaveBeenCalledTimes(1);
    expect(ipc.packageSetSettings).toHaveBeenLastCalledWith("zomboid", false, "f00d", [{ section: "Voice", key: "Microphone", value: "USB Mic" }]);
    expect(row("Microphone").querySelector("input")).toBe(box);
    await type(box, "Other");
    await key(box, "Escape");
    expect(box.value).toBe("USB Mic");
    await act(async () => box.dispatchEvent(new FocusEvent("focusout", { bubbles: true })));
    expect(ipc.packageSetSettings).toHaveBeenCalledTimes(1);
  });

  it("says so when the version lists no settings, when the file cannot be edited, and when reading fails", async () => {
    ipc.packageSettings.mockResolvedValue(null);
    await show();
    expect(container.textContent).toBe("This version of Zomboid Head Tracking lists no settings for HeadStart to show. It keeps its own.");

    act(() => root.unmount());
    root = createRoot(container);
    ipc.packageSettings.mockResolvedValue(settings({ notEdited: "the file is UTF-16, and a settings file is UTF-8" }));
    await show();
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("HeadStart does not change this file.the file is UTF-16");
    expect(row("Quality").querySelector("select")!.disabled).toBe(true);
    expect(row("Crosshair").querySelector<HTMLButtonElement>('[role="switch"]')!.disabled).toBe(true);
    expect(row("Cycle style key").querySelector("button")).toBeNull();
    expect(row("Cycle style key").textContent).toContain("F8");

    act(() => root.unmount());
    root = createRoot(container);
    ipc.packageSettings.mockRejectedValue("cameraunlock-settings.json does not parse");
    await show();
    expect(container.textContent).toBe("HeadStart could not read this game's settings.cameraunlock-settings.json does not parse");
  });
});
