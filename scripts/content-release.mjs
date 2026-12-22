// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The steps of .github/workflows/content.yml, which builds a content release (docs/updates.md)
// from a tag content-X.Y.Z-rN: the profiles, and the engines when they have changed, that
// installed copies of HeadStart X.Y.Z take without a full update.
//   pixi run content-release plan            whether the engines are rebuilt, for the later steps
//   pixi run content-release engine-files    this system's engine files that carry code
//   pixi run content-release pack [--engines]
//   pixi run content-release check           whether HeadStart X.Y.Z takes the packs
//   pixi run content-release publish
// The tag is GITHUB_REF_NAME.
import { execFileSync, spawnSync } from "node:child_process";
import { appendFileSync, existsSync, mkdirSync, readdirSync, realpathSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { writePack } from "./pack.mjs";
import { requireSigned } from "./signed.mjs";

const root = resolve(import.meta.dirname, "..");
const out = join(root, "target", "content");
const repo = "itsloopyo/headstart";
const system = process.platform === "win32" ? "windows" : "linux";
const TAG = /^content-(\d+\.\d+\.\d+)-r([1-9]\d*)$/;

// What the engines are built from. cameraunlock-core is a submodule, so a change to it is one path.
const ENGINE_SOURCES = ["native", "managed", "cameraunlock-core", "pixi.lock", "scripts/native.ps1", "scripts/native.sh", "scripts/native-linux.sh", "scripts/clang-cl-launcher.sh", "scripts/fetch-xwin.sh", "scripts/activate-linux.sh"];

function run(command, args) {
  return execFileSync(command, args, { cwd: root, encoding: "utf8", maxBuffer: 256 * 1024 * 1024 });
}

export function parseTag(tag) {
  const match = TAG.exec(tag ?? "");
  if (!match) throw new Error(`'${tag}' is not content-X.Y.Z-rN`);
  return { tag, app: match[1], revision: Number(match[2]) };
}

/** Whether a change to `path` changes an engine: not a profile, a manifest, a test or prose. */
export function isEngineSource(path) {
  if (!ENGINE_SOURCES.some((s) => path === s || path.startsWith(`${s}/`))) return false;
  return !/^native\/[^/]+\/(profiles\/|manifest\.toml$)|(^|\/)tests\/|^managed\/[^/]+\.Tests\/|\.md$/.test(path);
}

/** The bundle's files on `sys`, source to installed path, of tauri.conf.json's text and tauri.linux.conf.json's. */
export function resources(conf, linuxConf, sys) {
  const all = { ...JSON.parse(conf).bundle.resources };
  if (sys === "linux") {
    for (const [from, to] of Object.entries(JSON.parse(linuxConf).bundle.resources)) {
      if (to === null) delete all[from];
      else all[from] = to;
    }
  }
  return all;
}

const isProfile = (to) => /^backend\/[^/]+\/(manifest\.toml|profiles\/)$/.test(to);
const isEngine = (to) => to.startsWith("backend/") && !isProfile(to);

/** The installed paths of the engines in `all`. */
export function engines(all) {
  return Object.values(all).filter(isEngine);
}

/** Why the engines are rebuilt, or null: `changed` is every path changed since the engines players
 * have were built, and `had` and `has` the engine files then and now. */
export function rebuildReason(changed, had, has) {
  const source = changed.find(isEngineSource);
  if (source) return `${source} changed`;
  const added = has.find((f) => !had.includes(f));
  return added ? `${added} is new` : null;
}

/** The newest of `releases` before `revision` for `app` that is promoted and has engines, or null. */
export function promotedEngines(releases, app, revision) {
  const found = releases
    .filter((r) => !r.prerelease && !r.draft && TAG.test(r.tag_name) && r.assets.some((a) => a.name === "engines-windows.pack"))
    .map((r) => parseTag(r.tag_name))
    .filter((t) => t.app === app && t.revision < revision)
    .map((t) => t.revision);
  return found.length > 0 ? Math.max(...found) : null;
}

function resourcesAt(ref, sys) {
  const read = (name) => run("git", ["show", `${ref}:src-tauri/${name}`]);
  return resources(read("tauri.conf.json"), read("tauri.linux.conf.json"), sys);
}

function plan() {
  const { tag, app, revision } = parseTag(process.env.GITHUB_REF_NAME);
  const version = JSON.parse(run("git", ["show", "HEAD:src-tauri/tauri.conf.json"])).version;
  if (version !== app) throw new Error(`${tag} is for HeadStart ${app}, and src-tauri/tauri.conf.json says ${version}`);
  run("git", ["merge-base", "--is-ancestor", `v${app}`, "HEAD"]);
  const latest = JSON.parse(run("gh", ["api", `repos/${repo}/releases/latest`])).tag_name;
  if (latest !== `v${app}`) throw new Error(`${tag} is for HeadStart ${app}, and the latest release is ${latest}`);
  const releases = JSON.parse(run("gh", ["api", "--paginate", "--slurp", `repos/${repo}/releases?per_page=100`])).flat();
  const before = promotedEngines(releases, app, revision);
  const base = before === null ? `v${app}` : `content-${app}-r${before}`;
  const changed = run("git", ["diff", "--no-renames", "--name-only", "-z", base, "HEAD"]).split("\0").filter(Boolean);
  let why = null;
  for (const sys of ["windows", "linux"]) {
    why ??= rebuildReason(changed, engines(resourcesAt(base, sys)), engines(resourcesAt("HEAD", sys)));
  }
  console.log(why ? `The engines are rebuilt: since ${base}, ${why}.` : `The engines are ${base}'s: nothing they are built from changed.`);
  const said = { rebuild: why !== null, engines_revision: why !== null ? revision : (before ?? "") };
  appendFileSync(process.env.GITHUB_OUTPUT, Object.entries(said).map(([k, v]) => `${k}=${v}\n`).join(""));
}

/** Each file of the resources `wanted` picks by installed path: its path under backend/, and where it is. */
function files(wanted) {
  const list = [];
  for (const [from, to] of Object.entries(resourcesAt("HEAD", system))) {
    if (!wanted(to)) continue;
    const source = resolve(root, "src-tauri", from);
    const path = to.slice("backend/".length);
    if (!from.endsWith("/")) {
      list.push({ path, from: source });
      continue;
    }
    for (const e of readdirSync(source, { recursive: true, withFileTypes: true })) {
      if (!e.isFile()) continue;
      const file = join(e.parentPath, e.name);
      list.push({ path: path + file.slice(source.length + 1).replaceAll("\\", "/"), from: file });
    }
  }
  return list;
}

function codeFiles() {
  return files(isEngine).map((f) => f.from).filter((f) => /\.(dll|exe)$/i.test(f));
}

function pack(withEngines) {
  mkdirSync(out, { recursive: true });
  writePack(files(isProfile), join(out, `profiles-${system}.pack`));
  if (!withEngines) return;
  if (process.env.CI !== undefined && system === "windows") requireSigned(codeFiles());
  writePack(files(isEngine), join(out, `engines-${system}.pack`));
}

function must(command, args, options) {
  const ran = spawnSync(command, args, { cwd: root, stdio: "inherit", ...options });
  if (ran.error) throw ran.error;
  if (ran.status !== 0) throw new Error(`${command} ${args.join(" ")} ended ${ran.status}`);
}

function download(tag, pattern, dir) {
  must("gh", ["release", "download", tag, "--repo", repo, "--pattern", pattern, "--dir", dir]);
  const found = readdirSync(dir);
  if (found.length !== 1) throw new Error(`${tag} has ${found.length} files named ${pattern}, not one`);
  return join(dir, found[0]);
}

function check() {
  if (process.env.GITHUB_ACTIONS !== "true") throw new Error("This installs HeadStart for the current user, over the registration of any copy here. It runs only on a CI runner.");
  const { app, revision } = parseTag(process.env.GITHUB_REF_NAME);
  const work = join(root, "target", "content-check");
  mkdirSync(work, { recursive: true });
  let cli;
  if (system === "windows") {
    const installer = download(`v${app}`, "*-setup.exe", join(work, "installer"));
    const into = join(work, "installed");
    // NSIS reads /D= to the end of the command line, unquoted.
    must(installer, ["/S", "/NS", `/D=${into}`], { windowsVerbatimArguments: true });
    cli = join(into, "headstart-cli.exe");
  } else {
    const tar = download(`v${app}`, "*_amd64.tar.gz", join(work, "package"));
    must("tar", ["-xzf", tar, "-C", work]);
    cli = join(work, "Headstart", "lib", "Headstart", "bin", "headstart-cli");
  }
  const args = ["content", "check", "--profiles", join(out, `profiles-${system}.pack`)];
  const from = process.env.ENGINES_REVISION;
  if (from) {
    const name = `engines-${system}.pack`;
    args.push("--engines", Number(from) === revision ? join(out, name) : download(`content-${app}-r${from}`, name, join(work, "engines")));
  }
  must(cli, args);
}

function publish() {
  const { tag, app, revision } = parseTag(process.env.GITHUB_REF_NAME);
  const from = process.env.ENGINES_REVISION ? Number(process.env.ENGINES_REVISION) : null;
  const kinds = from === revision ? ["profiles", "engines"] : ["profiles"];
  const wanted = kinds.flatMap((kind) => [`${kind}-linux.pack`, `${kind}-windows.pack`]).sort();
  const found = readdirSync(out).sort();
  if (found.join() !== wanted.join()) throw new Error(`${out} holds ${found.join(", ")}, not ${wanted.join(", ")}`);
  writeFileSync(join(out, "content.json"), JSON.stringify({ app, revision, engines_revision: from }) + "\n");
  let before = `v${app}`;
  for (let r = revision - 1; r > 0 && before === `v${app}`; r--) {
    if (run("git", ["tag", "--list", `content-${app}-r${r}`]).trim()) before = `content-${app}-r${r}`;
  }
  const changes = run("git", ["log", "--no-merges", "--pretty=format:- %s", `${before}..HEAD`]);
  const notes = join(root, "target", "content-notes.md");
  writeFileSync(notes, `HeadStart ${app} downloads this by itself, so there's nothing to install here.\n\n${changes}\n`);
  must("gh", [
    "release", "create", tag, "--repo", repo, "--verify-tag", "--prerelease", "--latest=false",
    "--title", `Game support for HeadStart ${app}, revision ${revision}`, "--notes-file", notes,
    ...["content.json", ...wanted].map((f) => join(out, f)),
  ]);
}

if (process.argv[1] && existsSync(process.argv[1]) && realpathSync(process.argv[1]) === realpathSync(fileURLToPath(import.meta.url))) {
  const [command, ...rest] = process.argv.slice(2);
  const commands = {
    plan,
    "engine-files": () => console.log(codeFiles().join("\n")),
    pack: () => pack(rest.includes("--engines")),
    check,
    publish,
  };
  if (!commands[command]) {
    console.error(`usage: node scripts/content-release.mjs ${Object.keys(commands).join("|")}`);
    process.exit(2);
  }
  commands[command]();
}
