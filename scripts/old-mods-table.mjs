// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Writes crates/headstart-core/data/old-mods.json: what each of the itsloopyo *-headtracking
// mods puts in a game folder, read from the mod repos, so Headstart can tell one of them is
// installed in a game it handles and take it out without reading the repos at runtime.
//
//   node scripts/old-mods-table.mjs [<folder holding the *-headtracking repos>]
//
// The folder defaults to the one this repository's main checkout sits in. Per repo it reads
// launcher-manifest.json (files, config, loader), the CONFIG BLOCK of scripts/uninstall.cmd
// (the names its uninstall removes or keeps) and cameraunlock-core/data/games.json (the game's
// executable). Binaries named by any of those are hashed wherever a repo holds a build of them
// (vendor, bin, build, dist, release and the release ZIPs), so a copy the player installed is
// known by its bytes.

import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { existsSync, readFileSync, readdirSync, statSync, writeFileSync } from "node:fs";
import { basename, dirname, join, relative, resolve } from "node:path";
import { inflateRawSync } from "node:zlib";

const here = import.meta.dirname;
const out = resolve(here, "..", "crates", "headstart-core", "data", "old-mods.json");

function defaultRepos() {
  const common = execFileSync("git", ["rev-parse", "--path-format=absolute", "--git-common-dir"], { cwd: here, encoding: "utf8" }).trim();
  return dirname(dirname(common));
}

const repos = resolve(process.argv[2] ?? defaultRepos());
const gamesPath = join(repos, "cameraunlock-core", "data", "games.json");
if (!existsSync(gamesPath)) {
  throw new Error(`${gamesPath} is not there: pass the folder that holds cameraunlock-core and the *-headtracking repos`);
}
const games = JSON.parse(readFileSync(gamesPath, "utf8")).games;

const BINARY = /\.(dll|asi)$/i;
const sha256 = (bytes) => createHash("sha256").update(bytes).digest("hex");

