// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Fails on a __try body, in a source or header the native builds compile, that reads or writes
// memory in a way the clang-cl build (native/cmake/clang-cl-xwin.cmake) does not guard. clang-cl
// guards only the real calls a __try makes: a fault in the block's own instructions passes the
// handler by and takes the game down under Proton, where MSVC's build would have caught it. Such
// an access goes through CU_SEH_LOAD, CU_SEH_STORE, CU_SEH_MEMCPY or CU_SEH_MEMCMP
// (cameraunlock/memory/safe_memory.h), RT_SEH_FIELD or RT_SEH_TYPE in the RE Engine backend
// (native/re/src/rt/rt.h), or a function the block calls through a pointer, under
// `#if defined(__clang__)`.
//
// What it finds, in what clang-cl compiles (the MSVC-only branch of an `#if defined(__clang__)`
// is skipped; any other condition counts as compiled):
//   - a dereferenced pointer cast: `*reinterpret_cast<T*>(p)`, `reinterpret_cast<S*>(p)->f`,
//     `reinterpret_cast<T*>(p)[i]`, `*(T* const*)p`, `((S*)p)->f`, with static_cast and
//     const_cast too, and any of them in parentheses;
//   - memcpy, memmove, memset, memcmp, bcmp, strlen, wcslen, which clang may expand in place;
//   - an _Interlocked*, __movs*, __stos* or _mm*_load*/_mm*_store* intrinsic;
//   - FieldAddress or TypeOf (re_engine/tdb.h), inline functions that read the object.
// A plain `*p`, `p->f` or `p[i]` is not looked for: whether p is the engine's memory or the
// mod's own cannot be told from the text. Those are for review. A line the check is wrong about
// carries `// seh-ok: <why>`.
//
// It checks itself first, on scripts/fixtures/seh-guard (every line marked `// want` must be
// found, and nothing else), with LF and CRLF line ends. The files are the ones the configured
// native trees compile (native/build/<arch>) and the repository headers they include, so run
// `pixi run native-setup` and `pixi run native-x86-setup` first.
//
//   node scripts/seh-guard-check.mjs [file...]   checks the given files instead of the trees

import { existsSync, readFileSync, statSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), "..");
const inRepo = (f) => {
    const rel = path.relative(root, f);
    return rel && !rel.startsWith("..") && !path.isAbsolute(rel) && !rel.split(path.sep).slice(0, 2).join("/").startsWith("native/build");
};

// ---- What the trees compile ------------------------------------------------------------------

// A ninja line split on unescaped spaces, with `$ `, `$:` and `$$` unescaped.
function ninjaWords(line) {
    const words = [];
    let word = "";
    for (let i = 0; i < line.length; i++) {
        const c = line[i];
        if (c === "$" && i + 1 < line.length) {
            word += line[++i];
        } else if (c === " ") {
            if (word) words.push(word);
            word = "";
        } else {
            word += c;
        }
    }
    if (word) words.push(word);
    return words;
}

// A compiler flag string split as a command line: spaces outside double quotes.
function flagWords(text) {
    const words = [];
    for (const m of text.matchAll(/"([^"]*)"|(\S+)/g)) words.push(m[1] ?? m[2]);
    return words;
}

function includeDirs(flags) {
    const dirs = [];
    const words = flagWords(flags);
    for (let i = 0; i < words.length; i++) {
        const w = words[i];
        const m = w.match(/^[-/]I(.*)$/);
        if (!m) continue;
        dirs.push(m[1] || words[++i]);
    }
    return dirs;
}

