// Guest buffers for a GPU without sparse buffers or buffer device addresses (the Xbox Series consoles
// through Mesa Dozen). Adapted from Cosmo/gow3_xbox, xbox/graphics/dense_buffers.cpp
// (https://github.com/Cosmo/gow3_xbox, Devran Cosmo Uenal, GPL-2.0).
//
// The desktop renderer reserves one sparse buffer per 4 GiB of guest addresses and backs the parts in
// use. Here an arena is an ordinary buffer over one or more 16 MiB pages of guest addresses, created
// when first needed. A request across two arenas makes one bigger arena and copies both into it.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef GOW3_UWP
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <list>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <thread>
#include "gow3_stage_time.h"
#include "common/thread.h"
#include "gow3_toggles.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

extern "C" uint64_t runtime_memory_app_free(void); // src/runtime_memory.c
extern "C" void runtime_memory_need(uint64_t bytes); // uwp/guest_swap.inc
extern "C" uint64_t runtime_memory_page_out(uint64_t bytes);
extern "C" void runtime_memory_want_free(uint64_t bytes);

namespace VideoCore {

/// Gives the memory of guest buffers the GPU is done with back to the system, on a thread of its own:
/// the call can take long (28 Dec 2026: seconds each while the whole console was stalling, half of the
/// draw recording thread's time).
class ArenaFreer {
public:
    static ArenaFreer& Get() {
        static auto* freer = new ArenaFreer; // never destroyed: its thread runs until the process ends
        return *freer;
    }
    void Add(std::list<Buffer>& from, std::list<Buffer>::iterator arena) {
        {
            std::scoped_lock lock{mutex};
            waiting.splice(waiting.end(), from, arena);
        }
        added.notify_one();
    }
    /// Returns once everything handed over is freed.
    void Finish() {
        std::unique_lock lock{mutex};
        idle.wait(lock, [this] { return waiting.empty() && !busy; });
    }

private:
    ArenaFreer() {
        std::thread{[this] { Run(); }}.detach();
    }
    void Run() {
        Common::SetCurrentThreadName("gow3:ArenaFree");
        std::unique_lock lock{mutex};
        while (true) {
            added.wait(lock, [this] { return !waiting.empty(); });
            std::list<Buffer> arenas;
            arenas.splice(arenas.end(), waiting, waiting.begin());
            busy = true;
            lock.unlock();
            const auto start = std::chrono::steady_clock::now();
            const u64 size = arenas.front().size_bytes;
            arenas.clear();
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (ms >= 100.0) {
                std::printf("GPU: giving %llu MiB back took %.0f ms\n",
                            static_cast<unsigned long long>(size >> 20), ms);
            }
            lock.lock();
            busy = false;
            idle.notify_all();
        }
    }

