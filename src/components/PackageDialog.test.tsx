// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { CatalogRow } from "@/lib/catalog";
import type { PackageView } from "@/lib/ipc";

const ipc = vi.hoisted(() => ({ packageSettings: vi.fn(), followPrereleases: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc }));

import { PackageDialog } from "./PackageDialog";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipc)) f.mockReset();
  ipc.packageSettings.mockResolvedValue(null);
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const NIGHTLY = "0.7.0-nightly.20261223.f28bd3d59";
const pkg: PackageView = {
  id: "zomboid", name: "Zomboid Head Tracking", game: "Project Zomboid", latest: "0.7.0", dev: false, here: "0.7.0",
  here_prerelease: false, prereleases: false, prerelease: NIGHTLY, downloading: null, error: null,
};
const asked = vi.fn();
const show = (p: PackageView) =>
  act(async () => root.render(<PackageDialog row={{ name: "Project Zomboid" } as CatalogRow} pkg={p} onAsked={asked} onClose={vi.fn()} />));
const toggle = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="prereleases-label"]');

describe("a package's pre-release versions", () => {
  it("are off until the player turns them on, and say which one is out", async () => {
    await show(pkg);
    expect(toggle()!.getAttribute("aria-checked")).toBe("false");
    expect(container.textContent).toContain(`Pre-release ${NIGHTLY} is out.`);
    const answered = Promise.resolve();
    ipc.followPrereleases.mockReturnValueOnce(answered);
    await act(async () => toggle()!.click());
    expect(ipc.followPrereleases).toHaveBeenCalledWith("zomboid", true);
    expect(asked).toHaveBeenLastCalledWith(answered);

    await show({ ...pkg, prereleases: true, latest: NIGHTLY, here: NIGHTLY, here_prerelease: true });
    expect(toggle()!.getAttribute("aria-checked")).toBe("true");
    ipc.followPrereleases.mockResolvedValueOnce(undefined);
    await act(async () => toggle()!.click());
    expect(ipc.followPrereleases).toHaveBeenLastCalledWith("zomboid", false);
  });

  it("can be turned on before there is one, and before the package is on this PC", async () => {
    await show({ ...pkg, prerelease: null, here: null });
    expect(container.textContent).toContain("Nothing newer than the released version is out right now.");
    expect(toggle()!.disabled).toBe(false);
  });

  it("wait for a download, and say why a change was refused", async () => {
    await show({ ...pkg, downloading: [1, 4] });
    expect(toggle()!.disabled).toBe(true);
    await show(pkg);
    ipc.followPrereleases.mockRejectedValueOnce("another HeadStart is using it");
    await act(async () => toggle()!.click());
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("another HeadStart is using it");
    expect(toggle()!.getAttribute("aria-checked")).toBe("false");
    expect(toggle()!.disabled).toBe(false);
  });

  it("are not offered for a dev build's own tile", async () => {
    await show({ ...pkg, dev: true });
    expect(toggle()).toBeNull();
  });
});
