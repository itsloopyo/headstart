// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

const ipcMock = vi.hoisted(() => ({ openSupportPage: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { Support } from "./Support";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  ipcMock.openSupportPage.mockReset();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const button = (name: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === name)!;

describe("Support", () => {
  it("opens Patreon, Ko-fi and GitHub Sponsors from their buttons", async () => {
    ipcMock.openSupportPage.mockResolvedValue(undefined);
    act(() => root.render(<Support />));
    await act(async () => button("Patreon").click());
    await act(async () => button("Ko-fi").click());
    await act(async () => button("GitHub Sponsors").click());
    expect(ipcMock.openSupportPage.mock.calls).toEqual([["patreon"], ["kofi"], ["sponsors"]]);
    expect(container.querySelector("[role=alert]")).toBeNull();
  });

  it("says which site could not be opened, and why", async () => {
    ipcMock.openSupportPage.mockRejectedValue("no browser");
    act(() => root.render(<Support />));
    await act(async () => button("Ko-fi").click());
    expect(container.querySelector("[role=alert]")?.textContent).toBe("Headstart could not open Ko-fi in your browser.no browser");
  });
});