    std::mutex mutex;
    std::condition_variable added, idle;
    std::list<Buffer> waiting;
    bool busy = false;
};

/// The page table covers the first 128 GiB (16 MiB of GPU memory): the runtime places game memory
/// upward from 64 GiB. Shaders read zero beyond it; EnsureDenseResident reports that once.
static constexpr u64 DmaTableBits = 37;

void BufferCache::InitializeDenseBuffers() {
    block_shift = 16;
    block_size = 1u << block_shift;
    blocks_per_arena_page = arena_page_size / block_size;
    blocks_per_arena_page_shift = arena_page_bits - block_shift;
    const u64 pages = u64{1} << (DmaTableBits - block_shift);
    dense_last_use.resize(address_space.size());
    for (u32 slot = Shader::NUM_DMA_BUFFERS; slot-- > 0;) {
        dense_free_slots.push_back(slot);
    }
    fault_manager = std::make_unique<FaultManager>(instance, scheduler, *this, block_shift, pages);
    bda_pagetable_buffer = std::make_unique<Buffer>(instance, 0, pages * sizeof(u64),
                                                    MemoryType::DeviceLocal, "Guest Page Table");
    runtime.FillBuffer(bda_pagetable_buffer.get(), 0, pages * sizeof(u64), 0);
    null_buffer = std::make_unique<Buffer>(instance, 0, 64_KB, MemoryType::DeviceLocal, "Zero Buffer");
    runtime.FillBuffer(null_buffer.get(), 0, 64_KB, 0);
    std::printf("GPU: guest buffers are ordinary buffers over %llu MiB pages, %u reachable by address\n",
                static_cast<unsigned long long>(arena_page_size >> 20), Shader::NUM_DMA_BUFFERS);
}

std::array<vk::DescriptorBufferInfo, Shader::NUM_DMA_BUFFERS> BufferCache::GetDmaViews() const {
    std::array<vk::DescriptorBufferInfo, Shader::NUM_DMA_BUFFERS> views;
    for (u32 i = 0; i < views.size(); ++i) {
        const auto& view = dense_views[i];
        views[i] = view.arena
                       ? vk::DescriptorBufferInfo{view.arena->Handle(), view.offset, arena_page_size}
                       : vk::DescriptorBufferInfo{null_buffer->Handle(), 0, null_buffer->SizeBytes()};
    }
    return views;
}

namespace {
/// GOW3_EARLY_ROOM=0: guest buffers grow, leave and make room as before 0.3.77.
bool EarlyRoom() {
    static const bool on = [] {
        const char* env = std::getenv("GOW3_EARLY_ROOM");
        return !(env && env[0] == '0');
    }();
    return on;
}
/// What stays free beside a new guest buffer. Shader compiles take what is left at any moment, and end the
/// game when nothing is: less of it only while there are none.
u64 RoomBeside(u64 size) {
    const bool compiling = !EarlyRoom() || Gow3Stats::pipelines_building.load(std::memory_order_relaxed) > 0 ||
                           Gow3Stats::NowMs() - Gow3Stats::pipeline_built_at.load(std::memory_order_relaxed) < 3000;
    return size >= 32_MB ? (compiling ? 192_MB : 112_MB) : (compiling ? 128_MB : 96_MB);
}
} // namespace

const Buffer* BufferCache::GetDenseArena(u64 first_block, u64 last_block, u32 line) {
    u64 first_page = first_block >> blocks_per_arena_page_shift;
    u64 last_page = last_block >> blocks_per_arena_page_shift;
    ASSERT_MSG(last_page < address_space.size(), "Buffer request beyond the guest address space");
    for (u64 page = first_page; page <= last_page; ++page) {
        dense_last_use[page] = dense_now;
    }
    const Buffer* existing = address_space[first_page];
    if (existing && existing == address_space[last_page]) {
        return existing;
    }

    Gow3Stats::Timer timer{Gow3Stats::t_arenas};
    const Gow3Stage::Scope scope{Gow3Stage::Arenas};
    // Every arena the request touches becomes part of the new one, whole.
    std::set<const Buffer*> previous;
    for (bool grown = true; grown;) {
        grown = false;
        for (u64 page = first_page; page <= last_page; ++page) {
            const Buffer* old = address_space[page];
            if (!old || !previous.insert(old).second) {
                continue;
            }
            const u64 old_first = old->cpu_addr >> arena_page_bits;
            const u64 old_last = (old->cpu_addr + old->size_bytes - 1) >> arena_page_bits;
            grown |= old_first < first_page || old_last > last_page;
            first_page = std::min(first_page, old_first);
            last_page = std::max(last_page, old_last);
        }
    }

    // A big arena that grows page by page (a level's loading) was made again, whole, for each one:
    // it takes free pages beyond its new end along. Unused ones are split off later. Its neighbours there
    // join it at once as well: they came one at a time, each for the whole of it (33 of 63 big ones were made
    // to gain 16 MiB at most: 4 GiB copied for 256 MiB).
    if (const u64 pages = last_page - first_page + 1; !previous.empty() && pages << arena_page_bits >= 32_MB) {
        u64 old_first = ~u64{0}, old_last = 0;
        if (EarlyRoom()) {
            const Buffer* biggest = *std::ranges::max_element(
                previous, {}, [](const Buffer* old) { return old->size_bytes; });
            old_first = biggest->cpu_addr >> arena_page_bits;
            old_last = (biggest->cpu_addr + biggest->size_bytes - 1) >> arena_page_bits;
        } else {
            for (const Buffer* old : previous) {
                old_first = std::min(old_first, old->cpu_addr >> arena_page_bits);
                old_last = std::max(old_last, (old->cpu_addr + old->size_bytes - 1) >> arena_page_bits);
            }
        }
        const bool room = !EarlyRoom() || runtime_memory_app_free() >= (pages << arena_page_bits) + 240_MB;
        const u64 spare = room ? std::min<u64>(pages / 4, 16_MB >> arena_page_bits) : 0;
        // One that was just made and grows again takes far more of them: 72, 104, 124 and 160 MiB came one
        // after the other within a frame, 138 ms of them.
        const bool chain = Gow3Stats::NowMs() - dense_big_at < 3000;
        const u64 joined = !EarlyRoom() ? 0
                           : chain      ? std::min<u64>(pages, 96_MB >> arena_page_bits)
                                        : std::min<u64>(pages / 3, 48_MB >> arena_page_bits);
        const auto extend = [&](u64& end, s64 step, bool grows) {
            u64 empty = grows ? spare : 0, others = joined;
            while (step > 0 ? end + 1 < address_space.size() : end > 0) {
                const Buffer* next = address_space[end + step];
                const u64 count = next ? next->size_bytes >> arena_page_bits : 1;
                u64& budget = next ? others : empty;
                if (count > budget) {
                    break;
                }
                budget -= count;
                end += step * s64(count);
                if (next) {
                    previous.insert(next);
                }
            }
        };
        const bool upward = last_page > old_last, downward = first_page < old_first;
        if (upward || chain) {
            extend(last_page, 1, upward);
        }
        if (downward || chain) {
            extend(first_page, -1, downward);
        }
    }

    const u64 size = (last_page - first_page + 1) << arena_page_bits;
    MakeRoom(size);
    // Part of what counts as free holds pages of the game: that much goes now.
    runtime_memory_need(size);
    const Buffer* arena =
        &arenas.emplace_back(instance, first_page << arena_page_bits, size, MemoryType::DeviceLocal);
    for (const Buffer* old : previous) {
        const vk::BufferCopy copy{0, old->cpu_addr - arena->cpu_addr, old->size_bytes};
        runtime.CopyBuffer(old, arena, std::span{&copy, 1});
        retired_arenas.emplace_back(old, 0);
    }
    for (u64 page = first_page; page <= last_page; ++page) {
        address_space[page] = arena;
        dense_last_use[page] = dense_now;
        if (const auto slot = dense_slots.find(page); slot != dense_slots.end()) {
            dense_views[slot->second] = {arena, (page - first_page) << arena_page_bits};
        }
    }
    if (size < 32_MB) {
        return arena;
    }
    std::printf("GPU: guest buffer %#llx, %llu MiB (%zu replaced, %zu in use), for %llu KiB asked for in line %u\n",
                static_cast<unsigned long long>(arena->cpu_addr),
                static_cast<unsigned long long>(size >> 20), previous.size(),
                arenas.size() - retired_arenas.size(),
                static_cast<unsigned long long>((last_block - first_block + 1) * block_size >> 10), line);
    dense_big_at = Gow3Stats::NowMs();
    return arena;
}

void BufferCache::EnsureDenseResident(const Buffer* arena, u64 first_block, u64 last_block) {
    IntervalList gaps;
    resident_ranges.ForEachGap(first_block, last_block + 1,
                               [&](u64 first, u64 end) { gaps.Add({first, end}); });
    const u64 table_blocks = bda_pagetable_buffer->SizeBytes() / sizeof(u64);
    for (const auto& range : gaps) {
        Backing backing;
        backing.start = range.start;
        backing.end = range.end;
        backing.memory = VK_NULL_HANDLE;
        backing.offset = 0;
        resident_ranges.Add(backing);
        resident_in_use_blocks += range.end - range.start;

        const u64 end = std::min(range.end, table_blocks);
        if (static bool reported = false; range.end > table_blocks && !reported) {
            reported = true;
            std::printf("GPU: guest buffer at %#llx is beyond the page table; shaders that read it by "
                        "address get zero\n",
                        static_cast<unsigned long long>(range.start << block_shift));
        }
        if (range.start >= end) {
            continue;
        }
        WriteTableEntries(range.start, end);
    }
}

void BufferCache::WriteTableEntries(u64 first_block, u64 end_block) {
    const u64 bytes = (end_block - first_block) * sizeof(u64);
    const auto staging = staging_pool.Request(bytes, MemoryType::HostUncached);
    auto* entries = reinterpret_cast<u64*>(staging.mapped);
    for (u64 block = first_block; block < end_block; ++block) {
        const u64 address = block << block_shift;
        const auto slot = dense_slots.find(address >> arena_page_bits);
        *entries++ = slot == dense_slots.end()
                         ? 0
                         : (u64{slot->second + 1} << 32) | (address & (arena_page_size - 1));
    }
    staging.Flush();
    const vk::BufferCopy copy{staging.offset, first_block * sizeof(u64), bytes};
    runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), std::span{&copy, 1});
}