// The CONFIG BLOCK keys the shared uninstall body reads, and the lines its template carries
// beside them. A block with any other key belongs to an uninstall of its own, which this table
// does not describe.
const KNOWN_KEYS = new Set([
  "GAME_ID", "MOD_DISPLAY_NAME", "MOD_DLLS", "MOD_INTERNAL_NAME", "STATE_FILE", "FRAMEWORK_TYPE", "LEGACY_DLLS",
  "PLUGIN_SUBFOLDER", "MOD_SEED_FILES", "PRESERVE_FILES", "MANAGED_SUBFOLDER", "ASSEMBLY_DLL", "PATCH_MARKER",
  "MANAGED_EXTRAS", "ASI_LOADER_NAME", "UE4_BINARIES_RELDIR", "MOD_LEFTOVERS", "ROOT_EXTRAS", "USER_FOLDER_EXTRAS",
  "SHIM_MARKER", "SHIM_MARKER_ALT", "ASI_SUBDIR", "MOD_VERSION",
  "_SHIM", "_SHIM_OUT", "_GIVEN_ARG", "_PS_EC", "REMOVE_LOADER", "DEPLOY_DIR", "UE4_BINARIES_DIR", "REMOVED",
  "MANAGED_PATH", "ASSEMBLY_PATH", "BACKUP_PATH", "_MARKER_CHECK", "MODS_TXT", "_MODS_TMP",
  // Read by in-tree uninstall bodies, and by this script: the name an ASI mod moves the game's
  // own DLL to and the loader's other files (mass-effect-legendary-edition-headtracking
  // scripts/uninstall.cmd:36-50), and files outside the mod's folder
  // (cyberpunk-2077-headtracking scripts/uninstall.cmd:25-29,199-205).
  "ASI_LOADER_BACKUP", "ASI_LOADER_EXTRAS", "ASI_GAME_SUBDIRS", "GAME_EXES", "MOD_EXTRA_FILES",
]);
// Frameworks this table describes no files beside the game for: a BeamNG mod sits in BeamNG's
// user folder (`beamng` in the table).
const NO_DEPLOY_DIR = new Set(["BeamNGUserMods"]);
const slash = (p) => p.replace(/\\/g, "/").replace(/^\.\//, "").replace(/\/+$/, "");
const joinRel = (...parts) => slash(parts.filter((p) => p !== "" && p != null).join("/")).replace(/\/{2,}/g, "/");

function readJson(path) {
  return JSON.parse(readFileSync(path, "utf8").replace(/^\uFEFF/, ""));
}

/** The `set "NAME=value"` lines between the uninstall.cmd's CONFIG BLOCK markers. */
function uninstallConfig(path) {
  if (!existsSync(path)) return null;
  const text = readFileSync(path, "utf8");
  const start = text.indexOf(":: --- CONFIG BLOCK ---");
  const end = text.indexOf(":: --- END CONFIG BLOCK ---");
  // A mod with an uninstall.cmd of its own (no shared body) is named by its manifest alone.
  if (start < 0 || end < start) return { CUSTOM: "1" };
  const cfg = {};
  for (const m of text.slice(start, end).matchAll(/^set "(\w+)=(.*)"\s*$/gm)) {
    if (!(m[1] in cfg)) cfg[m[1]] = m[2];
  }
  return cfg;
}

/** A space-separated list as uninstall.cmd's `for %%F in (...)` reads it, quotes kept together. */
function names(value) {
  return [...(value ?? "").matchAll(/"([^"]+)"|(\S+)/g)].map((m) => m[1] ?? m[2]);
}

/** Entry names and their bytes in a ZIP, by its central directory. */
function* zipEntries(path) {
  const buf = readFileSync(path);
  let eocd = -1;
  for (let i = buf.length - 22; i >= Math.max(0, buf.length - 65557); i--) {
    if (buf.readUInt32LE(i) === 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0) throw new Error(`${path} is not a ZIP (no end of central directory)`);
  const count = buf.readUInt16LE(eocd + 10);
  let at = buf.readUInt32LE(eocd + 16);
  if (count === 0xffff || at === 0xffffffff) throw new Error(`${path} is a ZIP64, which this script does not read`);
  for (let n = 0; n < count; n++) {
    if (buf.readUInt32LE(at) !== 0x02014b50) throw new Error(`${path}: bad central directory entry ${n}`);
    const method = buf.readUInt16LE(at + 10);
    const size = buf.readUInt32LE(at + 20);
    const nameLen = buf.readUInt16LE(at + 28);
    const extraLen = buf.readUInt16LE(at + 30);
    const commentLen = buf.readUInt16LE(at + 32);
    const local = buf.readUInt32LE(at + 42);
    const name = buf.toString("utf8", at + 46, at + 46 + nameLen);
    at += 46 + nameLen + extraLen + commentLen;
    const data = () => {
      if (buf.readUInt32LE(local) !== 0x04034b50) throw new Error(`${path}: bad local header for ${name}`);
      const start = local + 30 + buf.readUInt16LE(local + 26) + buf.readUInt16LE(local + 28);
      const raw = buf.subarray(start, start + size);
      if (method === 0) return raw;
      if (method === 8) return inflateRawSync(raw);
      throw new Error(`${path}: ${name} uses compression method ${method}`);
    };
    yield { name: slash(name), dir: name.endsWith("/"), data };
  }
}

/** The files a loader archive puts in the game folder, as Lopari's deploy extracts it: `dest`
 * joined before each entry, entries outside `flatten` skipped and the rest lifted out of it,
 * each with the SHA-256 of its bytes. */
function archiveFiles(path, archive) {
  const files = [];
  const flatten = archive.flatten ? slash(archive.flatten).toLowerCase() + "/" : null;
  for (const e of zipEntries(path)) {
    if (e.dir) continue;
    let name = e.name;
    if (flatten) {
      if (!name.toLowerCase().startsWith(flatten)) continue;
      name = name.slice(flatten.length);
    }
    files.push({ path: joinRel(archive.dest ?? "", name), sha256: sha256(e.data()) });
  }
  return files;
}

const SKIP_DIRS = new Set([".git", ".lab", "node_modules", ".pixi", "target", "obj", "packages"]);

function* walk(dir, depth) {
  const entries = readdirSync(dir, { withFileTypes: true });
  for (const e of entries) {
    const p = join(dir, e.name);
    if (e.isDirectory()) {
      if (depth > 0 && !SKIP_DIRS.has(e.name)) yield* walk(p, depth - 1);
    } else if (e.isFile()) {
      yield p;
    }
  }
}

/** The executables a mod serves, relative to the game folder: `exe`, the one games.json names
 * or UE4SS loads into; `gameDirs`, the folder of each game when one uninstall serves several;
 * and `exes`, the executable in each of those folders, or `exe` alone. */
function executablesOf(repo, root, cfg, game) {
  // A UE4SS mod loads into the shipping executable beside UE4SS, not the launcher stub
  // games.json names: <Project>-Win64-Shipping.exe in UE4_BINARIES_RELDIR, as Unreal names it.
  const ue4ss = cfg?.FRAMEWORK_TYPE === "UE4SS" && cfg.UE4_BINARIES_RELDIR;
  const exe = ue4ss
    ? joinRel(cfg.UE4_BINARIES_RELDIR, `${slash(cfg.UE4_BINARIES_RELDIR).split("/")[0]}-Win64-Shipping.exe`)
    : slash(game.executable_relpath);
  // An uninstall that serves several games under one root names their folders under Game\
  // (ASI_GAME_SUBDIRS) and deploys to Game\<folder>\Binaries\Win64 for each, and names the
  // games' executables (GAME_EXES) for its running-game check
  // (mass-effect-legendary-edition-headtracking scripts/uninstall.cmd:46-50,216,255-257). The
  // two lists are taken in the same order, folder by folder; the mod does not pair them
  // itself, and the old-mods tests hold the outcome for it. The games.json executable is
  // then the launcher, which none of the games runs from.
  const subdirs = names(cfg?.ASI_GAME_SUBDIRS);
  const gameExes = names(cfg?.GAME_EXES);
  if (subdirs.length !== gameExes.length) {
    throw new Error(`${repo}: ASI_GAME_SUBDIRS and GAME_EXES go together, one executable a folder, and name ${subdirs.length} folders and ${gameExes.length} executables`);
  }
  if (subdirs.length) {
    if (cfg.FRAMEWORK_TYPE !== "ASILoader" || cfg.ASI_SUBDIR) {
      throw new Error(`${repo}: ASI_GAME_SUBDIRS is read only for an ASILoader mod with no ASI_SUBDIR`);
    }
    if (!readFileSync(join(root, "scripts", "uninstall.cmd"), "utf8").includes("\\Game\\%%g\\Binaries\\Win64")) {
      throw new Error(`${repo}: scripts/uninstall.cmd no longer deploys each ASI_GAME_SUBDIRS folder to Game\\<folder>\\Binaries\\Win64`);
    }
  }
  const gameDirs = subdirs.map((d) => joinRel("Game", d, "Binaries/Win64"));
  const exes = gameDirs.length ? gameDirs.map((d, i) => joinRel(d, gameExes[i])) : [exe];
  return { exe, gameDirs, exes };
}

/** The folder a framework's mods sit in, as compute_deploy_dir in
 * cameraunlock-core/scripts/uninstall-body.cmd gives it; undefined for a framework not listed. */
function deployDir(fw, cfg, bodyExeDir) {
  return {
    BepInEx: joinRel("BepInEx/plugins", cfg.PLUGIN_SUBFOLDER ?? ""),
    MelonLoader: "Mods",
    REFramework: "reframework/plugins",
    UE4SS: joinRel(cfg.UE4_BINARIES_RELDIR ?? "", "Mods", cfg.MOD_INTERNAL_NAME ?? ""),
    MonoCecil: joinRel(cfg.MANAGED_SUBFOLDER ?? ""),
    ASILoader: bodyExeDir,
    xNVSE: "Data/NVSE/Plugins",
    None: bodyExeDir,
    JavaAgent: bodyExeDir,
  }[fw];
}

// A UE4SS mod is a folder of Lua scripts the installer copies from its release zip's mod/
// into Mods/<MOD_INTERNAL_NAME>: those files, with every released copy's SHA-256 as proof.
function addUe4ssFiles(repo, root, deploy, add) {
  const release = join(root, "release");
  const zips = existsSync(release) ? readdirSync(release).filter((n) => /installer.*\.zip$/i.test(n)) : [];
  if (!zips.length) throw new Error(`${repo}: a UE4SS mod with no release installer zip to read its files from`);
  for (const z of zips) {
    for (const e of zipEntries(join(release, z))) {
      const name = slash(e.name);
      if (e.dir || !name.toLowerCase().startsWith("mod/")) continue;
      const rest = name.slice("mod/".length);
      add(joinRel(deploy, rest), /\.lua$/i.test(rest) ? "plugin" : "config");
      scriptHashes.push([sha256(e.data()), `${repo}/release/${z}!${name}`]);
    }
  }
}

/** The `$name = @('a', 'b')` arrays of a PowerShell script, by name. */
function psArrays(text) {
  const out = {};
  for (const m of text.matchAll(/^\s*\$(\w+)\s*=\s*@\(([^)]*)\)\s*$/gm)) {
    out[m[1]] = [...m[2].matchAll(/'([^']*)'/g)].map((x) => x[1]);
  }
  return out;
}

const withoutVersion = (marker) => marker.replace(/_v\d+$/, "");

/** The game assembly a Cecil patcher rewrote, as the uninstall body puts it back
 * (uninstall-body.cmd :remove_MonoCecil): MANAGED_SUBFOLDER\ASSEMBLY_DLL, told patched by
 * PATCH_MARKER, restored from its .original. A mod that moved off the patcher keeps the three set
 * so an older install comes off too. Markers lose their _vN, so an older release's patch counts;
 * an uninstall.ps1 of the mod's own may name more ($patchMarkers) and a backup the dev fast boot
 * leaves (.fastboot-backup). Lopari keeps its own copy as .lopari-backup. */
function cecilPatch(repo, root, cfg, manifest) {
  if (!cfg.MANAGED_SUBFOLDER || !cfg.ASSEMBLY_DLL || !cfg.PATCH_MARKER) {
    if (cfg.FRAMEWORK_TYPE === "MonoCecil") throw new Error(`${repo}: a MonoCecil mod without MANAGED_SUBFOLDER, ASSEMBLY_DLL and PATCH_MARKER`);
    return null;
  }
  const target = joinRel(cfg.MANAGED_SUBFOLDER, cfg.ASSEMBLY_DLL);
  const markers = [cfg.PATCH_MARKER];
  for (const p of manifest?.patches ?? []) {
    if (slash(p.target).toLowerCase() !== target.toLowerCase()) throw new Error(`${repo}: the manifest patches ${p.target}, the uninstall.cmd restores ${target}`);
    if (p.marker) markers.push(p.marker);
  }
  const backups = [".original", ".lopari-backup"];
  const ps1 = join(root, "scripts", "uninstall.ps1");
  if (existsSync(ps1)) {
    const text = readFileSync(ps1, "utf8");
    markers.push(...(psArrays(text).patchMarkers ?? []));
    if (text.includes(".fastboot-backup")) backups.push(".fastboot-backup");
  }
  const bare = [...new Set(markers.map(withoutVersion))];
  return {
    target,
    // A marker that holds another is found wherever that one is.
    markers: bare.filter((m) => !bare.some((o) => o !== m && m.includes(o))).sort(),
    backups: backups.map((b) => target + b),
  };
}

/** The site JVM config a Java agent install writes beside the executable, named after it, which
 * its uninstall removes while it names one of the mod's jars (uninstall-body.cmd
 * :remove_jvm_site_config, JVM_SITE_NAME). */
function jvmSiteOf(repo, cfg, manifest, exe, exeDir) {
  const name = `${basename(exe).replace(/\.exe$/i, "")}.site.json`;
  const site = manifest?.jvm_site_config?.site;
  if (site && slash(site).toLowerCase() !== name.toLowerCase()) throw new Error(`${repo}: the manifest's site config is ${site}, the uninstall.cmd removes ${name}`);
  const jars = [...names(cfg.MOD_DLLS), ...names(cfg.LEGACY_DLLS), ...(manifest?.jvm_site_config?.agent_jars ?? [])].filter((n) => /\.jar$/i.test(n));
  if (!jars.length) throw new Error(`${repo}: a JavaAgent mod that names no jar`);
  return { path: joinRel(exeDir, name), jars: [...new Set(jars)].sort() };
}

/** What a BeamNG mod puts in BeamNG's user folder: its archive in mods\, and what it writes there
 * as it runs (uninstall-body.cmd :compute_deploy_dir, :remove_user_folder_extras). */
function beamngFiles(cfg) {
  return {
    files: [
      ...[...names(cfg.MOD_DLLS), ...names(cfg.LEGACY_DLLS)].map((n) => ({ path: joinRel("mods", n), role: "plugin" })),
      ...names(cfg.USER_FOLDER_EXTRAS).map((n) => ({ path: joinRel(n), role: "leftover" })),
    ],
  };
}

/** UE4SS as the mod's vendored UE4SS.zip lays it down in UE4_BINARIES_RELDIR, which the body
 * removes only when the mod installed it (uninstall-body.cmd :remove_UE4SS), and the mod's line in
 * Mods\mods.txt, which it removes whoever did (:remove_ue4ss_mod). */
function addUe4ssLoader(repo, root, cfg, loaders, edits) {
  const zip = join(root, "vendor", "ue4ss", "UE4SS.zip");
  if (!existsSync(zip)) throw new Error(`${repo}: a UE4SS mod with no vendor/ue4ss/UE4SS.zip`);
  const dir = slash(cfg.UE4_BINARIES_RELDIR);
  const files = archiveFiles(zip, { dest: dir }).sort((a, b) => a.path.localeCompare(b.path));
  const detect = files.filter((f) => /\/UE4SS\.dll$/i.test(f.path)).map((f) => f.path);
  if (!detect.length) throw new Error(`${repo}: vendor/ue4ss/UE4SS.zip holds no UE4SS.dll`);
  loaders.push({ kind: "UE4SS", detect, files, mod_dirs: [joinRel(dir, "Mods")] });
  if (!cfg.MOD_INTERNAL_NAME) throw new Error(`${repo}: a UE4SS mod with no MOD_INTERNAL_NAME`);
  edits.push({ kind: "mods_txt", path: joinRel(dir, "Mods/mods.txt"), name: cfg.MOD_INTERNAL_NAME });
}

/** The CET mod's uninstall.ps1 takes its section out of CET's shared bindings.json and deletes the
 * .bak its deploy took (cyberpunk-2077-headtracking scripts/uninstall.ps1 Remove-CetBindings, and
 * it removes the payload the manifest names): that edit, or null for any other uninstall.cmd. */
function cetBindings(repo, root) {
  const ps1 = join(root, "scripts", "uninstall.ps1");
  if (!existsSync(ps1)) return null;
  const text = readFileSync(ps1, "utf8");
  if (!text.includes("function Remove-CetBindings")) return null;
  const m = text.match(/\$doc\.PSObject\.Properties\.Name -contains '([^']+)'/);
  if (!m || !text.includes(String.raw`"bin\x64\plugins\cyber_engine_tweaks\bindings.json"`) || !text.includes('"$bindingsPath.bak"')) {
    throw new Error(`${repo}: scripts/uninstall.ps1 no longer takes its section out of CET's bindings.json as this script reads it`);
  }
  const path = "bin/x64/plugins/cyber_engine_tweaks/bindings.json";
  return { kind: "json_key", path, key: m[1], stale: [`${path}.bak`] };
}

