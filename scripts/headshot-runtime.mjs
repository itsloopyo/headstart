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

function pin() {
  const to = pinned();
  const from = checkedOut();
  const dirty = changes();
  if (dirty) {
    const where = from === to ? "the commit the repo pins" : `${short(from)}, and the repo pins ${short(to)}`;
    console.log(`headshot-runtime: the submodule has changes of its own, so this build is of them, on ${where}:\n${dirty}`);
  } else if (from === to) {
    console.log(`headshot-runtime: the submodule is on ${short(to)}, the commit the repo pins`);
  } else {
    // A commit made in the submodule and not staged here would be left on no branch by the move.
    // checkOut fetches a pin by SHA, which moves no remote ref, so an earlier pin can be on the
    // remote's main and still held by nothing here until the remote's branches are read.
    const held = () => git(submodule, "for-each-ref", "--count=1", "--contains", from);
    if (!held()) git(submodule, "fetch", "--quiet", "origin");
    if (!held()) {
      throw new Error(
        `headshot-runtime: the submodule is on ${short(from)}, which no branch or tag of it holds, and the repo pins ${short(to)}. ` +
          `To build ${short(from)}: git add headshot-runtime. To drop it: git -C headshot-runtime checkout --detach ${short(to)}`,
      );
    }
    checkOut(to);
    console.log(`headshot-runtime: moved the submodule from ${short(from)} to ${short(to)}, the commit the repo pins`);
  }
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
        "Release it there: pixi run release patch|minor|major makes the tag, whose workflow leaves the release a draft; " +
        "then, on the owner's Windows machine with the tag checked out, pixi run -e native publish-engines vX.Y.Z publishes it. " +
        "Then pixi run bump-headshot-runtime here",
    );
  }
  console.log(`headshot-runtime: the repo pins ${tag} (${short(head)}), a published release`);
}

async function bump() {
  const from = git(repo, "ls-tree", "HEAD", "headshot-runtime").split(/\s+/)[2];
  if (pinned() !== from || checkedOut() !== from || changes()) {
    throw new Error(`headshot-runtime: the submodule is not cleanly on ${short(from)}, the commit the last commit pins`);
  }
  const uncommitted = git(repo, "status", "--porcelain");
  if (uncommitted) {
    throw new Error(`headshot-runtime: the suite must run on the tree the pin is committed to, and this one has changes:
${uncommitted}`);
  }
  // releases/latest skips drafts and pre-releases, so a release whose workflow has not yet
  // published it is never picked up.
  const { tag_name: tag } = await github("releases/latest");
  const to = tagCommit(tag);
  if (to === from) {
    console.log(`headshot-runtime: the repo already pins ${tag} (${short(to)}), the latest published release`);
    return;
  }
  if (!succeeds(submodule, "merge-base", "--is-ancestor", from, to)) {
    throw new Error(
      `headshot-runtime: the repo pins ${short(from)}, which ${tag} (${short(to)}) does not contain, so moving to ${tag} would drop work. ` +
        "Release headshot-runtime first (pixi run release patch|minor|major there)",
    );
  }
  const commits = git(submodule, "log", "--format=- %s", `${from}..${to}`);
  checkOut(to);
  console.log(`headshot-runtime: moved the submodule from ${short(from)} to ${tag} (${short(to)}); running the suite on it`);
  if (spawnSync("pixi run test", { cwd: repo, stdio: "inherit", shell: true }).status !== 0) {
    checkOut(from);
    throw new Error(`headshot-runtime: the suite failed on ${tag}, so the pin stays on ${short(from)} and the submodule is back on it`);
  }
  git(repo, "commit", "--quiet", "-m", `chore: pin headshot-runtime to ${tag}`, "-m", commits, "--", "headshot-runtime");
  console.log(`headshot-runtime: committed the pin on ${tag} (${short(to)})`);
}

const tasks = { pin, released, bump };
const task = tasks[process.argv[2]];
if (!task) throw new Error(`headshot-runtime: the task is one of ${Object.keys(tasks).join(", ")}, not ${process.argv[2]}`);
await task();
