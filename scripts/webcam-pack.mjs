// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The webcam tracker's pack, which a release's full installer carries and its updates download
// (src-tauri/src/webcam_pack.rs). Its GitHub release webcam-<system>-<key> is named by a hash of
// what it is made from, so HeadStart releases share one until that changes.
//   pixi run webcam-pack tag        the name of that release for this tree
//   pixi run webcam-pack find       whether that release is out: if it is, fetches the pack into target/webcam
//   pixi run webcam-pack make       makes the pack, for one that is not
//   pixi run webcam-pack publish <folder>   publishes the pack in <folder>, or checks the one that is out
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { appendFileSync, existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { resources } from "./content-release.mjs";
import { MAGIC, writePack } from "./pack.mjs";
import { requireSigned, signing } from "./signed.mjs";

const root = resolve(import.meta.dirname, "..");
const repo = "itsloopyo/headstart";
const out = join(root, "target", "webcam");
const system = process.platform === "win32" ? "windows" : "linux";
const name = `webcam-${system}.pack`;
const BUILT_BY = ["headshot-runtime/tools/fetch_onnxruntime.py", "headshot-runtime/tools/build_onnxruntime.py", "headshot-runtime/tools/native_bundle.py"];

const text = (path) => readFileSync(join(root, path), "utf8").replaceAll("\r\n", "\n");
const sha256 = (bytes) => createHash("sha256").update(bytes).digest("hex");

/** What the pack holds: each file's path in it, and where it is. */
function files() {
  const all = resources(text("src-tauri/tauri.conf.json"), text("src-tauri/tauri.linux.conf.json"), system);
  return Object.entries(all)
    .filter(([, to]) => to.startsWith("webcam/"))
    .map(([from, to]) => ({ path: to.slice("webcam/".length), from: resolve(root, "src-tauri", from) }));
}

function key() {
  const built = join(root, "vendor");
  const fetched = /^fetch-onnxruntime = .*$/m.exec(text("pixi.toml"));
  if (!fetched) throw new Error("pixi.toml has no fetch-onnxruntime task");
  // ONNX Runtime is known by what builds it: the key is wanted before the hour that takes.
  const held = files().map(({ path, from }) => [path, from.startsWith(built) ? "built" : sha256(readFileSync(from))]);
  const made = [MAGIC, system, held, fetched[0], BUILT_BY.map(text)];
  // A signed pack and an unsigned one are never taken for each other. Both are named here because
  // the packs published up to v0.1.6 are signed and their names do not say so.
  if (system === "windows") made.push(signing ? "signed" : "unsigned");
  return sha256(JSON.stringify(made)).slice(0, 16);
}

/** The asset `file` of the release `tag`, or null when there is no such release. */
async function released(tag, file) {
  const url = `https://api.github.com/repos/${repo}/releases/tags/${tag}`;
  const answer = await fetch(url, { headers: { accept: "application/vnd.github+json", authorization: `Bearer ${process.env.GH_TOKEN}` } });
  if (answer.status === 404) return null;
  if (!answer.ok) throw new Error(`${url} answered ${answer.status}: ${await answer.text()}`);
  const asset = (await answer.json()).assets.find((a) => a.name === file);
  if (!asset) throw new Error(`the release ${tag} has no ${file}: delete that release and its tag, and run this again`);
  if (!/^sha256:[0-9a-f]{64}$/.test(asset.digest ?? "")) throw new Error(`GitHub gives no sha256 for ${asset.browser_download_url}`);
  return { url: asset.browser_download_url, sha256: asset.digest.slice("sha256:".length), size: asset.size };
}

function write(pack) {
  mkdirSync(out, { recursive: true });
  writeFileSync(join(out, "pack.json"), JSON.stringify(pack) + "\n");
  console.log(`The webcam pack is ${pack.url}`);
}

async function find() {
  const tag = `webcam-${system}-${key()}`;
  const pack = await released(tag, name);
  if (pack) {
    const answer = await fetch(pack.url);
    if (!answer.ok) throw new Error(`${pack.url} answered ${answer.status}`);
    const bytes = Buffer.from(await answer.arrayBuffer());
    if (sha256(bytes) !== pack.sha256) throw new Error(`${pack.url} is not the file GitHub says it is`);
    write(pack);
    writeFileSync(join(out, name), bytes);
  } else console.log(`There is no release ${tag} yet.`);
  appendFileSync(process.env.GITHUB_OUTPUT, `found=${pack !== null}\n`);
}

function make() {
  const all = files();
  if (process.env.CI !== undefined && system === "windows") requireSigned(all.map((f) => f.from).filter((f) => f.endsWith(".dll")));
  mkdirSync(out, { recursive: true });
  const file = join(out, name);
  writePack(all, file);
  write({ url: `https://github.com/${repo}/releases/download/webcam-${system}-${key()}/${name}`, sha256: sha256(readFileSync(file)), size: statSync(file).size });
}

async function publish(folder) {
  const pack = JSON.parse(readFileSync(join(folder, "pack.json"), "utf8"));
  const [, tag, file] = /^https:\/\/github\.com\/itsloopyo\/headstart\/releases\/download\/(webcam-(?:windows|linux)-[0-9a-f]{16})\/([^/]+)$/.exec(pack.url);
  const there = await released(tag, file);
  if (there) {
    if (there.sha256 !== pack.sha256 || there.size !== pack.size || there.url !== pack.url) {
      throw new Error(`the release ${tag} holds another ${file} than the one this build names: run the whole release again, which then uses that one`);
    }
    console.log(`The release ${tag} is out already.`);
    return;
  }
  const made = join(folder, file);
  if (!existsSync(made)) throw new Error(`this build names ${pack.url}, which is not there`);
  const ran = spawnSync("gh", [
    "release", "create", tag, "--repo", repo, "--prerelease", "--latest=false",
    "--title", `Webcam tracker (${tag})`, "--notes", "HeadStart downloads this by itself, so there's nothing to install here.",
    made,
  ], { stdio: "inherit" });
  if (ran.error) throw ran.error;
  if (ran.status !== 0) throw new Error(`gh release create ${tag} ended ${ran.status}`);
}

const [command, folder] = process.argv.slice(2);
if (command === "tag") console.log(`webcam-${system}-${key()}`);
else if (command === "find") await find();
else if (command === "make") make();
else if (command === "publish" && folder) await publish(resolve(root, folder));
else {
  console.error("usage: node scripts/webcam-pack.mjs tag|find|make|publish <folder>");
  process.exit(2);
}
