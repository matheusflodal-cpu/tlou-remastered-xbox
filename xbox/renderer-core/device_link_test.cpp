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
#ifdef TLOU_DESCRIPTOR_LINK_TEST
#include "video_core/renderer_vulkan/vk_pipeline_common.h"
#include "probe_shaders.h"
#endif
#ifdef TLOU_BUFFER_LINK_TEST
#include "video_core/buffer_cache/buffer.h"
#endif
#ifdef TLOU_STAGING_LINK_TEST
#include "video_core/renderer_vulkan/vk_staging_buffer_pool.h"
#endif
#ifdef TLOU_RUNTIME_LINK_TEST
#include "common/slot_vector.h"
#include "video_core/amdgpu/resource.h"
#include "video_core/texture_cache/blit_helper.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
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

#ifndef TLOU_RUNTIME_LINK_TEST
// Earlier diagnostic configurations do not link the image implementation.
// The Runtime gate instead uses the original image recycler/reaper cleanup.
namespace VideoCore {
void FlushImageReaper() {}
}
#endif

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
#ifdef TLOU_DESCRIPTOR_LINK_TEST
// Only layout and host-shader construction are diagnostic-specific. Resource
// binding, descriptor pool allocation/retirement and recording are original.
class CopyProbePipeline final : public Vulkan::Pipeline {
public:
    CopyProbePipeline(const Vulkan::Instance& instance,Vulkan::Scheduler& scheduler,
                      Vulkan::DescriptorHeap& heap,const Shader::Profile& profile)
        : Pipeline(instance,scheduler,heap,profile,{},true) {
        const auto device=instance.GetDevice();
        std::array<vk::DescriptorSetLayoutBinding,3> bindings{};
        for(u32 i=0;i<bindings.size();++i) {
            bindings[i]={.binding=i,.descriptorType=vk::DescriptorType::eStorageBuffer,
                .descriptorCount=1,.stageFlags=vk::ShaderStageFlagBits::eCompute};
        }
        desc_layout=Vulkan::Check(device.createDescriptorSetLayoutUnique(
            vk::DescriptorSetLayoutCreateInfo{.bindingCount=3,.pBindings=bindings.data()}));
        const auto set_layout=*desc_layout;
        const vk::PushConstantRange push{.stageFlags=vk::ShaderStageFlagBits::eCompute,
            .offset=0,.size=sizeof(Shader::PushData)};
        pipeline_layout=Vulkan::Check(device.createPipelineLayoutUnique(
            vk::PipelineLayoutCreateInfo{.setLayoutCount=1,.pSetLayouts=&set_layout,
                .pushConstantRangeCount=1,.pPushConstantRanges=&push}));
        auto module=Vulkan::Check(device.createShaderModuleUnique(
            vk::ShaderModuleCreateInfo{.codeSize=sizeof(probe_copy_spv),.pCode=probe_copy_spv}));
        pipeline=Vulkan::Check(device.createComputePipelineUnique({},
            vk::ComputePipelineCreateInfo{.stage={.stage=vk::ShaderStageFlagBits::eCompute,
                .module=*module,.pName="main"},.layout=*pipeline_layout}));
    }
};
static int test_descriptors(Vulkan::Instance& instance,VkBuffer buffer,VmaAllocation allocation,
                            void* mapped,void (*log)(const char*)) {
    log("Original descriptor heap and Pipeline::BindResources: START");
    const auto alignment=instance.StorageMinAlignment();
    if(!alignment || 1024%alignment) {
        log("Original descriptor probe: unsupported buffer offset alignment");
        return 16;
    }
    Vulkan::Scheduler scheduler{instance,false};
    scheduler.EnableHostReadBarrier();
    const std::array<vk::DescriptorPoolSize,1> sizes{{
        {.type=vk::DescriptorType::eStorageBuffer,.descriptorCount=96}}};
    Vulkan::DescriptorHeap heap{instance,scheduler.GetWorkSemaphore(),sizes,32};
    const Shader::Profile profile{};
    CopyProbePipeline pipeline{instance,scheduler,heap,profile};
    log("Original descriptor compute pipeline: PASS");
    const auto allocator=instance.GetAllocator();
    auto* words=static_cast<uint32_t*>(mapped);
    const std::array<vk::DescriptorBufferInfo,3> infos{{
        {.buffer=vk::Buffer{buffer},.offset=0,.range=1024},
        {.buffer=vk::Buffer{buffer},.offset=1024,.range=1024},
        {.buffer=vk::Buffer{buffer},.offset=2048,.range=1024}}};
    auto alternate_infos=infos;
    alternate_infos[1].offset=3072;
    Shader::PushData push{};
    // Original host copy shader interprets the first push dword as range count.
    push.xoffset=std::bit_cast<float>(1u);
    for(u32 round=0;round<3;++round) {
        char checkpoint[96];
        std::snprintf(checkpoint,sizeof(checkpoint),"Original descriptor heap round %u: START",round+1);
        log(checkpoint);
        for(u32 i=0;i<256;++i) {words[i]=0x12340000u+round*256+i;words[256+i]=0xdeadbeefu;words[768+i]=0x76543210u;}
        words[512]=3;words[513]=7;words[514]=147;words[515]=0;
        if(vmaFlushAllocation(allocator,allocation,0,VK_WHOLE_SIZE)!=VK_SUCCESS) return 13;
        const auto tick=scheduler.CurrentTick();
        scheduler.Record([handle=pipeline.Handle()](vk::CommandBuffer cmd){
            cmd.bindPipeline(vk::PipelineBindPoint::eCompute,handle);
        });
        // Cross the original 32-set batch/pool boundary, with one actual
        // dispatch using the final bound descriptor set in each round.
        for(u32 i=0;i<33;++i) {
            const auto& selected_infos=i==32 ? infos : alternate_infos;
            Vulkan::Pipeline::DescriptorWrites writes;
            for(u32 binding=0;binding<3;++binding) writes.push_back({
                .dstBinding=binding,.descriptorCount=1,
                .descriptorType=vk::DescriptorType::eStorageBuffer,.pBufferInfo=&selected_infos[binding]});
            pipeline.BindResources(writes,push);
        }
        scheduler.Record([](vk::CommandBuffer cmd){cmd.dispatch(1,1,1);});
        scheduler.Flush();
        if(!scheduler.GetWorkSemaphore()->WaitFor(tick,10000000000ull)) {
            log("Original descriptor compute timeline: FAILED (timeout)");
            std::abort();
        }
        if(vmaInvalidateAllocation(allocator,allocation,0,VK_WHOLE_SIZE)!=VK_SUCCESS) return 14;
        for(u32 i=0;i<256;++i) {
            const auto expected=i>=7 && i<154 ? 0x12340000u+round*256+3+i-7 : 0xdeadbeefu;
            if(words[256+i]!=expected || words[768+i]!=0x76543210u || words[i]!=0x12340000u+round*256+i) return 15;
        }
        std::snprintf(checkpoint,sizeof(checkpoint),"Original descriptor heap round %u: PASS",round+1);
        log(checkpoint);
    }
    log("Original descriptor binding and GPU copy: PASS (99 binds, 3 dispatches)");
    return 0;
}
#endif
#ifdef TLOU_BUFFER_LINK_TEST
static int test_buffers(Vulkan::Instance& instance,void (*log)(const char*)) {
    log("Original Buffer and StreamBuffer: START");
    Vulkan::Scheduler scheduler{instance,false};
    scheduler.EnableHostReadBarrier();
    // Three original buffer types, small enough to avoid large guest arenas.
    VideoCore::StreamBuffer upload{instance,scheduler,VideoCore::MemoryType::HostUncached,16384};
    VideoCore::Buffer local{instance,0,4096,VideoCore::MemoryType::DeviceLocal,"Original buffer probe local"};
    VideoCore::Buffer readback{instance,0,4096,VideoCore::MemoryType::HostCached,"Original buffer probe readback"};
    if(upload.mapped_data.empty() || readback.mapped_data.empty()) return 17;
    log("Original buffer allocations: PASS");
    for(u32 round=0;round<6;++round) {
        char checkpoint[96];
        std::snprintf(checkpoint,sizeof(checkpoint),"Original stream buffer copy %u: START",round+1);
        log(checkpoint);
        const auto [data,offset]=upload.Map(4096,4096);
        if(!data || offset%4096 || offset+4096>upload.SizeBytes()) return 18;
        std::array<u32,1024> expected{};
        for(u32 i=0;i<expected.size();++i) expected[i]=0x87650000u+round*1024+i;
        std::memcpy(data,expected.data(),4096);
        upload.Commit();
        const auto tick=scheduler.CurrentTick();
        if(upload.LastTick()!=tick) return 19;
        scheduler.Record([src=upload.Handle(),dst=local.Handle(),out=readback.Handle(),offset](vk::CommandBuffer cmd){
            const vk::BufferCopy to_local{.srcOffset=offset,.dstOffset=0,.size=4096};
            cmd.copyBuffer(src,dst,1,&to_local);
            // Use a resource-specific barrier, avoiding the Windows MemoryBarrier macro.
            const vk::BufferMemoryBarrier barrier{
                .srcAccessMask=vk::AccessFlagBits::eTransferWrite,
                .dstAccessMask=vk::AccessFlagBits::eTransferRead,
                .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
                .buffer=dst,.offset=0,.size=4096};
            cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                vk::PipelineStageFlagBits::eTransfer,{},0,nullptr,1,&barrier,0,nullptr);
            const vk::BufferCopy to_host{.srcOffset=0,.dstOffset=0,.size=4096};
            cmd.copyBuffer(dst,out,1,&to_host);
        });
        scheduler.Flush();
        if(!scheduler.GetWorkSemaphore()->WaitFor(tick,10000000000ull)) {
            log("Original stream buffer timeline: FAILED (timeout)");
            std::abort();
        }
        readback.Invalidate(0,4096);
        if(std::memcmp(readback.mapped_data.data(),expected.data(),4096)!=0) return 20;
        std::snprintf(checkpoint,sizeof(checkpoint),"Original stream buffer copy %u: PASS",round+1);
        log(checkpoint);
    }
    if(upload.Wraps()==0) return 21;
    log("Original Buffer and StreamBuffer upload/readback: PASS (6 copies, ring wrap)");
    return 0;
}
#endif
#ifdef TLOU_STAGING_LINK_TEST
static int test_staging(Vulkan::Instance& instance,void (*log)(const char*)) {
    log("Original StagingBufferPool: START");
    Vulkan::Scheduler scheduler{instance,false};
    scheduler.EnableHostReadBarrier();
    Vulkan::StagingBufferPool pool{instance,scheduler};
    using VideoCore::MemoryType;
    const auto upload=pool.Request(8192,MemoryType::HostUncached,4096);
    const auto a=pool.Request(4096,MemoryType::HostCached,4096,true);
    const auto b=pool.Request(4096,MemoryType::HostCached,4096,true);
    if(!upload.mapped || !a.mapped || !b.mapped || a.buffer==b.buffer) return 22;
    std::array<u32,2048> expected{};
    for(u32 i=0;i<expected.size();++i) expected[i]=0x45670000u+i;
    std::memcpy(upload.mapped,expected.data(),8192);
    upload.Flush();
    const auto tick=scheduler.CurrentTick();
    scheduler.Record([upload,a,b](vk::CommandBuffer cmd){
        const vk::BufferCopy first{.srcOffset=upload.offset,.dstOffset=a.offset,.size=4096};
        const vk::BufferCopy second{.srcOffset=upload.offset+4096,.dstOffset=b.offset,.size=4096};
        cmd.copyBuffer(upload.buffer->Handle(),a.buffer->Handle(),1,&first);
        cmd.copyBuffer(upload.buffer->Handle(),b.buffer->Handle(),1,&second);
    });
    scheduler.Flush();
    if(!scheduler.GetWorkSemaphore()->WaitFor(tick,10000000000ull)) {
        log("Original staging timeline: FAILED (timeout)");
        std::abort();
    }
    a.Invalidate(); b.Invalidate();
    if(std::memcmp(a.mapped,expected.data(),4096) ||
       std::memcmp(b.mapped,expected.data()+1024,4096)) return 23;
    log("Original staging upload and deferred readbacks: PASS");
    // FreeDeferred associates the release with the current (unsubmitted) tick.
    pool.FreeDeferred(a);
    const auto c=pool.Request(4096,MemoryType::HostCached,4096,true);
    if(!c.mapped || c.buffer==a.buffer || c.buffer==b.buffer) return 24;
    log("Original staging prevents premature reuse: PASS");
    pool.FreeDeferred(b);
    pool.FreeDeferred(c);
    const auto retire=scheduler.CurrentTick();
    scheduler.Flush();
    if(!scheduler.GetWorkSemaphore()->WaitFor(retire,10000000000ull)) {
        log("Original staging retirement timeline: FAILED (timeout)");
        std::abort();
    }
    const auto reused=pool.Request(4096,MemoryType::HostCached,4096,true);
    if(!reused.mapped || (reused.buffer!=a.buffer && reused.buffer!=b.buffer &&
                          reused.buffer!=c.buffer)) return 25;
    pool.FreeDeferred(reused);
    const auto final_tick=scheduler.CurrentTick();
    scheduler.Flush();
    if(!scheduler.GetWorkSemaphore()->WaitFor(final_tick,10000000000ull)) std::abort();
    pool.TickFrame();
    log("Original StagingBufferPool deferred retirement and reuse: PASS");
    return 0;
}
#endif
#ifdef TLOU_RUNTIME_LINK_TEST
static int test_texture_transfer(Vulkan::Instance& instance, Vulkan::Runtime& runtime,
                                 void (*log)(const char*)) {
    log("Original Runtime BC1 two-layer texture transfer: START");
    Common::SlotVector<VideoCore::ImageView> views;
    VideoCore::ImageInfo info{};
    info.type = AmdGpu::ImageType::Color2DArray;
    info.pixel_format = vk::Format::eBc1RgbaUnormBlock;
    info.props.is_block = 1;
    // Keep the base extent block-aligned and exercise partial BC1 blocks at mip 2.
    info.size = {28, 20, 1};
    info.resources.levels = 3;
    info.resources.layers = 2;
    info.pitch = 28;
    // Two packed layers at each level: 7x5, 4x3, and 2x2 blocks of 8 bytes.
    info.guest_size = 2 * (35 + 12 + 4) * 8;
    log("Creating BC1 image: 28x20 base, 3 mips, 2 layers; transferring mip 2 (7x5)");
    VideoCore::Image texture{instance, runtime, views, info};
    log("Original BC1 image allocation: PASS");

    constexpr u32 bytes = 1024;
    VideoCore::Buffer upload{instance, 0, bytes, VideoCore::MemoryType::HostUncached, "BC1 upload"};
    VideoCore::Buffer output{instance, 0, bytes, VideoCore::MemoryType::HostCached, "BC1 readback"};
    if (upload.mapped_data.size() < bytes || output.mapped_data.size() < bytes) return 28;
    std::array<u8, bytes> expected;
    expected.fill(0xcd);
    // Two 8-byte BC1 blocks per row, two block rows per layer.
    for (u32 i = 0; i < 64; ++i) {
        const u8 value = static_cast<u8>(17 + 3 * i);
        upload.mapped_data[i] = value;
        expected[512 + (i / 32) * 192 + ((i / 16) % 2) * 64 + i % 16] = value;
    }
    upload.Flush(0, 64);
    runtime.FillBuffer(&output, 0, bytes, 0xcdcdcdcdu);
    const std::array<vk::BufferImageCopy, 1> packed{{
        {.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = 2, .layerCount = 2},
         .imageExtent = {7, 5, 1}}
    }};
    auto padded = packed;
    padded[0].bufferOffset = 512;
    padded[0].bufferRowLength = 32;
    padded[0].bufferImageHeight = 12;
    runtime.UploadImage(&texture, &upload, packed);
    runtime.DownloadImage(&texture, &output, padded);
    runtime.FlushBarriers();
    auto& scheduler = runtime.GetScheduler();
    const auto tick = scheduler.CurrentTick();
    scheduler.Flush();
    if (!scheduler.GetWorkSemaphore()->WaitFor(tick, 10000000000ull)) {
        log("Original Runtime texture transfer timeline: FAILED");
        std::abort();
    }
    output.Invalidate(0, bytes);
    for (u32 i = 0; i < bytes; ++i) {
        if (output.mapped_data[i] != expected[i]) {
            char message[120];
            std::snprintf(message, sizeof(message), "BC1 mismatch at %u: expected %u, read %u",
                          i, unsigned(expected[i]), unsigned(output.mapped_data[i]));
            log(message);
            return 29;
        }
    }
    log("Original Runtime BC1 texture upload and padded readback: PASS (64 bytes, 960 guards)");
    return 0;
}