/** A Shim mod whose uninstall.cmd hands to an uninstall.ps1 of its own that removes named files
 * from the executable's folder (rv-there-yet-headtracking and subnautica-2-headtracking
 * scripts/uninstall.ps1): those files and their roles, or null for any other uninstall.ps1.
 * $ambiguousLegacyFiles go only under -Force, so they are not listed. */
function shimUninstallFiles(repo, root, manifest) {
  const cmd = join(root, "scripts", "uninstall.cmd");
  const ps1 = join(root, "scripts", "uninstall.ps1");
  if (manifest?.strategy !== "Shim" || !readFileSync(cmd, "utf8").includes("uninstall.ps1") || !existsSync(ps1)) return null;
  const text = readFileSync(ps1, "utf8");
  if (!text.includes("$exeDir = Split-Path -Parent (Join-Path $install.Root $install.ExeRelpath)")) {
    throw new Error(`${repo}: scripts/uninstall.ps1 no longer removes its files from the executable's folder`);
  }
  const a = psArrays(text);
  for (const k of ["modFiles", "legacyFiles", "logArtefacts"]) {
    if (!a[k]) throw new Error(`${repo}: scripts/uninstall.ps1 sets no $${k}`);
  }
  return [
    ...[...a.modFiles, ...a.legacyFiles].map((n) => [n, BINARY.test(n) ? "plugin" : "leftover"]),
    ...a.logArtefacts.map((n) => [n, "leftover"]),
  ];
}

