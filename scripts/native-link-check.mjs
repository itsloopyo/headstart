// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Fails when anything in the native trees is compiled for whole-program optimisation (/GL,
// -flto) or linked with /LTCG. Either makes the linker generate code, which ccache cannot keep,
// and the two trees link about 200 DLLs and test programs against the same libraries: with
// cameraunlock-core's /GL and /LTCG on, a rebuild with every compile cached took 174 s on four
// jobs, and 33 s without (native/shared/CMakeLists.txt turns them off).
//
// It reads the statements of native/build/<arch>/CMakeFiles/impl-Release.ninja, which the
// build writes, so the trees must be built first. It checks itself before it reads them.
//
//   node scripts/native-link-check.mjs

import { existsSync, readFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), "..");

// The option words of a flags line. A quoted argument (a path with a space) is one word.
function words(flags) {
    return flags.match(/"[^"]*"|\S+/g) ?? [];
}

// /GL- and /LTCG:OFF turn them off. clang-cl takes -flto as it is or behind /clang:.
const COMPILE_FLAG = /^(?:[/-]GL|(?:\/clang:)?-flto(?:=.*)?)$/;
const LINK_FLAG = /^[/-]LTCG(?::(?!OFF$).*)?$/i;

// { compiles, links, found: [{ output, flag }] } for the text of an impl-<config>.ninja.
export function check(text) {
    const lines = text.split(/\r?\n/);
    const result = { compiles: 0, links: 0, found: [] };
    for (let n = 0; n < lines.length; n++) {
        const statement = lines[n].match(/^build (.+?): (?:C|CXX)_(?:(COMPILER)|[A-Z_]*LINKER)__/);
        if (!statement) continue;
        const compile = statement[2] !== undefined;
        if (compile) result.compiles++;
        else result.links++;
        // An option given as a library to link is passed to the linker with the libraries.
        const variables = compile ? ["FLAGS"] : ["LINK_FLAGS", "LINK_LIBRARIES"];
        const flag = compile ? COMPILE_FLAG : LINK_FLAG;
        for (let k = n + 1; k < lines.length && /^\s+\S/.test(lines[k]); k++) {
            const value = lines[k].match(/^\s+(\w+)\s*=\s*(.*)$/);
            if (!value || !variables.includes(value[1])) continue;
            for (const word of words(value[2])) {
                if (flag.test(word)) result.found.push({ output: statement[1], flag: word });
            }
        }
    }
    return result;
}

function selfTest() {
    const fixture = [
        "build a\\x.cpp.obj: CXX_COMPILER__a_unscanned_Release C$:\\src\\x.cpp || deps",
        "  FLAGS = /DWIN32 /O2 /GL /W3",
        "build a\\y.cpp.obj: CXX_COMPILER__a_unscanned_Release C$:\\src\\y.cpp",
        "  FLAGS = /O2 /GL- /GLX /Fo\"C:\\a b\\/GL\" -MT",
        "build a/z.c.obj: C_COMPILER__a_unscanned_Release /home/me/src/z.c",
        "  FLAGS = /O2 /imsvc \"/home/me/x win/crt/include\" -flto=thin",
        "build a/w.cpp.obj: CXX_COMPILER__a_unscanned_Release /home/me/src/w.cpp",
        "  FLAGS = /O2 /clang:-flto",
        "build a\\Release\\a.lib: CXX_STATIC_LIBRARY_LINKER__a_Release a\\x.cpp.obj",
        "  LINK_FLAGS = /machine:x64 /LTCG",
        "build a\\Release\\a.dll a\\Release\\a.lib: CXX_SHARED_LIBRARY_LINKER__a_Release a\\x.cpp.obj",
        "  FLAGS = /O2 /GL",
        "  LINK_FLAGS = /machine:x64 /INCREMENTAL:NO /MAP -ltcg:incremental",
        "build a/Release/t.exe: CXX_EXECUTABLE_LINKER__t_Release a/z.c.obj",
        "  LINK_FLAGS = /machine:x64 /libpath:\"/home/me/x win/LTCG\" /DEBUG /LTCG:OFF",
        "build a/Release/u.exe: CXX_EXECUTABLE_LINKER__u_Release a/z.c.obj",
        "  LINK_FLAGS = /machine:x64",
        "  LINK_LIBRARIES = a\\Release\\a.lib /LTCG kernel32.lib",
        "build all: phony a\\Release\\a.dll",
    ];
    const want = ["a\\x.cpp.obj /GL", "a/z.c.obj -flto=thin", "a/w.cpp.obj /clang:-flto", "a\\Release\\a.lib /LTCG", "a\\Release\\a.dll a\\Release\\a.lib -ltcg:incremental", "a/Release/u.exe /LTCG"];
    for (const eol of ["\n", "\r\n"]) {
        const got = check(fixture.join(eol));
        const had = got.found.map((f) => `${f.output} ${f.flag}`);
        if (got.compiles !== 4 || got.links !== 4 || had.join("\n") !== want.join("\n")) {
            console.error(`native-link-check: its own test failed with ${eol === "\n" ? "LF" : "CRLF"} line ends. ${got.compiles} compiles and ${got.links} links (4 and 4 expected), and it found:\n${had.join("\n")}\nwhere it should find:\n${want.join("\n")}`);
            process.exit(3);
        }
    }
}

selfTest();

let failed = false;
for (const arch of ["x64", "x86"]) {
    const ninja = path.join(root, "native", "build", arch, "CMakeFiles", "impl-Release.ninja");
    const shown = path.relative(root, ninja);
    if (!existsSync(ninja)) {
        console.error(`native-link-check: no ${arch} tree (${shown}); run pixi run native-build and pixi run native-x86-build first`);
        process.exit(2);
    }
    const got = check(readFileSync(ninja, "utf8"));
    if (!got.compiles || !got.links) {
        console.error(`native-link-check: ${shown} has ${got.compiles} compile and ${got.links} link statements that were recognised; it has changed shape`);
        process.exit(2);
    }
    for (const f of got.found) console.error(`native-link-check: ${arch}: ${f.output} has ${f.flag}`);
    if (got.found.length) {
        failed = true;
        console.error(`native-link-check: ${got.found.length} of the ${arch} tree's ${got.compiles} compiles and ${got.links} links ask for whole-program optimisation, so every link that takes them in generates code that no cache keeps. Turn it off where the target is made (for cameraunlock-core, CAMERAUNLOCK_LTCG in native/shared/CMakeLists.txt).`);
    } else {
        console.log(`native-link-check: ${arch}: ${got.compiles} compiles and ${got.links} links, none with /GL, -flto or /LTCG`);
    }
}
process.exit(failed ? 1 : 0);