bool BufferCache::MapForShaders(VAddr address, u64 size) {
    const u64 table_blocks = bda_pagetable_buffer->SizeBytes() / sizeof(u64);
    const u64 page_blocks = arena_page_size >> block_shift;
    bool changed = false;
    for (u64 page = address >> arena_page_bits; page <= (address + size - 1) >> arena_page_bits; ++page) {
        if (page >= address_space.size() || !address_space[page] || (page + 1) * page_blocks > table_blocks) {
            continue;
        }
        if (const auto slot = dense_slots.find(page); slot != dense_slots.end()) {
            dense_slot_use[slot->second] = dense_now;
            continue;
        }
        if (dense_free_slots.empty()) {
            // The one read longest ago; shaders that still want it report a fault and it comes back.
            const u32 oldest = static_cast<u32>(std::ranges::min_element(dense_slot_use) - dense_slot_use.begin());
            if (dense_now - dense_slot_use[oldest] < 2) {
                if (static bool reported = false; !reported) {
                    reported = true;
                    std::printf("GPU: over %u guest pages read by address at once; shaders get zero from the rest\n",
                                Shader::NUM_DMA_BUFFERS);
                }
                continue;
            }
            const u64 old_page = dense_slot_page[oldest];
            runtime.FillBuffer(bda_pagetable_buffer.get(), old_page * page_blocks * sizeof(u64),
                               page_blocks * sizeof(u64), 0);
            dense_slots.erase(old_page);
            dense_views[oldest] = {};
            dense_free_slots.push_back(oldest);
        }
        const u32 slot = dense_free_slots.back();
        dense_free_slots.pop_back();
        dense_slots.emplace(page, slot);
        dense_slot_page[slot] = page;
        dense_slot_use[slot] = dense_now;
        const Buffer* arena = address_space[page];
        dense_views[slot] = {arena, (page << arena_page_bits) - arena->cpu_addr};
        resident_ranges.ForEachInRange(page * page_blocks, (page + 1) * page_blocks, [&](const Backing& backing) {
            const u64 first = std::max(page * page_blocks, backing.start);
            const u64 end = std::min((page + 1) * page_blocks, backing.end);
            if (first < end) {
                WriteTableEntries(first, end);
            }
        });
        changed = true;
    }
    return changed;
}

