// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile_shared.h"

#include "anticheat_guard.h"
#include "paths.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cwchar>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>

#pragma comment(lib, "version.lib")

namespace uht::profile {

Reader::Reader(const std::string& text, std::string source) : source_(std::move(source)) {
    try {
        doc_ = toml::parse(text, source_);
    } catch (const toml::parse_error& e) {
        std::ostringstream os;
        os << e.description() << " at line " << e.source().begin.line;
        Fail(os.str());
    }
    Track(doc_, "the file");
    if (Integer(doc_, "schema") != 1) Fail("schema must be 1");
}

void Reader::Fail(const std::string& what) const { throw std::runtime_error("profile " + source_ + ": " + what); }

void Reader::Track(const toml::table& t, std::string where) { tables_.emplace_back(&t, std::move(where)); }

const toml::node* Reader::Node(const toml::table& t, const char* key) {
    read_.emplace(&t, key);
    return t.get(key);
}

const toml::table* Reader::Section(const char* name) {
    const toml::node* node = Node(doc_, name);
    if (!node) return nullptr;
    const toml::table* t = node->as_table();
    if (!t) Fail(std::string(name) + " must be a table, [" + name + "]");
    Track(*t, "[" + std::string(name) + "]");
    return t;
}

const toml::table* Reader::Table(const toml::table& t, const char* key, const std::string& where) {
    const toml::node* node = Node(t, key);
    if (!node) return nullptr;
    const toml::table* table = node->as_table();
    if (!table) Fail(where + " must be a table");
    Track(*table, where);
    return table;
}

std::vector<const toml::table*> Reader::List(const char* name) {
    std::vector<const toml::table*> out;
    const toml::node* node = Node(doc_, name);
    if (!node) return out;
    const toml::array* list = node->as_array();
    if (!list) Fail(std::string(name) + " must be an array of tables, [[" + name + "]]");
    for (const toml::node& n : *list) {
        const toml::table* t = n.as_table();
        if (!t) Fail(std::string(name) + " must be an array of tables, [[" + name + "]]");
        Track(*t, "[[" + std::string(name) + "]]");
        out.push_back(t);
    }
    return out;
}

std::optional<std::string> Reader::String(const toml::table& t, const char* key) {
    const toml::node* node = Node(t, key);
    if (!node) return std::nullopt;
    const auto v = node->value<std::string>();
    if (!v) Fail(std::string(key) + " must be a string");
    return v;
}

std::optional<bool> Reader::Bool(const toml::table& t, const char* key) {
    const toml::node* node = Node(t, key);
    if (!node) return std::nullopt;
    if (!node->is_boolean()) Fail(std::string(key) + " must be true or false");
    return node->value<bool>();
}

std::optional<double> Reader::Number(const toml::table& t, const char* key) {
    const toml::node* node = Node(t, key);
    if (!node) return std::nullopt;
    if (!node->is_number()) Fail(std::string(key) + " must be a number");
    return node->value<double>();
}

std::optional<std::int64_t> Reader::Integer(const toml::table& t, const char* key) {
    const toml::node* node = Node(t, key);
    if (!node) return std::nullopt;
    if (!node->is_integer()) Fail(std::string(key) + " must be a whole number");
    return node->value<std::int64_t>();
}

std::vector<std::string> Reader::Strings(const toml::table& t, const char* key, bool allowOne) {
    std::vector<std::string> out;
    const toml::node* node = Node(t, key);
    if (!node) return out;
    if (allowOne && node->is_string()) {
        out.push_back(*node->value<std::string>());
        return out;
    }
    const toml::array* array = node->as_array();
    if (!array) Fail(std::string(key) + " must be a list of names");
    for (const toml::node& n : *array) {
        const auto s = n.value<std::string>();
        if (!s) Fail(std::string(key) + " must be a list of names");
        out.push_back(*s);
    }
    return out;
}

void Reader::Finish() const {
    for (const auto& [table, where] : tables_)
        for (const auto& [key, node] : *table)
            if (!read_.count({table, std::string(key.str())})) Fail(where + " has no key '" + std::string(key.str()) + "'");
}

namespace {
std::string Trimmed(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t");
    return a == std::string::npos ? std::string{} : s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

// "backend: <file>: <how>", with a file name free of blanks and a how.
bool BackendDeclarationValid(const std::string& value) {
    if (value.rfind("backend:", 0) != 0) return false;
    const std::string rest = value.substr(8);
    const std::size_t colon = rest.find(':');
    if (colon == std::string::npos) return false;
    const std::string file = Trimmed(rest.substr(0, colon));
    return !file.empty() && file.find_first_of(" \t") == std::string::npos && !Trimmed(rest.substr(colon + 1)).empty();
}
}  // namespace

bool CrosshairDeclarationValid(const std::string& value) {
    if (value.rfind("none:", 0) == 0) return !Trimmed(value.substr(5)).empty();
    return BackendDeclarationValid(value);
}

bool WeaponDeclarationValid(const std::string& value) {
    for (const char* form : {"none:", "world:"}) {
        const std::size_t n = std::char_traits<char>::length(form);
        if (value.rfind(form, 0) == 0) return !Trimmed(value.substr(n)).empty();
    }
    return BackendDeclarationValid(value);
}

bool CullingDeclarationValid(const std::string& value) {
    if (value.rfind("unproven:", 0) == 0) return !Trimmed(value.substr(9)).empty();
    if (value.rfind("proven:", 0) == 0) {
        std::string lower = value.substr(7);
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (const char* word : {"yaw", "pitch", "60", "45"})
            if (lower.find(word) == std::string::npos) return false;
        return true;
    }
    return BackendDeclarationValid(value);
}

std::string AntiCheatProblem(const std::vector<std::string>& names) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        bool known = false;
        for (const char* k : kAntiCheats) known = known || names[i] == k;
        if (!known) {
            std::string all;
            for (const char* k : kAntiCheats) all += (all.empty() ? "" : ", ") + std::string(k);
            return "[game] anticheat '" + names[i] + "' is not one of " + all + " (an empty list is none)";
        }
        for (std::size_t j = 0; j < i; ++j)
            if (names[j] == names[i]) return "[game] anticheat names '" + names[i] + "' twice";
    }
    return {};
}