function compiled() {
    const sources = new Map(); // file -> Set of include directories
    for (const arch of ["x64", "x86"]) {
        const tree = path.join(root, "native", "build", arch);
        const ninja = path.join(tree, "CMakeFiles", "impl-Release.ninja");
        if (!existsSync(ninja)) {
            console.error(`seh-guard-check: no ${arch} tree (${path.relative(root, ninja)}); run pixi run native-setup and pixi run native-x86-setup first`);
            process.exit(2);
        }
        const lines = readFileSync(ninja, "utf8").split(/\r?\n/);
        let count = 0;
        for (let n = 0; n < lines.length; n++) {
            if (!lines[n].startsWith("build ")) continue;
            const words = ninjaWords(lines[n].slice(6));
            const colon = words.findIndex((w) => w.endsWith(":"));
            const rule = words[colon + 1] ?? "";
            if (colon < 0 || !/^C(XX)?_COMPILER/.test(rule)) continue;
            const inputs = [];
            for (const w of words.slice(colon + 2)) {
                if (w === "|" || w === "||") break;
                inputs.push(w);
            }
            let flags = "";
            for (let k = n + 1; k < lines.length && /^\s+\S/.test(lines[k]); k++) {
                const v = lines[k].match(/^\s+(INCLUDES|FLAGS)\s*=\s*(.*)$/);
                if (v) flags += ` ${v[2]}`;
            }
            const dirs = includeDirs(flags).map((d) => path.resolve(tree, d));
            for (const input of inputs) {
                const file = path.resolve(tree, input);
                if (!/\.(c|cc|cpp|cxx)$/.test(file)) continue;
                if (!sources.has(file)) sources.set(file, new Set());
                for (const d of dirs) sources.get(file).add(d);
                count++;
            }
        }
        if (!count) {
            console.error(`seh-guard-check: the ${arch} tree compiles nothing that was recognised; ${path.relative(root, ninja)} has changed shape`);
            process.exit(2);
        }
    }
    // The repository's headers those sources reach, by their #includes (every branch).
    const files = new Set();
    const seen = new Set();
    const read = new Map();
    const includesOf = (file) => {
        if (!read.has(file)) {
            let text = "";
            try {
                text = readFileSync(file, "utf8");
            } catch {}
            read.set(file, [...text.matchAll(/^\s*#\s*include\s*([<"])([^">]+)[">]/gm)].map((m) => [m[1], m[2]]));
        }
        return read.get(file);
    };
    for (const [source, dirs] of sources) {
        files.add(source);
        const key = [...dirs].sort().join("\n");
        const stack = [source];
        while (stack.length) {
            const file = stack.pop();
            for (const [kind, name] of includesOf(file)) {
                const candidates = (kind === '"' ? [path.dirname(file)] : []).concat([...dirs]).map((d) => path.resolve(d, name));
                const found = candidates.find((c) => existsSync(c) && statSync(c).isFile());
                if (!found || !inRepo(found)) continue;
                const visit = `${found}\n${key}`;
                if (seen.has(visit)) continue;
                seen.add(visit);
                files.add(found);
                stack.push(found);
            }
        }
    }
    return [...files];
}

// ---- Reading a file as clang-cl compiles it -------------------------------------------------------

// Comments, string and character literals blanked, every offset and newline kept.
function blank(src) {
    const out = src.split("");
    let i = 0;
    const fill = (a, b) => {
        for (let k = a; k < b; k++) if (out[k] !== "\n") out[k] = " ";
    };
    while (i < src.length) {
        if (src.startsWith("//", i)) {
            let j = src.indexOf("\n", i);
            if (j < 0) j = src.length;
            fill(i, j);
            i = j;
        } else if (src.startsWith("/*", i)) {
            let j = src.indexOf("*/", i + 2);
            j = j < 0 ? src.length : j + 2;
            fill(i, j);
            i = j;
        } else if (src[i] === '"' || (src[i] === "'" && !/[0-9a-fA-F]/.test(src[i - 1] ?? ""))) {
            const q = src[i];
            let j = i + 1;
            while (j < src.length && src[j] !== q && src[j] !== "\n") j += src[j] === "\\" ? 2 : 1;
            fill(i + 1, j);
            i = j + 1;
        } else {
            i++;
        }
    }
    return out.join("");
}

// What a condition says about clang-cl: true when it compiles the branch, false when it does
// not, null when the condition is about something else (the branch counts as compiled).
function aboutClang(directive, cond) {
    const c = cond.replace(/\s+/g, " ").trim();
    const clang = /^(?:defined ?\(? ?__clang__ ?\)?|__clang__)$/;
    const notClang = /^!(?: ?defined ?\(? ?__clang__ ?\)?| ?__clang__)$/;
    if (directive === "ifdef") return c === "__clang__" ? true : null;
    if (directive === "ifndef") return c === "__clang__" ? false : null;
    if (clang.test(c)) return true;
    if (notClang.test(c)) return false;
    // A conjunction with !defined(__clang__) in it is MSVC's alone.
    if (!c.includes("||") && c.split("&&").some((part) => notClang.test(part.trim().replace(/^\((.*)\)$/, "$1").trim()))) return false;
    return null;
}

// The lines clang-cl does not compile (a branch only MSVC takes) blanked.
function clangView(text) {
    const lines = text.split("\n");
    const stack = []; // per open #if: { state: true | false | null, anyTrue, anyUnknown }
    for (let n = 0; n < lines.length; n++) {
        const d = lines[n].match(/^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$/);
        if (d) {
            const [, kw, rest] = d;
            if (kw === "if" || kw === "ifdef" || kw === "ifndef") {
                const state = aboutClang(kw, rest);
                stack.push({ state, anyTrue: state === true, anyUnknown: state === null });
            } else if (kw === "elif" && stack.length) {
                const g = stack.at(-1);
                if (g.anyTrue) g.state = false;
                else {
                    const c = aboutClang("if", rest);
                    g.state = c === false ? false : c === true && !g.anyUnknown ? true : null;
                    if (g.state === true) g.anyTrue = true;
                    if (g.state === null) g.anyUnknown = true;
                }
            } else if (kw === "else" && stack.length) {
                const g = stack.at(-1);
                g.state = g.anyTrue ? false : g.anyUnknown ? null : true;
            } else if (kw === "endif") {
                stack.pop();
            }
            lines[n] = lines[n].replace(/./g, " ");
            continue;
        }
        if (stack.some((g) => g.state === false)) lines[n] = lines[n].replace(/./g, " ");
    }
    return lines.join("\n");
}

// ---- The accesses ----------------------------------------------------------------------------------

const builtins = [
    [/\b(?:std::|__builtin_)?(?:memcpy|memmove|memset|memcmp|bcmp|memchr|strlen|wcslen|strcmp|strncmp|strchr)\s*\(/g, "a raw memory or string function clang may expand into plain loads: CU_SEH_MEMCPY or CU_SEH_MEMCMP, or a call through a pointer"],
    [/\b(?:_Interlocked\w*|__movs[bwdq]|__stos[bwdq]|_mm\d*_(?:mask_)?(?:load|store|stream)\w*)\s*\(/g, "an intrinsic that touches memory: call it from a function under #if defined(__clang__), reached through a pointer"],
    [/\b(?:rt::|re_engine::)?(?:FieldAddress|TypeOf)\s*\(/g, "FieldAddress or TypeOf, which read the object inline: RT_SEH_FIELD or RT_SEH_TYPE"],
];

const close = { "(": ")", "[": "]", "<": ">", "{": "}" };

// The index just past the bracket that closes the one at `i`.
function pastClose(s, i) {
    const open = s[i];
    let depth = 0;
    for (let k = i; k < s.length; k++) {
        if (s[k] === open) depth++;
        else if (s[k] === close[open]) {
            // `->` is not a closing angle bracket.
            if (open === "<" && s[k - 1] === "-") continue;
            if (--depth === 0) return k + 1;
        }
    }
    return s.length;
}

const skipBack = (s, i) => {
    while (i > 0 && /\s/.test(s[i - 1])) i--;
    return i;
};
const skipOn = (s, i) => {
    while (i < s.length && /\s/.test(s[i])) i++;
    return i;
};

// The index of the bracket that opens the one closing just before `i`.
function openOf(s, i) {
    const shut = s[i - 1];
    const open = shut === ")" ? "(" : "[";
    let depth = 0;
    for (let k = i - 1; k >= 0; k--) {
        if (s[k] === shut) depth++;
        else if (s[k] === open && --depth === 0) return k;
    }
    return 0;
}

// Whether a `*` at `star` is a dereference rather than a multiplication.
function unaryStar(s, star) {
    const b = skipBack(s, star);
    if (b === 0) return true;
    if (/[=(,;{}!?:&|+\-<>\[~%^/*]/.test(s[b - 1])) return true;
    // After the condition of an if, while, for or switch, a `*` starts the statement.
    if (s[b - 1] === ")") return /\b(?:if|while|for|switch)\s*$/.test(s.slice(0, openOf(s, b)));
    return /\b(?:return|case|throw|co_return|sizeof|else|do)$/.test(s.slice(Math.max(0, b - 9), b));
}

// Whether `i` sits inside the parentheses of sizeof, alignof, decltype or noexcept, where nothing
// is read.
function unevaluated(s, i) {
    let depth = 0;
    for (let k = i - 1; k >= 0; k--) {
        if (s[k] === ")") depth++;
        else if (s[k] === "(") {
            if (depth > 0) depth--;
            else if (/\b(?:sizeof|alignof|decltype|noexcept)\s*$/.test(s.slice(Math.max(0, k - 12), k))) return true;
        }
    }
    return false;
}

// The parentheses straight round `i`, as [open, past close], or null at the top level.
function enclosing(s, i) {
    let depth = 0;
    for (let k = i - 1; k >= 0; k--) {
        if (s[k] === ")") depth++;
        else if (s[k] === "(") {
            if (depth === 0) return [k, pastClose(s, k)];
            depth--;
        }
    }
    return null;
}

// The expression [start, end) taken out of any parentheses wrapped straight round it, then
// whether it is dereferenced: a unary `*` before it, `->` or `[` after it.
function dereferenced(s, start, end) {
    for (;;) {
        const b = skipBack(s, start);
        const a = skipOn(s, end);
        if (b > 0 && s[b - 1] === "(" && s[a] === ")") {
            start = b - 1;
            end = a + 1;
        } else break;
    }
    if (unevaluated(s, start)) return false;
    const b = skipBack(s, start);
    // Nothing multiplies by a pointer, so a `*` straight before a pointer cast dereferences it.
    if (b > 0 && s[b - 1] === "*") return true;
    const a = skipOn(s, end);
    if (s.startsWith("->", a) || s[a] === "[") {
        // `&cast(p)->f` and `&cast(p)[i]`, then only `.member` steps, take an address and read
        // nothing: CU_SEH_LOAD's own field form. A second `->` or `[` reads on the way. Nothing
        // ANDs a pointer either, so a lone `&` is the address-of, and `&&` is not.
        const addressOf = b > 0 && s[b - 1] === "&" && s[b - 2] !== "&";
        return !(addressOf && onlyMembersAfterFirstStep(s, a));
    }
    // `*(cast(p) + n)` and `*(n + cast(p))`: arithmetic on the cast, then a dereference of the sum.
    const before = b > 0 ? s[b - 1] : "";
    const arithmeticAfter = (s[a] === "+" || (s[a] === "-" && s[a + 1] !== ">")) && s[a + 1] !== s[a];
    const arithmeticBefore = (before === "+" || before === "-") && s[b - 2] !== before;
    if (arithmeticAfter || arithmeticBefore) {
        const round = enclosing(s, start);
        // A call's parentheses hold an argument; what the call returns is no read of the cast.
        if (round && !/[\w>\])]/.test(s[skipBack(s, round[0]) - 1] ?? "")) return dereferenced(s, round[0], round[1]);
    }
    return false;
}

// Whether the postfix chain starting at `a` (a `->name` or `[i]`) goes on with `.member` steps only.
function onlyMembersAfterFirstStep(s, a) {
    let i;
    if (s[a] === "[") i = pastClose(s, a);
    else {
        const m = s.slice(skipOn(s, a + 2)).match(/^[A-Za-z_]\w*/);
        if (!m) return false;
        i = skipOn(s, a + 2) + m[0].length;
    }
    for (;;) {
        const k = skipOn(s, i);
        if (s[k] === "." && /[A-Za-z_]/.test(s[skipOn(s, k + 1)] ?? "")) {
            const m = s.slice(skipOn(s, k + 1)).match(/^[A-Za-z_]\w*/);
            i = skipOn(s, k + 1) + m[0].length;
        } else return !(s.startsWith("->", k) || s[k] === "[" || s[k] === "(");
    }
}

// The end of a cast's operand: a primary expression and the postfix operators on it.
function operandEnd(s, i) {
    i = skipOn(s, i);
    if (s[i] === "(") i = pastClose(s, i);
    else {
        const m = s.slice(i).match(/^(?:::)?[A-Za-z_]\w*(?:\s*::\s*[A-Za-z_]\w*)*/);
        if (!m) return i;
        i += m[0].length;
    }
    for (;;) {
        const k = skipOn(s, i);
        if (s[k] === "(" || s[k] === "[") i = pastClose(s, k);
        else if (s.startsWith("->", k) || (s[k] === "." && /[A-Za-z_]/.test(s[skipOn(s, k + 1)] ?? ""))) {
            const m = s.slice(skipOn(s, k + (s[k] === "." ? 1 : 2))).match(/^[A-Za-z_]\w*/);
            if (!m) return i;
            i = skipOn(s, k + (s[k] === "." ? 1 : 2)) + m[0].length;
        } else return i;
    }
}

function castHits(body) {
    const hits = [];
    // C++ casts to a pointer type.
    for (const m of body.matchAll(/\b(?:reinterpret_cast|static_cast|const_cast)\s*</g)) {
        const lt = m.index + m[0].length - 1;
        const gt = pastClose(body, lt);
        if (!body.slice(lt, gt).includes("*")) continue;
        const paren = skipOn(body, gt);
        if (body[paren] !== "(") continue;
        if (dereferenced(body, m.index, pastClose(body, paren))) hits.push([m.index, "a dereferenced cast: CU_SEH_LOAD or CU_SEH_STORE"]);
    }
    // C-style casts to a pointer type, `(T*)p` and `(T* const*)p`.
    const cCast = /\(\s*(?:(?:const|volatile|struct|class|unsigned|signed)\s+)*[A-Za-z_][\w:]*(?:\s*<[^()]*?>)?(?:\s+(?:const|volatile|long|int|char|short))*\s*(?:\*\s*(?:(?:const|volatile)\s*)?)+\)/g;
    for (const m of body.matchAll(cCast)) {
        const after = skipOn(body, m.index + m[0].length);
        if (!/[A-Za-z_(:]/.test(body[after] ?? "")) continue;
        // `sizeof(T*)` and a call's parameter list are not casts.
        if (/\b(?:sizeof|alignof|decltype|typeid)\s*$/.test(body.slice(Math.max(0, m.index - 12), m.index))) continue;
        if (dereferenced(body, m.index, operandEnd(body, m.index + m[0].length))) hits.push([m.index, "a dereferenced C-style cast: CU_SEH_LOAD or CU_SEH_STORE"]);
    }
    return hits;
}

export function check(src, name) {
    if (!src.includes("__try")) return [];
    const normal = src.replace(/\r\n?/g, "\n");
    const raw = normal.split("\n");
    const text = clangView(blank(normal));
    const lineAt = (offset) => text.slice(0, offset).split("\n").length;
    const found = [];
    for (const m of text.matchAll(/\b__try\s*\{/g)) {
        const start = m.index + m[0].length - 1;
        const body = text.slice(start, pastClose(text, start));
        const hits = castHits(body);
        for (const [re, why] of builtins) for (const h of body.matchAll(re)) hits.push([h.index, why]);
        for (const [at, why] of hits) {
            const line = lineAt(start + at);
            if (/\/\/\s*seh-ok:/.test(raw[line - 1])) continue;
            found.push({ line, text: `${name}:${line}: ${why}\n    ${raw[line - 1].trim()}` });
        }
    }
    return found;
}

// ---- Self-test -------------------------------------------------------------------------------------

function selfTest() {
    const dir = path.join(root, "scripts", "fixtures", "seh-guard");
    const problems = [];
    for (const name of ["flagged.cpp", "clean.cpp"]) {
        const lf = readFileSync(path.join(dir, name), "utf8").replace(/\r\n?/g, "\n");
        const want = new Set(lf.split("\n").flatMap((l, i) => (/\/\/\s*want\b/.test(l) ? [i + 1] : [])));
        if (name === "flagged.cpp" && want.size < 10) problems.push(`${name} marks only ${want.size} lines // want`);
        for (const [ends, src] of [["LF", lf], ["CRLF", lf.replaceAll("\n", "\r\n")]]) {
            const got = new Set(check(src, name).map((f) => f.line));
            for (const l of want) if (!got.has(l)) problems.push(`${name} (${ends}): line ${l} is not found`);
            for (const l of got) if (!want.has(l)) problems.push(`${name} (${ends}): line ${l} is found but not marked // want`);
        }
    }
    if (problems.length) {
        console.error(`seh-guard-check: its self-test failed:\n  ${problems.join("\n  ")}`);
        process.exit(3);
    }
}

// ---- Run -------------------------------------------------------------------------------------------

selfTest();
const files = process.argv.length > 2 ? process.argv.slice(2).map((f) => path.resolve(f)) : compiled();
let guarded = 0;
const found = [];
for (const file of files) {
    const src = readFileSync(file, "utf8");
    if (/\b__try\b/.test(src)) guarded++;
    found.push(...check(src, path.relative(root, file)).map((f) => f.text));
}
if (!guarded) {
    console.error(`seh-guard-check: none of the ${files.length} files holds a __try, which cannot be right`);
    process.exit(2);
}
const unique = [...new Set(found)];
if (unique.length) {
    console.error(`seh-guard-check: ${unique.length} access${unique.length === 1 ? "" : "es"} in a __try the clang-cl build does not guard:\n`);
    console.error(unique.join("\n"));
    process.exit(1);
}
console.log(`seh-guard-check: self-test passed; the __try bodies in ${guarded} of ${files.length} files are clear`);