const Buffer* BufferCache::CurrentArena(vk::Buffer& buffer, u64& offset) const {
    for (const auto& [old, tick] : retired_arenas) {
        if (old->Handle() == buffer) {
            const VAddr address = old->cpu_addr + offset;
            const Buffer* arena = address_space[address >> arena_page_bits];
            if (!arena) {
                return nullptr; // given back, not replaced
            }
            buffer = arena->Handle();
            offset = address - arena->cpu_addr;
            return arena;
        }
    }
    return nullptr;
}

bool BufferCache::HoldsGpuData(VAddr address, u64 size) {
    {
        std::shared_lock lock{gpu_ranges_mutex};
        if (gpu_modified_ranges.Intersects(address, size)) {
            return true;
        }
    }
    const auto lazy = lazy_pages.lower_bound(address);
    return memory_tracker->IsRegionGpuModified(address, size) ||
           PendingReadbackTick(address, size, false) ||
           (lazy != lazy_pages.end() && lazy->first < address + size);
}

void BufferCache::ForgetPages(VAddr address, u64 size) {
    const u64 first_block = address >> block_shift;
    const u64 end_block = (address + size) >> block_shift;
    u64 blocks = 0;
    resident_ranges.ForEachInRange(first_block, end_block, [&](const Backing& backing) {
        blocks += std::min(end_block, backing.end) - std::max(first_block, backing.start);
    });
    resident_ranges.Remove(first_block, end_block, [](const Backing& backing, u64 a, u64 b) {
        Backing part = backing;
        part.start = a;
        part.end = b;
        return part;
    });
    resident_in_use_blocks -= blocks;
    const u64 table_blocks = bda_pagetable_buffer->SizeBytes() / sizeof(u64);
    if (const u64 end = std::min(end_block, table_blocks); first_block < end) {
        runtime.FillBuffer(bda_pagetable_buffer.get(), first_block * sizeof(u64),
                           (end - first_block) * sizeof(u64), 0);
    }
    memory_tracker->MarkRegionAsCpuModified(address, size);
    for (u64 page = address >> arena_page_bits; page < (address + size) >> arena_page_bits; ++page) {
        address_space[page] = nullptr;
        if (const auto slot = dense_slots.find(page); slot != dense_slots.end()) {
            dense_views[slot->second] = {};
            dense_free_slots.push_back(slot->second);
            dense_slots.erase(slot);
        }
    }
}