std::optional<StartWithoutAntiCheat> ReadStartWithoutAntiCheat(Reader& r, const toml::table& game) {
    const toml::table* t = r.Table(game, "no_anticheat", "[game.no_anticheat]");
    if (!t) return std::nullopt;
    // Headstart's Play reads these.
    for (const char* key : {"args", "dir", "evidence", "online"}) r.Node(*t, key);
    const auto name = [&](const char* key) {
        const auto path = r.String(*t, key);
        if (!path || path->empty()) r.Fail(std::string("[game.no_anticheat] needs ") + key);
        const std::size_t cut = path->find_last_of("\\/");
        std::string file = cut == std::string::npos ? *path : path->substr(cut + 1);
        if (file.empty()) r.Fail(std::string("[game.no_anticheat] ") + key + " must name a file, not a folder");
        return file;
    };
    StartWithoutAntiCheat s;
    s.exe = name("exe");
    s.skips = name("skips");
    return s;
}

AntiCheat ReadAntiCheat(Reader& r, const toml::table& game) {
    constexpr const char* kStartNeedsRefused = "[game.no_anticheat] is for a game whose [game] anticheat names eac or battleye";
    std::optional<StartWithoutAntiCheat> start = ReadStartWithoutAntiCheat(r, game);
    if (!game.contains("anticheat")) {
        if (start) r.Fail(kStartNeedsRefused);
        return std::nullopt;
    }
    AntiCheat out = r.Strings(game, "anticheat");
    if (const std::string problem = AntiCheatProblem(*out); !problem.empty()) r.Fail(problem);
    if (start && RefusedAntiCheat(out).empty()) r.Fail(kStartNeedsRefused);
    out.start = std::move(start);
    return out;
}

std::string RefusedAntiCheat(const AntiCheat& anticheat) {
    if (!anticheat) return {};
    for (const std::string& name : *anticheat) {
        const char* named = name == "eac" ? "Easy Anti-Cheat" : name == "battleye" ? "BattlEye" : nullptr;
        if (named)
            return std::string("[game] anticheat says the game has ") + named +
                   ", and head tracking never runs in a game with Easy Anti-Cheat or BattlEye";
    }
    return {};
}

