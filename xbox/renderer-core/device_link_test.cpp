// SPDX-License-Identifier: GPL-2.0-or-later
// Link-only CI gate; not an APPX or a complete renderer.
// The executable requires the packaged Dozen ICD to run.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include "common/assert.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include <vk_mem_alloc.h>

namespace Common::Log {
bool ShouldLog(Level) { return true; }
void Write(std::string_view cls,Level,const char* file,int line,const char*,std::string&& msg) {
    std::fprintf(stderr,"%.*s %s:%d: %s\n",int(cls.size()),cls.data(),file,line,msg.c_str());
}
}
void assert_fail_impl() { std::abort(); }
[[noreturn]] void unreachable_impl() { std::abort(); }

// This test owns one buffer and no texture cache, reaper or guest memory.
// These symbols are scoped to this executable, never the renderer archive.
namespace VideoCore {
void FlushImageReaper() {}
void DescribeGpuMemory(u64,u64) { std::abort(); }
}

int main() {
    Vulkan::Instance instance{static_cast<s32>(-1),false};
    if (!instance.GetDevice() || !instance.GetGraphicsQueue() || !instance.GetAllocator())
        return 1;
    std::puts("Original headless Vulkan device and VMA: PASS");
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
    vmaDestroyBuffer(allocator,buffer,allocation);
    if(!result) std::puts("Original VMA host-visible buffer allocation and flush: PASS");
    return result;
}
