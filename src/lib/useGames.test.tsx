// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import { afterEach, expect, it, vi } from "vitest";

const ipc = vi.hoisted(() => ({ listGames: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc }));

import { useGames } from "./useGames";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

function Probe({ shown }: { shown: boolean }) {
  useGames(shown);
  return null;
}

afterEach(() => {
  vi.useRealTimers();
});

it("lists the games every 3 s on screen and every 15 s in the tray, and at once as the window is shown", async () => {
  vi.useFakeTimers();
  ipc.listGames.mockResolvedValue([]);
  const root = createRoot(document.createElement("div"));
  await act(async () => root.render(<Probe shown={true} />));
  await act(async () => void vi.advanceTimersByTime(15_000));
  expect(ipc.listGames).toHaveBeenCalledTimes(6);
  await act(async () => root.render(<Probe shown={false} />));
  ipc.listGames.mockClear();
  await act(async () => void vi.advanceTimersByTime(30_000));
  expect(ipc.listGames).toHaveBeenCalledTimes(2);
  await act(async () => root.render(<Probe shown={true} />));
  expect(ipc.listGames).toHaveBeenCalledTimes(3);
  act(() => root.unmount());
});
