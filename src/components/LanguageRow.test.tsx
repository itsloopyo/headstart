// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

const ipcMock = vi.hoisted(() => ({ settingsState: vi.fn(), changeSettings: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import list from "../../locales/languages.json";
import { setLanguage } from "@/lib/i18n";
import { loadSettings, resetSettingsStore, useSettings } from "@/lib/settings";
import { LanguageRow } from "./LanguageRow";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

const view = (language: string, language_set: boolean) => ({ language, language_set, system_language: "en" });
const select = () => container.querySelector<HTMLSelectElement>("#language")!;

/** As App does, starts the page again in a new language. */
function Page() {
  const state = useSettings().state;
  if (state?.state === "ready") setLanguage(state.view.language);
  return state?.state === "ready" ? <LanguageRow key={state.view.language} /> : null;
}

async function show(language: string, set: boolean) {
  ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(language, set) });
  await act(() => loadSettings());
  await act(async () => root.render(<Page />));
}

const pick = (code: string) =>
  act(async () => {
    select().value = code;
    select().dispatchEvent(new Event("change", { bubbles: true }));
  });

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  resetSettingsStore();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
  setLanguage("en");
});

describe("the language picker", () => {
  it("lists every language in its own name under the system's", async () => {
    await show("en", false);
    const options = [...select().options];
    expect(options[0].textContent).toBe("System default (English)");
    expect(select().value).toBe("system");
    for (const { code, name } of list) {
      const option = options.find((o) => o.value === code)!;
      expect(option.textContent).toBe(name);
      expect(option.lang).toBe(code);
    }
  });

  it("sets the language picked, and the picker that starts again in it takes the focus", async () => {
    await show("en", false);
    const before = select();
    ipcMock.changeSettings.mockResolvedValue(view("de", true));
    await pick("de");
    expect(ipcMock.changeSettings).toHaveBeenCalledWith({ kind: "set", setting: { key: "language", value: "de" } });
    expect(select()).not.toBe(before);
    expect(select().value).toBe("de");
    expect(container.querySelector('label[for="language"]')!.textContent).toBe("Sprache / Language");
    expect(document.documentElement.lang).toBe("de");
    expect(document.activeElement).toBe(select());
  });

  it("goes back to the system's language by resetting the setting", async () => {
    await show("de", true);
    expect(select().value).toBe("de");
    ipcMock.changeSettings.mockResolvedValue(view("en", false));
    await pick("system");
    expect(ipcMock.changeSettings).toHaveBeenCalledWith({ kind: "reset", key: { key: "language" } });
    expect(select().value).toBe("system");
    expect(container.querySelector('label[for="language"]')!.textContent).toBe("Language");
    expect(document.documentElement.lang).toBe("en");
  });

  it("leaves the focus alone the next time it shows, when the language picked is the one shown or was not saved", async () => {
    await show("en", false);
    ipcMock.changeSettings.mockResolvedValue(view("en", true));
    await pick("en");
    expect(select().value).toBe("en");
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view("en", true) });
    ipcMock.changeSettings.mockRejectedValue("settings.toml is read-only");
    await pick("fr");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not change the language.settings.toml is read-only");
    expect(select().value).toBe("en");
    act(() => root.unmount());
    root = createRoot(container);
    await act(async () => root.render(<Page />));
    expect(document.activeElement).toBe(document.body);
  });
});