void RefuseAntiCheat(const AntiCheat& anticheat, const std::string& source) {
    const std::string why = RefusedAntiCheat(anticheat);
    if (anticheat::StartedWithout() && (why.empty() || !anticheat.start))
        throw std::runtime_error("profile " + source +
                                 ": HeadStart's Play started this game without its anti-cheat, and this profile names no such start, "
                                 "so the backend does not run in it");
    if (why.empty()) return;
    if (!anticheat.start) throw std::runtime_error("profile " + source + ": " + why);
    if (const std::string guard = anticheat::Arm(anticheat.start->exe, anticheat.start->skips); !guard.empty())
        throw std::runtime_error("profile " + source + ": [game] anticheat says the game has anti-cheat, and " + guard);
}

bool ReadPvp(Reader& r, const toml::table& gate) { return r.Bool(gate, "pvp").value_or(false); }

std::string ReadAdsAbsent(Reader& r, bool hasAds) {
    const toml::table* t = r.Section("absent");
    if (!t) return {};
    const auto why = r.String(*t, "ads");
    if (!why) return {};
    if (Trimmed(*why).empty()) r.Fail("[absent] ads must say what the game does not have");
    if (hasAds) r.Fail("[absent] ads says the game has no sights, and the profile has [ads]");
    return *why;
}

std::string ReadKeepGameFov(Reader& r, const char* engine, DrawsGameFov draws) {
    const toml::table* t = r.Section("view");
    if (!t) return {};
    const auto why = r.String(*t, "keep_game_fov");
    if (!why) return {};
    if (std::all_of(why->begin(), why->end(), [](unsigned char c) { return std::isspace(c) != 0; }))
        r.Fail("[view] keep_game_fov must say why the game's own field of view is kept");
    if (draws == DrawsGameFov::No)
        r.Fail(std::string("[view] keep_game_fov: the ") + engine +
               " backend never draws GameFov, so the game keeps its own field of view already; take the key out");
    return *why;
}

void ReadGame(Reader& r, const char* engine, std::string& name, std::vector<std::string>& exes, std::string& product,
              std::vector<std::string>& files, AntiCheat& anticheat) {
    const toml::table* game = r.Section("game");
    if (!game) return;
    anticheat = ReadAntiCheat(r, *game);
    name = r.String(*game, "name").value_or(std::string{});
    if (const auto exe = r.String(*game, "exe")) exes.push_back(*exe);
    for (std::string& also : r.Strings(*game, "also_exe")) exes.push_back(std::move(also));
    product = r.String(*game, "product").value_or(std::string{});
    files = r.Strings(*game, "files");
    for (const std::string& f : files)
        if (!detail::FilesPathValid(f))
            r.Fail("[game] files entry '" + f +
                   "' is not a path from the executable's folder (names separated by /, with any '..' first)");
    // [game] crosshair says what becomes of a crosshair no [reticle] places; Headstart's tests
    // read it (crates/headstart-core/src/catalog.rs parse_crosshair), the backend checks its form.
    if (const auto c = r.String(*game, "crosshair"); c && !CrosshairDeclarationValid(*c))
        r.Fail(std::string("[game] crosshair must be ") + kCrosshairForm + ", not \"" + *c + "\"");
    // [game] culling says how nothing the head turns to is culled; Headstart's tests read it
    // (crates/headstart-core/src/catalog.rs parse_culling), the backend checks its form.
    if (const auto c = r.String(*game, "culling"); c && !CullingDeclarationValid(*c))
        r.Fail(std::string("[game] culling must be ") + kCullingForm + ", not \"" + *c + "\"");
    // [game] weapon says how the held gun and arms are drawn; Headstart's tests read it
    // (crates/headstart-core/src/catalog.rs parse_weapon), the backend checks its form.
    if (const auto w = r.String(*game, "weapon"); w && !WeaponDeclarationValid(*w))
        r.Fail(std::string("[game] weapon must be ") + kWeaponForm + ", not \"" + *w + "\"");
    // [game] prerelease says what is still wrong with the profile; Headstart parks the game in a
    // release build (crates/headstart-core/src/profiled.rs parked), the backend checks its form.
    if (const auto p = r.String(*game, "prerelease"); p && p->find_first_not_of(" \t\r\n") == std::string::npos)
        r.Fail("[game] prerelease must say what is still wrong with the profile");
    // The store ids, gamesdb and [game.direct_start] are Headstart's, for starting the game and
    // finding its box art, local_players is Headstart's account of the players on one PC
    // (crates/headstart-core/src/catalog/declaration.rs), seated keeps the height a player sets for VR from the game, seen_in has the Games page list the game with 3D or
    // VR on, stereo_args is what Play starts it with then, and online_warning, online_advice and online_mode are the warning
    // Headstart shows before it loads (src-tauri/src/online.rs); no backend has a use for them,
    // and Headstart checks the table's keys.
    for (const char* key : {"steam", "epic", "gog", "microsoft", "ubisoft", "gamesdb", "direct_start", "local_players", "seated", "seen_in", "stereo_args", "steam_flat_option", "online_warning", "online_advice", "online_mode"})
        r.Node(*game, key);
    if (const auto e = r.String(*game, "engine"); e && *e != engine)
        r.Fail("[game] engine is " + *e + ", and this is the " + engine + " backend");
}

