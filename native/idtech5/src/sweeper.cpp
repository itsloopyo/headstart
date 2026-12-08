// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>
#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "live_objects.h"

namespace uht::idt {
namespace {

namespace log = ::cameraunlock::logging;

// Regions are read a slice at a time; the game has allocations of hundreds of
// megabytes.
constexpr SIZE_T kSlice = 4u << 20;
constexpr auto kEvery = std::chrono::seconds(3);

std::mutex g_lock;
std::vector<LiveObject*> g_objects;

// One pass over resident private read-write memory for the vtables of the
// objects still wanted. Only exactly PAGE_READWRITE: the GL driver maps
// hundreds of megabytes write-combined, and uncached reads of it made the
// Wolfenstein mod's sweep take 7 to 10 seconds. Only pages in the working set:
// reading a demand-zero page gives it physical memory, which grew that mod's
// game by a gigabyte (wolfenstein-the-new-order-headtracking's notes
// "The singleton sweeps").
//
// The buffers are the sweeper thread's, kept while sweeps follow one another
// so each does not commit and zero 4 MB afresh, and let go once nothing is
// wanted.
struct Buffers {
    std::vector<std::uintptr_t> slice;
    std::vector<PSAPI_WORKING_SET_EX_INFORMATION> pages;
};

void Sweep(const std::vector<LiveObject*>& wanted, Buffers& buffers) {
    SIZE_T smallest = ~SIZE_T{0};
    for (LiveObject* o : wanted) smallest = std::min<SIZE_T>(smallest, o->GetShape().size);

    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const SIZE_T page = info.dwPageSize;
    std::vector<std::uintptr_t>& slice = buffers.slice;
    std::vector<PSAPI_WORKING_SET_EX_INFORMATION>& pages = buffers.pages;
    slice.resize(kSlice / sizeof(std::uintptr_t));
    pages.resize(kSlice / page);
    const auto own = reinterpret_cast<std::uintptr_t>(slice.data());

    std::vector<LiveObject*> left = wanted;
    auto at = reinterpret_cast<std::uintptr_t>(info.lpMinimumApplicationAddress);
    const auto limit = reinterpret_cast<std::uintptr_t>(info.lpMaximumApplicationAddress);
    while (at < limit && !left.empty()) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<LPCVOID>(at), &region, sizeof(region))) break;
        const auto base = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
        const std::uintptr_t next = base + region.RegionSize;
        const bool readable = region.State == MEM_COMMIT && region.Type == MEM_PRIVATE && region.Protect == PAGE_READWRITE;
        // An object lies inside one run of committed pages, so a run smaller
        // than the smallest class wanted cannot hold any of them.
        if (readable && region.RegionSize >= smallest) {
            for (SIZE_T done = 0; done < region.RegionSize && !left.empty(); done += kSlice) {
                const SIZE_T want = std::min<SIZE_T>(kSlice, region.RegionSize - done);
                const std::uintptr_t from = base + done;
                // The sweep's own buffer holds a copy of whatever it last read.
                if (from < own + kSlice && own < from + want) continue;
                const SIZE_T count = want / page;
                for (SIZE_T p = 0; p < count; ++p) pages[p].VirtualAddress = reinterpret_cast<PVOID>(from + p * page);
                if (!QueryWorkingSetEx(GetCurrentProcess(), pages.data(), static_cast<DWORD>(count * sizeof(pages[0])))) continue;
                for (SIZE_T first = 0; first < count && !left.empty();) {
                    if (!pages[first].VirtualAttributes.Valid) {
                        ++first;
                        continue;
                    }
                    SIZE_T last = first + 1;
                    while (last < count && pages[last].VirtualAttributes.Valid) ++last;
                    SIZE_T got = 0;
                    // A page decommitted since the query fails the read part
                    // way with `got` filled; that prefix is still good.
                    ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(from + first * page),
                                      slice.data() + first * page / sizeof(std::uintptr_t), (last - first) * page, &got);
                    const SIZE_T begin = first * page / sizeof(std::uintptr_t);
                    const SIZE_T end = begin + got / sizeof(std::uintptr_t);
                    for (SIZE_T i = begin; i < end && !left.empty(); ++i) {
                        for (auto it = left.begin(); it != left.end(); ++it) {
                            if (slice[i] != (*it)->GetShape().vtable) continue;
                            if ((*it)->Offer(from + i * sizeof(std::uintptr_t))) {
                                left.erase(it);
                                break;
                            }
                        }
                    }
                    first = last;
                }
            }
        }
        if (next <= at) break;
        at = next;
    }
}

void Run() {
    Buffers buffers;
    std::vector<LiveObject*> wanted;
    for (;;) {
        std::this_thread::sleep_for(kEvery);
        wanted.clear();
        {
            std::lock_guard<std::mutex> guard(g_lock);
            for (LiveObject* o : g_objects)
                if (o->Wanted()) wanted.push_back(o);
        }
        if (wanted.empty()) {
            buffers = {};
            continue;
        }
        Sweep(wanted, buffers);
    }
}

}  // namespace

LiveObject::LiveObject(const cameraunlock::memory::Memory& mem, Shape shape, Test adopt, Test keep)
    : mem_(mem), shape_(std::move(shape)), adopt_(std::move(adopt)), keep_(std::move(keep)) {
    std::lock_guard<std::mutex> guard(g_lock);
    g_objects.push_back(this);
}

LiveObject::~LiveObject() {
    std::lock_guard<std::mutex> guard(g_lock);
    g_objects.erase(std::remove(g_objects.begin(), g_objects.end(), this), g_objects.end());
}

bool LiveObject::Offer(std::uintptr_t object) {
    if (!HasShape(mem_, shape_, object) || (adopt_ && !adopt_(object))) return false;
    found_.store(object);
    log::Line("objects: %s at 0x%llx", shape_.cls.c_str(), static_cast<unsigned long long>(object));
    return true;
}

std::uintptr_t LiveObject::Get() {
    wanted_.store(true, std::memory_order_relaxed);
    std::uintptr_t object = found_.load();
    if (!object) return 0;
    if (HasShape(mem_, shape_, object) && (!keep_ || keep_(object))) return object;
    if (found_.compare_exchange_strong(object, 0))
        log::Line("objects: %s at 0x%llx is gone, looking again", shape_.cls.c_str(), static_cast<unsigned long long>(object));
    return 0;
}

void StartSweeper() {
    static std::once_flag started;
    std::call_once(started, [] { std::thread(Run).detach(); });
}

}  // namespace uht::idt
