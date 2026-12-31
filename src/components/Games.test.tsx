// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { CatalogBackend, GameRow, PackagesView, PackageView, SeenIn, StereoSettings, VrSettings } from "@/lib/ipc";
import { Games } from "./Games";
import { ArtNotLoaded } from "@/lib/boxart";
import { artChanged, downloadArt, resetArtVersion } from "@/lib/useBoxArt";
import { stereoOff, vrOff } from "@/lib/testStereo";

const ipc = vi.hoisted(() => ({
  installedGames: vi.fn(),
  boxArt: vi.fn(),
  startGame: vi.fn(),
  playOnlineWarning: vi.fn(),
  downloadBoxArt: vi.fn(),
  playState: vi.fn(),
  playDismiss: vi.fn(),
  catalogGameOptions: vi.fn(),
  catalogGameSetRows: vi.fn(),
  openPath: vi.fn(),
  storeOffers: vi.fn(),
  openStoreOffer: vi.fn(),
  downloadPackage: vi.fn(),
  deletePackage: vi.fn(),
  packageSettings: vi.fn(),
  pluginState: vi.fn(),
  pluginSetUp: vi.fn(),
  newGames: vi.fn(),
  dismissNewGames: vi.fn(),
  onNewGames: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({
  ipc,
  boxArtUrl: (id: number | string, version: number) =>
    `http://boxart.localhost/${typeof id === "number" ? id : id.startsWith("gamesdb:") ? `gamesdb-${id.slice(8)}` : `microsoft-${id}`}?v=${version}`,
}));
const settings = vi.hoisted(() => ({ state: null as unknown, changeSetting: vi.fn() }));
vi.mock("@/lib/settings", () => ({ useSettings: () => ({ state: settings.state }), changeSetting: settings.changeSetting }));
const boxArt = (ask: boolean, offered: (number | string)[]) => {
  settings.state = { state: "ready", view: { box_art: { ask, ask_set: !ask, offered } } };
};


(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;
let newGamesListed!: () => void;

beforeEach(() => {
  ipc.pluginState.mockResolvedValue(null);
  // The test environment's localStorage keeps nothing; the window's WebView2 one does.
  const kept = new Map<string, string>();
  vi.stubGlobal("localStorage", { getItem: (k: string) => kept.get(k) ?? null, setItem: (k: string, v: string) => void kept.set(k, v) });
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  resetArtVersion();
  ipc.installedGames.mockResolvedValue({ games: { "unreal/Thief": "Steam" }, on_disk: ["unreal/Thief"], problems: [] });
  ipc.boxArt.mockResolvedValue({ found: [239160], unavailable: [], problems: [] });
  ipc.startGame.mockResolvedValue(undefined);
  ipc.playOnlineWarning.mockResolvedValue(null);
  ipc.pluginState.mockResolvedValue(null);
  ipc.playState.mockResolvedValue({ starting: [], failed: [] });
  ipc.playDismiss.mockResolvedValue(undefined);
  ipc.newGames.mockResolvedValue({ unshown: [], first_listed: {} });
  ipc.dismissNewGames.mockResolvedValue(undefined);
  ipc.onNewGames.mockImplementation((f: () => void) => {
    newGamesListed = f;
    return Promise.resolve(() => undefined);
  });
  settings.state = null;
  settings.changeSetting.mockResolvedValue({});
  loadGenerated.mockResolvedValue(false);
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
  vi.unstubAllGlobals();
  vi.clearAllMocks();
});

const catalog: CatalogBackend[] = [
  {
    name: "unreal",
    label: "Unreal backend",
    games: [
      { name: "Thief", exes: ["Shipping-ThiefGame.exe"], java_mains: [], stores: { steam: 239160 } },
      { name: "ABZU", exes: ["AbzuGame-Win64-Shipping.exe"], java_mains: [], stores: { steam: 384190 } },
      { name: "Mixtape", exes: ["Mixtape.exe"], java_mains: [], stores: {} },
    ],
    others: ["Unreal Engine 4/5"],
  },
];

type Extra = Partial<{
  packages: PackagesView;
  trackerLive: boolean;
  onTracker: () => void;
  games: GameRow[];
  oneList: boolean;
  newestFirst: boolean;
  favourites: string[];
  stereo: StereoSettings;
  vr: VrSettings;
  everyGame: boolean;
  onEveryGame: (every: boolean) => void;
}>;
const render = (extra: Extra = {}) =>
  act(async () =>
    root.render(
      <Games
        catalog={catalog}
        error={null}
        packages={extra.packages ?? null}
        packagesError={null}
        onPackageAsked={vi.fn()}
        games={extra.games ?? []}
        onSelect={vi.fn()}
        trackerLive={extra.trackerLive ?? true}
        onTracker={extra.onTracker ?? vi.fn()}
        oneList={extra.oneList ?? false}
        newestFirst={extra.newestFirst ?? false}
        favourites={extra.favourites ?? []}
        stereo={extra.stereo ?? stereoOff()}
        vr={extra.vr ?? vrOff()}
        everyGame={extra.everyGame ?? false}
        onEveryGame={extra.onEveryGame ?? vi.fn()}
      />,
    ),
  );
const tile = (name: string) => [...container.querySelectorAll("li")].find((li) => li.querySelector("figcaption")?.textContent === name)!;
const loadGenerated = vi.hoisted(() => vi.fn());
vi.mock("@/lib/boxart", async (actual) => ({ ...(await actual<typeof import("@/lib/boxart")>()), loadGenerated }));

describe("the Games page", () => {
  it("asks Steam's cache for art once per app id, shows it, and gives a game without art its name on a card", async () => {
    await render();
    expect(ipc.boxArt).toHaveBeenCalledWith([239160, 384190]);
    expect(tile("Thief").querySelector("img")!.getAttribute("src")).toBe("http://boxart.localhost/239160?v=0");
    expect(tile("ABZU").querySelector("img")).toBeNull();
    expect(tile("ABZU").querySelector("div span")!.textContent).toBe("ABZU");
    // The name card's caption only keeps the rows even.
    expect(tile("ABZU").querySelector("figcaption")!.getAttribute("aria-hidden")).toBe("true");
    expect(tile("ABZU").querySelector("figcaption")!.className).toContain("invisible");
    expect(tile("Thief").querySelector("figcaption")!.hasAttribute("aria-hidden")).toBe(false);
    expect(tile("Mixtape").querySelector("img")).toBeNull();
  });

  it("shows Steam's generated portrait as its header band over a darkened blur of itself", async () => {
    loadGenerated.mockResolvedValue(true);
    await render();
    expect(loadGenerated).toHaveBeenCalledWith("http://boxart.localhost/239160?v=0");
    const band = tile("Thief").querySelector("[data-generated] img")!;
    expect(band.getAttribute("src")).toBe("http://boxart.localhost/239160?v=0");
    expect((band as HTMLElement).style.marginTop).toBe(`-${(130 / 900) * 150}%`);
    expect(tile("Thief").querySelector("img")!.className).toContain("blur-xl");
  });

  it("keeps the art as it is when it cannot be read, and lists why", async () => {
    loadGenerated.mockRejectedValue(new Error("the page could not make a canvas to read the art on"));
    await render();
    expect(tile("Thief").querySelector("[data-generated]")).toBeNull();
    expect(tile("Thief").querySelector("img")).not.toBeNull();
    expect(container.textContent).toContain("The box art for some games could not be read:");
    expect(container.textContent).toContain("The box art for Thief (Steam app 239160) could not be read.the page could not make a canvas to read the art on");
  });

  it("shows the name card when the art will not load, and lists it", async () => {
    await render();
    await act(async () => tile("Thief").querySelector("img")!.dispatchEvent(new Event("error")));
    expect(tile("Thief").querySelector("img")).toBeNull();
    expect(container.textContent).toContain("The box art for Thief (Steam app 239160) did not load.http://boxart.localhost/239160?v=0");
  });

  it("lists art that neither loads nor reads once", async () => {
    loadGenerated.mockRejectedValue(new ArtNotLoaded("http://boxart.localhost/239160?v=0"));
    await render();
    await act(async () => tile("Thief").querySelector("img")!.dispatchEvent(new Event("error")));
    const said = [...container.querySelectorAll("li")].filter((li) => li.textContent?.includes("did not load"));
    expect(said).toHaveLength(1);
  });

  it("tries the art again once downloaded art may have replaced it", async () => {
    await render();
    await act(async () => tile("Thief").querySelector("img")!.dispatchEvent(new Event("error")));
    expect(tile("Thief").querySelector("img")).toBeNull();
    await act(async () => artChanged());
    expect(tile("Thief").querySelector("img")!.getAttribute("src")).toBe("http://boxart.localhost/239160?v=1");
    expect(container.textContent).not.toContain("did not load");
  });

  it("shows no engine and no other games, and a click on the box art starts the game", async () => {
    await render();
    expect(container.textContent).not.toMatch(/Unreal|Other games/);
    const play = container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!;
    expect(play.querySelector("img")).not.toBeNull();
    expect(play.querySelector("[aria-hidden] .text-white")!.textContent).toBe("Play");
    play.focus();
    ipc.playState.mockResolvedValue({ starting: ["unreal/Thief"], failed: [] });
    await act(async () => play.click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", true, false, false);
    expect(tile("Thief").textContent).toContain("Starting");
    expect(tile("Thief").querySelector('[role="status"]')!.textContent).toBe("Starting Thief");
    expect(play.querySelector('[role="status"]')).toBeNull();
    // The same button stays, so the keyboard focus stays on the game.
    expect(document.activeElement).toBe(play);
    expect(play.getAttribute("aria-label")).toBe("Thief, starting");
    expect(play.getAttribute("aria-disabled")).toBe("true");
    await act(async () => play.click());
    expect(ipc.startGame).toHaveBeenCalledTimes(1);
  });

  it("plays a game from its name card when its art did not load", async () => {
    await render();
    await act(async () => tile("Thief").querySelector("img")!.dispatchEvent(new Event("error")));
    const play = container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!;
    expect(play.textContent).toContain("Thief");
    expect(play.querySelector(".selectable")).toBeNull();
    // With no caption under a name card, the hover sign carries the name.
    expect(play.querySelector("[aria-hidden] .text-white")!.textContent).toBe("Play Thief");
    await act(async () => play.click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", true, false, false);
  });

  it("gives a game no store has installed no way to play it", async () => {
    await render();
    expect(tile("ABZU").querySelector('[aria-label^="Play"]')).toBeNull();
  });

  it("opens a game's settings from its tile's button or a right-click, installed or not", async () => {
    ipc.catalogGameOptions.mockResolvedValue({
      path: "C:\\g\\Shipping-ThiefGame.ini",
      identity: null,
      notEdited: null,
      profile: "C:\\p\\Shipping-ThiefGame.toml",
      ads: false,
      firstPerson: false,
      frameRateUnlock: false,
      fxaa: false,
      mirrors: false,
      widescreen: false,
      gameFovOwnOnly: null,
      rows: [],
      keys: [],
    });
    await render();
    const button = tile("Thief").querySelector<HTMLButtonElement>('[aria-label="Settings for Thief"]')!;
    await act(async () => button.click());
    expect(ipc.catalogGameOptions).toHaveBeenLastCalledWith("unreal/Thief");
    const dialog = document.querySelector('[role="dialog"]')!;
    expect(dialog.textContent).toContain("Thief");
    expect(dialog.textContent).toContain("Settings for this game");
    expect(dialog.textContent).not.toContain("Show all settings");
    expect(ipc.startGame).not.toHaveBeenCalled();
    await act(async () => document.querySelector<HTMLButtonElement>('[aria-label="Close"]')!.click());
    expect(document.querySelector('[role="dialog"]')).toBeNull();

    const menu = new MouseEvent("contextmenu", { bubbles: true, cancelable: true });
    await act(async () => tile("ABZU").querySelector("figure")!.dispatchEvent(menu));
    expect(menu.defaultPrevented).toBe(true);
    expect(ipc.catalogGameOptions).toHaveBeenLastCalledWith("unreal/ABZU");
  });

  describe("a game that is not installed", () => {
    const steam = { store: "steam", label: "Steam", client: true, owned: false, install: "steam://install/384190", page: { kind: "url", target: "https://store.steampowered.com/app/384190/" } };
    const gog = { store: "gog", label: "GOG Galaxy", client: false, owned: true, install: null, page: { kind: "gog", target: 1 } };
    const microsoft = { store: "microsoft", label: "Microsoft Store", client: true, owned: false, install: null, page: { kind: "search", target: "ms-windows-store://search/?query=ABZU" } };
    const dialog = () => document.querySelector('[role="dialog"]');
    const inDialog = (text: string) => [...dialog()!.querySelectorAll("button")].filter((b) => b.textContent === text);
    const get = (name: string) => act(async () => tile(name).querySelector<HTMLButtonElement>(`[aria-label="Get ${name}"]`)!.click());

    it("opens the stores that sell it from its tile, owned first, and opens the one chosen", async () => {
      ipc.storeOffers.mockResolvedValue({ offers: [gog, steam, microsoft], problems: [] });
      ipc.openStoreOffer.mockResolvedValue(undefined);
      await render();
      expect(tile("Thief").querySelector('[aria-label="Get Thief"]')).toBeNull();
      await get("ABZU");
      expect(ipc.storeOffers).toHaveBeenLastCalledWith("unreal/ABZU");
      const rows = [...dialog()!.querySelectorAll("li")].map((li) => li.textContent);
      expect(rows[0]).toContain("GOG GalaxyYou own it here");
      expect(rows[0]).toContain("GOG Galaxy is not installed on this PC.");
      expect(rows[1]).not.toContain("You own it here");
      expect(rows[1]).not.toContain("not installed");
      await act(async () => inDialog("Install")[0].click());
      expect(ipc.openStoreOffer).toHaveBeenLastCalledWith("unreal/ABZU", "steam", "install");
      expect(inDialog("Install")).toHaveLength(1);
      await act(async () => inDialog("Store page")[0].click());
      expect(ipc.openStoreOffer).toHaveBeenLastCalledWith("unreal/ABZU", "gog", "page");
      await act(async () => inDialog("Search the store")[0].click());
      expect(ipc.openStoreOffer).toHaveBeenLastCalledWith("unreal/ABZU", "microsoft", "page");
      expect(ipc.startGame).not.toHaveBeenCalled();
    });

    it("offers no Get while the stores are read, and a right-click still opens the game's settings", async () => {
      ipc.installedGames.mockReturnValue(new Promise(() => undefined));
      ipc.catalogGameOptions.mockReturnValue(new Promise(() => undefined));
      await render();
      expect(tile("ABZU").querySelector('[aria-label="Get ABZU"]')).toBeNull();
      ipc.installedGames.mockResolvedValue({ games: {}, on_disk: [], problems: [] });
      await render();
      await act(async () => window.dispatchEvent(new Event("focus")));
      const menu = new MouseEvent("contextmenu", { bubbles: true, cancelable: true });
      await act(async () => tile("ABZU").querySelector('[aria-label="Get ABZU"]')!.dispatchEvent(menu));
      expect(menu.defaultPrevented).toBe(true);
      expect(ipc.catalogGameOptions).toHaveBeenLastCalledWith("unreal/ABZU");
      expect(ipc.storeOffers).not.toHaveBeenCalled();
    });

    it("holds the store buttons while a link is on its way", async () => {
      ipc.storeOffers.mockResolvedValue({ offers: [steam], problems: [] });
      let done: () => void = () => {};
      ipc.openStoreOffer.mockReturnValue(new Promise<void>((r) => (done = r)));
      await render();
      await get("ABZU");
      await act(async () => inDialog("Install")[0].click());
      expect(inDialog("Install")[0].disabled).toBe(true);
      expect(inDialog("Store page")[0].disabled).toBe(true);
      await act(async () => done());
      expect(inDialog("Install")[0].disabled).toBe(false);
    });

    it("says why a store could not be opened, and why ownership could not be read", async () => {
      ipc.storeOffers.mockResolvedValue({ offers: [steam], problems: ["GOG Galaxy's list of the games you own could not be read: locked"] });
      ipc.openStoreOffer.mockRejectedValue("Opening steam://install/384190: no handler");
      await render();
      await get("ABZU");
      expect(dialog()!.textContent).toContain("GOG Galaxy's list of the games you own could not be read: locked");
      await act(async () => inDialog("Install")[0].click());
      expect(dialog()!.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not open the store.Opening steam://install/384190: no handler");
    });

    it("says when the profile names no store, or the stores could not be looked up", async () => {
      ipc.storeOffers.mockResolvedValue({ offers: [], problems: [] });
      await render();
      await get("Mixtape");
      expect(dialog()!.textContent).toContain("HeadStart doesn't know a store that sells this game.");
      await act(async () => document.querySelector<HTMLButtonElement>('[aria-label="Close"]')!.click());
      ipc.storeOffers.mockRejectedValue("No profile is called unreal/Mixtape");
      await get("Mixtape");
      expect(dialog()!.textContent).toContain("No profile is called unreal/Mixtape");
    });
  });

  it("says why when a game's settings cannot be read", async () => {
    ipc.catalogGameOptions.mockRejectedValue("reading the profile: access is denied");
    await render();
    await act(async () => tile("Thief").querySelector<HTMLButtonElement>('[aria-label="Settings for Thief"]')!.click());
    expect(document.querySelector('[role="dialog"] [role="alert"]')!.textContent).toContain("reading the profile: access is denied");
  });

  it("offers no settings before it runs for a game whose profile names its executable by a pattern", async () => {
    const pattern: CatalogBackend = {
      name: "unity",
      label: "Unity backend",
      games: [{ name: "Patterned", exes: ["Patterned*.exe"], java_mains: [], stores: {} }],
      others: [],
    };
    await act(async () =>
      root.render(<Games catalog={[...catalog, pattern]} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive={true} onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />),
    );
    expect(tile("Patterned").querySelector('[aria-label^="Settings"]')).toBeNull();
  });

  it("downloads a package game's head tracking from Play alone, and shows the download", async () => {
    const zomboid: CatalogBackend = {
      name: "java",
      label: "Java backend",
      games: [{ name: "Project Zomboid", exes: ["ProjectZomboid64.exe"], java_mains: [], stores: { steam: 108600 }, package: "zomboid" }],
      others: [],
    };
    const pkg: PackageView = { id: "zomboid", name: "Zomboid Head Tracking", game: "Project Zomboid", latest: "0.7.0", dev: false, here: null, here_prerelease: false, prereleases: false, prerelease: null, downloading: null, error: null };
    const show = (p: PackageView, onPackageAsked = vi.fn()) =>
      act(async () =>
        root.render(
          <Games
            catalog={[...catalog, zomboid]}
            error={null}
            packages={{ packages: [p], catalog_error: null, store_error: null }}
            packagesError={null}
            onPackageAsked={onPackageAsked}
            games={[]}
            onSelect={vi.fn()}
            trackerLive
            onTracker={vi.fn()}
            oneList={false} newestFirst={false} favourites={[]}
            stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()}
          />,
        ),
      );
    ipc.installedGames.mockResolvedValue({ games: { "java/Project Zomboid": "Steam" }, on_disk: ["java/Project Zomboid"], problems: [] });
    ipc.downloadPackage.mockResolvedValue(undefined);
    let answer!: () => void;
    const started = new Promise<void>((r) => (answer = r));
    ipc.startGame.mockReturnValue(started);
    const asked = vi.fn();
    const lines = () => [...tile("Project Zomboid").querySelectorAll("p")].map((p) => p.textContent);
    const play = () => tile("Project Zomboid").querySelector<HTMLButtonElement>('[aria-label^="Play"]')!;
    await show(pkg, asked);
    // Not downloaded yet: nothing to press but Play, which says it downloads first.
    expect(lines()).toEqual([]);
    expect(play().title).toContain("HeadStart downloads Zomboid Head Tracking first when it is not on this PC or a newer version is out");
    await act(async () => play().click());
    expect(ipc.startGame).toHaveBeenCalledWith("java/Project Zomboid", true, false, false);
    expect(ipc.downloadPackage).not.toHaveBeenCalled();
    // The packages are read each second for as long as Play's start is unanswered.
    expect(asked).toHaveBeenCalledWith(started);

    await show({ ...pkg, downloading: [250, 1000] }, asked);
    expect(lines()).toEqual(["Downloading head tracking 25%"]);
    expect(tile("Project Zomboid").querySelector("button")!.textContent).toBe("Project ZomboidDownloading");
    await show({ ...pkg, here: "0.7.0" }, asked);
    expect(tile("Project Zomboid").querySelector("button")!.textContent).toBe("Project ZomboidStarting");
    await act(async () => answer());

    await show({ ...pkg, error: "the server said 404" }, asked);
    expect(lines()).toEqual(["Download failed. Try again"]);
    await act(async () => [...tile("Project Zomboid").querySelectorAll("button")].find((b) => b.textContent === "Try again")!.click());
    expect(ipc.downloadPackage).toHaveBeenCalledWith("zomboid", false);
    expect(asked).toHaveBeenCalledTimes(2);
    await show({ ...pkg, here: "0.7.0" });
    expect(tile("Project Zomboid").textContent).not.toContain("head tracking");
    await show({ ...pkg, here: "0.6.0" });
    expect(lines()).toEqual([]);
    await show({ ...pkg, here: "0.6.0", error: "the server said 404" });
    expect(tile("Project Zomboid").textContent).toContain("Download failed. Try again");
  });

  it("deletes a package game's download from its tile's dialog, and says why when HeadStart refuses", async () => {
    const zomboid: CatalogBackend = {
      name: "java",
      label: "Java backend",
      games: [{ name: "Project Zomboid", exes: ["ProjectZomboid64.exe"], java_mains: [], stores: { steam: 108600 }, package: "zomboid" }],
      others: [],
    };
    const pkg: PackageView = { id: "zomboid", name: "Zomboid Head Tracking", game: "Project Zomboid", latest: "0.7.0", dev: false, here: "0.7.0", here_prerelease: false, prereleases: false, prerelease: null, downloading: null, error: null };
    const asked = vi.fn();
    const show = (p: PackageView) =>
      act(async () =>
        root.render(
          <Games
            catalog={[...catalog, zomboid]}
            error={null}
            packages={{ packages: [p], catalog_error: null, store_error: null }}
            packagesError={null}
            onPackageAsked={asked}
            games={[]}
            onSelect={vi.fn()}
            trackerLive
            onTracker={vi.fn()}
            oneList={false} newestFirst={false} favourites={[]}
            stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()}
          />,
        ),
      );
    ipc.installedGames.mockResolvedValue({ games: { "java/Project Zomboid": "Steam" }, on_disk: ["java/Project Zomboid"], problems: [] });
    ipc.packageSettings.mockResolvedValue(null);
    await show(pkg);
    await act(async () => tile("Project Zomboid").querySelector<HTMLButtonElement>('[aria-label="Settings for Project Zomboid"]')!.click());
    expect(ipc.packageSettings).toHaveBeenCalledWith("zomboid", false);
    expect(container.querySelector('[role="dialog"]')!.textContent).toContain("This version of Zomboid Head Tracking lists no settings for HeadStart to show.");
    const dialog = () => container.querySelector('[role="dialog"]')!;
    const del = () => [...dialog().querySelectorAll("button")].find((b) => b.textContent === "Delete")!;
    expect(dialog().textContent).toContain("This game's head tracking is Zomboid Head Tracking 0.7.0, which HeadStart downloaded to this PC.");
    expect(ipc.catalogGameOptions).not.toHaveBeenCalled();

    ipc.deletePackage.mockRejectedValueOnce("Project Zomboid is running, and it may have Zomboid Head Tracking open. Close the game first");
    await act(async () => del().click());
    expect(dialog().querySelector('[role="alert"]')!.textContent).toContain("Close the game first");
    expect(del().disabled).toBe(false);

    const gone = Promise.resolve();
    ipc.deletePackage.mockReturnValueOnce(gone);
    await act(async () => del().click());
    expect(ipc.deletePackage).toHaveBeenLastCalledWith("zomboid", false);
    expect(asked).toHaveBeenLastCalledWith(gone);
    expect(dialog().querySelector('[role="alert"]')).toBeNull();
    await show({ ...pkg, here: null });
    expect(dialog().textContent).toContain("Deleted. Play downloads Zomboid Head Tracking again.");
    expect(del().disabled).toBe(true);
    await show({ ...pkg, here: null, downloading: [1, 4] });
    expect(dialog().textContent).toContain("HeadStart is downloading Zomboid Head Tracking.");
    expect(del().disabled).toBe(true);

    // A current version that cannot be read is what Delete puts right.
    ipc.deletePackage.mockResolvedValue(undefined);
    await show({ ...pkg, here: null, error: "zomboid 0.7.0 is current, and its manifest is gone" });
    expect(dialog().textContent).toContain("HeadStart could not download it or read what is here. If you delete what is here, Play downloads it again.zomboid 0.7.0 is current, and its manifest is gone");
    await act(async () => del().click());
    expect(ipc.deletePackage).toHaveBeenCalledTimes(3);
  });

  it("lists a package's dev build as a pre-release game of its own, with its own download and Play, beside the released game", async () => {
    const steam = { steam: 108600 };
    const zomboid: CatalogBackend = {
      name: "java",
      label: "Java backend",
      games: [
        { name: "Project Zomboid", exes: ["ProjectZomboid64.exe"], java_mains: [], stores: steam, package: "zomboid", dev_build: false },
        {
          name: "Project Zomboid (dev build)",
          exes: ["ProjectZomboid64.exe"],
          java_mains: [],
          stores: steam,
          package: "zomboid",
          dev_build: true,
          prerelease: "Dev build 0.7.1-nightly.5 of Zomboid Head Tracking",
        },
      ],
      others: [],
    };
    const DEV = "Project Zomboid (dev build)";
    const keys = ["java/Project Zomboid", `java/${DEV}`];
    ipc.installedGames.mockResolvedValue({ games: Object.fromEntries(keys.map((k) => [k, "Steam"])), on_disk: keys, problems: [] });
    ipc.boxArt.mockResolvedValue({ found: [], unavailable: [], problems: [] });
    const released: PackageView = { id: "zomboid", name: "Zomboid Head Tracking", game: "Project Zomboid", latest: "0.7.0", dev: false, here: "0.7.0", here_prerelease: false, prereleases: false, prerelease: null, downloading: null, error: null };
    const dev: PackageView = { ...released, latest: "0.7.1-nightly.5", dev: true, here: null };
    const show = (d: PackageView, games: GameRow[] = []) =>
      act(async () =>
        root.render(
          <Games
            catalog={[zomboid]}
            error={null}
            packages={{ packages: [released, d], catalog_error: null, store_error: null }}
            packagesError={null}
            onPackageAsked={vi.fn()}
            games={games}
            onSelect={vi.fn()}
            trackerLive
            onTracker={vi.fn()}
            oneList={false} newestFirst={false} favourites={[]}
            stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()}
          />,
        ),
      );
    const lines = (name: string) => [...tile(name).querySelectorAll("p")].map((p) => p.textContent);
    ipc.downloadPackage.mockResolvedValue(undefined);

    await show(dev);
    expect([...container.querySelectorAll("h2")].map((h) => h.textContent)).toEqual(["Pre-release", "Installed on this PC"]);
    expect([...container.querySelectorAll("ul[aria-label]")].map((ul) => [...ul.querySelectorAll("figcaption")].map((f) => f.textContent))).toEqual([[DEV], ["Project Zomboid"]]);
    expect(lines("Project Zomboid")).toEqual([]);
    expect(lines(DEV)).toEqual(["Pre-release", "Dev build 0.7.1-nightly.5"]);
    expect(tile(DEV).querySelector<HTMLButtonElement>('[aria-label^="Play"]')!.title).toContain("HeadStart downloads dev build 0.7.1-nightly.5 of Zomboid Head Tracking first");

    await act(async () => tile(DEV).querySelector<HTMLButtonElement>('[aria-label^="Play"]')!.click());
    expect(ipc.startGame).toHaveBeenCalledWith(`java/${DEV}`, true, false, false);

    await show({ ...dev, downloading: [250, 1000] });
    expect(lines(DEV)).toContain("Downloading dev build 0.7.1-nightly.5 25%");
    expect(lines("Project Zomboid")).toEqual([]);
    await show({ ...dev, here: "0.7.1-nightly.5" });
    expect(lines(DEV)).toEqual(["Pre-release", "Dev build 0.7.1-nightly.5"]);
    await show({ ...dev, here: "0.7.1-nightly.4" });
    expect(lines(DEV)).toContain("Using 0.7.1-nightly.4. Download dev build 0.7.1-nightly.5");
    await act(async () => [...tile(DEV).querySelectorAll("button")].find((b) => b.textContent === "Download dev build 0.7.1-nightly.5")!.click());
    expect(ipc.downloadPackage).toHaveBeenCalledWith("zomboid", true);
    await show({ ...dev, here: "0.7.1-nightly.4", error: "the server said 404" });
    expect(lines(DEV)).toContain("Download failed. Try again");

    released.here = "0.7.1-nightly.4";
    released.here_prerelease = true;
    await show(dev);
    expect(lines("Project Zomboid"), "a pre-release the player chose to get is named").toEqual(["Pre-release 0.7.1-nightly.4"]);

    // A running Project Zomboid is the released game's, however it was started.
    const running = { pid: 7, name: "ProjectZomboid64", java_main: null, info: { supported: true, profile: { state: "named", game: "Project Zomboid" } } } as unknown as GameRow;
    await show(dev, [running]);
    expect(tile("Project Zomboid").textContent).toContain("Running");
    expect(tile(DEV).textContent).not.toContain("Running");
    const unnamed = { pid: 7, name: "ProjectZomboid64", java_main: null, info: { supported: true } } as unknown as GameRow;
    await show(dev, [unnamed]);
    expect(tile("Project Zomboid").textContent).toContain("Running");
    expect(tile(DEV).textContent).not.toContain("Running");
  });

  it("offers no settings before it runs for a game told apart by something other than its executable", async () => {
    const java: CatalogBackend = {
      name: "java",
      label: "Java backend",
      games: [{ name: "Blockgame", exes: [], java_mains: ["net.example.Main"], stores: {} }],
      others: [],
    };
    await act(async () =>
      root.render(<Games catalog={[...catalog, java]} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive={true} onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />),
    );
    expect(tile("Blockgame").querySelector('[aria-label^="Settings"]')).toBeNull();
    const menu = new MouseEvent("contextmenu", { bubbles: true, cancelable: true });
    await act(async () => tile("Blockgame").querySelector("figure")!.dispatchEvent(menu));
    expect(menu.defaultPrevented).toBe(false);
    expect(ipc.catalogGameOptions).not.toHaveBeenCalled();
  });

  it("lists an app whose art could not be read, and shows its name", async () => {
    ipc.boxArt.mockResolvedValue({ found: [], unavailable: [], problems: ["Steam app 239160: reading C:\\x: denied"] });
    await render();
    expect(container.textContent).toContain("The box art for some games could not be read:");
    expect(container.textContent).toContain("Steam app 239160: reading C:\\x: denied");
    expect(tile("Thief").querySelector("img")).toBeNull();
  });

  it("opens a running game's page from its tile", async () => {
    const onSelect = vi.fn();
    const running = { pid: 4321, name: "Shipping-ThiefGame", info: { supported: true } } as unknown as import("@/lib/ipc").GameRow;
    await act(async () =>
      root.render(
        <Games
          catalog={catalog}
          error={null}
          packages={null}
          packagesError={null}
          onPackageAsked={vi.fn()}
          games={[running]}
          onSelect={onSelect}
          trackerLive={true}
          onTracker={vi.fn()}
          oneList={false} newestFirst={false} favourites={[]}
          stereo={stereoOff()}
          vr={vrOff()} everyGame={false} onEveryGame={vi.fn()}
        />,
      ),
    );
    expect(tile("Thief").querySelector('[aria-label^="Play"]')).toBeNull();
    const button = [...tile("Thief").querySelectorAll("button")].find((b) => b.textContent === "Running")!;
    await act(async () => button.click());
    expect(onSelect).toHaveBeenCalledWith(4321);
  });

  it("marks a game no store has installed", async () => {
    await render();
    expect(tile("ABZU").textContent).toContain("Not installed");
    expect(tile("ABZU").querySelector("figure > button > span")!.className).toContain("grayscale");
    expect(tile("Thief").querySelector(".grayscale")).toBeNull();
    expect(tile("Thief").textContent).not.toContain("Not installed");
  });

  it("marks a game Steam installed as its Linux build, which HeadStart cannot load into", async () => {
    ipc.installedGames.mockResolvedValue({ games: { "unreal/Thief": "Steam" }, on_disk: ["unreal/Thief"], linux_builds: ["unreal/Thief"], problems: [] });
    await render();
    const note = [...tile("Thief").querySelectorAll("p")].find((p) => p.textContent?.startsWith("Linux version, no head tracking"))!;
    expect(note.title).toContain("Steam installed the Linux version of Thief");
    expect(note.querySelector(".sr-only")!.textContent).toContain("Force the use of a specific Steam Play compatibility tool");
    expect(tile("ABZU").textContent).not.toContain("Linux version");
  });

  it("lists every game, ungrouped, while the stores are read, then all under Not installed when none is", async () => {
    let answer: (v: unknown) => void = () => {};
    ipc.installedGames.mockReturnValue(new Promise((r) => (answer = r)));
    await render();
    expect(container.querySelectorAll("figcaption")).toHaveLength(3);
    expect(container.textContent).not.toContain("Not installed");
    await act(async () => answer({ games: {}, on_disk: [], problems: [] }));
    expect(container.querySelectorAll("ul[aria-label]")).toHaveLength(1);
    expect(container.querySelector("ul[aria-label]")!.getAttribute("aria-label")).toBe("Not installed: games with a profile");
  });

  it("counts a game a store lists as installed even when Play cannot start it", async () => {
    ipc.installedGames.mockResolvedValue({
      games: {},
      on_disk: ["unreal/Thief"],
      problems: ["Thief: HeadStart will not start it without EasyAntiCheat: no exe"],
    });
    await render();
    const first = container.querySelector('ul[aria-label="Installed on this PC: games with a profile"]')!;
    expect([...first.querySelectorAll("figcaption")].map((c) => c.textContent)).toEqual(["Thief"]);
    expect(tile("Thief").querySelector('[aria-label^="Play"]')).toBeNull();
  });

  it("claims nothing about installs when the stores could not be read", async () => {
    ipc.installedGames.mockRejectedValue("registry denied");
    await render();
    expect(container.textContent).toContain("HeadStart could not read which games are installed.registry denied");
    expect(container.querySelectorAll("figcaption")).toHaveLength(3);
    expect(container.textContent).not.toContain("Not installed");
    expect(tile("ABZU").querySelector(".grayscale")).toBeNull();
  });

  const ctrlF = () =>
    act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "f", code: "KeyF", ctrlKey: true, cancelable: true })));
  const type = (input: HTMLInputElement, text: string) =>
    act(async () => {
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(input, text);
      input.dispatchEvent(new Event("input", { bubbles: true }));
    });
  const finder = () => container.querySelector<HTMLInputElement>('input[type="search"]');

  it("finds games only once Ctrl+F opens the finder, and says when none matches", async () => {
    await render();
    expect(finder()).toBeNull();
    const press = new KeyboardEvent("keydown", { key: "f", code: "KeyF", ctrlKey: true, cancelable: true });
    await act(async () => void window.dispatchEvent(press));
    expect(press.defaultPrevented).toBe(true);
    expect(document.activeElement).toBe(finder());
    await type(finder()!, "thi");
    expect([...container.querySelectorAll("figcaption")].map((c) => c.textContent)).toEqual(["Thief"]);
    await type(finder()!, "zzz");
    expect(container.textContent).toContain('No supported game matches "zzz".');
    expect(container.querySelectorAll("figcaption")).toHaveLength(0);
  });

  it("clears the find and closes the finder on Escape", async () => {
    await render();
    await ctrlF();
    await type(finder()!, "thi");
    await act(async () => void finder()!.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true })));
    expect(finder()).toBeNull();
    expect(container.querySelectorAll("figcaption")).toHaveLength(3);
  });

  it("takes the focus out of the finder before Escape removes it, so the page hears that typing stopped", async () => {
    await render();
    await ctrlF();
    expect(document.activeElement).toBe(finder());
    const focusout = vi.fn();
    document.addEventListener("focusout", focusout);
    try {
      await act(async () => void finder()!.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true })));
      expect(finder()).toBeNull();
      expect(focusout).toHaveBeenCalledTimes(1);
    } finally {
      document.removeEventListener("focusout", focusout);
    }
  });

  it("leaves Ctrl+F alone while a dialog is up", async () => {
    await render();
    const dialog = document.createElement("div");
    dialog.setAttribute("aria-modal", "true");
    document.body.appendChild(dialog);
    try {
      await ctrlF();
      expect(finder()).toBeNull();
    } finally {
      dialog.remove();
    }
  });

  it("says when the box art could not be looked for", async () => {
    ipc.boxArt.mockRejectedValue("listing C:\\Steam\\appcache\\librarycache\\239160: denied");
    await render();
    expect(container.querySelector('[role="alert"]')!.textContent).toBe(
      "HeadStart could not look for box art.listing C:\\Steam\\appcache\\librarycache\\239160: denied",
    );
  });

  describe("box art", () => {
    const dialog = () => document.body.querySelector('[role="dialog"]');
    const button = (text: string) => [...document.body.querySelectorAll("button")].find((b) => b.textContent === text)!;

    it("does not offer while a download from Settings runs", async () => {
      boxArt(true, []);
      let finish: (r: { got: number[]; failed: string[] }) => void = () => {};
      ipc.downloadBoxArt.mockReturnValue(new Promise((r) => (finish = r)));
      const running = downloadArt([384190]);
      await render();
      expect(dialog()).toBeNull();
      await act(async () => {
        finish({ got: [384190], failed: [] });
        await running;
      });
    });

    it("offers to download what is missing, downloads it on yes and shows it", async () => {
      boxArt(true, []);
      ipc.downloadBoxArt.mockResolvedValue({ got: [384190], failed: [] });
      await render();
      expect(dialog()!.textContent).toContain("1 game is missing proper box art.");
      ipc.boxArt.mockResolvedValue({ found: [239160, 384190], unavailable: [], problems: [] });
      await act(async () => button("Download box art").click());
      expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "box_art_offered", value: [384190] } });
      expect(settings.changeSetting).toHaveBeenCalledTimes(1);
      expect(ipc.downloadBoxArt).toHaveBeenCalledWith([384190], expect.any(Function));
      expect(dialog()!.textContent).toContain("HeadStart downloaded box art for 1 game.");
      // A new address, so art a download replaced loads again.
      expect(tile("ABZU").querySelector("img")!.getAttribute("src")).toBe("http://boxart.localhost/384190?v=1");
      await act(async () => button("Done").click());
      expect(dialog()).toBeNull();
    });

    it("offers only what is missing when the game profiles are read after the page opens", async () => {
      boxArt(true, []);
      const page = (read: CatalogBackend[] | null) =>
        act(async () =>
          root.render(<Games catalog={read} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />),
        );
      ipc.downloadBoxArt.mockResolvedValue({ got: [384190], failed: [] });
      await page(null);
      expect(dialog()).toBeNull();
      await page(catalog);
      expect(ipc.boxArt).toHaveBeenCalledWith([239160, 384190]);
      expect(dialog()!.textContent).toContain("1 game is missing proper box art.");
      await act(async () => button("Download box art").click());
      expect(ipc.downloadBoxArt).toHaveBeenCalledWith([384190], expect.any(Function));
    });

    it("names Steam's stand-in portraits in that offer too", async () => {
      boxArt(true, []);
      loadGenerated.mockImplementation((url: string) => Promise.resolve(url.includes("/239160?")));
      const page = (read: CatalogBackend[] | null) =>
        act(async () =>
          root.render(<Games catalog={read} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />),
        );
      await page(null);
      await page(catalog);
      expect(dialog()!.textContent).toContain("2 games are missing proper box art.");
    });

    it("offers to replace every portrait Steam generated in the same offer as the missing art", async () => {
      boxArt(true, []);
      ipc.boxArt.mockResolvedValue({ found: [239160], unavailable: [], problems: [] });
      loadGenerated.mockImplementation((url: string) => Promise.resolve(url.includes("/239160?")));
      ipc.downloadBoxArt.mockResolvedValue({ got: [239160, 384190], failed: [] });
      await render();
      expect(dialog()!.textContent).toContain("2 games are missing proper box art.");
      await act(async () => button("Download box art").click());
      expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "box_art_offered", value: [239160, 384190] } });
      expect(ipc.downloadBoxArt).toHaveBeenCalledWith([239160, 384190], expect.any(Function));
    });

    it("offers a portrait Steam generated when the missing art was asked about before", async () => {
      boxArt(true, [384190]);
      loadGenerated.mockResolvedValue(true);
      ipc.downloadBoxArt.mockResolvedValue({ got: [239160], failed: [] });
      await render();
      await act(async () => button("Download box art").click());
      // A yes downloads every game with none, the one asked about before as well.
      expect(ipc.downloadBoxArt).toHaveBeenCalledWith([239160, 384190], expect.any(Function));
    });

    it("records Not now and Don't ask again without downloading", async () => {
      boxArt(true, []);
      await render();
      await act(async () => dialog()!.querySelector<HTMLInputElement>('input[type="checkbox"]')!.click());
      await act(async () => button("Not now").click());
      expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "box_art_offered", value: [384190] } });
      expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "box_art_ask", value: false } });
      expect(ipc.downloadBoxArt).not.toHaveBeenCalled();
      expect(dialog()).toBeNull();
    });

    it("lists each picture that did not download, on the page after the dialog closes", async () => {
      boxArt(true, []);
      const why = "Steam app 384190: Steam has no 600 x 900 box art for this game, and GOG's games database has no entry for it (https://x answered 404)";
      ipc.downloadBoxArt.mockResolvedValue({ got: [], failed: [why] });
      await render();
      await act(async () => button("Download box art").click());
      expect(dialog()!.querySelector("h2")!.textContent).toBe("No box art downloaded");
      expect(dialog()!.textContent).toContain("HeadStart downloaded no box art. 1 game keeps its name card:");
      await act(async () => button("Done").click());
      expect(container.textContent).toContain("Box art for some games did not download, so they show their name:");
      expect(container.textContent).toContain(why);
      expect(tile("ABZU").querySelector("img")).toBeNull();
    });

    it("keeps the dialog open with the reason when the answer cannot be saved", async () => {
      boxArt(true, []);
      settings.changeSetting.mockRejectedValueOnce("settings.toml is read-only");
      await render();
      await act(async () => button("Download box art").click());
      expect(dialog()!.textContent).toContain("HeadStart could not save your answer. Not now closes this, and the page asks again next time.settings.toml is read-only");
      expect(ipc.downloadBoxArt).not.toHaveBeenCalled();
      settings.changeSetting.mockRejectedValue("settings.toml is read-only");
      await act(async () => button("Not now").click());
      expect(dialog()).toBeNull();
    });

    it("keeps Escape from closing it while the download runs, and puts focus back after", async () => {
      boxArt(true, []);
      let finish: (v: unknown) => void = () => {};
      let told: (p: { done: number; total: number; failed: number }) => void = () => {};
      ipc.downloadBoxArt.mockImplementation((_ids: unknown, onProgress: typeof told) => {
        told = onProgress;
        return new Promise((r) => (finish = r));
      });
      const before = document.createElement("button");
      document.body.appendChild(before);
      before.focus();
      await render();
      expect(document.activeElement!.textContent).toBe("Download box art");
      await act(async () => button("Download box art").click());
      await act(async () => window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
      expect(dialog()!.textContent).toContain("Downloading box art: 0 of 1 game done.");
      act(() => told({ done: 1, total: 1, failed: 0 }));
      expect(dialog()!.textContent).toContain("Downloading box art: 1 of 1 game done.");
      await act(async () => finish({ got: [384190], failed: [] }));
      await act(async () => window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
      expect(dialog()).toBeNull();
      expect(document.activeElement).toBe(before);
      before.remove();
    });

    it("does not ask about games already offered, or once told not to ask", async () => {
      boxArt(true, [384190]);
      await render();
      expect(dialog()).toBeNull();
      boxArt(false, []);
      await render();
      expect(dialog()).toBeNull();
    });
  });

  describe("the first screen", () => {
    const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text);

    it("asks nothing about Auto head tracking, which the sidebar switch turns on", async () => {
      await render();
      expect(container.textContent).not.toContain("Auto head tracking");
      expect(container.textContent).not.toContain("by itself");
      expect([...container.querySelectorAll('[role="switch"]')].map((s) => s.getAttribute("aria-labelledby"))).toEqual(["one-list-label", "newest-first-label"]);
    });

    it("lists the installed games first, then the rest, each in the catalog's order", async () => {
      await render();
      const headings = [...container.querySelectorAll("h2")].map((h) => h.textContent);
      expect(headings).toEqual(["Installed on this PC", "Not installed"]);
      expect([...container.querySelectorAll('[data-testid="section-count"] .sr-only')].map((c) => c.textContent)).toEqual(["1 game", "2 games"]);
      const lists = [...container.querySelectorAll("ul[aria-label]")].map((ul) => [...ul.querySelectorAll("figcaption")].map((f) => f.textContent));
      expect(lists).toEqual([["Thief"], ["ABZU", "Mixtape"]]);
      expect(container.textContent).not.toContain("Installed only");
    });

    describe("with pre-release games", () => {
      const withPre: CatalogBackend[] = [
        {
          ...catalog[0],
          games: [
            ...catalog[0].games,
            { name: "Pinball Game", exes: ["PinballGame.exe"], java_mains: [], stores: {}, prerelease: "the ball flies off" },
            { name: "Wild Frontier", exes: ["WildFrontier.exe"], java_mains: [], stores: {}, prerelease: "the aim cross is ahead" },
          ],
        },
      ];
      const renderWithPre = () =>
        act(async () => root.render(<Games catalog={withPre} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />));
      const headings = () => [...container.querySelectorAll("h2")].map((h) => h.textContent);
      const lists = () => [...container.querySelectorAll("ul[aria-label]")].map((ul) => [...ul.querySelectorAll("figcaption")].map((f) => f.textContent));
      const PARKED = "Profiles parked until they are fixed, and dev builds of packages.";
      const sectionWith = (text: string) => [...container.querySelectorAll("h2")].filter((h) => h.parentElement!.parentElement!.textContent!.includes(text)).map((h) => h.textContent);

      it("lists the installed ones above the installed games and the others last, each marked pre-release without the reason", async () => {
        ipc.installedGames.mockResolvedValue({
          games: { "unreal/Thief": "Steam", "unreal/Wild Frontier": "Steam" },
          on_disk: ["unreal/Thief", "unreal/Wild Frontier"],
          problems: [],
        });
        await renderWithPre();
        expect(headings()).toEqual(["Pre-release", "Installed on this PC", "Not installed", "Pre-release, not installed"]);
        expect([...container.querySelectorAll('[data-testid="section-count"] .sr-only')].map((c) => c.textContent)).toEqual(["1 game", "1 game", "2 games", "1 game"]);
        expect(lists()).toEqual([["Wild Frontier"], ["Thief"], ["ABZU", "Mixtape"], ["Pinball Game"]]);
        expect([...tile("Pinball Game").querySelectorAll("p")].map((p) => p.textContent)).toEqual(["Not installed", "Pre-release"]);
        expect(container.innerHTML).not.toContain("the ball flies off");
        expect(sectionWith(PARKED)).toEqual(["Pre-release"]);
        expect(sectionWith("HeadStart looks for games in Steam")).toEqual(["Not installed"]);
      });

      it("has no section above the installed games when no pre-release game is installed, and says what pre-release means at the bottom", async () => {
        await renderWithPre();
        expect(headings()).toEqual(["Installed on this PC", "Not installed", "Pre-release, not installed"]);
        expect(lists()).toEqual([["Thief"], ["ABZU", "Mixtape"], ["Pinball Game", "Wild Frontier"]]);
        expect(sectionWith(PARKED)).toEqual(["Pre-release, not installed"]);
      });

      it("says where HeadStart looks for installs under the bottom section when the finder leaves no other game that is not installed", async () => {
        await renderWithPre();
        await ctrlF();
        await type(finder()!, "pinball");
        expect(headings()).toEqual(["Pre-release, not installed"]);
        expect(sectionWith("HeadStart looks for games in Steam")).toEqual(["Pre-release, not installed"]);
      });

      it("counts a running pre-release game that no store lists as installed", async () => {
        const running = { pid: 7, name: "PinballGame", java_main: null, info: { supported: true } } as unknown as GameRow;
        await act(async () => root.render(<Games catalog={withPre} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[running]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />));
        expect(headings()).toEqual(["Pre-release", "Installed on this PC", "Not installed", "Pre-release, not installed"]);
        expect(lists()).toEqual([["Pinball Game"], ["Thief"], ["ABZU", "Mixtape"], ["Wild Frontier"]]);
      });
    });

    describe("the one list switch", () => {
      const toggle = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="one-list-label"]')!;
      const headings = () => [...container.querySelectorAll("h2")].map((h) => h.textContent);
      const lists = () => [...container.querySelectorAll("ul[aria-label]")].map((ul) => [...ul.querySelectorAll("figcaption")].map((f) => f.textContent));
      const withPre: CatalogBackend[] = [
        { ...catalog[0], games: [...catalog[0].games, { name: "Pinball Game", exes: ["PinballGame.exe"], java_mains: [], stores: {}, prerelease: "the ball flies off" }] },
      ];
      const renderWithPre = (oneList: boolean) =>
        act(async () => root.render(<Games catalog={withPre} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={oneList} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />));

      it("is off while the games are grouped, and turning it on sets one_game_list", async () => {
        await render();
        expect(toggle().getAttribute("aria-checked")).toBe("false");
        expect(container.querySelector("#one-list-label")!.textContent).toBe("All games in one list");
        expect(headings()).toEqual(["Installed on this PC", "Not installed"]);
        await act(async () => toggle().click());
        expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "one_game_list", value: true } });
      });

      it("when on, lists every game, pre-release and not installed too, under one heading by name", async () => {
        await renderWithPre(true);
        expect(headings()).toEqual(["All games"]);
        expect([...container.querySelectorAll('[data-testid="section-count"] .sr-only')].map((c) => c.textContent)).toEqual(["4 games"]);
        expect(lists()).toEqual([["ABZU", "Mixtape", "Pinball Game", "Thief"]]);
        expect(tile("ABZU").textContent).toContain("Not installed");
        expect(tile("Pinball Game").textContent).toContain("Pre-release");
        expect(tile("Thief").textContent).not.toContain("Not installed");
      });

      it("when on, keeps the notes on where HeadStart looks for installs and what pre-release means", async () => {
        await renderWithPre(true);
        expect(container.textContent).toContain("HeadStart looks for games in Steam, Epic, GOG");
        expect(container.textContent).toContain("Pre-release games are profiles parked until they are fixed, and dev builds of packages.");
        await render({ oneList: true });
        expect(container.textContent).toContain("HeadStart looks for games in Steam, Epic, GOG");
        expect(container.textContent).not.toContain("parked");
      });

      it("when on, still narrows to what the finder matches", async () => {
        await render({ oneList: true });
        await ctrlF();
        await type(finder()!, "mix");
        expect(lists()).toEqual([["Mixtape"]]);
      });

      it("turning it off resets one_game_list, so the file goes back to its default", async () => {
        await render({ oneList: true });
        expect(toggle().getAttribute("aria-checked")).toBe("true");
        await act(async () => toggle().click());
        expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "reset", key: { key: "one_game_list" } });
      });

      it("says so when the change could not be made", async () => {
        settings.changeSetting.mockRejectedValue("settings.toml is read only");
        await render();
        await act(async () => toggle().click());
        const alerts = [...container.querySelectorAll('[role="alert"]')].map((a) => a.textContent);
        expect(alerts).toContain("HeadStart could not change how the games are listed.settings.toml is read only");
      });
    });

    it("heads the released games apart from the pre-release ones while the stores are not read", async () => {
      ipc.installedGames.mockReturnValue(new Promise(() => undefined));
      const withPre: CatalogBackend[] = [
        { ...catalog[0], games: [...catalog[0].games, { name: "Pinball Game", exes: ["PinballGame.exe"], java_mains: [], stores: {}, prerelease: "the ball flies off" }] },
      ];
      await act(async () =>
        root.render(<Games catalog={withPre} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />),
      );
      expect([...container.querySelectorAll("h2")].map((h) => h.textContent)).toEqual(["Pre-release", "Released"]);
    });

    it("shows the setup card until the tracker is live or a game is on", async () => {
      const onTracker = vi.fn();
      await render({ trackerLive: false, onTracker });
      expect(container.textContent).toContain("Set up your tracker");
      await act(async () => button("Open the Tracker page")!.click());
      expect(onTracker).toHaveBeenCalled();
      await render({ trackerLive: true });
      expect(container.textContent).not.toContain("Set up your tracker");
      const off = { pid: 8, backend_loaded: false } as GameRow;
      await render({ trackerLive: false, games: [off] });
      expect(container.textContent).toContain("Set up your tracker");
      const on = { pid: 9, backend_loaded: true } as GameRow;
      await render({ trackerLive: false, games: [off, on] });
      expect(container.textContent).not.toContain("Set up your tracker");
    });

    it("puts the setup card over the new games, and keeps it away once dismissed", async () => {
      ipc.newGames.mockResolvedValue({ unshown: ["Thief"], first_listed: { Thief: "2026-11-25" } });
      const cards = () => [...container.querySelectorAll("section[aria-labelledby$='-title'] section")].map((s) => s.getAttribute("aria-labelledby"));
      await render({ trackerLive: false });
      expect(cards()).toEqual(["setup-title", "new-games-title"]);
      const dismiss = [...container.querySelectorAll<HTMLButtonElement>('[aria-labelledby="setup-title"] button')].find((b) => b.textContent === "Dismiss")!;
      await act(async () => dismiss.click());
      expect(cards()).toEqual(["new-games-title"]);
      expect(ipc.dismissNewGames).not.toHaveBeenCalled();
      act(() => root.unmount());
      root = createRoot(container);
      await render({ trackerLive: false });
      expect(cards()).toEqual(["new-games-title"]);
    });
  });
});