void ReadSharedNoPath(Reader& r, const char* engine, const std::string& refusal, Shared<NoPath>& p, DrawsGameFov draws) {
    const auto refuse = [&refusal](const std::string& text) -> NoPath {
        throw std::invalid_argument("'" + text + "' is a path into the game, and " + refusal);
    };
    ReadShared(r, engine, PathRules<NoPath>{refuse, refuse}, p, draws);
}

void ReadPosition(Reader& r, Position& out) {
    const toml::table* t = r.Section("position");
    if (!t) return;
    const std::string basis = r.String(*t, "basis").value_or(std::string("horizon"));
    if (basis != "horizon" && basis != "view") r.Fail("[position] basis must be horizon or view, not " + basis);
    out.horizon = basis == "horizon";
}

void ReadHotkeys(Reader& r, Hotkeys& out) {
    const toml::table* t = r.Section("hotkeys");
    if (!t) return;
    out.toggle = r.String(*t, "toggle").value_or(std::string{});
    out.cycleTrackingMode = r.String(*t, "cycle_tracking_mode").value_or(std::string{});
    out.yawMode = r.String(*t, "yaw_mode").value_or(std::string{});
    out.aimMode = r.String(*t, "aim_mode").value_or(std::string{});
}

std::array<double, 3> ReadEyeOffsetM(Reader& r, const toml::table& t) {
    std::array<double, 3> out{0, 0, 0};
    const toml::node* o = r.Node(t, "eye_offset_m");
    if (!o) return out;
    const toml::array* a = o->as_array();
    if (!a || a->size() != 3) r.Fail("[first_person] eye_offset_m must be [right, up, ahead] in metres");
    for (std::size_t i = 0; i < 3; ++i) {
        const std::optional<double> v = (*a)[i].value<double>();
        if (!v || !std::isfinite(*v) || std::fabs(*v) > 1.0) r.Fail("[first_person] eye_offset_m must be [right, up, ahead] in metres, each within 1");
        out[i] = *v;
    }
    return out;
}

void ReadCollision(Reader& r, const toml::table& t, CollisionShared& out) {
    out.enabled = r.Bool(t, "enabled").value_or(out.enabled);
    out.radiusCm = r.Number(t, "radius_cm").value_or(out.radiusCm);
    if (!(out.radiusCm > 0)) r.Fail("[collision] radius_cm must be above 0");
}

void ReadReticle(Reader& r, const toml::table& t, ReticleShared& out) {
    const double metres = r.Number(t, "distance_m").value_or(out.distanceCm / 100.0);
    if (!(metres > 0)) r.Fail("[reticle] distance_m must be above 0");
    out.distanceCm = metres * 100.0;
}

std::string Narrow(const std::wstring& w) { return paths::Utf8(w); }

