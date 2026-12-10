// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { CatalogBackend, PackagesView } from "@/lib/ipc";

const ipc = vi.hoisted(() => ({ supportedGames: vi.fn(), packageState: vi.fn(), onGamesChanged: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc }));

import { useCatalog } from "./useCatalog";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;
let catalog: CatalogBackend[] | null = null;

function Probe() {
  catalog = useCatalog(true).catalog;
  return null;
}

beforeEach(() => {
  ipc.supportedGames.mockReset();
  ipc.packageState.mockReset();
  ipc.onGamesChanged.mockReset();
  ipc.onGamesChanged.mockResolvedValue(() => {});
  container = document.createElement("div");
  root = createRoot(container);
});

afterEach(() => {
  act(() => root.unmount());
});

describe("the catalog's games", () => {
  it("keeps the list read for the newer packages when the read for the older ones answers last", async () => {
    const older = [{ backend: "older" }] as unknown as CatalogBackend[];
    const newer = [{ backend: "newer" }] as unknown as CatalogBackend[];
    let answerOlder: (c: CatalogBackend[]) => void = () => {};
    ipc.supportedGames.mockReturnValueOnce(new Promise<CatalogBackend[]>((r) => (answerOlder = r))).mockResolvedValueOnce(newer);
    const packages = { packages: [{ id: "zomboid", dev: false, downloading: null }] } as unknown as PackagesView;
    ipc.packageState.mockResolvedValue(packages);
    await act(async () => root.render(<Probe />));
    expect(ipc.supportedGames).toHaveBeenCalledTimes(2);
    expect(catalog).toBe(newer);
    await act(async () => answerOlder(older));
    expect(catalog).toBe(newer);
  });

  it("reads the games again once Headstart has newer profiles", async () => {
    let changed: () => void = () => {};
    ipc.onGamesChanged.mockImplementation((f: () => void) => {
      changed = f;
      return Promise.resolve(() => {});
    });
    ipc.supportedGames.mockResolvedValue([]);
    ipc.packageState.mockResolvedValue({ packages: [] } as unknown as PackagesView);
    await act(async () => root.render(<Probe />));
    expect(ipc.supportedGames).toHaveBeenCalledTimes(1);
    await act(async () => changed());
    expect(ipc.supportedGames).toHaveBeenCalledTimes(2);
  });
});
