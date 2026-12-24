// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import { say, setLanguage, t } from "./i18n";
import type { CatalogBackend, GameRow } from "./ipc";
import { artIds, artMissing, artName, artToOffer, catalogRows, filterRows, gameSections, newGamesInstalledNote, newRows, newestFirst, rowAction, rowMatches, runningPid, type CatalogRow } from "./catalog";

const backends: CatalogBackend[] = [
  {
    name: "unreal",
    label: "Unreal backend",
    games: [
      { name: "Thief", exes: ["Shipping-ThiefGame.exe"], java_mains: [], stores: { steam: 239160 } },
      { name: "ABZU", exes: ["AbzuGame-Win64-Shipping.exe"], java_mains: [], stores: {} },
    ],
    others: ["Unreal Engine 4/5"],
  },
  {
    name: "unity",
    label: "Unity backend",
    games: [{ name: "R.E.P.O.", exes: ["REPO.exe"], java_mains: [], stores: {} }],
    others: [],
  },
  { name: "source", label: "Source backend", games: [{ name: "Portal", exes: [], java_mains: [], stores: { steam: 400 } }], others: ["Source"] },
  {
    name: "java",
    label: "Java backend",
    games: [
      { name: "Minecraft: Java Edition", exes: [], java_mains: ["net.minecraft.client.main.Main"], stores: { microsoft: "Microsoft.4297127D64EC6!Minecraft" } },
    ],
    others: ["Java"],
  },
  {
    name: "bedrock",
    label: "Bedrock backend",
    games: [{ name: "Minecraft: Bedrock Edition", exes: ["Minecraft.Windows.exe"], java_mains: [], stores: { microsoft: "Microsoft.MinecraftUWP", steam: 1 } }],
    others: [],
  },
];

function running(name: string, supported = true, javaMain: string | null = null): GameRow {
  return {
    pid: 7,
    name,
    title: "",
    exe_path: null,
    engine: null,
    info: { engine: "unknown", label: "", supported, backend: "", profile: supported ? { state: "untested" } : null, stereo: false },
    probe_error: null,
    backend_loaded: false,
    auto_note: null,
    installed_mod: null,
    parked: null,
    java_main: javaMain,
    product_name: null,
    files: [],
    steam: null,
    package: null,
  };
}

describe("catalogRows", () => {
  it("lists every backend's games in one A to Z list with their art ids, a Steam app id before a package name", () => {
    expect(catalogRows(backends).map((r) => [r.name, r.art])).toEqual([
      ["ABZU", null],
      ["Minecraft: Bedrock Edition", 1],
      ["Minecraft: Java Edition", "Microsoft.4297127D64EC6"],
      ["Portal", 400],
      ["R.E.P.O.", null],
      ["Thief", 239160],
    ]);
  });

  it("finds a game in no store by its id in GOG's games database, kept a string", () => {
    const votv = { name: "Voices of the Void", exes: ["VotV-Win64-Shipping.exe"], java_mains: [], stores: {}, gamesdb: "55958606455284348" };
    const rows = catalogRows([{ name: "unreal", label: "Unreal backend", games: [votv], others: [] }]);
    expect(rows.map((r) => r.art)).toEqual(["gamesdb:55958606455284348"]);
    expect(artIds(rows)).toEqual(["gamesdb:55958606455284348"]);
  });

  it("sorts a name starting with The by the word after it", () => {
    const games = ["Thief", "The Ascent", "Theme Hospital", "ABZU", "the Witness"].map((name) => ({ name, exes: [], java_mains: [], stores: {} }));
    expect(catalogRows([{ name: "unreal", label: "Unreal backend", games, others: [] }]).map((r) => r.name)).toEqual([
      "ABZU",
      "The Ascent",
      "Theme Hospital",
      "Thief",
      "the Witness",
    ]);
  });

  it("asks for each art id once, Steam app ids in order and then package names", () => {
    const rows = catalogRows(backends);
    expect(artIds([...rows, ...rows])).toEqual([1, 400, 239160, "Microsoft.4297127D64EC6"]);
    expect(say(artName(400))).toBe("Steam app 400");
    expect(say(artName("Microsoft.MinecraftUWP"))).toBe("Microsoft Store package Microsoft.MinecraftUWP");
    expect(say(artName("gamesdb:55958606455284348"))).toBe("GOG games database game 55958606455284348");
  });
});

