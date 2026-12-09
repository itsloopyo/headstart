// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Keeps locales/ in order. What locales.test.ts checks is worked out here.
//
//   node scripts/locales.mjs add <file.json>      puts the file's keys in en.json, sorted
//   node scripts/locales.mjs put <lang> <file.json>  puts the file's translations in <lang>.json and stamps them
//   node scripts/locales.mjs stamp <lang|all> [key...]  records that the translations are of the English as it is now
//   node scripts/locales.mjs installer           writes the installer's messages, src-tauri/installer-strings.nsh, and its languages in tauri.conf.json
//   node scripts/locales.mjs stale [lang]         lists the keys to translate, with their English
//   node scripts/locales.mjs reviewed <lang> <key...>   records that a native speaker checked this safety text

import { createHash } from "node:crypto";
import { existsSync, readdirSync, readFileSync, writeFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), "..");
const at = (...p) => path.join(root, "locales", ...p);
export const read = (file) => JSON.parse(readFileSync(file, "utf8"));
const byCode = (a, b) => (a[0] < b[0] ? -1 : 1);
const write = (file, value) => writeFileSync(file, `${JSON.stringify(value, null, 2)}\n`);
const writeSorted = (file, value) => write(file, Object.fromEntries(Object.entries(value).sort(byCode)));

export const hash = (value) => createHash("sha256").update(typeof value === "string" ? value : JSON.stringify(value)).digest("hex").slice(0, 10);

export const languages = () => read(at("languages.json")).map((l) => l.code).filter((c) => c !== "en");
export const english = () => read(at("en.json"));
export const translation = (lang) => read(at(`${lang}.json`));
export const safety = () => read(at("safety.json"));
const stampsFile = (lang) => at("stamps", `${lang}.json`);
export const stamps = (lang) => (existsSync(stampsFile(lang)) ? read(stampsFile(lang)) : {});

/** The English documents with a translation in docs/<lang>/, by the key their stamp has. */
export const readme = () => readFileSync(path.join(root, "README.md"), "utf8").replace(/\r\n/g, "\n");

/** What the translated READMEs are made from: the English one's sections but its games. */
export function readmeSource() {
  const text = readme();
  return ["", ...["Getting started", "Keys", "Anti-cheat"]].map((title) => section(text, title)).join("\n");
}

function section(text, title) {
  if (!title) return text.slice(0, text.indexOf("\n## ")).replace(/<!-- languages -->.*?<!-- \/languages -->/s, "");
  const start = text.indexOf(`\n## ${title}`);
  if (start < 0) throw new Error(`README.md has no section called ${title}`);
  const end = text.indexOf("\n## ", start + 4);
  return text.slice(start, end < 0 ? undefined : end);
}

export const README = "README.md";

/** The forms a language needs for the whole numbers Headstart counts. */
export function forms(lang) {
  const rules = new Intl.PluralRules(lang);
  return [...new Set(Array.from({ length: 1001 }, (_, n) => rules.select(n)))].sort();
}

const allOf = (value) => (typeof value === "string" ? [value] : Object.values(value));
const marks = (text) => [...text.matchAll(/\{\w+\}|<\/?\w+>/g)].map((m) => m[0]).sort();
/** The placeholders and tags in a text, each once for every time every form has it. */
const marksOf = (value) => [...new Set(allOf(value).flatMap(marks))].sort();

/** Everything wrong with one language's translations. */
export function problems(lang, there = translation(lang)) {
  const en = english();
  const made = stamps(lang);
  const out = [];
  for (const key of Object.keys(there)) if (!(key in en)) out.push(`${key} is not in en.json`);
  for (const [key, source] of Object.entries(en)) {
    const text = there[key];
    if (text === undefined) {
      out.push(`${key} is missing`);
      continue;
    }
    if (typeof text !== typeof source) out.push(`${key} is ${typeof source === "string" ? "one text" : "counted"} in English and not here`);
    else if (typeof text === "object") {
      const missing = forms(lang).filter((f) => !text[f]);
      if (missing.length) out.push(`${key} has no ${missing.join(", ")} form`);
    }
    if (allOf(text).some((s) => !s.trim())) out.push(`${key} is empty`);
    if (marksOf(text).join() !== marksOf(source).join()) out.push(`${key} has ${marksOf(text).join(" ") || "no placeholders"} where the English has ${marksOf(source).join(" ") || "none"}`);
    for (const [form, s] of typeof text === "string" ? [[null, text]] : Object.entries(text)) {
      const missing = marksOf(source).filter((mark) => (mark !== "{count}" || form !== "one") && !marks(s).includes(mark));
      if (missing.length) out.push(`${key} has a form missing ${missing.join(" ")}`);
      if (/[{}<>]/.test(s.replace(/<(\w+)>([^<>]*)<\/\1>/g, "$2").replace(/\{\w+\}/g, ""))) out.push(`${key} has a placeholder or tag that is not whole`);
      const dup = marks(s).filter((m, i, a) => m.startsWith("<") && a.indexOf(m) !== i);
      if (dup.length) out.push(`${key} has ${dup.join(" ")} more than once`);
      if (/[—–]/.test(s) && !/[—–]/.test(allOf(source).join())) out.push(`${key} has a dash that is not a hyphen`);
    }
    if (made[key] !== hash(source)) out.push(`${key}: the English changed since this was translated (node scripts/locales.mjs stale ${lang})`);
  }
  for (const key of Object.keys(made)) if (key !== README && !(key in en)) out.push(`stamps/${lang}.json has ${key}, which is not in en.json`);
  return out;
}