const mods = [];
const skipped = [];
const wanted = new Set();
// Hashes of mod files that are not binaries (a UE4SS mod's Lua), recorded as builds.
const scriptHashes = [];
const repoDirs = readdirSync(repos, { withFileTypes: true })
  .filter((e) => e.isDirectory() && e.name.endsWith("-headtracking"))
  .map((e) => e.name)
  .sort();

for (const repo of repoDirs) {
  const root = join(repos, repo);
  const slug = repo.slice(0, -"-headtracking".length);
  const manifestPath = join(root, "launcher-manifest.json");
  const manifest = existsSync(manifestPath) ? readJson(manifestPath) : null;
  const cfg = uninstallConfig(join(root, "scripts", "uninstall.cmd"));
  const ownBody = cfg && !cfg.CUSTOM && !readFileSync(join(root, "scripts", "uninstall.cmd"), "utf8").includes("uninstall-body.cmd");
  if (!manifest && !cfg) {
    skipped.push(`${repo}: no launcher-manifest.json and no scripts/uninstall.cmd`);
    continue;
  }
  const gameId = manifest?.mod_info?.game_id || cfg?.GAME_ID || slug;
  const game = games[gameId] ?? games[slug];
  if (!/\.exe$/i.test(game?.executable_relpath ?? "")) {
    skipped.push(`${repo}: games.json names no executable for ${gameId} (${game?.executable_relpath ?? "none"})`);
    continue;
  }
  const { exe, gameDirs, exes } = executablesOf(repo, root, cfg, game);
  const exeDir = exe.includes("/") ? exe.slice(0, exe.lastIndexOf("/")) : "";
  const at = (anchor, target) => {
    if (anchor !== "exe_dir") return joinRel(target);
    if (gameDirs.length) throw new Error(`${repo}: a file anchored at exe_dir, and the mod serves ${gameDirs.length} executables`);
    return joinRel(exeDir, target);
  };
  const files = new Map();
  const add = (path, role, extra = {}) => {
    const key = path.toLowerCase();
    if (!files.has(key)) files.set(key, { path, role, ...extra });
    if (BINARY.test(path)) wanted.add(basename(path).toLowerCase());
  };
  const loaders = [];
  const notes = [];
  const fileSets = [manifest?.files ?? [], ...(manifest?.variants ?? []).map((v) => v.files ?? [])];
  const loaderSpecs = [manifest?.loader, ...(manifest?.variants ?? []).map((v) => v.loader)].filter(Boolean);
  // An OWML mod goes in through Outer Wilds Mod Manager into OWML's Mods folder, which is
  // Lopari's mod home for it: Headstart finds it there by the manifest's uniqueName, and hashes
  // its binaries' builds to know them.
  const owmlId = manifest?.strategy === "OWML" ? manifest.external?.owml_mod_id : undefined;
  if (manifest?.strategy === "OWML" && !owmlId) throw new Error(`${repo}: an OWML mod with no external.owml_mod_id`);
  for (const set of fileSets) {
    for (const f of set) {
      const source = slash(f.source ?? f.release_asset ?? "");
      if (source && BINARY.test(source)) wanted.add(basename(source).toLowerCase());
      if (f.anchor === "mod_home") continue;
      if (owmlId) throw new Error(`${repo}: an OWML mod with a file outside its mod home (${f.target})`);
      const vendored = source.startsWith("vendor/");
      add(at(f.anchor, f.target), vendored || f.backup ? "proxy" : "plugin", f.backup ? { backup: true } : {});
    }
  }
  const config = manifest?.config;
  if (config && config.anchor !== "mod_home") {
    for (const p of [config.path, config.legacy_source]) if (p) add(at(config.anchor, p), "config");
  }
  for (const spec of loaderSpecs) {
    const anchor = spec.anchor;
    if (anchor === "mod_home") continue;
    const detect = (spec.detect ?? []).map((d) => at(anchor, d));
    const archive = (spec.seed ?? []).map((sd) => {
      if (typeof sd.content_b64 !== "string") throw new Error(`${repo}: a loader seed with no content_b64 (${sd.target})`);
      return { path: at(sd.anchor ?? anchor, sd.target), sha256: sha256(Buffer.from(sd.content_b64, "base64")) };
    });
    for (const a of spec.archives ?? []) {
      if (!a.source) {
        notes.push(`a loader archive fetched at install time (${JSON.stringify(a.fetch)})`);
        continue;
      }
      const zip = join(root, a.source);
      if (!existsSync(zip)) throw new Error(`${repo}: the manifest's loader archive ${a.source} is not in the repo`);
      archive.push(...archiveFiles(zip, a).map((f) => ({ path: at(anchor, f.path), sha256: f.sha256 })));
    }
    const byPath = new Map(archive.map((f) => [f.path.toLowerCase(), f]));
    loaders.push({ kind: manifest.strategy, detect, files: [...byPath.values()].sort((a, b) => a.path.localeCompare(b.path)) });
  }
  const patches = [];
  const edits = [];
  let jvmSite = null;
  let beamng = null;
  if (cfg && !cfg.CUSTOM) {
    const unknown = Object.keys(cfg).filter((k) => !KNOWN_KEYS.has(k));
    if (unknown.length) notes.push(`an uninstall.cmd of its own (it sets ${unknown.join(", ")})`);
    const fw = cfg.FRAMEWORK_TYPE ?? "";
    // EXE_DIR as the body derives it: the executable's folder, shifted by ASI_SUBDIR, or each
    // game's folder for an uninstall that serves several.
    const bodyExeDirs = gameDirs.length ? gameDirs : [joinRel(exeDir, cfg.ASI_SUBDIR ?? "")];
    const bodyExeDir = bodyExeDirs[0];
    const deploy = deployDir(fw, cfg, bodyExeDir);
    if (deploy === undefined) {
      if (!NO_DEPLOY_DIR.has(fw)) throw new Error(`${repo}: FRAMEWORK_TYPE ${JSON.stringify(fw)} is not one the shared uninstall body knows`);
    } else {
      for (const d of deploy === bodyExeDir ? bodyExeDirs : [deploy]) {
        for (const n of names(cfg.MOD_DLLS)) add(joinRel(d, n), "plugin");
        for (const n of names(cfg.LEGACY_DLLS)) add(joinRel(d, n), "plugin");
        for (const n of names(cfg.MOD_LEFTOVERS)) add(joinRel(d, n), "leftover");
        for (const n of names(cfg.MOD_SEED_FILES)) add(joinRel(d, n), "config");
      }
    }
    // The body takes MANAGED_EXTRAS out of the Managed folder, whatever the framework is now
    // (uninstall-body.cmd :remove_managed_extras, :remove_cecil_leftovers). A mod that moved
    // off the Cecil patcher lists its old DLLs there, which load through the patched assembly.
    if (cfg.MANAGED_SUBFOLDER && (fw === "MonoCecil" || (cfg.ASSEMBLY_DLL && cfg.PATCH_MARKER))) {
      for (const n of names(cfg.MANAGED_EXTRAS)) add(joinRel(cfg.MANAGED_SUBFOLDER, n), BINARY.test(n) ? "plugin" : "leftover");
    }
    for (const n of names(cfg.MOD_EXTRA_FILES)) add(joinRel(n), "plugin");
    for (const n of names(cfg.ROOT_EXTRAS)) add(joinRel(n), "leftover");
    for (const n of names(cfg.PRESERVE_FILES)) add(joinRel(n), "config");
    if (fw === "ASILoader" && cfg.ASI_LOADER_NAME) {
      for (const d of bodyExeDirs) {
        // The game's own DLL of the proxy's name is renamed to ASI_LOADER_BACKUP, and comes back
        // from there (mass-effect-legendary-edition-headtracking scripts/uninstall.cmd:293-323).
        const extra = cfg.ASI_LOADER_BACKUP ? { backup: true, original: joinRel(d, cfg.ASI_LOADER_BACKUP) } : {};
        add(joinRel(d, cfg.ASI_LOADER_NAME), "proxy", extra);
        Object.assign(files.get(joinRel(d, cfg.ASI_LOADER_NAME).toLowerCase()), extra);
        // The loader's other files come out with it, and are in its vendored archive.
        for (const n of names(cfg.ASI_LOADER_EXTRAS)) {
          const p = joinRel(d, n).toLowerCase();
          if (!loaders.some((l) => l.files.some((f) => f.path.toLowerCase() === p))) {
            throw new Error(`${repo}: ASI_LOADER_EXTRAS names ${n}, which no vendored loader archive puts in ${d}`);
          }
        }
      }
    }
    if (fw === "UE4SS" && deploy) {
      addUe4ssFiles(repo, root, deploy, add);
      addUe4ssLoader(repo, root, cfg, loaders, edits);
    }
    // An uninstall.cmd with a CONFIG BLOCK that does not call the shared body does what this
    // script cannot read, unless it is one whose extra work is known here.
    if (ownBody) {
      const cet = cetBindings(repo, root);
      if (cet) edits.push(cet);
      else notes.push("an uninstall.cmd of its own");
    }
    const patch = cecilPatch(repo, root, cfg, manifest);
    if (patch) patches.push(patch);
    if (fw === "JavaAgent") jvmSite = jvmSiteOf(repo, cfg, manifest, exe, exeDir);
    if (fw === "BeamNGUserMods") beamng = beamngFiles(cfg);
  } else if (cfg?.CUSTOM) {
    const shim = shimUninstallFiles(repo, root, manifest);
    if (shim) {
      for (const [n, role] of shim) add(joinRel(exeDir, n), role);
    } else {
      notes.push("an uninstall.cmd of its own");
    }
  }
  const strategy = manifest?.strategy ?? cfg?.FRAMEWORK_TYPE;
  if (owmlId && (files.size || loaders.length || cfg)) {
    throw new Error(`${repo}: an OWML mod that also puts files, a loader or an uninstall.cmd in the game folder`);
  }
  if (files.size === 0 && notes.length === 0 && !owmlId && !beamng) {
    skipped.push(`${repo}: puts nothing in the game folder (its files go to Lopari's mod home)`);
    continue;
  }
  for (const p of manifest?.patches ?? []) {
    if (!patches.some((t) => t.target.toLowerCase() === slash(p.target).toLowerCase())) notes.push(`patches ${p.target}, which its uninstall.cmd does not name`);
  }
  if (manifest?.jvm_site_config && !jvmSite) notes.push("writes a JVM site config its uninstall.cmd does not name");
  // One entry per executable the mod serves, each without what the mod puts in the other
  // games' folders, so a game is told only of what loads into it or sits in the shared root.
  for (const [i, e] of exes.entries()) {
    const own = (path) =>
      !gameDirs.some((d, j) => j !== i && path.toLowerCase().startsWith(`${d.toLowerCase()}/`));
    mods.push({
      repo,
      name: cfg?.MOD_DISPLAY_NAME || `${game.display_name} Head Tracking`,
      game: game.display_name,
      exe: e,
      strategy,
      files: [...files.values()].filter((f) => own(f.path)).sort((a, b) => a.path.localeCompare(b.path)),
      loaders: loaders.map((l) => ({ ...l, detect: l.detect.filter(own), files: l.files.filter((f) => own(f.path)) })),
      ...(patches.length ? { patches } : {}),
      ...(edits.length ? { edits } : {}),
      ...(jvmSite ? { jvm_site: jvmSite } : {}),
      ...(beamng ? { beamng } : {}),
      // What Headstart does not take out by itself; a mod with any of these is named, not removed.
      unsupported: [...new Set(notes)],
      ...(owmlId ? { owml: { unique_name: owmlId } } : {}),
    });
  }
}

