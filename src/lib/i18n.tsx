// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { Fragment, type ReactNode } from "react";
import type en from "../../locales/en.json";
import list from "../../locales/languages.json";
import safety from "../../locales/safety.json";

export type Key = keyof typeof en;
type Forms = Partial<Record<Intl.LDMLPluralRule, string>>;
type Texts = Record<string, string | Forms>;

/** Something Rust tells the player (headstart-core's locale.rs). `detail` is English. */
export interface Msg {
  key: Key;
  args?: Record<string, Arg>;
  detail?: string;
}
/** Text as it is, a number, or another message. */
export type Arg = string | number | Msg;
type Args = Record<string, Arg>;

const files = import.meta.glob<Texts>("../../locales/*.json", { eager: true, import: "default" });
const textsOf = (code: string): Texts => {
  const texts = files[`../../locales/${code}.json`];
  if (!texts) throw new Error(`locales/${code}.json is missing`);
  return texts;
};

/** The stretched, accented English that shows up text missed and layouts that break. */
export const PSEUDO = "en-XA";
const pseudoOffered = import.meta.env.DEV;

/** The languages the picker offers, each in its own name. */
export const languages: { code: string; name: string }[] = [
  ...list.map(({ code, name }) => ({ code, name })),
  ...(pseudoOffered ? [{ code: PSEUDO, name: "[Ƥşéûðö]" }] : []),
];

export const languageName = (code: string) => languages.find((l) => l.code === code)?.name ?? code;

const ACCENTS: Record<string, string> = Object.fromEntries([..."aàeéiïoöuûyÿcçnñsšzžAÀEÉIÎOÖUÛCÇNÑSŠdðlłrřtŧgğ".matchAll(/(.)(.)/gu)].map((m) => [m[1], m[2]]));

/** `text` accented and made 40% longer, its placeholders and tags left alone. */
export function pseudo(text: string): string {
  const accented = text.replace(/\{[^}]*\}|<[^>]*>|[a-zA-Z]/g, (m) => (m.length > 1 ? m : (ACCENTS[m] ?? m)));
  const letters = text.replace(/\{[^}]*\}|<[^>]*>/g, "").length;
  return `[${accented}${" ~~~~".repeat(Math.ceil((letters * 0.4) / 5))}]`;
}

// Null until the settings say, so text made too early, at a module's top level, throws.
let shown: { code: string; texts: Texts; intl: string } | null = null;

export function setLanguage(code: string) {
  if (shown?.code === code) return;
  shown = { code, texts: textsOf(code === PSEUDO ? "en" : code), intl: code === PSEUDO ? "en" : code };
  if (typeof document !== "undefined") document.documentElement.lang = code;
}

function current() {
  if (!shown) throw new Error("text was asked for before the language was known");
  return shown;
}

export const languageCode = () => current().code;
export const languageKnown = () => shown !== null;

function form(code: string, texts: Texts, key: string, args: Record<string, unknown>): string {
  const text = texts[key];
  if (text === undefined) throw new Error(`locales/${code}.json has no ${key}`);
  if (typeof text === "string") return text;
  if (typeof args.count !== "number") throw new Error(`${key} was given no count`);
  const which = text[new Intl.PluralRules(code).select(args.count)] ?? text.other;
  if (which === undefined) throw new Error(`locales/${code}.json has no form of ${key} for ${args.count}`);
  return which;
}

function pattern(key: Key, args: Record<string, unknown>): string {
  const { code, texts, intl } = current();
  const text = form(intl, texts, key, args);
  return code === PSEUDO ? pseudo(text) : text;
}

const argOf = (key: string, args: Record<string, unknown>, name: string) => {
  if (!(name in args)) throw new Error(`${key} was given no ${name}`);
  return args[name];
};

const argText = (arg: Arg): string => (typeof arg === "string" ? arg : typeof arg === "number" ? num(arg) : say(arg));

/** The text `key` names, in the language shown. */
export function t(key: Key, args: Args = {}): string {
  return pattern(key, args).replace(/\{(\w+)\}/g, (_, name: string) => argText(argOf(key, args, name) as Arg));
}

/** A technical problem with no sentence of its own. In English its detail is one. */
const OTHER: Key = "error.other";

/** A message from Rust as one line, with any English detail in brackets after it. */
export function say(msg: Msg): string {
  if (msg.key === OTHER && msg.detail && languageCode() === "en") return msg.detail;
  const text = t(msg.key, msg.args);
  return msg.detail ? `${text} (${msg.detail})` : text;
}

/** The English of `key`, for safety text. */
function english(key: Key, args: Args): string {
  return form("en", textsOf("en"), key, args).replace(/\{(\w+)\}/g, (_, name: string) => {
    const arg = argOf(key, args, name) as Arg;
    if (typeof arg !== "object") return String(arg);
    return arg.key === OTHER && arg.detail ? arg.detail : english(arg.key, arg.args ?? {});
  });
}

const reviewed = safety.reviewed as Record<string, Record<string, string> | undefined>;

function unreviewed(code: string, key: Key, args: Args): boolean {
  if ((safety.keys as string[]).includes(key) && !reviewed[code]?.[key]) return true;
  return Object.values(args).some((arg) => typeof arg === "object" && unreviewed(code, arg.key, arg.args ?? {}));
}

/** The English to show below safety text that no native speaker has checked, or null. */
export function safetyEnglish(key: Key, args: Args = {}): string | null {
  const { code } = current();
  if (code === "en" || !unreviewed(code, key, args)) return null;
  return english(key, args);
}