describe("a Microsoft Store game on the Games page", () => {
  const minecraft: CatalogBackend[] = [
    ...catalog,
    {
      name: "bedrock",
      label: "Bedrock backend",
      games: [{ name: "Minecraft: Bedrock Edition", exes: ["Minecraft.Windows.exe"], java_mains: [], stores: { microsoft: "Microsoft.MinecraftUWP" } }],
      others: [],
    },
    {
      name: "java",
      label: "Java backend",
      games: [{ name: "Minecraft: Java Edition", exes: [], java_mains: ["net.minecraft.client.main.Main"], stores: { microsoft: "Microsoft.4297127D64EC6!Minecraft" } }],
      others: [],
    },
  ];
  const show = () =>
    act(async () =>
      root.render(
        <Games catalog={minecraft} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />,
      ),
    );

  it("asks for its art by package name and shows it without looking for a Steam generated portrait", async () => {
    ipc.boxArt.mockResolvedValue({ found: [239160, "Microsoft.MinecraftUWP"], unavailable: [], problems: [] });
    await show();
    expect(ipc.boxArt).toHaveBeenCalledWith([239160, 384190, "Microsoft.4297127D64EC6", "Microsoft.MinecraftUWP"]);
    const img = tile("Minecraft: Bedrock Edition").querySelector("img")!;
    expect(img.getAttribute("src")).toBe("http://boxart.localhost/microsoft-Microsoft.MinecraftUWP?v=0");
    expect(loadGenerated).toHaveBeenCalledTimes(1);
    expect(loadGenerated).toHaveBeenCalledWith("http://boxart.localhost/239160?v=0");
    expect(tile("Minecraft: Java Edition").querySelector("img")).toBeNull();
  });

  it("offers to download its art only when it is installed", async () => {
    boxArt(true, [384190]);
    ipc.boxArt.mockResolvedValue({ found: [239160], unavailable: ["Microsoft.4297127D64EC6"], problems: [] });
    await show();
    const dialog = document.body.querySelector('[role="dialog"]')!;
    expect(dialog.textContent).toContain("from Steam, the Microsoft Store or GOG.");
    await act(async () => [...dialog.querySelectorAll("button")].find((b) => b.textContent === "Not now")!.click());
    expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "box_art_offered", value: [384190, "Microsoft.MinecraftUWP"] } });
  });

  it("makes no offer when the only game missing art is one HeadStart cannot download", async () => {
    boxArt(true, [384190]);
    ipc.boxArt.mockResolvedValue({ found: [239160, "Microsoft.MinecraftUWP"], unavailable: ["Microsoft.4297127D64EC6"], problems: [] });
    await show();
    expect(document.body.querySelector('[role="dialog"]')).toBeNull();
  });
});

