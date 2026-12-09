// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Runs the backend's discovery with no game running, and writes what it logs
// to bedrock_scan.log and bedrock_scan_session.log in the current directory:
//   bedrock_scan <Minecraft.Windows.exe>
//   bedrock_scan <saved memory image> <the hex address it was loaded at>
// The exe is laid out at its section addresses; none of its code runs. The
// client's and the level's vtables, which the game hands the backend, are
// looked for here among every vtable in the image. The local server's, which
// decides whether a multiplayer world is remote, is not tried.

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "discovery/block_access.h"
#include "discovery/code_resolver.h"
#include "discovery/entity_access.h"
#include "discovery/game_rules.h"
#include "discovery/layout_resolver.h"
#include "discovery/session_access.h"

namespace {

using namespace uht::bedrock::discovery;
namespace log = cameraunlock::logging;

std::vector<unsigned char> ReadFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("cannot open ") + path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

const IMAGE_NT_HEADERS64& Headers(const std::vector<unsigned char>& bytes) {
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data());
    if (bytes.size() < 0x1000 || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0x800) {
        throw std::runtime_error("not an exe");
    }
    return *reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes.data() + dos->e_lfanew);
}

std::vector<unsigned char> LaidOut(const std::vector<unsigned char>& file) {
    const IMAGE_NT_HEADERS64& nt = Headers(file);
    std::vector<unsigned char> image(nt.OptionalHeader.SizeOfImage);
    std::memcpy(image.data(), file.data(), 0x1000);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(&nt);
    for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i, ++s) {
        const std::size_t n = s->SizeOfRawData < s->Misc.VirtualSize ? s->SizeOfRawData : s->Misc.VirtualSize;
        if (s->PointerToRawData + n > file.size() || s->VirtualAddress + n > image.size()) {
            throw std::runtime_error("a section runs past the file or the image");
        }
        std::memcpy(image.data() + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return image;
}

// Every run of pointers into .text in .rdata, by its first slot.
std::vector<const unsigned char*> Vtables(const ModuleImage& image) {
    std::vector<const unsigned char*> out;
    const unsigned char* const rdata = image.Base + image.RdataRva;
    bool inRun = false;
    for (std::size_t at = 0; at + 8 <= image.RdataSize; at += 8) {
        std::uint64_t target;
        std::memcpy(&target, rdata + at, sizeof(target));
        const std::uint64_t rva = target - image.Loaded;
        const bool code = rva >= image.TextRva && rva < std::uint64_t{image.TextRva} + image.TextSize;
        if (code && !inRun) out.push_back(rdata + at);
        inRun = code;
    }
    return out;
}

bool Session(const ModuleImage& image, const std::vector<RulesGetter>& rules, const HitEvidence& hits,
             const std::vector<CountRead>& counts) {
    // The log is closed while candidates are tried: each one that is not the
    // level says so.
    log::Close();
    const std::vector<const unsigned char*> vtables = Vtables(image);
    const unsigned char* clientAt = nullptr;
    const unsigned char* levelAt = nullptr;
    std::size_t clients = 0, levels = 0;
    ClientAccess client;
    for (const unsigned char* vtable : vtables) {
        ClientAccess tried;
        if (!ResolveClientAccess(image, vtable, tried)) continue;
        ++clients;
        clientAt = vtable;
        client = tried;
    }
    for (const unsigned char* vtable : vtables) {
        LevelAccess tried;
        if (clientAt == nullptr || !ResolveLevelAccess(image, vtable, client, rules, counts, tried)) continue;
        ++levels;
        levelAt = vtable;
    }
    log::Open(L"bedrock_scan_session.log");
    log::Line("session: %zu client vtables, %zu level vtables, of %zu", clients, levels, vtables.size());
    if (clientAt == nullptr || levelAt == nullptr) return false;
    log::Line("client vtable +0x%llX, level vtable +0x%llX", static_cast<unsigned long long>(clientAt - image.Base),
              static_cast<unsigned long long>(levelAt - image.Base));
    LevelAccess level;
    HitResultAccess hit;
    ResolveLevelAccess(image, levelAt, client, rules, counts, level);
    const bool picked = ResolveHitResult(image, levelAt, hits, hit);
    log::Line("hit result %s", picked ? "read" : "not read");
    return picked;
}

bool Scan(const ModuleImage& image) {
    ResolvedCode code;
    ResolvedLayout layout;
    if (!ResolveCode(image, code) || !ResolveLayout(image, code.CameraSetup, code.Lookup ? code.Lookup->Bytes : 0, layout)) return false;
    EntityAccess entities;
    ResolveEntityAccess(image, code.Lookup, entities);
    const HitEvidence hits = ResolveHitEvidence(image);
    BlockAccess blocks;
    const bool lean = ResolveBlockAccess(image, hits, blocks);
    const std::vector<RulesGetter> rules = ResolveGameRules(image);
    const std::vector<CountRead> counts = ResolveCountReads(image);
    const bool crosshair = code.HudCursorRender != 0 && code.UiBlit != 0 && code.CursorControlSize != 0;
    const bool collision = lean && entities.Walk && entities.BlockSourceBytes != 0;
    log::Line("crosshair %s, head turn %s, lean collision %s",
              crosshair ? "found" : "NOT FOUND",
              entities.HeadTurn() ? "found" : "NOT FOUND",
              collision ? "found" : "NOT FOUND");
    const bool session = Session(image, rules, hits, counts);
    return crosshair && entities.HeadTurn() && collision && session;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) {
        std::fprintf(stderr, "bedrock_scan <Minecraft.Windows.exe> | <memory image> <hex base>\n");
        return 2;
    }
    try {
        std::vector<unsigned char> bytes = ReadFile(argv[1]);
        std::uintptr_t loaded;
        if (argc == 3) {
            loaded = std::stoull(argv[2], nullptr, 16);
        } else {
            loaded = static_cast<std::uintptr_t>(Headers(bytes).OptionalHeader.ImageBase);
            bytes = LaidOut(bytes);
        }
        log::Open(L"bedrock_scan.log");
        ModuleImage image;
        if (!MapImage(bytes.data(), loaded, image)) throw std::runtime_error("the headers do not read");
        const bool ok = Scan(image);
        log::Line("scan: %s", ok ? "everything found" : "NOT everything was found");
        log::Close();
        return ok ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 2;
    }
}
