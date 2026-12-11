// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import ts from "typescript";
import { describe, expect, it } from "vitest";

const sources = import.meta.glob<string>(["../**/*.{ts,tsx}", "!../**/*.test.*"], { eager: true, query: "?raw", import: "default" });

/** Problem reports, profile requests and the hidden Test updates are for us, in English; testWords is a test's. */
const ENGLISH = ["./report.ts", "./untested.ts", "./testWords.ts", "./i18n.tsx", "../components/TestUpdates.tsx"];

/** Names, which no language translates. */
const NAMES = new Set(["HeadStart", "Headcam", "Discord", "OpenTrack", "Steam", "GitHub", "GitHub Sponsors", "Ko-fi", "Language", "/ Language", "/ ", "UDP", "FPS", "PID", "ms", "MB", "GB", "cm", "x", "X", "Y", "Z"]);

/** JSX attributes a player reads or hears. */
const SAID = new Set(["title", "alt", "placeholder", "label", "help", "text", "heading", "hint", "note", "aria-label", "aria-description", "aria-roledescription", "aria-valuetext"]);

const words = (text: string) => /\p{L}{2,}/u.test(text) && !NAMES.has(text.trim());
/** A sentence, or the start of one: it begins with a capital and holds two words. */
const sentence = (text: string) => /^\s*[A-Z][\p{L}'-]*\s+\p{L}/u.test(text) && !NAMES.has(text.trim());

/** A template with two words in a row. It may begin with a placeholder, so no capital is asked for. */
const phrase = (node: ts.Node) => ts.isTemplateExpression(node) && [node.head.text, ...node.templateSpans.map((s) => s.literal.text)].some((part) => /(^|\s)[a-z]{2,}\s+[a-z]{2,}(\s|$)/.test(part));

/** Operators that give one of their sides, or both joined. A comparison gives neither. */
const JOINS = new Set<ts.SyntaxKind>([ts.SyntaxKind.BarBarToken, ts.SyntaxKind.QuestionQuestionToken, ts.SyntaxKind.PlusToken]);

/** The text in `node` when it is a string or template. */
function literal(node: ts.Node): string | null {
  if (ts.isStringLiteralLike(node)) return node.text;
  if (ts.isTemplateExpression(node)) return [node.head.text, ...node.templateSpans.map((s) => s.literal.text)].join(" ");
  return null;
}

/** Whether `node` is inside something no player sees: an Error's message, an import or a type. */
function unseen(node: ts.Node): boolean {
  for (let n = node.parent; n; n = n.parent) {
    if (ts.isThrowStatement(n) || ts.isImportDeclaration(n) || ts.isTypeNode(n)) return true;
    if (ts.isCallExpression(n) && (n.expression.kind === ts.SyntaxKind.SuperKeyword || n.expression.getText().startsWith("console."))) return true;
    if (ts.isJsxAttribute(n) && n.name.getText() === "className") return true;
    if (ts.isFunctionLike(n)) return false;
  }
  return false;
}

export function hardcoded(file: string, source: string): string[] {
  const tree = ts.createSourceFile(file, source, ts.ScriptTarget.Latest, true, file.endsWith("x") ? ts.ScriptKind.TSX : ts.ScriptKind.TS);
  const found: string[] = [];
  const add = (node: ts.Node, text: string) => {
    const { line } = tree.getLineAndCharacterOfPosition(node.getStart());
    found.push(`${file}:${line + 1} ${text.trim()}`);
  };
  /** The strings an expression can come to. A comparison comes to none. */
  const results = (e: ts.Node): ts.Node[] =>
    ts.isParenthesizedExpression(e)
      ? results(e.expression)
      : ts.isConditionalExpression(e)
        ? [...results(e.whenTrue), ...results(e.whenFalse)]
        : ts.isBinaryExpression(e) && e.operatorToken.kind === ts.SyntaxKind.AmpersandAmpersandToken
          ? results(e.right)
          : ts.isBinaryExpression(e) && JOINS.has(e.operatorToken.kind)
            ? [...results(e.left), ...results(e.right)]
            : [e];
  const visit = (node: ts.Node) => {
    if (ts.isJsxText(node) && words(node.text)) add(node, node.text);
    const said =
      (ts.isJsxAttribute(node) && SAID.has(node.name.getText()) && node.initializer) ||
      (ts.isJsxExpression(node) && !ts.isJsxAttribute(node.parent) && node.expression);
    if (said) {
      const of = ts.isJsxExpression(said) ? said.expression : said;
      for (const r of of ? results(of) : []) {
        const text = literal(r);
        if (text !== null && words(text)) add(r, text);
      }
    }
    const text = literal(node);
    if (text !== null && (sentence(text) || phrase(node)) && !unseen(node)) add(node, text);
    ts.forEachChild(node, visit);
  };
  visit(tree);
  return [...new Set(found)];
}

describe("text a player reads", () => {
  it.each(Object.entries(sources).filter(([f]) => !ENGLISH.includes(f)))("comes from locales in %s", (file, source) => {
    expect(hardcoded(file, source)).toEqual([]);
  });

  it("is found wherever it is written in by hand", () => {
    const found = (jsx: string) => hardcoded("x.tsx", `const a = (n: number) => ${jsx};`).length;
    expect(found(`<p>Hello there</p>`)).toBe(1);
    expect(found(`<p>{n ? "on" : "off"}</p>`)).toBe(2);
    expect(found(`<p title="Close" />`)).toBe(1);
    expect(found(`<p>{\`\${n} games\`}</p>`)).toBe(1);
    expect(found(`f(\`\${n} did not start\`)`)).toBe(1);
    expect(found(`f("The port is open")`)).toBe(1);
    expect(found(`<p className="text-sm font-bold">{t("a.b")}</p>`)).toBe(0);
    expect(found(`<p>{n} · 100%</p>`)).toBe(0);
    expect(found(`<p>{n === "done" && <b />}</p>`)).toBe(0);
    expect(found(`<p>{n === "done" && "off"}</p>`)).toBe(1);
    expect(found(`<p>{n === "present" && <b />}</p>`)).toBe(0);
    expect(found(`<p>{n || "nothing"}</p>`)).toBe(1);
  });
});