static int test_runtime(Vulkan::Instance& instance,void (*log)(const char*)) {
    log("Original Vulkan Runtime and BlitHelper: START");
    Vulkan::Scheduler scheduler{instance,false};
    scheduler.EnableHostReadBarrier();
    Vulkan::Runtime runtime{instance,scheduler};
    log("Original Vulkan Runtime and BlitHelper initialization: PASS");
    VideoCore::Buffer local{instance,0,4096,VideoCore::MemoryType::DeviceLocal,"Runtime source"};
    VideoCore::Buffer out{instance,0,4096,VideoCore::MemoryType::HostCached,"Runtime readback"};
    if(out.mapped_data.empty()) return 26;
    for(u32 round=0;round<3;++round) {
        const u32 pattern=0x24680000u+round;
        runtime.FillBuffer(&local,0,4096,pattern);
        runtime.InlineData(&local,12,0xabcdef01u);
        runtime.FillBuffer(&out,0,4096,0xdeadbeefu);
        const std::array<vk::BufferCopy,2> copies{{
            {.srcOffset=0,.dstOffset=256,.size=1024},
            {.srcOffset=2048,.dstOffset=2048,.size=1024}}};
        runtime.CopyBuffer(&local,&out,copies);
        runtime.FlushBarriers();
        const auto tick=scheduler.CurrentTick();
        scheduler.Flush();
        if(!scheduler.GetWorkSemaphore()->WaitFor(tick,10000000000ull)) {
            log("Original Vulkan Runtime timeline: FAILED (timeout)");
            std::abort();
        }
        out.Invalidate(0,4096);
        const auto* words=reinterpret_cast<const u32*>(out.mapped_data.data());
        for(u32 i=0;i<1024;++i) {
            const u32 expected=i==67 ? 0xabcdef01u :
                ((i>=64 && i<320) || (i>=512 && i<768)) ? pattern : 0xdeadbeefu;
            if(words[i]!=expected) return 27;
        }
    }
    log("Original Vulkan Runtime fill, inline update and tracked copies: PASS");
    return test_texture_transfer(instance, runtime, log);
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
    buffer_info.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT
#ifdef TLOU_DESCRIPTOR_LINK_TEST
        | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
#endif
        ;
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
 #ifdef TLOU_DESCRIPTOR_LINK_TEST
    if(!result) result=test_descriptors(instance,buffer,allocation,mapped.pMappedData,log);
#endif
    vmaDestroyBuffer(allocator,buffer,allocation);
#ifdef TLOU_BUFFER_LINK_TEST
    if(!result) result=test_buffers(instance,log);
#endif
#ifdef TLOU_STAGING_LINK_TEST
    if(!result) result=test_staging(instance,log);
#endif
#ifdef TLOU_RUNTIME_LINK_TEST
    if(!result) result=test_runtime(instance,log);
#endif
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
