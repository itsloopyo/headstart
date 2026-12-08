// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "flow.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/heap_search.h>

#include "classes.h"
#include "game.h"

namespace uht::asobo::flow {
namespace {

namespace log = ::cameraunlock::logging;

// How far into the flow its stack is looked for, the most states the stack may
// hold, and how often the thread looks whether a search is asked for. A search
// reads all of the heap, so after one that found nothing the next waits
// kFirstWaitMs, doubling to kLongestWaitMs; the third in a row is logged.
constexpr std::uint32_t kFlowSpan = 0x800, kMostStates = 16;
constexpr auto kTick = std::chrono::milliseconds(250);
constexpr std::uint64_t kFirstWaitMs = 5000, kLongestWaitMs = 300000;
constexpr int kLoggedAfter = 3;
constexpr std::string_view kStatePrefix = ".?AVGlobalFlowStateClass_";

using classes::Plain;
using classes::Plausible;
using classes::PrimaryVtable;

}  // namespace

Flow::Flow(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti)
    : flowVtable_(PrimaryVtable(rtti, ".?AVCGlobalFlow_G@@")), drawNames_(image, rtti), searchNames_(image, rtti) {
    thread_ = std::thread([this] { Run(); });
}

std::string Flow::Missing() const {
    std::lock_guard<std::mutex> hold(lock_);
    return missing_;
}

std::string_view Flow::Top(std::uintptr_t flow, std::uint32_t at, classes::Names& names) const {
    const std::uint32_t count = game::Read<std::uint32_t>(flow + at - 4).value_or(0);
    const std::uintptr_t array = game::Read<std::uintptr_t>(flow + at).value_or(0);
    if (count == 0 || count > kMostStates || !Plausible(array)) return {};
    std::string_view top;
    for (std::uint32_t i = 0; i < count; ++i) {
        top = names.Of(game::Read<std::uintptr_t>(array + 8 * i).value_or(0));
        if (!top.starts_with(kStatePrefix)) return {};
    }
    return top;
}

bool Flow::Search() {
    const auto started = GetTickCount64();
    std::vector<std::uintptr_t> hits;
    const cameraunlock::memory::HeapSearch search =
        cameraunlock::memory::FindInPrivateMemory(game::At(flowVtable_), [&](std::uintptr_t at) { hits.push_back(at); });
    if (!search.pagesRead)
        throw std::runtime_error("the heap search read no pages (QueryWorkingSetEx failed on " + std::to_string(search.unread) +
                                 " runs of pages, last error " + std::to_string(search.lastError) + ")");
    if (search.unread)
        log::Line("flow: QueryWorkingSetEx failed on %zu runs of pages (last error %lu), which were not looked in", search.unread, search.lastError);
    const double read = search.pagesRead * 4096.0;
    std::uintptr_t found = 0;
    std::uint32_t at = 0;
    int flows = 0;
    for (const std::uintptr_t flow : hits)
        for (std::uint32_t a = 8; a < kFlowSpan; a += 8) {
            if (!Top(flow, a, searchNames_).empty()) {
                found = flow;
                at = a;
                ++flows;
                break;
            }
        }
    std::lock_guard<std::mutex> hold(lock_);
    if (flows == 1) {
        stack_ = at;
        flow_ = found;
        log::Line("flow: the game's CGlobalFlow_G found in %.0f MB of its heap in %llu ms, its state stack at +0x%X", read / 1048576.0,
                  GetTickCount64() - started, at);
        return true;
    }
    missing_ = hits.empty() ? (search.unread ? "no CGlobalFlow_G is in the parts of the game's heap that could be looked in yet"
                                             : "no CGlobalFlow_G is in the game's heap yet")
                            : std::to_string(flows) + " of the " + std::to_string(hits.size()) +
                                  " places that hold CGlobalFlow_G's vtable hold a stack of flow states, where one was expected";
    return false;
}

void Flow::Run() {
    try {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        std::uint64_t searched = 0, wait = 0;
        int failed = 0;
        for (;;) {
            if (searchAsked_ && !flow_ && GetTickCount64() - searched >= wait) {
                searched = GetTickCount64();
                searchAsked_ = false;
                if (Search()) {
                    failed = 0;
                    wait = 0;
                } else {
                    wait = wait ? (std::min)(wait * 2, kLongestWaitMs) : kFirstWaitMs;
                    if (++failed == kLoggedAfter) log::Line("flow: %d searches of the heap found no flow: %s", failed, Missing().c_str());
                }
            }
            std::this_thread::sleep_for(kTick);
        }
    } catch (const std::exception& e) {
        log::Line("FATAL: flow: the search for the game's flow stopped: %s", e.what());
    }
}

std::string_view Flow::Current() {
    const std::uintptr_t flow = flow_;
    if (flow && game::Read<std::uintptr_t>(flow).value_or(0) == game::At(flowVtable_)) {
        // The game pushes and pops its stack on its own thread, so a read can
        // land halfway through one: the state read last stands for that frame.
        const std::string_view top = Top(flow, stack_, drawNames_);
        if (!top.empty()) last_ = Plain(top);
        return last_;
    }
    if (flow) {
        std::lock_guard<std::mutex> hold(lock_);
        missing_ = "the game's flow went and is looked for again";
        flow_ = 0;
    }
    last_ = {};
    searchAsked_ = true;
    return {};
}

}  // namespace uht::asobo::flow