function main([command, ...args]) {
  const en = english();
  switch (command) {
    case "add":
      for (const file of args) writeSorted(at("en.json"), { ...english(), ...read(file) });
      return;
    case "put": {
      const [lang, file] = args;
      const given = read(file);
      const extra = Object.keys(given).filter((k) => !(k in en));
      if (extra.length) throw new Error(`not in en.json: ${extra.join(", ")}`);
      const kept = Object.fromEntries(Object.entries({ ...translation(lang), ...given }).filter(([k]) => k in en));
      writeSorted(at(`${lang}.json`), kept);
      stamp(lang, Object.keys(given));
      return;
    }
    case "stamp": {
      const [which, ...keys] = args;
      for (const lang of which === "all" ? languages() : [which]) stamp(lang, keys.length ? keys : Object.keys(translation(lang)));
      return;
    }
    case "stale":
      for (const lang of args[0] ? args : languages()) {
        const made = stamps(lang);
        const there = translation(lang);
        const todo = Object.fromEntries(Object.entries(en).filter(([k, v]) => !(k in there) || made[k] !== hash(v)));
        console.log(args[0] ? JSON.stringify(todo, null, 2) : `${lang}: ${Object.keys(todo).length}`);
      }
      return;
    case "reviewed": {
      const [lang, ...keys] = args;
      const s = safety();
      const there = translation(lang);
      for (const key of keys) {
        if (!s.keys.includes(key)) throw new Error(`${key} is not safety text`);
        (s.reviewed[lang] ??= {})[key] = hash(there[key]);
      }
      write(at("safety.json"), s);
      return;
    }
    case "installer":
      writeFileSync(installerFile, installer());
      writeFileSync(tauriConf, readFileSync(tauriConf, "utf8").replace(/("languages": )\[[^\]]*\]/, `$1[${read(at("languages.json")).map((l) => JSON.stringify(l.nsis)).join(", ")}]`));
      return;
    default:
      throw new Error("add, installer, put, stamp, stale or reviewed");
  }
}

function stamp(lang, keys) {
  const en = english();
  const made = Object.fromEntries(Object.entries(stamps(lang)).filter(([k]) => k in en || k === README));
  for (const key of keys) made[key] = key === README ? hash(readmeSource()) : hash(en[key]);
  writeSorted(stampsFile(lang), made);
}

/** The installer's messages in every language, for installer-hooks.nsh. The language ids are written
 * as numbers because the hooks are read before the installer names its languages.
 *
 * These are the first LangStrings makensis reads, so the order of their languages is the order of
 * the installer's language tables, and a Windows in a language the installer does not have gets
 * the first table. The last LangString read gives its language to every VIAddVersionKey without
 * /LANG, which Tauri's template adds just after the hooks: the version info on the Details tab of
 * the installer's and uninstaller's Properties. So English comes first, and its last message is
 * held back to end the file. */
export function installer() {
  const name = (key) => key.replace("installer.", "headstart_");
  const value = (text) =>
    text.replace(/\$/g, "$$$$").replace(/"/g, '$\\"').replace(/\{what\}/g, "$$HeadstartWhat").replace(/\{where\}/g, "$$HeadstartWhere");
  const languages = read(at("languages.json"));
  if (languages[0].code !== "en") throw new Error(`locales/languages.json must list English first, not ${languages[0].code}`);
  const keys = Object.keys(english()).filter((k) => k.startsWith("installer."));
  const lines = languages.flatMap(({ code, langid }) => {
    const texts = code === "en" ? english() : translation(code);
    return keys.map((k) => `LangString ${name(k)} ${langid} "${value(texts[k])}"`);
  });
  if (keys.length < 2) throw new Error(`English must start and end the installer's messages, which needs two installer.* keys, not ${keys.length}`);
  const lastEnglish = keys.length - 1;
  const ordered = [...lines.slice(0, lastEnglish), ...lines.slice(lastEnglish + 1), lines[lastEnglish]];
  return `\ufeff; SPDX-License-Identifier: LicenseRef-Headstart\n; Copyright (c) 2026 itsloopyo\n\n; Made from locales/ by node scripts/locales.mjs installer.\n${ordered.join("\n")}\n`;
}

export const installerFile = path.join(root, "src-tauri", "installer-strings.nsh");

const tauriConf = path.join(root, "src-tauri", "tauri.conf.json");

export const files = () => readdirSync(at()).filter((f) => f.endsWith(".json"));

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) main(process.argv.slice(2));