// Every copy of a named binary any repo holds, by its SHA-256: the repos' own builds, and the
// third-party loaders they vendor (which a game or another mod may also carry).
const builds = {};
const vendored = {};
const record = (hash, from) => {
  const isVendored = /(^|\/|!)vendor\//.test(from.slice(from.indexOf("/") + 1));
  const into = isVendored ? vendored : builds;
  if (!(hash in into) || from < into[hash]) into[hash] = from;
};
for (const repo of [...repoDirs, "cameraunlock-core"]) {
  const root = join(repos, repo);
  for (const sub of ["vendor", "bin", "build", "dist", "release", "plugins"]) {
    const dir = join(root, sub);
    if (!existsSync(dir)) continue;
    for (const p of walk(dir, 5)) {
      const name = basename(p);
      const at = `${repo}/${slash(relative(root, p))}`;
      if (BINARY.test(name) && wanted.has(name.toLowerCase())) {
        record(sha256(readFileSync(p)), at);
      } else if (/\.zip$/i.test(name)) {
        if (statSync(p).size > 300 * 1024 * 1024) {
          skipped.push(`${at}: over 300 MB, not read`);
          continue;
        }
        for (const e of zipEntries(p)) {
          if (!e.dir && BINARY.test(e.name) && wanted.has(basename(e.name).toLowerCase())) {
            record(sha256(e.data()), `${at}!${e.name}`);
          }
        }
      }
    }
  }
}
for (const [hash, from] of scriptHashes) record(hash, from);
// A file both built and vendored somewhere is taken as the vendored loader.
for (const h of Object.keys(builds)) if (h in vendored) delete builds[h];

const sortKeys = (o) => Object.fromEntries(Object.entries(o).sort(([a], [b]) => a.localeCompare(b)));
const table = { schema: 2, mods, builds: sortKeys(builds), vendored: sortKeys(vendored) };
writeFileSync(out, JSON.stringify(table, null, 1) + "\n");
console.log(`${mods.length} mods, ${Object.keys(builds).length} builds, ${Object.keys(vendored).length} vendored binaries -> ${relative(process.cwd(), out)}`);
for (const sk of skipped) console.log(`  skipped ${sk}`);