describe("filterRows", () => {
  const rows = catalogRows(backends);
  it("ignores case and punctuation", () => {
    expect(filterRows(rows, "repo").map((r) => r.name)).toEqual(["R.E.P.O."]);
    expect(filterRows(rows, "THI").map((r) => r.name)).toEqual(["Thief"]);
  });
  it("matches names only, as the engine is not shown", () => {
    expect(filterRows(rows, "unreal")).toEqual([]);
  });
  it("keeps everything for an empty query", () => {
    expect(filterRows(rows, " ").length).toBe(6);
  });

  const found = (name: string, query: string) => rowMatches({ ...rows[0], name }, query);
  it("ignores Latin accents, typed whole or as a mark of their own", () => {
    for (const query of ["pokemon", "POKÉMON", "poke\u0301mon"]) expect(found("Pokémon", query)).toBe(true);
    expect(found("Pokemon", "pokémon")).toBe(true);
  });
  it("finds a game by its name in the player's language, and by its English one", () => {
    const portal = { ...rows[0], name: "Portal 2", art: 620 };
    expect(rowMatches(portal, "传送门 2")).toBe(false);
    setLanguage("zh-CN");
    try {
      for (const query of ["传送门 2", "传送门2", "portal"]) expect(rowMatches(portal, query)).toBe(true);
    } finally {
      setLanguage("en");
    }
  });
  it("takes every Turkish i for the same letter", () => {
    for (const query of ["inside", "INSIDE", "İNSİDE", "ınsıde"]) expect(found("INSIDE", query)).toBe(true);
    expect(found("İnside", "inside")).toBe(true);
  });
  it("reads full-width and half-width letters as the usual ones, and leaves trademark signs out", () => {
    expect(found("Portal 2", "ｐｏｒｔａｌ２")).toBe(true);
    expect(found("バイオハザード", "ﾊﾞｲｵ")).toBe(true);
    expect(found("Splinter™ Cell", "splinter cell")).toBe(true);
  });
  it("keeps the marks that make Thai, Devanagari and kana words different", () => {
    expect(found("เกมที่ดี", "ที่")).toBe(true);
    expect(found("เกมที่ดี", "ทุ")).toBe(false);
    expect(found("हिन्दी", "हिन्")).toBe(true);
    expect(found("हिन्दी", "हु")).toBe(false);
    expect(found("ハス", "バス")).toBe(false);
  });
});

describe("runningPid", () => {
  const thief = catalogRows(backends).find((r) => r.name === "Thief")!;
  it("finds a running supported game by its executable", () => {
    expect(runningPid(thief, [running("shipping-thiefgame")])).toBe(7);
  });
  it("ignores a process HeadStart does not support", () => {
    expect(runningPid(thief, [running("Shipping-ThiefGame", false)])).toBeNull();
  });
  it("finds a Java game by what its launcher runs, not by javaw.exe", () => {
    const minecraft = catalogRows(backends).find((r) => r.name === "Minecraft: Java Edition")!;
    expect(runningPid(minecraft, [running("javaw", true, "org.example.Tool")])).toBeNull();
    expect(runningPid(minecraft, [running("javaw", true, "net.minecraft.client.main.Main")])).toBe(7);
  });
  it("finds only the game whose profile was picked when two profiles share an executable", () => {
    const metro: CatalogBackend[] = [
      {
        name: "4a",
        label: "4A backend",
        games: [
          { name: "Metro 2033 Redux", exes: ["metro.exe"], java_mains: [], stores: {} },
          { name: "Metro: Last Light Redux", exes: ["metro.exe"], java_mains: [], stores: {} },
        ],
        others: [],
      },
    ];
    const [redux2033, lastLight] = catalogRows(metro);
    const game = running("metro");
    game.info!.profile = { state: "named", game: "Metro 2033 Redux" };
    expect(runningPid(redux2033, [game])).toBe(7);
    expect(runningPid(lastLight, [game])).toBeNull();
  });
  it("never takes a running game for its package's dev build, which shares its executable", () => {
    const zomboid: CatalogBackend[] = [
      {
        name: "java",
        label: "Java backend",
        games: [
          { name: "Project Zomboid", exes: ["ProjectZomboid64.exe"], java_mains: [], stores: {}, package: "zomboid" },
          { name: "Project Zomboid (dev build)", exes: ["ProjectZomboid64.exe"], java_mains: [], stores: {}, package: "zomboid", dev_build: true, prerelease: "Dev build 0.7.1-nightly.5" },
        ],
        others: [],
      },
    ];
    const [released, dev] = catalogRows(zomboid);
    expect([released.devBuild, dev.devBuild]).toEqual([false, true]);
    expect(runningPid(released, [running("ProjectZomboid64")])).toBe(7);
    expect(runningPid(dev, [running("ProjectZomboid64")])).toBeNull();
  });
  it("finds nothing for a profile with no executable", () => {
    const portal = catalogRows(backends).find((r) => r.name === "Portal")!;
    expect(runningPid(portal, [running("hl2")])).toBeNull();
  });
});