bool BufferCache::SplitArena(const Buffer& arena, u32 stamped, u32 max_age, u64 free_bytes) {
    // Ranges that cross from one page into the next join arenas for good: a few such ranges made
    // arenas of 100-190 MiB, mostly unused, and the next join needed that much again at once.
    const u64 first_page = arena.cpu_addr >> arena_page_bits;
    const u64 pages = arena.size_bytes >> arena_page_bits;
    if (pages < 3) {
        return false;
    }
    std::vector<bool> used(pages);
    u64 used_pages = 0;
    for (u64 i = 0; i < pages; ++i) {
        const u64 page = first_page + i;
        used[i] = stamped - dense_last_use[page] < max_age ||
                  HoldsGpuData(page << arena_page_bits, arena_page_size);
        used_pages += used[i];
    }
    const u64 idle_pages = pages - used_pages;
    if (idle_pages * arena_page_size < 16_MB || idle_pages * 4 < pages ||
        free_bytes < used_pages * arena_page_size + 96_MB) {
        return false;
    }
    for (u64 i = 0; i < pages;) {
        u64 end = i + 1;
        while (end < pages && used[end] == used[i]) {
            ++end;
        }
        const VAddr address = (first_page + i) << arena_page_bits;
        const u64 size = (end - i) << arena_page_bits;
        if (used[i]) {
            const Buffer* part = &arenas.emplace_back(instance, address, size, MemoryType::DeviceLocal);
            const vk::BufferCopy copy{address - arena.cpu_addr, 0, size};
            runtime.CopyBuffer(&arena, part, std::span{&copy, 1});
            for (u64 page = first_page + i; page < first_page + end; ++page) {
                address_space[page] = part;
                if (const auto slot = dense_slots.find(page); slot != dense_slots.end()) {
                    dense_views[slot->second] = {part, (page << arena_page_bits) - address};
                }
            }
        } else {
            ForgetPages(address, size);
        }
        i = end;
    }
    retired_arenas.emplace_back(&arena, 0);
    std::printf("GPU: guest buffer %#llx of %llu MiB split, %llu MiB of it kept; the app has %llu MiB left\n",
                static_cast<unsigned long long>(arena.cpu_addr),
                static_cast<unsigned long long>(arena.size_bytes >> 20),
                static_cast<unsigned long long>(used_pages * arena_page_size >> 20),
                static_cast<unsigned long long>(free_bytes >> 20));
    return true;
}

