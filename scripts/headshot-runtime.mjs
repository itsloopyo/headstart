// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { execFileSync, spawnSync } from "node:child_process";
import { existsSync } from "node:fs";
import path from "node:path";

const REPO = "itsloopyo/headshot-runtime";

const git = (cwd, ...args) =>
  execFileSync("git", ["-C", cwd, ...args], { encoding: "utf8", stdio: ["ignore", "pipe", "inherit"] }).trim();
const succeeds = (cwd, ...args) => spawnSync("git", ["-C", cwd, ...args], { stdio: "ignore" }).status === 0;
const short = (commit) => commit.slice(0, 7);

const repo = git(".", "rev-parse", "--show-toplevel");
const submodule = path.join(repo, "headshot-runtime");
if (!existsSync(path.join(submodule, ".git"))) {
  throw new Error("headshot-runtime: the submodule is not checked out; run git submodule update --init headshot-runtime");
}

// The index, not HEAD, so a commit staged with `git add headshot-runtime` is the one that builds.
const pinned = () => git(repo, "ls-files", "--stage", "--", "headshot-runtime").split(/\s+/)[1];
const checkedOut = () => git(submodule, "rev-parse", "HEAD");
const changes = () => git(submodule, "status", "--porcelain");

function checkOut(commit) {
  if (!succeeds(submodule, "cat-file", "-e", `${commit}^{commit}`)) {
    git(submodule, "fetch", "--quiet", "origin", commit);
  }
  git(submodule, "checkout", "--quiet", "--detach", commit);
}

// GitHub limits requests without a token to 60 an hour for each address, which CI runners share.
// CI hands one in as GH_TOKEN; on a developer's machine it is the gh login.
function token() {
  if (process.env.GH_TOKEN) return process.env.GH_TOKEN;
  const login = spawnSync("gh", ["auth", "token"], { encoding: "utf8" });
  if (login.status !== 0 || !login.stdout.trim()) {
    throw new Error(
      `headshot-runtime: there is no GH_TOKEN and no gh login to read ${REPO}'s releases with: ` +
        `${(login.stderr || "").trim() || "gh auth token printed nothing"}. Run gh auth login, or set GH_TOKEN`,
    );
  }
  return login.stdout.trim();
}

async function github(route) {
  const url = `https://api.github.com/repos/${REPO}/${route}`;
  const headers = { Accept: "application/vnd.github+json", "User-Agent": "headstart-build", Authorization: `Bearer ${token()}` };
  const res = await fetch(url, { headers });
  if (!res.ok) throw new Error(`headshot-runtime: GitHub answered ${res.status} for ${url}: ${await res.text()}`);
  return res.json();
}

function tagCommit(tag) {
  git(submodule, "fetch", "--quiet", "origin", `+refs/tags/${tag}:refs/tags/${tag}`);
  return git(submodule, "rev-parse", `refs/tags/${tag}^{commit}`);
}

// The sibling checkout is beside the main checkout, from a worktree too.
const sibling = path.join(path.dirname(path.dirname(git(repo, "rev-parse", "--path-format=absolute", "--git-common-dir"))), "headshot-runtime");

// Every main there is to build: GitHub's, and the sibling checkout's if there is one. Fetched
// into the submodule, so builds in several worktrees never race on the sibling's refs.
function mains() {
  git(submodule, "fetch", "--quiet", "origin", "+refs/heads/main:refs/remotes/origin/main");
  const found = [["origin/main", git(submodule, "rev-parse", "refs/remotes/origin/main")]];
  if (existsSync(path.join(sibling, ".git"))) {
    git(submodule, "fetch", "--quiet", sibling, "+refs/heads/main:refs/remotes/sibling/main");
    found.push([`main in ${sibling}`, git(submodule, "rev-parse", "refs/remotes/sibling/main")]);
  }
  return found;
}

const contains = (commit, other) => succeeds(submodule, "merge-base", "--is-ancestor", other, commit);