describe("rowAction", () => {
  const thief = catalogRows(backends).find((r) => r.name === "Thief")!;
  const installed = { "unreal/Thief": "Steam" };
  it("offers Play for an installed game that is not running", () => {
    expect(rowAction(thief, [], installed, new Set())).toEqual({ kind: "play", store: "Steam" });
  });
  it("offers nothing for a game no store has installed", () => {
    expect(rowAction(thief, [], {}, new Set())).toEqual({ kind: "none" });
  });
  it("says starting while HeadStart says the game is on its way, and running once it runs", () => {
    const starting = new Set(["unreal/Thief"]);
    expect(rowAction(thief, [], installed, starting)).toEqual({ kind: "starting" });
    expect(rowAction(thief, [running("Shipping-ThiefGame")], installed, starting)).toEqual({ kind: "running", pid: 7 });
    expect(rowAction(thief, [], installed, new Set(["unreal/ABZU"]))).toEqual({ kind: "play", store: "Steam" });
  });
});

describe("artToOffer", () => {
  const art = (found: (number | string)[], unavailable: (number | string)[] = [], generated: (number | string)[] = []) => ({
    found: new Set(found),
    unavailable: new Set(unavailable),
    generated: new Set(generated),
  });
  it("offers the ids with no art the player was not asked about, and none before the art is read", () => {
    expect(artToOffer([400, 239160, 384190], art([239160]), [400])).toEqual([384190]);
    expect(artToOffer([400, 239160], art([400, 239160]), [])).toEqual([]);
    expect(artToOffer([400], null, [])).toEqual([]);
    expect(artToOffer([400, "A.B", "C.D"], art([400]), ["C.D"])).toEqual(["A.B"]);
  });

  it("offers a Steam game whose only art is the portrait Steam generated, unless the player was asked about it", () => {
    expect(artToOffer([21090, 239160], art([21090, 239160], [], [21090]), [])).toEqual([21090]);
    expect(artToOffer([21090], art([21090], [], [21090]), [21090])).toEqual([]);
  });

  it("never offers art HeadStart cannot download", () => {
    expect(artMissing([400, "A.B", "C.D"], art([400], ["C.D"]))).toEqual(["A.B"]);
    expect(artToOffer(["C.D"], art([], ["C.D"]), [])).toEqual([]);
  });
});

describe("newestFirst", () => {
  it("lists the games first listed most recently first, keeps a day's games in order and puts a game with no day last", () => {
    const rows = catalogRows(backends);
    const sorted = newestFirst(rows, { Thief: "2026-11-25", Portal: "2026-11-25", ABZU: "2026-11-01", "R.E.P.O.": "2026-10-30", "Minecraft: Java Edition": "2026-11-01" });
    expect(sorted.map((r) => r.name)).toEqual(["Portal", "Thief", "ABZU", "Minecraft: Java Edition", "R.E.P.O.", "Minecraft: Bedrock Edition"]);
    expect(rows.map((r) => r.name)[0]).toBe("ABZU");
  });
});

describe("newRows", () => {
  const row = (name: string, more: Partial<CatalogRow> = {}): CatalogRow => ({
    key: `unreal/${name}`,
    name,
    exes: [],
    javaMains: [],
    art: null,
    manualAnticheat: null,
    neverLoads: null,
    prerelease: null,
    seenIn: [],
    package: null,
    devBuild: false,
    ...more,
  });

  it("names each new released game once, and no dev build or pre-release game", () => {
    const rows = [row("Prey"), row("Prey", { key: "unreal-x86/Prey" }), row("Prey", { devBuild: true }), row("Parked", { prerelease: "aim" }), row("Bully")];
    expect(newRows(rows, ["Prey", "Parked", "Gone"]).map((r) => r.key)).toEqual(["unreal/Prey"]);
  });
});