std::string EngineDefaultsSource(const std::wstring& dir, const std::wstring& exeName) {
    std::wstring stem = exeName;
    if (const std::size_t dot = stem.find_last_of(L'.'); dot != std::wstring::npos) stem.resize(dot);
    return "engine defaults (no " + Narrow(dir + L"\\" + stem + L".toml") + ", and no profile names " + Narrow(exeName) + ")";
}

namespace detail {

std::string ReadFile(const std::wstring& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("profile " + Narrow(path) + ": cannot be opened");
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::vector<std::wstring> ProfileFiles(const std::wstring& dir) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW((dir + L"\\*.toml").c_str(), &found);
    // Only a folder with no profile in it reads as no profiles: one that could not be listed
    // would otherwise put a game whose profile names its anti-cheat on engine defaults.
    const auto fail = [&](DWORD error) {
        throw std::runtime_error("profiles in " + Narrow(dir) + " could not be listed (Windows error " + std::to_string(error) + ")");
    };
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) fail(error);
        return out;
    }
    do out.push_back(dir + L"\\" + found.cFileName);
    while (FindNextFileW(search, &found));
    const DWORD ended = GetLastError();
    FindClose(search);
    if (ended != ERROR_NO_MORE_FILES) fail(ended);
    return out;
}

namespace {

std::vector<std::string> SplitFilesPath(const std::string& path) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= path.size(); ++i)
        if (i == path.size() || path[i] == '/' || path[i] == '\\') {
            parts.push_back(path.substr(start, i - start));
            start = i + 1;
        }
    return parts;
}

// Case-insensitive, '*' for any run and '?' for one character, as Headstart's glob.
bool Glob(const wchar_t* pattern, const wchar_t* name) {
    if (!*pattern) return !*name;
    if (*pattern == L'*') return Glob(pattern + 1, name) || (*name && Glob(pattern, name + 1));
    if (!*name) return false;
    if (*pattern != L'?' && towlower(*pattern) != towlower(*name)) return false;
    return Glob(pattern + 1, name + 1);
}

std::wstring Widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

bool PathUnder(const std::wstring& dir, const std::vector<std::wstring>& names, std::size_t at) {
    WIN32_FIND_DATAW found{};
    const HANDLE first = FindFirstFileW((dir + L"\\*").c_str(), &found);
    if (first == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return false;
        // A folder that cannot be listed is not one the file is missing from.
        throw std::runtime_error("the folder " + Narrow(dir) + " cannot be listed (error " + std::to_string(error) + ")");
    }
    // Closed however the walk ends, a throw from a folder below included.
    const std::unique_ptr<void, decltype(&FindClose)> search(first, &FindClose);
    bool hit = false;
    bool more = true;
    do {
        const std::wstring entry = found.cFileName;
        if (entry == L"." || entry == L".." || !Glob(names[at].c_str(), entry.c_str())) continue;
        if (at + 1 == names.size()) hit = true;
        else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) hit = PathUnder(dir + L"\\" + entry, names, at + 1);
    } while (!hit && (more = FindNextFileW(search.get(), &found) != 0));
    const DWORD error = more ? ERROR_SUCCESS : GetLastError();
    if (!more && error != ERROR_NO_MORE_FILES)
        throw std::runtime_error("the folder " + Narrow(dir) + " could not be listed to its end (error " + std::to_string(error) + ")");
    return hit;
}

}  // namespace

bool FilesPathValid(const std::string& path) {
    const std::vector<std::string> parts = SplitFilesPath(path);
    std::size_t ups = 0;
    while (ups < parts.size() && parts[ups] == "..") ++ups;
    if (ups == parts.size()) return false;
    for (std::size_t i = ups; i < parts.size(); ++i)
        if (parts[i].empty() || parts[i] == "." || parts[i] == ".." || parts[i].find(':') != std::string::npos) return false;
    return true;
}

bool FileBeside(const std::wstring& exeDir, const std::string& path) {
    const std::vector<std::string> parts = SplitFilesPath(path);
    std::wstring dir = exeDir;
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
    std::size_t at = 0;
    for (; parts[at] == ".."; ++at) {
        const std::size_t slash = dir.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return false;
        dir.resize(slash);
    }
    std::vector<std::wstring> names;
    for (; at < parts.size(); ++at) names.push_back(Widen(parts[at]));
    return PathUnder(dir, names, 0);
}