function tip() {
  // GitHub builds the commit it was pushed, and release.ps1 the published release it has moved to.
  if (process.env.CI || process.env.HEADSTART_RUNTIME === "pinned") {
    console.log(`headshot-runtime: this build is of ${short(checkedOut())}, as checked out`);
    return;
  }
  const dirty = changes();
  if (dirty) {
    console.log(`headshot-runtime: the submodule has changes of its own, so this build is of them, on ${short(checkedOut())}:\n${dirty}`);
    return;
  }
  const [[name, main], ...others] = mains();
  let [from, tip] = [name, main];
  for (const [other, commit] of others) {
    if (contains(commit, tip)) [from, tip] = [other, commit];
    else if (!contains(tip, commit)) {
      throw new Error(`headshot-runtime: ${from} (${short(tip)}) and ${other} (${short(commit)}) have diverged: settle it in ${sibling}`);
    }
  }
  const was = checkedOut();
  if (!contains(tip, was) && !git(submodule, "for-each-ref", "--count=1", "--contains", was)) {
    throw new Error(
      `headshot-runtime: the submodule is on ${short(was)}, which no branch or tag of it holds. ` +
        `To drop it: git -C headshot-runtime checkout --detach ${short(tip)}`,
    );
  }
  if (was !== tip) git(submodule, "checkout", "--quiet", "--detach", tip);
  console.log(`headshot-runtime: this build is of ${short(tip)}, the tip (${from})`);
  if (pinned() !== tip) console.log(`headshot-runtime: the repo pins ${short(pinned())}, which is what GitHub's builds use until a release moves it`);
}

// Asked of GitHub alone: the release workflow's checkout keeps no credentials for the
// submodule's own remote, so a git fetch there cannot sign in.
async function releaseOf(commit) {
  for (let page = 1; ; ++page) {
    const releases = await github(`releases?per_page=100&page=${page}`);
    for (const release of releases) {
      if (release.draft || release.prerelease) continue;
      const { sha } = await github(`commits/${encodeURIComponent(release.tag_name)}`);
      if (sha === commit) return release.tag_name;
    }
    if (releases.length < 100) return null;
  }
}

async function released() {
  const head = git(repo, "ls-tree", "HEAD", "headshot-runtime").split(/\s+/)[2];
  if (pinned() !== head || checkedOut() !== head || changes()) {
    throw new Error(`headshot-runtime: the submodule is not cleanly on ${short(head)}, the commit the last commit pins`);
  }
  const tag = await releaseOf(head);
  if (!tag) {
    throw new Error(
      `headshot-runtime: the repo pins ${short(head)}, which is no published release of headshot-runtime. ` +
        "Release it there: pixi run release patch|minor|major",
    );
  }
  console.log(`headshot-runtime: the repo pins ${tag} (${short(head)}), a published release`);
}

// What HeadStart takes from headshot-runtime (scripts/webcam-pack.mjs and the crates' Cargo.toml).
const CARRIED = [
  "crates/headshot", "crates/headshot-host", "crates/headshot-ort", "crates/headshot-v4l2", "models",
  "tools/fetch_onnxruntime.py", "tools/build_onnxruntime.py", "tools/native_bundle.py",
];

// For release.ps1, which runs the suite on it and commits it.
async function latest() {
  const dirty = changes();
  if (dirty) throw new Error(`headshot-runtime: the submodule has changes of its own:\n${dirty}`);
  const { tag_name: tag } = await github("releases/latest");
  const to = tagCommit(tag);
  if (!contains(to, pinned())) {
    throw new Error(`headshot-runtime: the repo pins ${short(pinned())}, which ${tag} does not contain. In ${sibling}: pixi run release patch`);
  }
  // A local build is of the tip, so a release short of it would not be what was tried.
  for (const [name, commit] of mains()) {
    const newer = git(submodule, "log", "--format=  %h %s", `${to}..${commit}`, "--", ...CARRIED);
    if (newer) throw new Error(`headshot-runtime: ${name} has work that ${tag} does not:\n${newer}\nIn ${sibling}: pixi run release patch`);
  }
  checkOut(to);
  console.log(`headshot-runtime: the release carries ${tag} (${short(to)})`);
}

const tasks = { tip, released, latest };
const task = tasks[process.argv[2]];
if (!task) throw new Error(`headshot-runtime: the task is one of ${Object.keys(tasks).join(", ")}, not ${process.argv[2]}`);
await task();