describe("gameSections", () => {
  const row = (name: string, more: Partial<CatalogRow> = {}): CatalogRow => ({
    key: `unreal/${name}`,
    name,
    exes: [],
    javaMains: [],
    art: null,
    manualAnticheat: null,
    neverLoads: null,
    prerelease: null,
    seenIn: [],
    package: null,
    devBuild: false,
    ...more,
  });
  const here = row("Here");
  const away = row("Away");
  const preHere = row("PreHere", { prerelease: "aim" });
  const preAway = row("PreAway", { prerelease: "aim" });
  const liked = row("Liked");
  const all = [away, here, liked, preAway, preHere];
  const onPc = (r: CatalogRow) => r === here || r === preHere || r === liked;
  const shape = (sections: ReturnType<typeof gameSections>) =>
    sections.map((s) => [s.id, s.title && t(s.title), s.rows.map((r) => r.name), s.storesNote, s.prereleaseNote]);

  it("groups by installed and pre-release, favourites first, with the notes under the sections not installed", () => {
    expect(shape(gameSections(all, { oneList: false, favourites: new Set([liked.key]), isInstalled: onPc }))).toEqual([
      ["favourites", "Favourites", ["Liked"], false, false],
      ["pre", "Pre-release", ["PreHere"], false, true],
      ["installed", "Installed on this PC", ["Here"], false, false],
      ["not-installed", "Not installed", ["Away"], true, false],
      ["pre-not-installed", "Pre-release, not installed", ["PreAway"], false, false],
    ]);
  });

  it("splits nothing by install while the stores are unread, and says nothing of where HeadStart looks", () => {
    expect(shape(gameSections(all, { oneList: false, favourites: new Set(), isInstalled: null }))).toEqual([
      ["pre", "Pre-release", ["PreAway", "PreHere"], false, true],
      ["released", "Released", ["Away", "Here", "Liked"], false, false],
    ]);
    expect(shape(gameSections([here], { oneList: false, favourites: new Set(), isInstalled: null }))).toEqual([["released", null, ["Here"], false, false]]);
    expect(shape(gameSections([here, liked], { oneList: false, favourites: new Set([liked.key]), isInstalled: null }))).toEqual([
      ["favourites", "Favourites", ["Liked"], false, false],
      ["released", "Other games", ["Here"], false, false],
    ]);
  });

  it("puts the notes under the next section that lists such a game, and under the favourites last", () => {
    expect(shape(gameSections([preAway, here], { oneList: false, favourites: new Set(), isInstalled: onPc }))).toEqual([
      ["installed", "Installed on this PC", ["Here"], false, false],
      ["pre-not-installed", "Pre-release, not installed", ["PreAway"], true, true],
    ]);
    expect(shape(gameSections([away, preHere], { oneList: false, favourites: new Set([away.key, preHere.key]), isInstalled: onPc }))).toEqual([
      ["favourites", "Favourites", ["Away", "PreHere"], true, true],
    ]);
  });

  it("lists every game in one list, favourites first, with both notes under it", () => {
    expect(shape(gameSections(all, { oneList: true, favourites: new Set([liked.key]), isInstalled: onPc }))).toEqual([
      ["all", "All games", ["Liked", "Away", "Here", "PreAway", "PreHere"], true, true],
    ]);
    expect(shape(gameSections([here, preHere], { oneList: true, favourites: new Set(), isInstalled: onPc }))).toEqual([["all", "All games", ["Here", "PreHere"], false, true]]);
  });
});

describe("newGamesInstalledNote", () => {
  it("says how many of the new games are installed, for one game or several", () => {
    expect(newGamesInstalledNote(1, 0)).toBe("It isn't installed on this PC.");
    expect(newGamesInstalledNote(3, 0)).toBe("None of them are installed on this PC.");
    expect(newGamesInstalledNote(1, 1)).toBe("It's installed on this PC.");
    expect(newGamesInstalledNote(3, 3)).toBe("All of them are installed on this PC.");
    expect(newGamesInstalledNote(3, 1)).toBe("1 of them is installed on this PC.");
    expect(newGamesInstalledNote(4, 2)).toBe("2 of them are installed on this PC.");
  });
});