/** The English below a line of safety text no native speaker of the language has checked. */
export function English({ of, args }: { of: Key; args?: Args }) {
  const text = safetyEnglish(of, args);
  return text && <span lang="en" className="mt-0.5 block text-xs opacity-80">{text}</span>;
}

/** A line of safety text, with the English below it until a native speaker has checked it. */
export function Safety({ k, args }: { k: Key; args?: Args }) {
  return (
    <>
      {t(k, args)}
      <English of={k} args={args} />
    </>
  );
}

/** What Rust tells the player, with any English detail on a line below. A plain string is a
 * technical problem in English. */
export function Said({ msg }: { msg: Msg | string }) {
  if (typeof msg === "string") return <span lang="en" className={languageCode() === "en" ? undefined : "text-xs opacity-80"}>{msg}</span>;
  if (msg.key === OTHER && msg.detail && languageCode() === "en") return <span lang="en">{msg.detail}</span>;
  return (
    <>
      {t(msg.key, msg.args)}
      <English of={msg.key} args={msg.args} />
      {details(msg).map((d) => (
        <span key={d} lang="en" className="selectable mt-0.5 block text-xs opacity-80">
          {d}
        </span>
      ))}
    </>
  );
}

function details(msg: Msg): string[] {
  return msg.detail ? [msg.detail] : [];
}

/** A thing a command rejected with: a message, or a technical problem as English text. */
export function problemOf(e: unknown): Msg | string {
  if (typeof e === "object" && e !== null && "key" in e && typeof e.key === "string" && e.key in textsOf("en")) return e as Msg;
  return String(e);
}

/** Text whose placeholders may be elements, and whose <name>...</name> parts `tags` wraps. */
export function T({
  k,
  args = {},
  tags = {},
}: {
  k: Key;
  args?: Record<string, ReactNode>;
  tags?: Record<string, (inside: ReactNode) => ReactNode>;
}) {
  const parts = (text: string): ReactNode[] =>
    text.split(/(<(?:\w+)>.*?<\/\w+>|\{\w+\})/s).map((part, i) => {
      const tag = /^<(\w+)>(.*)<\/\1>$/s.exec(part);
      if (tag) {
        const wrap = tags[tag[1]];
        if (!wrap) throw new Error(`${k} was given no <${tag[1]}>`);
        return <Fragment key={i}>{wrap(parts(tag[2]))}</Fragment>;
      }
      const name = /^\{(\w+)\}$/.exec(part)?.[1];
      if (!name) return part;
      const arg = argOf(k, args, name) as ReactNode;
      return <Fragment key={i}>{typeof arg === "number" ? num(arg) : arg}</Fragment>;
    });
  return <>{parts(pattern(k, args))}</>;
}

/** `value` as the language writes numbers, with exactly `decimals` decimals when given. */
export function num(value: number, decimals?: number): string {
  return new Intl.NumberFormat(current().intl, {
    useGrouping: false,
    numberingSystem: "latn",
    minimumFractionDigits: decimals,
    maximumFractionDigits: decimals ?? 3,
  }).format(value);
}

/** `value` in full, for a field it is typed in: rounding it there would change it. */
export function numTyped(value: number): string {
  return new Intl.NumberFormat(current().intl, { useGrouping: false, numberingSystem: "latn", maximumSignificantDigits: 21 }).format(value);
}

/** A list in the language's own way: "a, b and c". */
export function listText(items: string[], type: "conjunction" | "disjunction" | "unit" = "conjunction"): string {
  const parts = new Intl.ListFormat(current().intl, { type, style: type === "unit" ? "narrow" : "long" }).formatToParts(items);
  // Chinese puts its "or" straight against Latin key names, which Headstart's Chinese text spaces.
  const spaced = current().code.startsWith("zh") ? / ?([或和]) ?/ : /$^/;
  return parts.map((p) => (p.type === "literal" ? p.value.replace(spaced, " $1 ") : p.value)).join("");
}

/** A day as the language writes it, in the Gregorian calendar. */
export function day(date: Date): string {
  return new Intl.DateTimeFormat(current().intl, { dateStyle: "medium", calendar: "gregory", numberingSystem: "latn" }).format(date);
}

/** Puts names in the language's order. */
export function compare(a: string, b: string): number {
  return a.localeCompare(b, current().intl);
}

/** The number typed in a field: a decimal comma counts as a point, and so do the full-width
 * digits an East Asian keyboard types. Null for anything else, and for what may be a thousands
 * mark: 1,000 where the decimal mark is a point, 1.000 where it is a comma. */
export function parseNumber(text: string): number | null {
  const typed = text.normalize("NFKC").trim().replace(/^−/, "-");
  const thousands = num(0.5).includes(",") ? /^[-+]?[1-9]\d{0,2}\.\d{3}(?:e[-+]?\d+)?$/i : /^[-+]?[1-9]\d{0,2},\d{3}(?:e[-+]?\d+)?$/i;
  if (thousands.test(typed)) return null;
  const plain = typed.replace(/[,،。]/, ".");
  if (!/^[-+]?(\d+\.?\d*|\.\d+)(e[-+]?\d+)?$/i.test(plain)) return null;
  const value = Number(plain);
  return Number.isFinite(value) ? value : null;
}

/** What a player is told by Rust: a message to say in their language, or a technical problem in
 * English. */
export type Told = Msg | string;

/** `told` as one line, for a tooltip or a screen reader. */
export const toldText = (told: Told): string => (typeof told === "string" ? told : say(told));
