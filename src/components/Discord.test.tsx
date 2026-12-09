// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

const ipcMock = vi.hoisted(() => ({ openSupportPage: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { DiscordRow, DiscordLink } from "./Discord";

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

describe("Discord", () => {
  it("opens Discord from the sidebar row and from a game page", async () => {
    ipcMock.openSupportPage.mockResolvedValue(undefined);
    act(() => root.render(<><DiscordRow /><DiscordLink /></>));
    const [row, post] = container.querySelectorAll("button");
    expect(row.textContent).toContain("Chat, ask for a game, report a bug");
    expect(post.textContent).toBe("Open the Discord server");
    await act(async () => row.click());
    await act(async () => post.click());
    expect(ipcMock.openSupportPage.mock.calls).toEqual([["discord"], ["discord"]]);
    expect(container.querySelector("[role=alert]")).toBeNull();
  });

  it("says Discord could not be opened, and why", async () => {
    ipcMock.openSupportPage.mockRejectedValue("no browser");
    act(() => root.render(<DiscordLink />));
    await act(async () => container.querySelector("button")!.click());
    expect(container.querySelector("[role=alert]")?.textContent).toBe("HeadStart could not open Discord in your browser.no browser");
  });
});
