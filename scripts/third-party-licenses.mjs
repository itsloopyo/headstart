// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Writes vendor/licenses/THIRD-PARTY-LICENSES.txt, which the installer puts beside
// headstart.exe: the licence of every Rust crate from crates.io linked into headstart.exe and
// headstart-cli.exe, of the window's production npm dependencies and of Tailwind CSS, whose
// base styles are in the window's stylesheet, each with the licence files its own package
// carries. Their licences ask for the notice to go with a binary, and the binaries
// themselves carry none. The Rust standard library is linked in too: its copyright file is
// copied from the toolchain to vendor/licenses/RUST-STANDARD-LIBRARY-COPYRIGHT.html.

import { execSync } from "node:child_process";
import { copyFileSync, mkdirSync, readFileSync, readdirSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";

const root = join(import.meta.dirname, "..");
const kept = join(import.meta.dirname, "licenses");
const outDir = join(root, "vendor", "licenses");
const out = join(outDir, "THIRD-PARTY-LICENSES.txt");
const LICENCE_FILE = /^(licen[sc]e|copying|notice|unlicense|copyright)/i;
const RULE = "=".repeat(79);

// Packages that carry no licence file of their own. Each names where its text is: `files`
// kept in scripts/licenses (copied from the project's own repository, at the URL given),
// `sameAs`, a package here under the same licence whose files hold the text, or
// `standard`, for a package whose repository has no licence file either: its declared
// licence and authors are printed with the standard texts the Rust toolchain ships. A
// package with no licence file that is missing from this table fails the run.
const WITHOUT_FILE = {
  "@react-three/fiber": { files: ["react-three-fiber.LICENSE"], from: "https://github.com/pmndrs/react-three-fiber/blob/master/LICENSE" },
  "alloc-stdlib": { sameAs: "alloc-no-stdlib" },
  "selectors": { sameAs: "cssparser" },
  "phf": { files: ["rust-phf.LICENSE"], from: "https://github.com/rust-phf/rust-phf/blob/master/LICENSE" },
  "phf_shared": { files: ["rust-phf.LICENSE"], from: "https://github.com/rust-phf/rust-phf/blob/master/LICENSE" },
  "webview2-com": { files: ["webview2-rs.LICENSE"], from: "https://github.com/wravery/webview2-rs/blob/main/LICENSE" },
  // The crate also carries Microsoft's WebView2 loader (WebView2LoaderStatic.lib), which is
  // linked into headstart.exe under the WebView2 SDK's own licence.
  "webview2-com-sys": {
    files: ["webview2-rs.LICENSE", "webview2-sdk.LICENSE.txt", "webview2-sdk.NOTICE.txt"],
    from: "https://github.com/wravery/webview2-rs/blob/main/LICENSE and the Microsoft.Web.WebView2 1.0.3800.47 NuGet package",
  },
  "openxr": { files: ["openxrs.LICENSE"], from: "https://github.com/Ralith/openxrs/blob/master/LICENSE-MIT" },
  // The crate also carries Khronos' OpenXR loader and the jsoncpp that is compiled into it, which
  // are linked into headstart.exe.
  "openxr-sys": {
    files: ["openxrs.LICENSE", "openxr-sdk.LICENSE", "jsoncpp.LICENSE"],
    from: "https://github.com/Ralith/openxrs/blob/master/LICENSE-MIT, and from OpenXR-SDK 1.1.58, whose source its package holds",
  },
  "dlopen2": { files: ["dlopen2.LICENSE"], from: "https://github.com/OpenByteDev/dlopen2/blob/master/LICENSE" },
  "libappindicator-sys": { sameAs: "libappindicator" },
};

function run(command) {
  return execSync(command, { cwd: root, encoding: "utf8", maxBuffer: 256 << 20 });
}

function read(path) {
  return readFileSync(path, "utf8").replace(/\r\n/g, "\n").trimEnd();
}

function licenceFiles(dir) {
  return readdirSync(dir, { withFileTypes: true })
    .filter((e) => e.isFile() && LICENCE_FILE.test(e.name))
    .map((e) => e.name)
    .sort()
    .map((name) => ({ name, text: read(join(dir, name)) }));
}

// What ships, by the platform it is built for. The Linux package carries a Windows headstart-cli
// in both sizes too, which loads the backends under Wine.
const WINDOWS = "x86_64-pc-windows-msvc";
const WINDOWS_X86 = "i686-pc-windows-msvc";
const SHIPPED =
  process.platform === "linux"
    ? [["x86_64-unknown-linux-gnu", ["headstart", "headstart-cli"]], [WINDOWS, ["headstart-cli"]], [WINDOWS_X86, ["headstart-cli"]]]
    : [[WINDOWS, ["headstart", "headstart-cli", "headstart-camera-source"]]];

function linkedCrates() {
  const all = SHIPPED.flatMap(([platform, programs]) => cratesIn(platform, programs));
  return [...new Map(all.map((p) => [`${p.name} ${p.version}`, p])).values()];
}

function cratesIn(platform, programs) {
  const meta = JSON.parse(run(`cargo metadata --format-version 1 --locked --filter-platform ${platform}`));
  const byId = new Map(meta.packages.map((p) => [p.id, p]));
  const nodes = new Map(meta.resolve.nodes.map((n) => [n.id, n]));
  const isMacro = (p) => p.targets.some((t) => t.kind.includes("proc-macro"));
  const seen = new Set();
  const walk = (id) => {
    if (seen.has(id)) return;
    seen.add(id);
    for (const dep of nodes.get(id).deps) {
      // Build and dev dependencies and procedural macros run on the build machine only.
      if (!dep.dep_kinds.some((k) => k.kind === null) || isMacro(byId.get(dep.pkg))) continue;
      walk(dep.pkg);
    }
  };
  for (const p of meta.packages) if (programs.includes(p.name)) walk(p.id);
  return [...seen]
    .map((id) => byId.get(id))
    .filter((p) => p.source !== null)
    .map((p) => ({ kind: "Rust crate", name: p.name, version: p.version, licence: p.license, home: p.repository ?? p.homepage, authors: p.authors, dir: dirname(p.manifest_path) }));
}

function windowPackages() {
  const production = Object.values(JSON.parse(run("pnpm licenses list --json --prod"))).flat();
  // A development dependency, but its base styles are written into the window's stylesheet.
  const tailwind = Object.values(JSON.parse(run("pnpm licenses list --json"))).flat().filter((p) => p.name === "tailwindcss");
  if (tailwind.length !== 1) throw new Error(`expected one tailwindcss package, found ${tailwind.length}`);
  return [...production, ...tailwind].flatMap((p) => p.paths.map((dir, i) => ({ kind: "npm package", name: p.name, version: p.versions[i], licence: p.license, home: p.homepage, authors: [], dir })));
}

const sysrootDocs = join(run("rustc --print sysroot").trim(), "share", "doc", "rust");
const byVersion = (a, b) => a.localeCompare(b, undefined, { numeric: true });
const packages = [...linkedCrates(), ...windowPackages()].sort((a, b) => a.kind.localeCompare(b.kind) || a.name.localeCompare(b.name) || byVersion(a.version, b.version));
const lines = [
  "Third-party software in HeadStart",
  "",
  "HeadStart is copyright itsloopyo, all rights reserved (see LICENSE). The components",
  "THIRD-PARTY-NOTICES.md lists are covered there. This file covers the rest: the Rust",
  "crates from crates.io compiled into headstart.exe and headstart-cli.exe, the window's",
  "production npm dependencies and Tailwind CSS, each under the licence named and with the",
  "licence files from its own package. The Rust standard library is compiled in as well,",
  "under MIT OR Apache-2.0; its copyright file, as the Rust toolchain ships it, is",
  "RUST-STANDARD-LIBRARY-COPYRIGHT.html beside this file.",
  "",
];
const problems = [];
for (const p of packages) {
  if (!p.licence) problems.push(`${p.kind} ${p.name} ${p.version} names no licence`);
  const own = licenceFiles(p.dir);
  const elsewhere = own.length === 0 ? WITHOUT_FILE[p.name] : undefined;
  if (own.length === 0 && !elsewhere) {
    problems.push(`${p.kind} ${p.name} ${p.version} (${p.licence}, ${p.home}) carries no licence file: add it to WITHOUT_FILE`);
    continue;
  }
  lines.push(RULE, `${p.name} ${p.version} (${p.kind})`, `Licence: ${p.licence}`);
  if (p.home) lines.push(`Source: ${p.home}`);
  // MPL-2.0 3.2(a): say where this exact version's source is, not just the project's repository.
  if (p.kind === "Rust crate" && p.licence?.includes("MPL")) lines.push(`Source of this version: https://crates.io/crates/${p.name}/${p.version}`);
  let files = own;
  if (elsewhere?.standard) {
    lines.push(
      `Authors, from its package: ${p.authors.join(", ")}`,
      "Its package carries no licence file. It is used under the licence its package names; the standard texts of those licences follow, as the Rust toolchain ships them.",
    );
    files = elsewhere.standard.map((name) => ({ name: `standard text: ${name}`, text: read(join(sysrootDocs, "licenses", name)) }));
  }
  if (elsewhere?.files) {
    lines.push(`Its package carries no licence file. The text below is from ${elsewhere.from}.`);
    files = elsewhere.files.map((name) => ({ name, text: read(join(kept, name)) }));
  }
  if (elsewhere?.sameAs) {
    const source = packages.find((q) => q.name === elsewhere.sameAs);
    if (!source) {
      problems.push(`${p.name} takes its licence text from ${elsewhere.sameAs}, which is not among the packages`);
      continue;
    }
    lines.push(`Its package carries no licence file. It is under the same licence as ${source.name} ${source.version}, whose licence files follow.`);
    files = licenceFiles(source.dir);
    if (files.length === 0) problems.push(`${p.name} takes its licence text from ${source.name}, which has none`);
  }
  lines.push(RULE);
  for (const f of files) lines.push("", `--- ${f.name} ---`, "", f.text);
  lines.push("");
}
if (problems.length) throw new Error(problems.join("\n"));
mkdirSync(outDir, { recursive: true });
writeFileSync(out, lines.join("\n") + "\n");
copyFileSync(join(sysrootDocs, "COPYRIGHT-library.html"), join(outDir, "RUST-STANDARD-LIBRARY-COPYRIGHT.html"));
console.log(`${out}: ${packages.length} packages`);
