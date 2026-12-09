// SPDX-License-Identifier: GPL-2.0-or-later
// Link-only CI gate; not an APPX or a complete renderer.
// The executable requires the packaged Dozen ICD to run.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <exception>
#include "common/assert.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include <vk_mem_alloc.h>
#ifdef TLOU_SCHEDULER_LINK_TEST
#include <windows.h>
#include "common/thread.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#endif

#ifndef TLOU_PACKAGED_DEVICE_TEST
namespace Common::Log {
bool ShouldLog(Level) { return true; }
void Write(std::string_view cls,Level,const char* file,int line,const char*,std::string&& msg) {
    std::fprintf(stderr,"%.*s %s:%d: %s\n",int(cls.size()),cls.data(),file,line,msg.c_str());
}
}
void assert_fail_impl() { std::abort(); }
[[noreturn]] void unreachable_impl() { std::abort(); }
#endif

// This test owns one buffer and no texture cache, reaper or guest memory.
// These symbols are scoped to this executable, never the renderer archive.
namespace VideoCore {
void FlushImageReaper() {}
void DescribeGpuMemory(u64,u64) { std::abort(); }
}

#ifdef TLOU_SCHEDULER_LINK_TEST
// The hosted link test supplies its own toggle; the APPX uses runtime_memory.c.
#ifndef TLOU_PACKAGED_DEVICE_TEST
extern "C" { std::uint64_t runtime_disabled_optimizations=0; }
#endif
// Diagnostic hooks only; no rasterizer is loaded.
namespace Vulkan {
void DumpTracedDispatches() {
    std::fputs("No rasterizer dispatch history in scheduler-only test\n",stderr);
}
}
namespace Common {
void SetCurrentThreadName(const char* name) {
    // A diagnostic name is not a scheduling dependency.
    OutputDebugStringA(name);
}
}
static int test_scheduler(Vulkan::Instance& instance,VkBuffer buffer,VmaAllocation allocation,
                          const void* mapped,void (*log)(const char*)) {
    log("Original Vulkan scheduler and timeline semaphore: START");
    Vulkan::Scheduler scheduler{instance,false};
    scheduler.EnableHostReadBarrier();
    unsigned submission=0;
    for(const uint32_t pattern : {0x12345678u,0xa5c39e17u,0x9012bcdeu,0xfedc4321u,0x13579bdfu,0x2468ace0u}) {
        char checkpoint[96];
        std::snprintf(checkpoint,sizeof(checkpoint),"Original scheduler submission %u: START",++submission);
        log(checkpoint);
        const u64 tick=scheduler.CurrentTick();
        scheduler.Record([buffer,pattern](vk::CommandBuffer cmd) {
            cmd.fillBuffer(vk::Buffer{buffer},0,4096,pattern);
        });
        scheduler.Flush();
        // Bounded timeline wait for diagnostics. On timeout the GPU may still
        // own the buffer and scheduler objects: terminate rather than destroy
        // in-flight resources. The host checkpoint survives termination.
        if(!scheduler.GetWorkSemaphore()->WaitFor(tick,10000000000ull)) {
            log("Original scheduler timeline: FAILED (10 second timeout)");
            std::abort();
        }
        if(!scheduler.IsFree(tick)) return 5;
        if(vmaInvalidateAllocation(instance.GetAllocator(),allocation,0,VK_WHOLE_SIZE)!=VK_SUCCESS)
            return 6;
        const auto* words=static_cast<const uint32_t*>(mapped);
        for(size_t i=0;i<1024;++i) if(words[i]!=pattern) return 7;
        std::snprintf(checkpoint,sizeof(checkpoint),"Original scheduler submission %u: PASS",submission);
        log(checkpoint);
    }
    log("Original scheduler GPU fill and timeline readback: PASS (6 submissions, 1024 dwords each)");
    return 0;
}
#endif
static int test_device(void (*log)(const char*)) {
    log("Original headless Vulkan device and VMA: START");
    Vulkan::Instance instance{static_cast<s32>(-1),false};
    if (!instance.GetDevice() || !instance.GetGraphicsQueue() || !instance.GetAllocator())
        return 1;
    log("Original headless Vulkan device and VMA: PASS");
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size=4096;
    buffer_info.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    buffer_info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo allocation_info{};
    allocation_info.usage=VMA_MEMORY_USAGE_AUTO;
    allocation_info.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                         VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buffer{};
    VmaAllocation allocation{};
    VmaAllocationInfo mapped{};
    auto allocator=instance.GetAllocator();
    if(vmaCreateBuffer(allocator,&buffer_info,&allocation_info,&buffer,&allocation,&mapped)!=VK_SUCCESS)
        return 2;
    int result=0;
    if(!mapped.pMappedData) result=3;
    else {
        std::memset(mapped.pMappedData,0x5a,4096);
        if(vmaFlushAllocation(allocator,allocation,0,VK_WHOLE_SIZE)!=VK_SUCCESS)
            result=4;
    }
    if(!result) log("Original VMA host-visible buffer allocation and flush: PASS");
#ifdef TLOU_SCHEDULER_LINK_TEST
    if(!result) result=test_scheduler(instance,buffer,allocation,mapped.pMappedData,log);
#endif
    vmaDestroyBuffer(allocator,buffer,allocation);
    return result;
}

#ifdef TLOU_PACKAGED_DEVICE_TEST
extern "C" void tlou_renderer_log_sink(void (*)(const char*)) noexcept;
extern "C" int tlou_renderer_device_selftest(void (*log)(const char*)) noexcept {
    if(!log) return 10;
    struct Reset { ~Reset(){tlou_renderer_log_sink(nullptr);} } reset;
    tlou_renderer_log_sink(log);
    try { return test_device(log); }
    catch(const std::exception& e) { log(e.what()); return 11; }
    catch(...) { log("Original renderer device exception"); return 12; }
}
#else
int main() { return test_device([](const char* s){std::puts(s);}); }
#endif