void BufferCache::MakeRoom(u64 size) {
    const u64 wanted = size + RoomBeside(size);
    u64 free_bytes = runtime_memory_app_free();
    if (free_bytes >= wanted) {
        return;
    }
    Gow3Stats::Timer timer{Gow3Stats::t_make_room};
    const auto start = std::chrono::steady_clock::now();
    // Replaced arenas wait for the GPU; those the current draw may still name have no tick yet.
    const auto free_done = [&] {
        u64 freed = 0;
        std::erase_if(retired_arenas, [&](const auto& retired) {
            if (!retired.second || !scheduler.IsFree(retired.second) || SideFetchReads(retired.first)) {
                return false;
            }
            freed += retired.first->size_bytes;
            arenas.remove_if([&](const Buffer& candidate) { return &candidate == retired.first; });
            return true;
        });
        ArenaFreer::Get().Finish();
        free_bytes = runtime_memory_app_free();
        return freed;
    };
    const u64 had = free_bytes;
    u64 freed = free_done();
    if (free_bytes < wanted) {
        // Only as far into the GPU's work as it takes: all of it stopped this thread for whole frames.
        std::vector<std::pair<u64, u64>> waiting;
        for (const auto& [arena, tick] : retired_arenas) {
            if (tick) {
                waiting.emplace_back(tick, arena->size_bytes);
            }
        }
        std::ranges::sort(waiting);
        u64 tick = 0, expected = free_bytes;
        for (const auto& [at, bytes] : waiting) {
            tick = at;
            expected += bytes;
            if (expected >= wanted) {
                break;
            }
        }
        if (tick) {
            scheduler.Wait(tick);
            freed += free_done();
        }
    }
    const u64 left = free_bytes;
    if (free_bytes < wanted) {
        runtime_memory_page_out(wanted - free_bytes);
    }
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (ms >= 10.0) {
        std::printf("GPU: %.0f ms to make room for a guest buffer of %llu MiB: %llu MiB left, %llu MiB of "
                    "replaced ones freed, %llu MiB of the game's memory paged out\n",
                    ms, static_cast<unsigned long long>(size >> 20), static_cast<unsigned long long>(had >> 20),
                    static_cast<unsigned long long>(freed >> 20),
                    static_cast<unsigned long long>(left < wanted ? (wanted - left) >> 20 : 0));
    }
}

void BufferCache::StampRetiredArenas() {
    for (auto& [arena, tick] : retired_arenas) {
        if (!tick) {
            tick = scheduler.CurrentTick();
        }
    }
}