bool ExeMatches(const std::string& pattern, const std::wstring& exeName) {
    return Glob(Widen(pattern).c_str(), exeName.c_str());
}

}  // namespace detail

bool ProductAndFilesHold(const std::string& product, const std::vector<std::string>& files,
                         std::optional<ExeFacts>& facts, const std::function<ExeFacts()>& exe) {
    if (product.empty() && files.empty()) return true;
    if (!facts) facts = exe();
    if (!product.empty() && _stricmp(product.c_str(), facts->product.c_str()) != 0) return false;
    for (const std::string& f : files)
        if (!detail::FileBeside(facts->directory, f)) return false;
    return true;
}

namespace {

std::wstring RunningExePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0) throw std::runtime_error("the executable's path does not read (" + std::to_string(GetLastError()) + ")");
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

}  // namespace

namespace detail {

std::string ModuleProductName(const void* module) {
    const HMODULE exe = static_cast<HMODULE>(const_cast<void*>(module));
    // RT_VERSION's number, wide whether or not the backend defines UNICODE (native/re does not).
    const HRSRC found = FindResourceW(exe, MAKEINTRESOURCEW(VS_VERSION_INFO), MAKEINTRESOURCEW(16));
    if (!found) {
        const DWORD error = GetLastError();
        if (error == ERROR_RESOURCE_TYPE_NOT_FOUND || error == ERROR_RESOURCE_NAME_NOT_FOUND || error == ERROR_RESOURCE_DATA_NOT_FOUND)
            return {};
        throw std::runtime_error("the module's version resource is not found (" + std::to_string(error) + ")");
    }
    const HGLOBAL loaded = LoadResource(exe, found);
    const DWORD size = SizeofResource(exe, found);
    const void* bytes = loaded ? LockResource(loaded) : nullptr;
    if (!bytes || !size)
        throw std::runtime_error("the module's version resource does not load (" + std::to_string(GetLastError()) + ")");
    // GetFileVersionInfoW leaves as much room again after the resource, which VerQueryValue
    // may write converted copies of its strings into; this buffer is laid out the same.
    std::vector<std::uint8_t> info(static_cast<std::size_t>(size) * 2);
    std::memcpy(info.data(), bytes, size);
    struct Translation {
        WORD language, codePage;
    };
    Translation* tr = nullptr;
    UINT trLen = 0;
    // Headstart reads US English, Unicode, when the resource lists no translation.
    Translation pick{0x0409, 0x04B0};
    if (VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&tr), &trLen) &&
        trLen >= sizeof(Translation))
        pick = *tr;
    wchar_t key[64];
    swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\ProductName", pick.language, pick.codePage);
    wchar_t* value = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(info.data(), key, reinterpret_cast<void**>(&value), &len) || !len) return {};
    const std::wstring text(value, wcsnlen(value, len));
    const std::size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return {};
    return Narrow(text.substr(first, text.find_last_not_of(L" \t\r\n") - first + 1));
}

}  // namespace detail

ExeFacts RunningExe() {
    const std::wstring path = RunningExePath();
    ExeFacts facts;
    facts.directory = path.substr(0, path.find_last_of(L"\\/"));
    facts.product = detail::ModuleProductName(GetModuleHandleW(nullptr));
    return facts;
}

void ReadLightMultiplier(Reader& r, const toml::table& t, std::optional<double>& out) {
    const auto m = r.Number(t, "multiplier");
    if (!m) return;
    if (!(*m >= 0) || *m > 5) r.Fail("[[follow]] multiplier must be 0 to 5, as LightMultiplier is");
    if (out && *out != *m) r.Fail("every [[follow]] multiplier is the game's one LightMultiplier default, so they must agree");
    out = m;
}

GameDefaults Defaults(const Hotkeys& keys, std::optional<double> lightMultiplier) {
    GameDefaults d;
    d.toggleKey = keys.toggle;
    d.cycleTrackingModeKey = keys.cycleTrackingMode;
    d.yawModeKey = keys.yawMode;
    d.aimModeKey = keys.aimMode;
    d.lightMultiplier = lightMultiplier;
    return d;
}

}  // namespace uht::profile