describe("a game with PunkBuster on the Games page", () => {
  const withFear: CatalogBackend[] = [
    { ...catalog[0], games: [...catalog[0].games, { name: "F.E.A.R.", exes: ["FEAR.exe"], java_mains: [], stores: { steam: 21090 }, manual_anticheat: "PunkBuster" }] },
  ];
  const showFear = async () => {
    ipc.installedGames.mockResolvedValue({ games: { "unreal/F.E.A.R.": "Steam" }, on_disk: ["unreal/F.E.A.R."], problems: [] });
    ipc.boxArt.mockResolvedValue({ found: [21090], unavailable: [], problems: [] });
    await act(async () =>
      root.render(
        <Games catalog={withFear} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />,
      ),
    );
  };
  const dialog = () => document.body.querySelector('[role="alertdialog"]');
  const dialogButton = (text: string) => [...dialog()!.querySelectorAll("button")].find((b) => b.textContent === text)!;

  it("says on its tile that it is turned on by hand, and Play asks with the warning before it starts", async () => {
    await showFear();
    const fear = tile("F.E.A.R.");
    expect(fear.textContent).toContain("PunkBuster: turn on by hand");
    expect(tile("Thief").textContent).not.toContain("turn on by hand");
    const play = fear.querySelector("button")!;
    expect(play.title).toBe("Start F.E.A.R. through Steam. HeadStart asks about PunkBuster before it turns head tracking on");
    await act(async () => play.click());
    expect(ipc.startGame).not.toHaveBeenCalled();
    expect(dialog()!.textContent).toContain("F.E.A.R. runs PunkBuster");
    expect(dialog()!.textContent).toContain("PunkBuster may detect HeadStart.");
    expect(document.activeElement).toBe(dialogButton("Start without head tracking"));
  });

  it("starts it and turns head tracking on with the warning accepted when the player accepts", async () => {
    await showFear();
    await act(async () => tile("F.E.A.R.").querySelector("button")!.click());
    ipc.playState.mockResolvedValue({ starting: ["unreal/F.E.A.R."], failed: [] });
    await act(async () => dialogButton("Start with head tracking").click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/F.E.A.R.", true, true, false);
    expect(dialog()).toBeNull();
    expect(tile("F.E.A.R.").textContent).toContain("Starting");
  });

  it("starts it without head tracking on the other answer, and starts nothing on Escape", async () => {
    await showFear();
    await act(async () => tile("F.E.A.R.").querySelector("button")!.click());
    await act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(dialog()).toBeNull();
    expect(ipc.startGame).not.toHaveBeenCalled();
    await act(async () => tile("F.E.A.R.").querySelector("button")!.click());
    await act(async () => dialogButton("Start without head tracking").click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/F.E.A.R.", false, false, false);
    expect(dialog()).toBeNull();
  });

  it("asks about online play next where the game has that warning too", async () => {
    ipc.playOnlineWarning.mockResolvedValue([{ key: "online.risk", args: { game: "F.E.A.R." } }]);
    await showFear();
    await act(async () => tile("F.E.A.R.").querySelector("button")!.click());
    await act(async () => dialogButton("Start with head tracking").click());
    expect(ipc.startGame).not.toHaveBeenCalled();
    expect(dialog()!.textContent).toContain("Before you play F.E.A.R. online");
    await act(async () => dialogButton("Start with head tracking").click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/F.E.A.R.", true, true, true);
  });

  it("asks again on every Play, remembering no answer", async () => {
    await showFear();
    for (let i = 0; i < 2; i++) {
      await act(async () => tile("F.E.A.R.").querySelector("button")!.click());
      expect(dialog()).not.toBeNull();
      await act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    }
    expect(ipc.startGame).not.toHaveBeenCalled();
  });
});

describe("Play turns head tracking on", () => {
  it("asks for head tracking whether Auto head tracking is on or off", async () => {
    await render();
    const play = container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!;
    expect(play.title).toBe("Start Thief through Steam. HeadStart turns head tracking on once it runs");
    await act(async () => play.click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", true, false, false);
    expect(document.body.querySelector('[role="alertdialog"]')).toBeNull();
  });

  it("only starts a game whose profile names Easy Anti-Cheat with no start without it, and says why", async () => {
    const withEac: CatalogBackend[] = [
      { ...catalog[0], games: catalog[0].games.map((g) => (g.name === "Thief" ? { ...g, refused_anticheat: "Easy Anti-Cheat", no_anticheat: null } : g)) },
    ];
    await act(async () =>
      root.render(
        <Games catalog={withEac} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />,
      ),
    );
    const play = container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!;
    expect(play.title).toBe("Start Thief through Steam. HeadStart never loads into a game with Easy Anti-Cheat");
    await act(async () => play.click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", false, false, false);
  });

  it("asks for head tracking in a game whose profile names a start without its anti-cheat", async () => {
    const withStart: CatalogBackend[] = [
      { ...catalog[0], games: catalog[0].games.map((g) => (g.name === "Thief" ? { ...g, refused_anticheat: "Easy Anti-Cheat", no_anticheat: { exe: "x.exe" } } : g)) },
    ];
    await act(async () =>
      root.render(
        <Games catalog={withStart} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={false} newestFirst={false} favourites={[]} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />,
      ),
    );
    await act(async () => container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!.click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", true, false, false);
  });

  it("says when the game never came up or could not be turned on, until dismissed", async () => {
    const message = "HeadStart did not find Thief running within 10 minutes of Play, so it did not turn head tracking on in it. Once it runs, turn it on from its page under Running games";
    ipc.playState.mockResolvedValue({ starting: [], failed: [{ key: "unreal/Thief", name: "Thief", message }] });
    await render();
    const line = [...container.querySelectorAll('[role="alert"]')].find((a) => a.textContent?.includes(message))!;
    expect(line).toBeDefined();
    ipc.playState.mockResolvedValue({ starting: [], failed: [] });
    await act(async () => [...line.querySelectorAll("button")].find((b) => b.textContent === "Dismiss")!.click());
    expect(ipc.playDismiss).toHaveBeenCalledWith("unreal/Thief");
    expect(container.textContent).not.toContain(message);
  });

  it("says Starting while HeadStart says the game is on its way, and offers Play again with its line once HeadStart says it did not start", async () => {
    vi.useFakeTimers();
    try {
      await render();
      let answer!: () => void;
      ipc.startGame.mockReturnValue(new Promise<void>((r) => (answer = r)));
      // Play is pressed but Headstart has not answered, and the reads still say nothing is on its way.
      await act(async () => container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!.click());
      await act(async () => vi.advanceTimersByTimeAsync(2000));
      expect(tile("Thief").textContent).toContain("Starting");
      ipc.playState.mockResolvedValue({ starting: ["unreal/Thief"], failed: [] });
      await act(async () => answer());
      expect(tile("Thief").textContent).toContain("Starting");
      await act(async () => vi.advanceTimersByTimeAsync(10_000));
      expect(tile("Thief").textContent).toContain("Starting");
      const message = "Thief did not start within 60 seconds of Play. If its start was cancelled, press Play to try again";
      ipc.playState.mockResolvedValue({ starting: [], failed: [{ key: "unreal/Thief", name: "Thief", message }] });
      await act(async () => vi.advanceTimersByTimeAsync(2000));
      expect(tile("Thief").textContent).not.toContain("Starting");
      expect(container.querySelector('[aria-label="Play Thief through Steam"]')).not.toBeNull();
      expect([...container.querySelectorAll('[role="alert"]')].some((a) => a.textContent?.includes(message))).toBe(true);
    } finally {
      vi.useRealTimers();
    }
  });

  it("does not let a read that answers late take back a start a later read saw", async () => {
    vi.useFakeTimers();
    try {
      await render();
      let stale!: (v: unknown) => void;
      ipc.playState.mockReturnValueOnce(new Promise((r) => (stale = r)));
      // The read every 2 s asks before Play is pressed and answers after the read Play makes.
      await act(async () => vi.advanceTimersByTimeAsync(2000));
      ipc.playState.mockResolvedValue({ starting: ["unreal/Thief"], failed: [] });
      await act(async () => container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!.click());
      expect(tile("Thief").textContent).toContain("Starting");
      await act(async () => stale({ starting: [], failed: [] }));
      expect(tile("Thief").textContent).toContain("Starting");
    } finally {
      vi.useRealTimers();
    }
  });

  it("says when what came of Play cannot be read", async () => {
    ipc.playState.mockRejectedValue("the app is gone");
    await render();
    expect(container.textContent).toContain("HeadStart could not check what happened after Play.the app is gone");
  });
});

describe("games new since the player last looked", () => {
  const section = () => container.querySelector<HTMLElement>('section[aria-labelledby="new-games-title"]');
  const lists = () =>
    [...section()!.querySelectorAll("ul[aria-label]")].map((ul) => [ul.getAttribute("aria-label"), [...ul.querySelectorAll("figcaption")].map((f) => f.textContent)]);

  it("shows them over the page, the installed ones first, with both counts", async () => {
    ipc.newGames.mockResolvedValue({ unshown: ["ABZU", "Thief"], first_listed: { ABZU: "2026-11-25", Thief: "2026-11-25", Mixtape: "2026-11-01" } });
    await render();
    expect(section()!.querySelector("h2")!.textContent).toBe("Head tracking in 2 new games");
    expect(section()!.textContent).toContain("1 of them is installed on this PC.");
    expect(lists()).toEqual([
      ["New games installed on this PC", ["Thief"]],
      ["New games not installed", ["ABZU"]],
    ]);
  });

  it("says when none of them are installed", async () => {
    ipc.newGames.mockResolvedValue({ unshown: ["ABZU", "Mixtape"], first_listed: { ABZU: "2026-11-25", Mixtape: "2026-11-25" } });
    await render();
    expect(section()!.textContent).toContain("None of them are installed on this PC.");
    expect(lists()).toEqual([["New games not installed", ["ABZU", "Mixtape"]]]);
  });

  it("shows nothing when there are none, and reads them again when HeadStart lists a game for the first time", async () => {
    await render();
    expect(section()).toBeNull();
    ipc.newGames.mockResolvedValue({ unshown: ["Mixtape"], first_listed: { Mixtape: "2026-11-25" } });
    await act(async () => newGamesListed());
    expect(section()!.querySelector("h2")!.textContent).toBe("Head tracking in 1 new game");
    expect(section()!.textContent).toContain("It isn't installed on this PC.");
  });

  it("Dismiss tells HeadStart every new game it was showing, and the section goes", async () => {
    ipc.newGames.mockResolvedValue({ unshown: ["Thief", "Gone from the catalog"], first_listed: { Thief: "2026-11-25", "Gone from the catalog": "2026-11-25" } });
    await render();
    ipc.newGames.mockResolvedValue({ unshown: [], first_listed: { Thief: "2026-11-25" } });
    const dismiss = [...section()!.querySelectorAll("button")].find((b) => b.textContent === "Dismiss")!;
    await act(async () => dismiss.click());
    expect(ipc.dismissNewGames).toHaveBeenCalledWith(["Thief", "Gone from the catalog"]);
    expect(section()).toBeNull();
  });

  it("says so when the dismiss could not be recorded", async () => {
    ipc.newGames.mockResolvedValue({ unshown: ["Thief"], first_listed: { Thief: "2026-11-25" } });
    ipc.dismissNewGames.mockRejectedValue("known-games.toml is read only");
    await render();
    const dismiss = [...section()!.querySelectorAll("button")].find((b) => b.textContent === "Dismiss")!;
    await act(async () => dismiss.click());
    const alerts = [...container.querySelectorAll('[role="alert"]')].map((a) => a.textContent);
    expect(alerts).toContain("HeadStart could not dismiss the new games.known-games.toml is read only");
  });

  it("Newest first lists the games most recently listed first, and the switch sets newest_first", async () => {
    ipc.newGames.mockResolvedValue({ unshown: [], first_listed: { ABZU: "2026-11-01", Mixtape: "2026-11-25", Thief: "2026-11-20" } });
    await render({ oneList: true, newestFirst: true });
    const names = () => [...container.querySelectorAll('ul[aria-label="All games: games with a profile"] figcaption')].map((f) => f.textContent);
    expect(names()).toEqual(["Mixtape", "Thief", "ABZU"]);
    const toggle = container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="newest-first-label"]')!;
    expect(toggle.getAttribute("aria-checked")).toBe("true");
    await act(async () => toggle.click());
    expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "reset", key: { key: "newest_first" } });
    await render({ oneList: true });
    expect(names()).toEqual(["ABZU", "Mixtape", "Thief"]);
  });
});

describe("favourite games on the Games page", () => {
  const heart = (name: string) => container.querySelector<HTMLButtonElement>(`ul[data-games] [aria-label="Favourite ${name}"]`)!;
  const headings = () => [...container.querySelectorAll("h2")].map((h) => h.textContent);
  const lists = () => [...container.querySelectorAll("ul[data-games]")].map((ul) => [...ul.querySelectorAll("figcaption")].map((f) => f.textContent));
  const sectionWith = (text: string) => [...container.querySelectorAll("h2")].filter((h) => h.parentElement!.parentElement!.textContent!.includes(text)).map((h) => h.textContent);
  const alerts = () => [...container.querySelectorAll('[role="alert"]')].map((a) => a.textContent);
  const STORES = "HeadStart looks for games in Steam";
  const withPre: CatalogBackend[] = [
    {
      ...catalog[0],
      games: [
        ...catalog[0].games,
        { name: "Pinball Game", exes: ["PinballGame.exe"], java_mains: [], stores: {}, prerelease: "the ball flies off" },
        { name: "Wild Frontier", exes: ["WildFrontier.exe"], java_mains: [], stores: {}, prerelease: "the aim cross is ahead" },
      ],
    },
  ];
  const renderWithPre = (favourites: string[], oneList = false) =>
    act(async () =>
      root.render(
        <Games catalog={withPre} error={null} packages={null} packagesError={null} onPackageAsked={vi.fn()} games={[]} onSelect={vi.fn()} trackerLive onTracker={vi.fn()} oneList={oneList} newestFirst={false} favourites={favourites} stereo={stereoOff()} vr={vrOff()} everyGame={false} onEveryGame={vi.fn()} />,
      ),
    );

  it("gives every game a heart, installed or not, and pressing one makes the game a favourite by its key without starting it", async () => {
    await render();
    expect(headings()).toEqual(["Installed on this PC", "Not installed"]);
    for (const name of ["Thief", "ABZU", "Mixtape"]) expect(heart(name).getAttribute("aria-pressed")).toBe("false");
    expect(heart("ABZU").title).toBe("Make ABZU a favourite, listed before the other games");
    await act(async () => heart("ABZU").click());
    expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "favourite_game", value: "unreal/ABZU" } });
    await act(async () => heart("Thief").click());
    expect(settings.changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "favourite_game", value: "unreal/Thief" } });
    expect(ipc.startGame).not.toHaveBeenCalled();
    expect(document.querySelector('[role="dialog"]')).toBeNull();
  });

  it("lists the favourites in a section of their own above the others, installed or not, and nowhere else", async () => {
    await render({ favourites: ["unreal/Thief", "unreal/Mixtape", "unreal/Gone from the catalog"] });
    expect(headings()).toEqual(["Favourites", "Not installed"]);
    expect([...container.querySelectorAll('[data-testid="section-count"] .sr-only')].map((c) => c.textContent)).toEqual(["2 games", "1 game"]);
    expect(lists()).toEqual([["Mixtape", "Thief"], ["ABZU"]]);
    expect(container.querySelector("ul[data-games]")!.getAttribute("aria-label")).toBe("Favourites: games with a profile");
    expect(tile("Mixtape").textContent).toContain("Not installed");
    expect(tile("Thief").querySelector('[aria-label="Play Thief through Steam"]')).not.toBeNull();
    expect(sectionWith(STORES)).toEqual(["Not installed"]);
  });

  it("shows a favourite's heart pressed, and pressing it again takes the game out of the favourites", async () => {
    await render({ favourites: ["unreal/Thief"] });
    expect(heart("Thief").getAttribute("aria-pressed")).toBe("true");
    expect(heart("Thief").className).not.toContain("opacity-0");
    expect(heart("Thief").querySelector("svg")!.getAttribute("class")).toContain("fill-current");
    expect(heart("ABZU").getAttribute("aria-pressed")).toBe("false");
    expect(heart("ABZU").className).toContain("opacity-0");
    expect(heart("ABZU").querySelector("svg")!.getAttribute("class")).not.toContain("fill-current");
    expect(heart("Thief").title).toBe("Take Thief out of your favourites");
    await act(async () => heart("Thief").click());
    expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "reset", key: { key: "favourite_game", game: "unreal/Thief" } });
  });

  it("says where HeadStart looks for installs under the favourites only when no other section lists a game that is not installed", async () => {
    await render({ favourites: ["unreal/ABZU", "unreal/Mixtape"] });
    expect(headings()).toEqual(["Favourites", "Installed on this PC"]);
    expect(sectionWith(STORES)).toEqual(["Favourites"]);
    await render({ favourites: ["unreal/Thief"] });
    expect(headings()).toEqual(["Favourites", "Not installed"]);
    expect(sectionWith(STORES)).toEqual(["Not installed"]);
  });

  it("says what pre-release means under the favourites only when no other section lists a pre-release game", async () => {
    await renderWithPre(["unreal/Pinball Game"]);
    expect(headings()).toEqual(["Favourites", "Installed on this PC", "Not installed", "Pre-release, not installed"]);
    expect(lists()).toEqual([["Pinball Game"], ["Thief"], ["ABZU", "Mixtape"], ["Wild Frontier"]]);
    expect(tile("Pinball Game").textContent).toContain("Pre-release");
    expect(sectionWith("parked until they are fixed")).toEqual(["Pre-release, not installed"]);
    await renderWithPre(["unreal/Pinball Game", "unreal/Wild Frontier"]);
    expect(headings()).toEqual(["Favourites", "Installed on this PC", "Not installed"]);
    expect(sectionWith("Pre-release games are profiles parked until they are fixed")).toEqual(["Favourites"]);
    expect(sectionWith(STORES)).toEqual(["Not installed"]);
  });

  it("lists the favourites first in the one list, under its one heading", async () => {
    ipc.newGames.mockResolvedValue({ unshown: [], first_listed: { ABZU: "2026-11-01", Mixtape: "2026-11-25", Thief: "2026-11-20", "Pinball Game": "2026-11-22" } });
    await renderWithPre(["unreal/Thief", "unreal/Pinball Game"], true);
    expect(headings()).toEqual(["All games"]);
    expect([...container.querySelectorAll('[data-testid="section-count"] .sr-only')].map((c) => c.textContent)).toEqual(["5 games"]);
    expect(lists()).toEqual([["Pinball Game", "Thief", "ABZU", "Mixtape", "Wild Frontier"]]);
    expect(sectionWith(STORES)).toEqual(["All games"]);
    expect(sectionWith("Pre-release games are profiles parked until they are fixed")).toEqual(["All games"]);
    await render({ oneList: true, newestFirst: true, favourites: ["unreal/ABZU", "unreal/Thief"] });
    expect(lists()).toEqual([["Thief", "ABZU", "Mixtape"]]);
  });

  it("heads the other games apart from the favourites while the stores are not read", async () => {
    ipc.installedGames.mockReturnValue(new Promise(() => undefined));
    await render({ favourites: ["unreal/Mixtape"] });
    expect(headings()).toEqual(["Favourites", "Other games"]);
    expect(lists()).toEqual([["Mixtape"], ["ABZU", "Thief"]]);
    expect(container.textContent).not.toContain(STORES);
    await renderWithPre(["unreal/Mixtape"]);
    expect(headings()).toEqual(["Favourites", "Pre-release", "Released"]);
  });

  it("narrows the favourites to what the finder matches", async () => {
    await render({ favourites: ["unreal/Thief", "unreal/Mixtape"] });
    await act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "f", code: "KeyF", ctrlKey: true, cancelable: true })));
    const input = container.querySelector<HTMLInputElement>('input[type="search"]')!;
    await act(async () => {
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(input, "mix");
      input.dispatchEvent(new Event("input", { bubbles: true }));
    });
    expect(headings()).toEqual(["Favourites"]);
    expect(lists()).toEqual([["Mixtape"]]);
  });

  it("says so when a favourite could not be made or taken out", async () => {
    settings.changeSetting.mockRejectedValue("settings.toml is read only");
    await render({ favourites: ["unreal/Thief"] });
    await act(async () => heart("ABZU").click());
    expect(alerts()).toEqual(["HeadStart could not make ABZU a favourite.settings.toml is read only"]);
    await act(async () => heart("Thief").click());
    expect(alerts()).toEqual(["HeadStart could not take Thief out of your favourites.settings.toml is read only"]);
    settings.changeSetting.mockResolvedValue({});
    await act(async () => heart("Thief").click());
    expect(alerts()).toEqual([]);
  });

  const press = async (name: string) => {
    heart(name).focus();
    await act(async () => heart(name).click());
  };

  it("keeps the keyboard at the place in the list where a heart was pressed, on the game that moves up into it", async () => {
    await render();
    expect(lists()).toEqual([["Thief"], ["ABZU", "Mixtape"]]);
    await press("ABZU");
    await render({ favourites: ["unreal/ABZU"] });
    expect(lists()).toEqual([["ABZU"], ["Thief"], ["Mixtape"]]);
    expect(document.activeElement).toBe(heart("Mixtape"));

    await render({ favourites: ["unreal/ABZU", "unreal/Mixtape", "unreal/Thief"] });
    expect(lists()).toEqual([["ABZU", "Mixtape", "Thief"]]);
    await press("Thief");
    await render({ favourites: ["unreal/ABZU", "unreal/Mixtape"] });
    expect(lists()).toEqual([["ABZU", "Mixtape"], ["Thief"]]);
    expect(document.activeElement).toBe(heart("Mixtape"));
  });

  it("leaves the focus on the pressed game when its list goes with it", async () => {
    await render({ favourites: ["unreal/ABZU"] });
    expect(headings()).toEqual(["Favourites", "Installed on this PC", "Not installed"]);
    await press("ABZU");
    await render();
    expect(headings()).toEqual(["Installed on this PC", "Not installed"]);
    expect(document.activeElement).toBe(heart("ABZU"));
  });

  it("keeps the keyboard at the same place along the one list", async () => {
    await render({ oneList: true });
    await press("Thief");
    await render({ oneList: true, favourites: ["unreal/Thief"] });
    expect(lists()).toEqual([["Thief", "ABZU", "Mixtape"]]);
    expect(document.activeElement).toBe(heart("Mixtape"));
    await press("Thief");
    await render({ oneList: true });
    expect(lists()).toEqual([["ABZU", "Mixtape", "Thief"]]);
    expect(document.activeElement).toBe(heart("ABZU"));
    await press("ABZU");
    await render({ oneList: true, favourites: ["unreal/ABZU"] });
    expect(lists()).toEqual([["ABZU", "Mixtape", "Thief"]]);
    expect(document.activeElement).toBe(heart("ABZU"));
  });

  it("moves the focus only once the pressed game's change shows, and not at all when it was refused or the focus has gone elsewhere", async () => {
    await render();
    await press("ABZU");
    await render({ newestFirst: true });
    expect(document.activeElement).toBe(heart("ABZU"));
    await render({ favourites: ["unreal/ABZU"] });
    expect(document.activeElement).toBe(heart("Mixtape"));

    heart("Mixtape").blur();
    await render({ favourites: ["unreal/ABZU", "unreal/Thief"] });
    expect(document.activeElement).toBe(document.body);

    settings.changeSetting.mockRejectedValue("settings.toml is read only");
    await press("Mixtape");
    heart("Mixtape").blur();
    await render({ favourites: ["unreal/ABZU", "unreal/Mixtape", "unreal/Thief"] });
    expect(document.activeElement).toBe(document.body);

    settings.changeSetting.mockResolvedValue({});
    await render();
    await press("ABZU");
    const cog = tile("Thief").querySelector<HTMLButtonElement>('[aria-label="Settings for Thief"]')!;
    cog.focus();
    await render({ favourites: ["unreal/ABZU"] });
    expect(document.activeElement).toBe(cog);
  });

  it("gives a new game's tile over the page a heart too, and leaves the focus on it when pressed there", async () => {
    ipc.newGames.mockResolvedValue({ unshown: ["ABZU"], first_listed: { ABZU: "2026-11-25" } });
    await render();
    const fresh = () => container.querySelector('section[aria-labelledby="new-games-title"]')!.querySelector<HTMLButtonElement>('[aria-label="Favourite ABZU"]')!;
    fresh().focus();
    await act(async () => fresh().click());
    expect(settings.changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "favourite_game", value: "unreal/ABZU" } });
    await render({ favourites: ["unreal/ABZU"] });
    expect(fresh().getAttribute("aria-pressed")).toBe("true");
    expect(heart("ABZU").getAttribute("aria-pressed")).toBe("true");
    expect(document.activeElement).toBe(fresh());
  });

  it("says what a heart press changed, for a screen reader", async () => {
    await render({ favourites: ["unreal/Thief"] });
    const said = () => container.querySelector('p[role="status"].sr-only')!.textContent;
    expect(said()).toBe("");
    await press("ABZU");
    expect(said()).toBe("ABZU is a favourite, listed before the other games");
    await press("Thief");
    expect(said()).toBe("Thief is no longer a favourite");
    settings.changeSetting.mockRejectedValue("settings.toml is read only");
    await press("Mixtape");
    expect(said()).toBe("Thief is no longer a favourite");
  });
});