void BufferCache::ReleaseUnusedArenas() {
    static const auto start = std::chrono::steady_clock::now();
    // Uses since the last call carry the time of that call: ages count from it, or everything
    // would look unused after a pause longer than the limit.
    const u32 stamped = dense_now;
    dense_now = 1 + static_cast<u32>(std::chrono::duration_cast<std::chrono::seconds>(
                                         std::chrono::steady_clock::now() - start)
                                         .count());
    if (dense_now < dense_next_sweep) {
        return;
    }
    // Not in the frames that make a big guest buffer or bring many textures (a second later at most), unless
    // memory is short.
    if (EarlyRoom()) {
        const auto now = Gow3Stats::NowMs();
        const u64 uploaded = Gow3Stats::image_upload_bytes.load(std::memory_order_relaxed);
        if (uploaded - dense_seen_uploads >= 4_MB) {
            dense_busy_at = now;
        }
        dense_seen_uploads = uploaded;
        if (now - std::max(dense_big_at, dense_busy_at) < 100 && dense_now < dense_next_sweep + 1 &&
            runtime_memory_app_free() >= 200_MB) {
            return;
        }
    }
    u64 arena_bytes = 0;
    for (const Buffer& arena : arenas) {
        arena_bytes += arena.size_bytes;
    }
    Gow3Stats::arena_memory_bytes = arena_bytes;
    Gow3Stats::arena_in_use_bytes = resident_in_use_blocks << block_shift;
    dense_next_sweep = dense_now + 2;
    // An arena repeats guest memory: without GPU-written bytes the next use only uploads it again.
    const u64 free_bytes = runtime_memory_app_free();
    const u32 max_age = free_bytes < 200_MB ? 2 : free_bytes < 320_MB ? 4 : free_bytes < 600_MB ? 10 : 30;
    // Splitting copies what stays and most came back together within the minute (23 of 32, for 656 MiB
    // freed and 772 copied): only what lay idle for long, unless memory is really short.
    const u32 split_age = free_bytes < 200_MB ? 2 : free_bytes < 320_MB ? 8 : free_bytes < 600_MB ? 30 : 60;
    std::set<const Buffer*> seen;
    for (const auto& [arena, tick] : retired_arenas) {
        seen.insert(arena);
    }
    u64 released = 0;
    u32 count = 0, kept = 0;
    for (const Buffer& arena : arenas) {
        if (seen.contains(&arena)) {
            continue;
        }
        const VAddr address = arena.cpu_addr;
        const u64 size = arena.size_bytes;
        const u64 first_page = address >> arena_page_bits;
        const u64 end_page = (address + size) >> arena_page_bits;
        u32 last_use = 0;
        for (u64 page = first_page; page < end_page; ++page) {
            last_use = std::max(last_use, dense_last_use[page]);
        }
        if (stamped - last_use < max_age) {
            continue;
        }
        if (HoldsGpuData(address, size)) {
            ++kept;
            continue;
        }
        ForgetPages(address, size);
        retired_arenas.emplace_back(&arena, 0);
        released += size;
        ++count;
    }
    // One a sweep, the one that gives most for the bytes it copies: its pages in use are held twice until
    // the GPU is done.
    std::vector<std::pair<s64, const Buffer*>> partly_idle;
    for (const Buffer& arena : arenas) {
        const u64 first_page = arena.cpu_addr >> arena_page_bits;
        const u64 end_page = (arena.cpu_addr + arena.size_bytes) >> arena_page_bits;
        if (seen.contains(&arena) || address_space[first_page] != &arena) {
            continue;
        }
        u64 idle = 0;
        for (u64 page = first_page; page < end_page; ++page) {
            idle += stamped - dense_last_use[page] >= split_age;
        }
        if (idle * arena_page_size >= 16_MB) {
            partly_idle.emplace_back(s64(idle) - s64(end_page - first_page - idle) / 2, &arena);
        }
    }
    // A big one with a neighbour will be joined with it before long, both held twice until the GPU is done:
    // the pager makes that room meanwhile, not this thread when it needs it.
    if (EarlyRoom()) {
        u64 next = 0;
        for (const Buffer& arena : arenas) {
            const u64 first_page = arena.cpu_addr >> arena_page_bits;
            const u64 end_page = (arena.cpu_addr + arena.size_bytes) >> arena_page_bits;
            if (arena.size_bytes < 64_MB || address_space[first_page] != &arena) {
                continue;
            }
            const Buffer* below = first_page ? address_space[first_page - 1] : nullptr;
            const Buffer* above = end_page < address_space.size() ? address_space[end_page] : nullptr;
            const u64 beside = std::max(below ? below->size_bytes : 0, above ? above->size_bytes : 0);
            if (beside) {
                next = std::max<u64>(next, arena.size_bytes + beside);
            }
        }
        if (next) {
            runtime_memory_want_free(std::min<u64>(next + RoomBeside(next), 448_MB));
        }
    }
    std::ranges::sort(partly_idle, std::greater{}, &std::pair<s64, const Buffer*>::first);
    for (const auto& [gain, arena] : partly_idle) {
        if (SplitArena(*arena, stamped, split_age, free_bytes)) {
            break;
        }
    }
    if (count) {
        std::printf("GPU: %u guest buffers (%llu MiB) unused for %u s given back; %u kept for their GPU "
                    "data; the app has %llu MiB left\n",
                    count, static_cast<unsigned long long>(released >> 20), max_age, kept,
                    static_cast<unsigned long long>(free_bytes >> 20));
    }
}

void BufferCache::ReleaseRetiredArenas() {
    // A draw resolves its buffers before recording them, possibly across a submission: only at the
    // next call is every use of a replaced arena recorded, by the tick taken here.
    std::erase_if(retired_arenas, [&](auto& retired) {
        if (!retired.second) {
            retired.second = scheduler.CurrentTick();
            return false;
        }
        if (!scheduler.IsFree(retired.second) || SideFetchReads(retired.first)) {
            return false;
        }
        const auto arena = std::ranges::find_if(
            arenas, [&](const Buffer& candidate) { return &candidate == retired.first; });
        if (arena != arenas.end()) {
            ArenaFreer::Get().Add(arenas, arena);
        }
        return true;
    });
}

} // namespace VideoCore
#endif
