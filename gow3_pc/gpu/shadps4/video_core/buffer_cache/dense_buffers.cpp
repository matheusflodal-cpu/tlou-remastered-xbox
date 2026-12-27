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
#include <chrono>
#include <cstdio>
#include <set>
#include <shared_mutex>
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

extern "C" uint64_t runtime_memory_app_free(void); // src/runtime_memory.c

namespace VideoCore {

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

const Buffer* BufferCache::GetDenseArena(u64 first_block, u64 last_block) {
    u64 first_page = first_block >> blocks_per_arena_page_shift;
    u64 last_page = last_block >> blocks_per_arena_page_shift;
    ASSERT_MSG(last_page < address_space.size(), "Buffer request beyond the guest address space");
    dense_last_use[first_page] = dense_last_use[last_page] = dense_now;
    const Buffer* existing = address_space[first_page];
    if (existing && existing == address_space[last_page]) {
        return existing;
    }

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

    const u64 size = (last_page - first_page + 1) << arena_page_bits;
    const Buffer* arena =
        &arenas.emplace_back(instance, first_page << arena_page_bits, size, MemoryType::DeviceLocal);
    for (const Buffer* old : previous) {
        const vk::BufferCopy copy{0, old->cpu_addr - arena->cpu_addr, old->size_bytes};
        runtime.CopyBuffer(old, arena, std::span{&copy, 1});
        retired_arenas.emplace_back(old, 0);
    }
    u64 without_view = 0;
    for (u64 page = first_page; page <= last_page; ++page) {
        address_space[page] = arena;
        dense_last_use[page] = dense_now;
        auto slot = dense_slots.find(page);
        if (slot == dense_slots.end() && !dense_free_slots.empty()) {
            slot = dense_slots.emplace(page, dense_free_slots.back()).first;
            dense_free_slots.pop_back();
        }
        if (slot != dense_slots.end()) {
            dense_views[slot->second] = {arena, (page - first_page) << arena_page_bits};
        } else {
            ++without_view;
        }
    }
    if (static bool reported = false; without_view && !reported) {
        reported = true;
        std::printf("GPU: over %u guest pages in use; shaders that read by address get zero from others\n",
                    Shader::NUM_DMA_BUFFERS);
    }
    std::printf("GPU: guest buffer %#llx, %llu MiB (%zu replaced, %zu in use)\n",
                static_cast<unsigned long long>(arena->cpu_addr),
                static_cast<unsigned long long>(size >> 20), previous.size(),
                arenas.size() - retired_arenas.size());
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
        const u64 bytes = (end - range.start) * sizeof(u64);
        const auto staging = staging_pool.Request(bytes, MemoryType::HostUncached);
        auto* entries = reinterpret_cast<u64*>(staging.mapped);
        for (u64 block = range.start; block < end; ++block) {
            const u64 address = block << block_shift;
            const auto slot = dense_slots.find(address >> arena_page_bits);
            *entries++ = slot == dense_slots.end()
                             ? 0
                             : (u64{slot->second + 1} << 32) | (address & (arena_page_size - 1));
        }
        staging.Flush();
        const vk::BufferCopy copy{staging.offset, range.start * sizeof(u64), bytes};
        runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), std::span{&copy, 1});
    }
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
    dense_next_sweep = dense_now + 2;
    // An arena repeats guest memory: without GPU-written bytes the next use only uploads it again.
    const u64 free_bytes = runtime_memory_app_free();
    const u32 max_age = free_bytes < 512_MB ? 4 : free_bytes < 1_GB ? 10 : 30;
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
        bool busy;
        {
            std::shared_lock lock{gpu_ranges_mutex};
            busy = gpu_modified_ranges.Intersects(address, size);
        }
        if (const auto lazy = lazy_pages.lower_bound(address);
            busy || memory_tracker->IsRegionGpuModified(address, size) ||
            PendingReadbackTick(address, size, false) ||
            (lazy != lazy_pages.end() && lazy->first < address + size)) {
            ++kept;
            continue;
        }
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
        for (u64 page = first_page; page < end_page; ++page) {
            address_space[page] = nullptr;
            if (const auto slot = dense_slots.find(page); slot != dense_slots.end()) {
                dense_views[slot->second] = {};
                dense_free_slots.push_back(slot->second);
                dense_slots.erase(slot);
            }
        }
        retired_arenas.emplace_back(&arena, 0);
        released += size;
        ++count;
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
        if (!scheduler.IsFree(retired.second)) {
            return false;
        }
        arenas.remove_if([&](const Buffer& candidate) { return &candidate == retired.first; });
        return true;
    });
}

} // namespace VideoCore
#endif