describe("a game that may ban players online on the Games page", () => {
  const paragraphs = [
    { key: "online.risk", args: { game: "Thief" } },
    { key: "online.to_cancel", args: { cancel: "Start without head tracking" } },
    { key: "online.to_accept", args: { ok: "Start with head tracking" } },
  ];
  const dialog = () => document.body.querySelector('[role="alertdialog"]');
  const dialogButton = (text: string) => [...dialog()!.querySelectorAll("button")].find((b) => b.textContent === text)!;
  const pressPlay = async () => {
    ipc.playOnlineWarning.mockResolvedValue(paragraphs);
    await render();
    await act(async () => container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!.click());
  };

  it("asks before the game starts, not in front of it, and starts it with the warning accepted", async () => {
    await pressPlay();
    expect(ipc.playOnlineWarning).toHaveBeenCalledWith("unreal/Thief");
    expect(ipc.startGame).not.toHaveBeenCalled();
    expect(dialog()!.textContent).toContain("Before you play Thief online");
    expect(dialog()!.textContent).toContain("Thief may ban players who use outside tools online.");
    expect(dialog()!.textContent).toContain("If you are going to play online, click Start without head tracking");
    expect(document.activeElement).toBe(dialogButton("Start without head tracking"));
    await act(async () => dialogButton("Start with head tracking").click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", true, false, true);
    expect(dialog()).toBeNull();
  });

  it("starts it without head tracking on the other answer, and nothing on Escape", async () => {
    await pressPlay();
    await act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(dialog()).toBeNull();
    expect(ipc.startGame).not.toHaveBeenCalled();
    await act(async () => container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!.click());
    await act(async () => dialogButton("Start without head tracking").click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", false, false, false);
  });

  it("starts a game once when Play is pressed twice while its warnings are read", async () => {
    let read!: (v: null) => void;
    ipc.playOnlineWarning.mockReturnValue(new Promise((r) => (read = r)));
    await render();
    const play = container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!;
    await act(async () => play.click());
    await act(async () => play.click());
    await act(async () => read(null));
    expect(ipc.startGame).toHaveBeenCalledTimes(1);
  });

  it("says why it could not start when the warning could not be read", async () => {
    ipc.playOnlineWarning.mockRejectedValue("the catalog is not read yet");
    await render();
    await act(async () => container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!.click());
    expect(ipc.startGame).not.toHaveBeenCalled();
    expect(container.textContent).toContain("the catalog is not read yet");
  });
});

describe("Play of a game that loads HeadStart's plugin itself", () => {
  const dialog = () => document.body.querySelector('[role="alertdialog"]');
  const dialogButton = (text: string) => [...dialog()!.querySelectorAll("button")].find((b) => b.textContent === text)!;
  const state = { set_up: false, in_game: false, profiles: 1, skipped: [] as string[] };
  const pressPlay = async (over: Partial<typeof state> = {}) => {
    ipc.pluginState.mockResolvedValue({ ...state, ...over });
    ipc.pluginSetUp.mockResolvedValue({ ...state, set_up: true });
    await render();
    await act(async () => container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!.click());
  };

  it("offers to set it up, then sets it up and starts it", async () => {
    await pressPlay();
    expect(ipc.startGame).not.toHaveBeenCalled();
    expect(dialog()!.textContent).toContain("Set up head tracking in Thief?");
    expect(dialog()!.textContent).toContain("TruckersMP can ban players");
    expect(dialog()!.textContent).toContain("TruckersMP can ban you for using this");
    expect(dialog()!.textContent).toContain("Click OK there");
    expect(document.activeElement).toBe(dialogButton("Start without head tracking"));
    await act(async () => dialogButton("I understand, set it up and start").click());
    expect(ipc.pluginSetUp).toHaveBeenCalledWith("unreal/Thief");
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", true, false, false);
    expect(ipc.pluginSetUp.mock.invocationCallOrder[0]).toBeLessThan(ipc.startGame.mock.invocationCallOrder[0]);
    expect(dialog()).toBeNull();
  });

  it("starts it as it is, set up in no way, or not at all", async () => {
    await pressPlay();
    await act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape" })));
    expect(dialog()).toBeNull();
    expect(ipc.startGame).not.toHaveBeenCalled();
    await act(async () => container.querySelector<HTMLButtonElement>('[aria-label="Play Thief through Steam"]')!.click());
    await act(async () => dialogButton("Start without head tracking").click());
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", false, false, false);
    expect(ipc.pluginSetUp).not.toHaveBeenCalled();
  });

  it("does not start a game it could not set up, and says why", async () => {
    await pressPlay();
    ipc.pluginSetUp.mockRejectedValue("settings.toml was changed outside HeadStart");
    await act(async () => dialogButton("I understand, set it up and start").click());
    expect(ipc.startGame).not.toHaveBeenCalled();
    expect(container.textContent).toContain("settings.toml was changed outside HeadStart");
  });

  it("says in the offer when the game has no saved controls yet", async () => {
    await pressPlay({ profiles: 0 });
    expect(dialog()!.textContent).toContain("HeadStart found no saved controls in this game yet");
  });

  it("starts a game that is set up without asking", async () => {
    await pressPlay({ set_up: true });
    expect(dialog()).toBeNull();
    expect(ipc.startGame).toHaveBeenCalledWith("unreal/Thief", true, false, false);
  });
});

describe("the games known to work in 3D and VR", () => {
  const seenIn: Record<string, SeenIn[]> = { Thief: ["3d", "vr"], ABZU: ["3d"] };
  let was: CatalogBackend["games"];
  beforeEach(() => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    was = catalog[0].games;
    catalog[0].games = was.map((g) => ({ ...g, seen_in: seenIn[g.name] }));
  });
  afterEach(() => {
    catalog[0].games = was;
    vi.restoreAllMocks();
  });
  const in3d = { ...stereoOff(), enabled: true };
  const inVr = { ...vrOff(), enabled: true };
  const listed = () => [...container.querySelectorAll("[data-games] figcaption")].map((c) => c.textContent).sort();
  const press = (text: string) => act(async () => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!.click());

  it("asks for Proton only when VR is on for a native Linux game with head tracking", async () => {
    ipc.installedGames.mockResolvedValue({ games: { "unreal/Thief": "Steam" }, on_disk: ["unreal/Thief"], linux_builds: [], tracking_only: ["unreal/Thief", "unreal/ABZU"], problems: [] });
    await render();
    expect(tile("Thief").textContent).not.toContain("Proton");
    await render({ vr: inVr });
    expect(tile("Thief").textContent).toContain("For VR, enable Proton");
    expect(tile("Thief").textContent).not.toContain("no head tracking");
    await render({ vr: inVr, everyGame: true });
    expect(tile("ABZU").textContent).not.toContain("Proton");
  });

  it("lists every game with 3D and VR off, and says nothing", async () => {
    await render();
    expect(listed()).toEqual(["ABZU", "Mixtape", "Thief"]);
    expect(container.textContent).not.toContain("known to work");
  });

  it("lists only those that work in what is on, and says why and how many are left out", async () => {
    await render({ stereo: in3d });
    expect(listed()).toEqual(["ABZU", "Thief"]);
    expect(container.textContent).toContain("3D is on, so only the games known to work in 3D are listed.");
    expect(container.textContent).toContain("Show 1 other game");
    await render({ vr: inVr });
    expect(listed()).toEqual(["Thief"]);
    expect(container.textContent).toContain("VR is on, so only the games known to work in VR are listed.");
    expect(container.textContent).toContain("Show 2 other games");
    await render({ stereo: in3d, vr: inVr });
    expect(listed()).toEqual(["Thief"]);
    expect(container.textContent).toContain("3D and VR are on, so only the games known to work in both are listed.");
  });

  it("goes by 3D for a headset that shows games on a screen, and says so", async () => {
    await render({ vr: { ...inVr, mode: "screen" } });
    expect(listed()).toEqual(["ABZU", "Thief"]);
    expect(container.textContent).toContain("VR shows games in 3D on a screen in front of you, so only the games known to work in 3D are listed.");
    await render({ stereo: in3d, vr: { ...inVr, mode: "screen" } });
    expect(container.textContent).toContain("3D is on, so only the games known to work in 3D are listed.");
  });

  it("lists games known to work in VR on Linux", async () => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (X11; Linux x86_64)");
    await render({ vr: inVr });
    expect(listed()).toEqual(["Thief"]);
    expect(container.textContent).toContain("known to work");
  });

  it("lists the others too on request, with a way back", async () => {
    const onEveryGame = vi.fn();
    await render({ stereo: in3d, onEveryGame });
    await press("Show 1 other game");
    expect(onEveryGame).toHaveBeenLastCalledWith(true);
    await render({ stereo: in3d, onEveryGame, everyGame: true });
    expect(listed()).toEqual(["ABZU", "Mixtape", "Thief"]);
    expect(container.textContent).not.toContain("3D is on");
    await press("Show only the games known to work");
    expect(onEveryGame).toHaveBeenLastCalledWith(false);
  });

  const find = async (text: string) => {
    await act(async () => void window.dispatchEvent(new KeyboardEvent("keydown", { key: "f", code: "KeyF", ctrlKey: true, cancelable: true })));
    const input = container.querySelector<HTMLInputElement>('input[type="search"]')!;
    await act(async () => {
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(input, text);
      input.dispatchEvent(new Event("input", { bubbles: true }));
    });
  };

  it("says that no supported game matches the finder only when none is left out", async () => {
    await render({ stereo: in3d });
    await find("mixtape");
    expect(listed()).toEqual([]);
    expect(container.textContent).toContain("Show 1 other game");
    expect(container.textContent).not.toContain("No supported game");
    await find("zzz");
    expect(container.textContent).toContain("No supported game");
  });

  it("keeps the button that was pressed when the finder matches only games that are listed either way", async () => {
    await render({ stereo: in3d, everyGame: true });
    await find("thief");
    expect(container.textContent).toContain("Show only the games known to work");
    await render({ stereo: in3d, everyGame: false });
    expect(container.textContent).toContain("Show 1 other game");
  });

  it("keeps a new game that is left out for when it is listed", async () => {
    ipc.newGames.mockResolvedValue({ unshown: ["ABZU", "Mixtape"], first_listed: {} });
    await render({ stereo: in3d });
    expect(container.querySelector("#new-games-title")!.parentElement!.textContent).toContain("1");
    await press("Dismiss");
    expect(ipc.dismissNewGames).toHaveBeenCalledWith(["ABZU"]);
  });
});
