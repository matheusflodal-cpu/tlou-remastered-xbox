// SPDX-License-Identifier: GPL-2.0-or-later
// Direct packaged ICD loading follows Cosmo/gow3_xbox's UWP present_bridge.cpp.
// No desktop Vulkan loader, registry ICD discovery, or software fallback.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <memory>
#include <cstring>
#include <utility>
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vector>
#include <string>
#include <cstdio>
#include <chrono>
#ifdef TLOU_DOZEN_SHADERS
#include "probe_shaders.h"
#endif



// The single-frame interop path mirrors Cosmo's UWP present_bridge.cpp:
// match adapter LUID, export a D3D12 resource, release Vulkan ownership,
// copy on a native direct queue, then present through CoreWindow.
using Microsoft::WRL::ComPtr;
struct NativeDisplay {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain3> swapchain;
    ComPtr<ID3D12Resource> source,dest;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    HANDLE event=nullptr;
    ~NativeDisplay() { if(event) CloseHandle(event); }
};
static NativeDisplay *retained_display=nullptr;
static int present_shared(VkPhysicalDevice physical,VkDevice device,VkDeviceMemory memory,
        PFN_vkGetInstanceProcAddr get,VkInstance instance,PFN_vkGetDeviceProcAddr proc,
        IUnknown *window,void (*log)(const char*),bool& pending) {
    if(!window || retained_display) return 50;
    auto props=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(get(instance,"vkGetPhysicalDeviceProperties2"));
    auto export_handle=reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(proc(device,"vkGetMemoryWin32HandleKHR"));
    if(!props||!export_handle) return 51;
    VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2}; p.pNext=&ids;
    props(physical,&p);
    if(!ids.deviceLUIDValid) return 52;
    LUID luid{}; static_assert(sizeof(luid)==VK_LUID_SIZE);
    std::memcpy(&luid,ids.deviceLUID,sizeof(luid));
    auto state=std::make_unique<NativeDisplay>();
    auto check=[&](HRESULT hr,const char* action) {
        if(SUCCEEDED(hr)) return true;
        char msg[192]; snprintf(msg,sizeof(msg),"%s: HRESULT 0x%08lx",action,static_cast<unsigned long>(hr));
        log(msg); return false;
    };
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    if(!check(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory)),"DXGI factory") ||
       !check(factory->EnumAdapterByLuid(luid,IID_PPV_ARGS(&adapter)),"Dozen LUID adapter") ||
       !check(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&state->device)),"Presentation D3D12 device")) return 53;
    log("Dozen and D3D12 adapter LUID match: PASS");
    VkMemoryGetWin32HandleInfoKHR hi{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
    hi.memory=memory; hi.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
    HANDLE shared=nullptr;
    if(export_handle(device,&hi,&shared)!=VK_SUCCESS || !shared) return 54;
    HRESULT opened=state->device->OpenSharedHandle(shared,IID_PPV_ARGS(&state->source));
    CloseHandle(shared);
    if(!check(opened,"D3D12 OpenSharedHandle")) return 55;
    log("Dozen shared D3D12 resource: PASS");
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
    if(!check(state->device->CreateCommandQueue(&qd,IID_PPV_ARGS(&state->queue)),"Native copy queue")) return 56;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width=1280; sd.Height=720; sd.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count=1; sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount=2; sd.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD; sd.Scaling=DXGI_SCALING_STRETCH;
    ComPtr<IDXGISwapChain1> chain;
    log("CoreWindow swapchain: START");
    if(!check(factory->CreateSwapChainForCoreWindow(state->queue.Get(),window,&sd,nullptr,&chain),"Create CoreWindow swapchain") ||
       !check(chain.As(&state->swapchain),"Query CoreWindow swapchain")) return 57;
    log("CoreWindow 720p swapchain: PASS");
    if(!check(state->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&state->allocator)),"Copy allocator") ||
       !check(state->device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,state->allocator.Get(),nullptr,IID_PPV_ARGS(&state->list)),"Copy command list") ||
       !check(state->device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&state->fence)),"Copy fence") ||
       !check(state->swapchain->GetBuffer(state->swapchain->GetCurrentBackBufferIndex(),IID_PPV_ARGS(&state->dest)),"CoreWindow backbuffer")) return 58;
    state->event=CreateEventExW(nullptr,nullptr,0,EVENT_ALL_ACCESS);
    if(!state->event) return 59;
    D3D12_RESOURCE_BARRIER barriers[2]{};
    for(auto& b:barriers) { b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; }
    barriers[0].Transition={state->source.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_SOURCE};
    barriers[1].Transition={state->dest.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_DEST};
    state->list->ResourceBarrier(2,barriers);
    state->list->CopyResource(state->dest.Get(),state->source.Get());
    for(auto& b:barriers) std::swap(b.Transition.StateBefore,b.Transition.StateAfter);
    state->list->ResourceBarrier(2,barriers);
    if(!check(state->list->Close(),"Close native copy list")) return 60;
    // Keep the native display and all in-flight resources alive even on failure.
    retained_display=state.release();
    ID3D12CommandList* lists[]={retained_display->list.Get()};
    log("D3D12 copy and CoreWindow Present: START");
    pending=true;
    retained_display->queue->ExecuteCommandLists(1,lists);
    HRESULT presented=retained_display->swapchain->Present(1,0);
    if(!check(retained_display->queue->Signal(retained_display->fence.Get(),1),"Signal native fence") ||
       !check(retained_display->fence->SetEventOnCompletion(1,retained_display->event),"Native fence event") ||
       WaitForSingleObject(retained_display->event,10000)!=WAIT_OBJECT_0 ||
       retained_display->fence->GetCompletedValue()!=1) return 61;
    pending=false;
    if(!check(presented,"Present CoreWindow frame") || presented!=S_OK) return 62;
    retained_display->source.Reset();
    retained_display->dest.Reset();
    retained_display->list.Reset();
    retained_display->allocator.Reset();
    log("Vulkan -> shared D3D12 image -> CoreWindow PRESENTED: PASS");
    return 0;
}


#ifdef TLOU_DOZEN_SHADERS
// Keep Vulkan pipeline/image-view objects live through GPU completion.

// Bounded, versioned diagnostic cache. The Vulkan header identifies the
// implementation; the outer checksum detects truncated/torn local writes.
// A cache failure is nonfatal and does not imply a driver cache hit.
static constexpr size_t cache_limit=16u*1024u*1024u;
struct CacheHeader {
    uint64_t magic=UINT64_C(0x3145484341434c54); // TL CACHE1, little endian
    uint32_t driver=0, size=0;
    uint64_t checksum=0;
};
static_assert(sizeof(CacheHeader)==24);
static uint64_t cache_hash(const std::vector<unsigned char>& bytes) {
    uint64_t h=UINT64_C(14695981039346656037);
    for(auto b:bytes) { h^=b; h*=UINT64_C(1099511628211); }
    return h;
}
static bool cache_compatible(const std::vector<unsigned char>& bytes,const VkPhysicalDeviceProperties& props) {
    if(bytes.size()<sizeof(VkPipelineCacheHeaderVersionOne)) return false;
    VkPipelineCacheHeaderVersionOne header{};
    std::memcpy(&header,bytes.data(),sizeof(header));
    return header.headerSize>=sizeof(header) && header.headerSize<=bytes.size() &&
        header.headerVersion==VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
        header.vendorID==props.vendorID && header.deviceID==props.deviceID &&
        !std::memcmp(header.pipelineCacheUUID,props.pipelineCacheUUID,VK_UUID_SIZE);
}
static std::vector<unsigned char> load_cache(const wchar_t* path,const VkPhysicalDeviceProperties& props,void (*log)(const char*)) {
    if(!path || !*path) return {};
    HANDLE file=CreateFile2(path,GENERIC_READ,FILE_SHARE_READ,OPEN_EXISTING,nullptr);
    if(file==INVALID_HANDLE_VALUE) { log("Dozen persistent cache: cold or unavailable"); return {}; }
    struct Close { HANDLE h; ~Close(){CloseHandle(h);} } close{file};
    LARGE_INTEGER length{};
    CacheHeader header{}; DWORD n=0;
    if(!GetFileSizeEx(file,&length) || length.QuadPart<static_cast<LONGLONG>(sizeof(header)) ||
       length.QuadPart>static_cast<LONGLONG>(sizeof(header)+cache_limit) ||
       !ReadFile(file,&header,sizeof(header),&n,nullptr)||n!=sizeof(header)||
       header.magic!=CacheHeader{}.magic||header.driver!=props.driverVersion||
       header.size!=length.QuadPart-sizeof(header)||header.size>cache_limit) {
        log("Dozen persistent cache: rejected header, size or driver version"); return {};
    }
    std::vector<unsigned char> bytes(header.size);
    if(!ReadFile(file,bytes.data(),header.size,&n,nullptr)||n!=header.size||
       cache_hash(bytes)!=header.checksum||!cache_compatible(bytes,props)) {
        log("Dozen persistent cache: rejected checksum or Vulkan UUID"); return {};
    }
    char msg[128]; snprintf(msg,sizeof(msg),"Dozen persistent cache: loaded %u bytes (compatible header)",header.size);
    log(msg); return bytes;
}
static bool store_cache(const wchar_t* path,const VkPhysicalDeviceProperties& props,const std::vector<unsigned char>& bytes) {
    if(!path||!*path||bytes.size()>cache_limit||!cache_compatible(bytes,props)) return false;
    CacheHeader header{}; header.driver=props.driverVersion; header.size=static_cast<uint32_t>(bytes.size());
    header.checksum=cache_hash(bytes);
    // Direct write is intentional for this diagnostic; partial writes are
    // rejected by size/checksum on next startup. Production needs atomic replacement.
    HANDLE file=CreateFile2(path,GENERIC_WRITE,0,CREATE_ALWAYS,nullptr);
    if(file==INVALID_HANDLE_VALUE) return false;
    DWORD n=0;
    bool ok=WriteFile(file,&header,sizeof(header),&n,nullptr)&&n==sizeof(header)&&
        WriteFile(file,bytes.data(),header.size,&n,nullptr)&&n==header.size&&FlushFileBuffers(file);
    CloseHandle(file); return ok;
}

#include "original_compute_probe.inc"
#ifdef TLOU_FULL_COMPILER_PROBE
#include "full_compiler_dispatch.inc"
#endif


#ifdef TLOU_ORIGINAL_SIRIT
// Exercise the original vendored SPIR-V assembler at runtime, rather than
// glslang. This constructs a synthetic fragment shader, not GCN translation.
#include <sirit/sirit.h>
extern "C" int tlou_original_ir_selftest(uint32_t*) noexcept;
static std::vector<uint32_t> assemble_probe_fragment(uint32_t channel) {
    Sirit::Module m{0x00010300};
    m.AddCapability(spv::Capability::Shader);
    m.SetMemoryModel(spv::AddressingModel::Logical,spv::MemoryModel::GLSL450);
    const auto tvoid=m.TypeVoid();
    const auto f32=m.TypeFloat(32);
    const auto f4=m.TypeVector(f32,4);
    const auto out=m.AddGlobalVariable(m.TypePointer(spv::StorageClass::Output,f4),spv::StorageClass::Output);
    m.Decorate(out,spv::Decoration::Location,0);
    const auto zero=m.Constant(f32,0.f),one=m.Constant(f32,1.f);
    const auto blue_channel=m.Constant(f32,float(channel)/255.f);
    const auto blue=m.ConstantComposite(f4,zero,zero,blue_channel,one);
    const auto fn=m.OpFunction(tvoid,spv::FunctionControlMask::MaskNone,m.TypeFunction(tvoid));
    m.AddLabel();
    m.OpStore(out,blue);
    m.OpReturn();
    m.OpFunctionEnd();
    m.AddEntryPoint(spv::ExecutionModel::Fragment,fn,"main",out);
    m.AddExecutionMode(fn,spv::ExecutionMode::OriginUpperLeft);
    return m.Assemble();
}
#endif

#ifdef TLOU_FULL_COMPILER_PROBE
extern "C" int tlou_full_compiler_fragment(uint32_t*,size_t,size_t*,void (*)(const char*)) noexcept;
extern "C" int tlou_full_compiler_texture(uint32_t*,size_t,size_t*,int,void (*)(const char*)) noexcept;
extern "C" int tlou_full_compiler_vertex(uint32_t*,size_t,size_t*,int,void (*)(const char*)) noexcept;
extern "C" int tlou_full_compiler_srt(uint32_t*,size_t,size_t*,uint32_t*,uint32_t*,uint32_t*,void (*)(const char*)) noexcept;
#endif
struct ProbeDraw {
    VkDevice device;
    PFN_vkGetDeviceProcAddr proc;
    VkPhysicalDeviceProperties properties{};
    const wchar_t* cache_path=nullptr;
    VkShaderModule vert=VK_NULL_HANDLE,frag=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkPipeline pipeline=VK_NULL_HANDLE;
    VkPipelineCache cache=VK_NULL_HANDLE;
    VkImageView view=VK_NULL_HANDLE;
#ifdef TLOU_FULL_COMPILER_PROBE
    VkPhysicalDeviceMemoryProperties memory_properties{};
    VkBuffer flat_buffers[2]{};
    VkDeviceMemory flat_memory[2]{};
    VkDescriptorSetLayout flat_layout=VK_NULL_HANDLE;
    VkDescriptorPool flat_pool=VK_NULL_HANDLE;
    VkDescriptorSet flat_sets[2]{};
    bool texture_test=false;
    bool sampler_test=false;
    bool indexed_test=false;
    bool vertex_fetch=false;
    bool depth_test=false;
    bool stencil_test=false;
    VkFormat depth_format() const {return stencil_test?VK_FORMAT_D32_SFLOAT_S8_UINT:VK_FORMAT_D32_SFLOAT;}
    VkImage depth_image=VK_NULL_HANDLE;
    VkDeviceMemory depth_memory=VK_NULL_HANDLE;
    VkImageView depth_view=VK_NULL_HANDLE;
    static constexpr VkDeviceSize index_offset=1024,vertex_offset=2048,vertex_bytes=96;
    int prepare_depth(VkCommandBuffer cmd,uint32_t width,uint32_t height,void (*log)(const char*)) {
#define LOAD(name) auto name=reinterpret_cast<PFN_##name>(proc(device,#name)); if(!name)return 201
        LOAD(vkCreateImage); LOAD(vkGetImageMemoryRequirements2); LOAD(vkAllocateMemory);
        LOAD(vkBindImageMemory); LOAD(vkCreateImageView); LOAD(vkCmdPipelineBarrier);
#undef LOAD
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        // The reference dzn image path strips the depth attachment usage
        // when selecting the backing DXGI format. Mutable creation can
        // select R32_TYPELESS on drivers without relaxed format casting.
        ii.flags=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        ii.imageType=VK_IMAGE_TYPE_2D;ii.format=depth_format();
        ii.extent={width,height,1};ii.mipLevels=1;ii.arrayLayers=1;
        ii.samples=VK_SAMPLE_COUNT_1_BIT;ii.tiling=VK_IMAGE_TILING_OPTIMAL;
        ii.usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        ii.sharingMode=VK_SHARING_MODE_EXCLUSIVE;ii.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        log(stencil_test?"Dozen mutable D32S8 depth/stencil image: START":"Dozen mutable D32 depth image: START");
        if(vkCreateImage(device,&ii,nullptr,&depth_image)!=VK_SUCCESS)return 202;
        VkMemoryDedicatedRequirements dedicated_req{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
        VkMemoryRequirements2 req2{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
        req2.pNext=&dedicated_req;
        VkImageMemoryRequirementsInfo2 query{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2};
        query.image=depth_image;
        vkGetImageMemoryRequirements2(device,&query,&req2);
        const auto& req=req2.memoryRequirements;
        char msg[240];
        snprintf(msg,sizeof(msg),"Dozen D32 memory: size=%llu alignment=%llu types=%08x dedicated_required=%u preferred=%u",
            static_cast<unsigned long long>(req.size),static_cast<unsigned long long>(req.alignment),
            req.memoryTypeBits,unsigned(dedicated_req.requiresDedicatedAllocation),
            unsigned(dedicated_req.prefersDedicatedAllocation));log(msg);
        if(!req.size||req.size==UINT64_MAX||!req.alignment||!req.memoryTypeBits) {
            log("Dozen mutable D32 image returned invalid memory requirements; no allocation attempted");
            return 207;
        }
        log("Dozen mutable D32 image memory requirements: PASS");
        uint32_t type=UINT32_MAX;int best=-1;
        for(uint32_t i=0;i<memory_properties.memoryTypeCount;++i) {
            if(!(req.memoryTypeBits&(1u<<i)))continue;
            const auto flags=memory_properties.memoryTypes[i].propertyFlags;
            snprintf(msg,sizeof(msg),"Dozen D32 compatible memory type %u flags=%08x heap=%u",
                i,unsigned(flags),memory_properties.memoryTypes[i].heapIndex);log(msg);
            // Prefer an unmapped device-local type: dzn's dedicated image
            // path creates a committed D3D12 resource, not a placed one.
            int score=((flags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)?2:0)+
                      ((flags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)?0:4);
            if(score>best){type=i;best=score;}
        }
        if(type==UINT32_MAX)return 203;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image=depth_image;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.pNext=&dedicated;ai.allocationSize=req.size;ai.memoryTypeIndex=type;
        auto status=vkAllocateMemory(device,&ai,nullptr,&depth_memory);
        snprintf(msg,sizeof(msg),"Dozen D32 dedicated vkAllocateMemory type=%u VkResult=%d",type,int(status));log(msg);
        if(status!=VK_SUCCESS)return 204;
        status=vkBindImageMemory(device,depth_image,depth_memory,0);
        snprintf(msg,sizeof(msg),"Dozen D32 dedicated vkBindImageMemory VkResult=%d",int(status));log(msg);
        if(status!=VK_SUCCESS)return 206;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image=depth_image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=depth_format();
        vi.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
        if(stencil_test)vi.subresourceRange.aspectMask|=VK_IMAGE_ASPECT_STENCIL_BIT;
        if(vkCreateImageView(device,&vi,nullptr,&depth_view)!=VK_SUCCESS)return 205;
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.dstAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;barrier.newLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=depth_image;barrier.subresourceRange=vi.subresourceRange;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            0,0,nullptr,0,nullptr,1,&barrier);
        log(stencil_test?"Dozen D32S8 depth/stencil attachment allocated and transitioned: PASS":"Dozen D32 depth attachment allocated and transitioned: PASS (mutable format, dedicated memory)");
        return 0;
    }
    VkSampler texture_sampler=VK_NULL_HANDLE;
    VkImage textures[2]{};
    VkDeviceMemory texture_memory[2]{};
    VkImageView texture_views[2]{};
    VkBuffer staging=VK_NULL_HANDLE;
    VkDeviceMemory staging_memory=VK_NULL_HANDLE;
    int prepare_texture(VkCommandBuffer cmd,void (*log)(const char*)) {
#define LOAD(name) auto name=reinterpret_cast<PFN_##name>(proc(device,#name)); if(!name)return 171
        LOAD(vkCreateImage); LOAD(vkGetImageMemoryRequirements); LOAD(vkBindImageMemory);
        LOAD(vkCreateImageView); LOAD(vkCreateBuffer); LOAD(vkGetBufferMemoryRequirements);
        LOAD(vkBindBufferMemory); LOAD(vkAllocateMemory); LOAD(vkMapMemory); LOAD(vkUnmapMemory);
        LOAD(vkFlushMappedMemoryRanges); LOAD(vkCreateDescriptorSetLayout); LOAD(vkCreateDescriptorPool);
        LOAD(vkAllocateDescriptorSets); LOAD(vkUpdateDescriptorSets);
        LOAD(vkCmdPipelineBarrier); LOAD(vkCmdCopyBufferToImage); LOAD(vkCreateSampler);
#undef LOAD
        auto choose=[&](uint32_t bits,VkMemoryPropertyFlags required,VkMemoryPropertyFlags preferred) {
            uint32_t fallback=UINT32_MAX;
            for(uint32_t j=0;j<memory_properties.memoryTypeCount;++j) {
                auto flags=memory_properties.memoryTypes[j].propertyFlags;
                if(!(bits&(1u<<j))||(flags&required)!=required)continue;
                if((flags&preferred)==preferred)return j;
                if(fallback==UINT32_MAX)fallback=j;
            }
            return fallback;
        };
        // Match the original synthetic 2x2 T# with 64 texels per row.
        // Two independent images, with distinct (0,0) texels and red
        // sentinels everywhere else. The original shader fetches (0,0).
        constexpr VkDeviceSize pitch=64*4, slice=pitch*2;
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        static_assert(slice*2==index_offset);
        if(vertex_fetch&&vertex_offset%properties.limits.minStorageBufferOffsetAlignment)return 185;
        const VkDeviceSize position_bytes=depth_test?2*vertex_bytes:vertex_bytes;
        bi.size=vertex_fetch?vertex_offset+position_bytes:slice*2+(indexed_test?6*sizeof(uint16_t):0);
        bi.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if(sampler_test)bi.usage|=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        if(indexed_test)bi.usage|=VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        if(vkCreateBuffer(device,&bi,nullptr,&staging)!=VK_SUCCESS)return 172;
        VkMemoryRequirements br{};vkGetBufferMemoryRequirements(device,staging,&br);
        auto bt=choose(br.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if(bt==UINT32_MAX)return 173;
        VkMemoryAllocateInfo ba{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ba.allocationSize=br.size;ba.memoryTypeIndex=bt;
        if(vkAllocateMemory(device,&ba,nullptr,&staging_memory)!=VK_SUCCESS||
           vkBindBufferMemory(device,staging,staging_memory,0)!=VK_SUCCESS)return 174;
        void* mapped=nullptr;
        if(vkMapMemory(device,staging_memory,0,VK_WHOLE_SIZE,0,&mapped)!=VK_SUCCESS)return 175;
        auto* pixels=static_cast<uint32_t*>(mapped);
        for(size_t j=0;j<slice*2/4;++j)pixels[j]=0xff0000ffu;
        pixels[0]=0xff00ffffu; // yellow RGBA
        pixels[slice/4]=0xffffff00u; // cyan RGBA
        if(indexed_test) {
            // First triangle is degenerate, second is the full-screen
            // triangle with permuted indices and a nonzero base vertex.
            const uint16_t indices[6]={0,0,0,5,7,6};
            std::memcpy(static_cast<unsigned char*>(mapped)+index_offset,indices,sizeof(indices));
        }
        if(vertex_fetch) {
            const float records[3][8]={
                {99,99,-1,-1,0.5f,1,99,99},
                {99,99, 3,-1,0.5f,1,99,99},
                {99,99,-1, 3,0.5f,1,99,99}};
            static_assert(sizeof(records)==vertex_bytes);
            std::memcpy(static_cast<unsigned char*>(mapped)+vertex_offset,records,sizeof(records));
            if(depth_test) {
                float far_records[3][8];std::memcpy(far_records,records,sizeof(records));
                for(auto& row:far_records)row[4]=0.75f;
                std::memcpy(static_cast<unsigned char*>(mapped)+vertex_offset+vertex_bytes,far_records,sizeof(far_records));
            }
        }
        VkResult flush=VK_SUCCESS;
        if(!(memory_properties.memoryTypes[bt].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            VkMappedMemoryRange mr{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
            mr.memory=staging_memory;mr.size=VK_WHOLE_SIZE;
            flush=vkFlushMappedMemoryRanges(device,1,&mr);
        }
        vkUnmapMemory(device,staging_memory);
        if(flush!=VK_SUCCESS)return 176;
        VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        host.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT;host.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        host.buffer=staging;host.size=VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&host,0,nullptr);
        if(indexed_test) {
            host.dstAccessMask=VK_ACCESS_INDEX_READ_BIT;
            host.offset=index_offset;host.size=6*sizeof(uint16_t);
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,0,0,nullptr,1,&host,0,nullptr);
            log("Original vertex index data uploaded: PASS (uint16, firstIndex=3, vertexOffset=-5)");
        }
        if(vertex_fetch) {
            host.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;host.offset=vertex_offset;host.size=position_bytes;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,0,0,nullptr,1,&host,0,nullptr);
            log("Original V# vertex records uploaded: PASS");
        }
        for(unsigned i=0;i<2;++i) {
            VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ii.imageType=VK_IMAGE_TYPE_2D;ii.format=VK_FORMAT_R8G8B8A8_UNORM;
            ii.extent={2,2,1};ii.mipLevels=1;ii.arrayLayers=1;
            ii.samples=VK_SAMPLE_COUNT_1_BIT;ii.tiling=VK_IMAGE_TILING_OPTIMAL;
            ii.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
            ii.sharingMode=VK_SHARING_MODE_EXCLUSIVE;ii.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
            if(vkCreateImage(device,&ii,nullptr,&textures[i])!=VK_SUCCESS)return 177;
            VkMemoryRequirements req{};vkGetImageMemoryRequirements(device,textures[i],&req);
            auto type=choose(req.memoryTypeBits,0,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if(type==UINT32_MAX)return 178;
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=req.size;ai.memoryTypeIndex=type;
            if(vkAllocateMemory(device,&ai,nullptr,&texture_memory[i])!=VK_SUCCESS||
               vkBindImageMemory(device,textures[i],texture_memory[i],0)!=VK_SUCCESS)return 179;
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image=textures[i];vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=ii.format;
            vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            if(vkCreateImageView(device,&vi,nullptr,&texture_views[i])!=VK_SUCCESS)return 180;
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
            barrier.image=textures[i];barrier.subresourceRange=vi.subresourceRange;
            barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
            VkBufferImageCopy copy{};
            copy.bufferOffset=i*slice;copy.bufferRowLength=64;copy.bufferImageHeight=2;
            copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={2,2,1};
            vkCmdCopyBufferToImage(cmd,staging,textures[i],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
            barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        }
        const uint32_t vertex_bindings=vertex_fetch?2u:sampler_test?1u:0u;
        VkDescriptorSetLayoutBinding bindings[4]{};
        bindings[0]={vertex_bindings,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        bindings[1]={vertex_bindings+1,VK_DESCRIPTOR_TYPE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        bindings[2]={vertex_fetch?1u:0u,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr};
        bindings[3]={0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr};
        if(sampler_test) {
            VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            si.magFilter=si.minFilter=VK_FILTER_LINEAR;
            si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
            si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            si.maxLod=0.f;si.maxAnisotropy=1.f;
            if(vkCreateSampler(device,&si,nullptr,&texture_sampler)!=VK_SUCCESS)return 184;
        }
        VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dl.bindingCount=vertex_fetch?4:sampler_test?3:1;dl.pBindings=bindings;
        if(vkCreateDescriptorSetLayout(device,&dl,nullptr,&flat_layout)!=VK_SUCCESS)return 181;
        VkDescriptorPoolSize ps[3]={{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,2},{VK_DESCRIPTOR_TYPE_SAMPLER,2},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,vertex_fetch?4u:2u}};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets=2;dp.poolSizeCount=sampler_test?3:1;dp.pPoolSizes=ps;
        if(vkCreateDescriptorPool(device,&dp,nullptr,&flat_pool)!=VK_SUCCESS)return 182;
        VkDescriptorSetLayout layouts[2]={flat_layout,flat_layout};
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool=flat_pool;da.descriptorSetCount=2;da.pSetLayouts=layouts;
        if(vkAllocateDescriptorSets(device,&da,flat_sets)!=VK_SUCCESS)return 183;
        VkDescriptorImageInfo infos[2]{};VkWriteDescriptorSet writes[2]{};
        for(unsigned i=0;i<2;++i) {
            infos[i].imageView=texture_views[i];infos[i].imageLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;writes[i].dstSet=flat_sets[i];
            writes[i].dstBinding=vertex_bindings;writes[i].descriptorCount=1;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            writes[i].pImageInfo=&infos[i];
        }
        vkUpdateDescriptorSets(device,2,writes,0,nullptr);
        if(sampler_test) {
            VkDescriptorImageInfo si{};si.sampler=texture_sampler;
            for(unsigned i=0;i<2;++i) {
                writes[i].dstBinding=vertex_bindings+1;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_SAMPLER;
                writes[i].pImageInfo=&si;
            }
            vkUpdateDescriptorSets(device,2,writes,0,nullptr);
            // No clip planes are enabled, so the original vertex shader
            // does not read this storage descriptor. Supply valid backing
            // instead of requiring optional nullDescriptor support.
            VkDescriptorBufferInfo clip{staging,0,96};
            for(unsigned i=0;i<2;++i) {
                writes[i].dstBinding=vertex_fetch?1u:0u;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                writes[i].pImageInfo=nullptr;writes[i].pBufferInfo=&clip;
            }
            vkUpdateDescriptorSets(device,2,writes,0,nullptr);
            if(vertex_fetch) {
                VkDescriptorBufferInfo positions{staging,vertex_offset,position_bytes};
                for(unsigned i=0;i<2;++i) {
                    writes[i].dstBinding=0;writes[i].pBufferInfo=&positions;
                }
                vkUpdateDescriptorSets(device,2,writes,0,nullptr);
                log("Original V# vertex storage descriptor binding: PASS");
            }
            log("Original vertex clip-plane and fragment texture/sampler bindings: PASS");
            log("Original sampler linear clamp Vulkan binding: PASS");
        }
        log("Original texture upload and two sampled-image descriptors recorded: PASS");
        return 0;
    }
    int prepare_flat(const uint32_t (&flat)[2][17],void (*log)(const char*)) {
#define LOAD(name) auto name=reinterpret_cast<PFN_##name>(proc(device,#name)); if(!name) return 151
        LOAD(vkCreateBuffer); LOAD(vkGetBufferMemoryRequirements);
        LOAD(vkAllocateMemory); LOAD(vkBindBufferMemory);
        LOAD(vkMapMemory); LOAD(vkUnmapMemory); LOAD(vkFlushMappedMemoryRanges);
        LOAD(vkCreateDescriptorSetLayout); LOAD(vkCreateDescriptorPool);
        LOAD(vkAllocateDescriptorSets); LOAD(vkUpdateDescriptorSets);
#undef LOAD
        constexpr VkDeviceSize bytes=17*sizeof(uint32_t);
        for(unsigned i=0;i<2;++i) {
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bi.size=bytes;bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
            if(vkCreateBuffer(device,&bi,nullptr,&flat_buffers[i])!=VK_SUCCESS)return 152;
            VkMemoryRequirements req{};vkGetBufferMemoryRequirements(device,flat_buffers[i],&req);
            uint32_t type=UINT32_MAX;
            for(uint32_t j=0;j<memory_properties.memoryTypeCount;++j) {
                auto flags=memory_properties.memoryTypes[j].propertyFlags;
                if(!(req.memoryTypeBits&(1u<<j))||!(flags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))continue;
                if(type==UINT32_MAX)type=j;
                if(flags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT){type=j;break;}
            }
            if(type==UINT32_MAX)return 153;
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ai.allocationSize=req.size;ai.memoryTypeIndex=type;
            if(vkAllocateMemory(device,&ai,nullptr,&flat_memory[i])!=VK_SUCCESS||
               vkBindBufferMemory(device,flat_buffers[i],flat_memory[i],0)!=VK_SUCCESS)return 154;
            void* mapped=nullptr;
            if(vkMapMemory(device,flat_memory[i],0,VK_WHOLE_SIZE,0,&mapped)!=VK_SUCCESS)return 155;
            std::memcpy(mapped,flat[i],bytes);
            VkResult flush=VK_SUCCESS;
            if(!(memory_properties.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
                range.memory=flat_memory[i];range.size=VK_WHOLE_SIZE;
                flush=vkFlushMappedMemoryRanges(device,1,&range);
            }
            vkUnmapMemory(device,flat_memory[i]);
            if(flush!=VK_SUCCESS)return 156;
        }
        VkDescriptorSetLayoutBinding binding{};
        binding.binding=0;binding.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        binding.descriptorCount=1;binding.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dl.bindingCount=1;dl.pBindings=&binding;
        if(vkCreateDescriptorSetLayout(device,&dl,nullptr,&flat_layout)!=VK_SUCCESS)return 157;
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets=2;dp.poolSizeCount=1;dp.pPoolSizes=&ps;
        if(vkCreateDescriptorPool(device,&dp,nullptr,&flat_pool)!=VK_SUCCESS)return 158;
        VkDescriptorSetLayout layouts[2]={flat_layout,flat_layout};
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool=flat_pool;da.descriptorSetCount=2;da.pSetLayouts=layouts;
        if(vkAllocateDescriptorSets(device,&da,flat_sets)!=VK_SUCCESS)return 159;
        VkDescriptorBufferInfo infos[2]{};VkWriteDescriptorSet writes[2]{};
        for(unsigned i=0;i<2;++i) {
            infos[i]={flat_buffers[i],0,bytes};
            writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet=flat_sets[i];writes[i].dstBinding=0;
            writes[i].descriptorCount=1;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo=&infos[i];
        }
        vkUpdateDescriptorSets(device,2,writes,0,nullptr);
        log("Original SRT snapshots uploaded to two Vulkan storage descriptors: PASS");
        return 0;
    }
#endif
    void destroy() {
#define FREE_OBJ(fn,obj) if(obj) reinterpret_cast<PFN_##fn>(proc(device,#fn))(device,obj,nullptr)
        FREE_OBJ(vkDestroyPipeline,pipeline);
        FREE_OBJ(vkDestroyPipelineCache,cache);
        FREE_OBJ(vkDestroyPipelineLayout,layout);
        FREE_OBJ(vkDestroyShaderModule,frag);
        FREE_OBJ(vkDestroyShaderModule,vert);
        FREE_OBJ(vkDestroyImageView,view);
#ifdef TLOU_FULL_COMPILER_PROBE
        FREE_OBJ(vkDestroyDescriptorPool,flat_pool);
        FREE_OBJ(vkDestroyDescriptorSetLayout,flat_layout);
        FREE_OBJ(vkDestroyImageView,depth_view);
        FREE_OBJ(vkDestroyImage,depth_image);
        FREE_OBJ(vkFreeMemory,depth_memory);
        FREE_OBJ(vkDestroySampler,texture_sampler);
        FREE_OBJ(vkDestroyBuffer,staging);
        FREE_OBJ(vkFreeMemory,staging_memory);
        for(unsigned i=0;i<2;++i) {
            FREE_OBJ(vkDestroyImageView,texture_views[i]);
            FREE_OBJ(vkDestroyImage,textures[i]);
            FREE_OBJ(vkFreeMemory,texture_memory[i]);
            FREE_OBJ(vkDestroyBuffer,flat_buffers[i]);
            FREE_OBJ(vkFreeMemory,flat_memory[i]);
        }
#endif
#undef FREE_OBJ
    }
    void save(void (*log)(const char*)) {
        auto data=reinterpret_cast<PFN_vkGetPipelineCacheData>(proc(device,"vkGetPipelineCacheData"));
        if(!data||!cache) { log("Dozen persistent cache: export unavailable"); return; }
        size_t size=0;
        if(data(device,cache,&size,nullptr)!=VK_SUCCESS||size<sizeof(VkPipelineCacheHeaderVersionOne)||size>cache_limit) {
            log("Dozen persistent cache: invalid export size"); return;
        }
        std::vector<unsigned char> bytes(size);
        if(data(device,cache,&size,bytes.data())!=VK_SUCCESS||size>bytes.size()) {
            log("Dozen persistent cache: export failed"); return;
        }
        bytes.resize(size);
        if(!store_cache(cache_path,properties,bytes)) { log("Dozen persistent cache: save FAILED"); return; }
        auto roundtrip=load_cache(cache_path,properties,log);
        if(roundtrip!=bytes) { log("Dozen persistent cache: roundtrip FAILED"); return; }
        char msg[160]; snprintf(msg,sizeof(msg),"Dozen persistent cache: saved and verified %zu bytes (%s)",size,
            size>sizeof(VkPipelineCacheHeaderVersionOne)?"contains driver payload":"header only; no reusable payload proven");
        log(msg);
    }
    int record(VkCommandBuffer cmd,VkImage image,uint32_t width,uint32_t height,void (*log)(const char*)) {
#define LOAD(name) auto name=reinterpret_cast<PFN_##name>(proc(device,#name)); if(!name) return 70
        LOAD(vkCreateShaderModule); LOAD(vkDestroyShaderModule);
        LOAD(vkCreatePipelineLayout); LOAD(vkDestroyPipelineLayout);
        LOAD(vkCreateGraphicsPipelines); LOAD(vkDestroyPipeline);
        LOAD(vkCreatePipelineCache); LOAD(vkDestroyPipelineCache);
        LOAD(vkCreateImageView); LOAD(vkDestroyImageView);
        LOAD(vkCmdBindPipeline); LOAD(vkCmdDraw);
#ifdef TLOU_FULL_COMPILER_PROBE
        LOAD(vkCmdPushConstants); LOAD(vkCmdBindDescriptorSets); LOAD(vkCmdSetScissor); LOAD(vkCmdPipelineBarrier);
        LOAD(vkCmdBindIndexBuffer); LOAD(vkCmdDrawIndexed); LOAD(vkCmdSetStencilReference);
#endif
        LOAD(vkCmdBeginRenderingKHR); LOAD(vkCmdEndRenderingKHR);
#undef LOAD
        log("Dozen SPIR-V shader modules: START");
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize=sizeof(probe_vert_spv); sm.pCode=probe_vert_spv;
#ifdef TLOU_FULL_COMPILER_PROBE
        std::vector<uint32_t> translated_vertex(4096);
        if(sampler_test) {
            size_t count=0;
            int result=tlou_full_compiler_vertex(translated_vertex.data(),translated_vertex.size(),&count,depth_test?2:vertex_fetch?1:0,log);
            if(result) {char msg[100];snprintf(msg,sizeof(msg),"Original GCN vertex FAILED stage %d",result);log(msg);return 190+result;}
            sm.codeSize=count*sizeof(uint32_t);sm.pCode=translated_vertex.data();
        }
#endif
        if(vkCreateShaderModule(device,&sm,nullptr,&vert)!=VK_SUCCESS) return 71;
#ifdef TLOU_ORIGINAL_SIRIT
        log("Original Sirit runtime SPIR-V assembly: START");
        uint32_t channel=0;
        log("Original IR emitter, dominators and constant propagation: START");
        const int ir_result=tlou_original_ir_selftest(&channel);
        if(ir_result||channel!=255) { char msg[100]; snprintf(msg,sizeof(msg),"Original IR optimization FAILED stage %d",ir_result); log(msg); return 78; }
        log("Original IR emitter, dominators and constant propagation: PASS (19 + 23 + 213 = 255)");
        const auto generated=assemble_probe_fragment(channel);
        if(generated.size()<5||generated[0]!=0x07230203u) return 77;
        sm.codeSize=generated.size()*sizeof(uint32_t); sm.pCode=generated.data();
        log("Original Sirit runtime SPIR-V assembly: PASS");
#else
        sm.codeSize=sizeof(probe_frag_spv); sm.pCode=probe_frag_spv;
#endif
#ifdef TLOU_FULL_COMPILER_PROBE
        // Keep the original IR/Sirit selftest above, but the actual draw must
        // use only the SPIR-V generated by TranslateProgram and EmitSPIRV.
        std::vector<uint32_t> translated(4096);
        size_t translated_words=0;
        const int translated_result=tlou_full_compiler_fragment(translated.data(),translated.size(),&translated_words,log);
        if(translated_result) {
            char msg[100]; snprintf(msg,sizeof(msg),"Original GCN fragment FAILED stage %d",translated_result); log(msg); return 130+translated_result;
        }
        // Preserve the resource-free translation check above. Render the
        // resource-backed shader instead, using two actual walker snapshots.
        uint32_t flat[2][17]{};
        uint32_t aux[32]{};
        if(texture_test) {
            int texture=tlou_full_compiler_texture(translated.data(),translated.size(),&translated_words,vertex_fetch?2:sampler_test?1:0,log);
            if(texture) {char msg[100];snprintf(msg,sizeof(msg),"Original texture translation FAILED stage %d",texture);log(msg);return 160+texture;}
            int result=prepare_texture(cmd,log);
            if(result)return result;
        } else {
        int srt_result=tlou_full_compiler_srt(translated.data(),translated.size(),&translated_words,flat[0],flat[1],aux,log);
        if(srt_result) {char msg[100];snprintf(msg,sizeof(msg),"Original SRT diagnostic FAILED stage %d",srt_result);log(msg);return 140+srt_result;}
        int flat_result=prepare_flat(flat,log);
        if(flat_result)return flat_result;
        }
        sm.codeSize=translated_words*4; sm.pCode=translated.data();
#endif
        if(vkCreateShaderModule(device,&sm,nullptr,&frag)!=VK_SUCCESS) return 72;
        log("Dozen SPIR-V shader modules: PASS");
#ifdef TLOU_FULL_COMPILER_PROBE
        if(sampler_test)log("Original GCN vertex and fragment shader modules: PASS");
#endif
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
#ifdef TLOU_FULL_COMPILER_PROBE
        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT,0,128};
        if(vertex_fetch)push.stageFlags|=VK_SHADER_STAGE_VERTEX_BIT;
        li.pushConstantRangeCount=1; li.pPushConstantRanges=&push;
        li.setLayoutCount=1;li.pSetLayouts=&flat_layout;
#endif
        if(vkCreatePipelineLayout(device,&li,nullptr,&layout)!=VK_SUCCESS) return 73;
        VkPipelineCacheCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        auto initial=load_cache(cache_path,properties,log);
        pci.initialDataSize=initial.size(); pci.pInitialData=initial.empty()?nullptr:initial.data();
        auto cache_result=vkCreatePipelineCache(device,&pci,nullptr,&cache);
        if(cache_result!=VK_SUCCESS && !initial.empty()) {
            log("Dozen persistent cache: driver rejected initial data; retry empty");
            cache=VK_NULL_HANDLE; pci.initialDataSize=0; pci.pInitialData=nullptr;
            cache_result=vkCreatePipelineCache(device,&pci,nullptr,&cache);
        }
        if(cache_result!=VK_SUCCESS) return 74;
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType=stages[1].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT; stages[0].module=vert; stages[0].pName="main";
        stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module=frag; stages[1].pName="main";
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkViewport viewport{0,0,float(width),float(height),0,1};
        VkRect2D scissor{{0,0},{width/2,height}};
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount=1; vp.pViewports=&viewport; vp.scissorCount=1; vp.pScissors=&scissor;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode=VK_POLYGON_MODE_FILL; rs.cullMode=VK_CULL_MODE_NONE;
        rs.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth=1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount=1; cb.pAttachments=&blend;
        VkFormat format=VK_FORMAT_R8G8B8A8_UNORM;
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        rendering.colorAttachmentCount=1; rendering.pColorAttachmentFormats=&format;
        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gp.pNext=&rendering; gp.stageCount=2; gp.pStages=stages;
        gp.pVertexInputState=&vi; gp.pInputAssemblyState=&ia; gp.pViewportState=&vp;
        gp.pRasterizationState=&rs; gp.pMultisampleState=&ms; gp.pColorBlendState=&cb; gp.layout=layout;
#ifdef TLOU_FULL_COMPILER_PROBE
        VkPipelineDepthStencilStateCreateInfo depth_state{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        if(depth_test) {
            int result=prepare_depth(cmd,width,height,log);
            if(result)return result;
            depth_state.depthTestEnable=VK_TRUE;depth_state.depthWriteEnable=VK_TRUE;
            depth_state.depthCompareOp=VK_COMPARE_OP_LESS;
            rendering.depthAttachmentFormat=depth_format();
            gp.pDepthStencilState=&depth_state;
            if(stencil_test) {
                rendering.stencilAttachmentFormat=depth_format();
                depth_state.stencilTestEnable=VK_TRUE;
                VkStencilOpState st{};
                st.failOp=VK_STENCIL_OP_KEEP;st.passOp=VK_STENCIL_OP_INCREMENT_AND_CLAMP;
                st.depthFailOp=VK_STENCIL_OP_KEEP;st.compareOp=VK_COMPARE_OP_EQUAL;
                st.compareMask=0xff;st.writeMask=0xff;
                depth_state.front=depth_state.back=st;
            }
        }
        VkDynamicState dynamic_states[]={VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_STENCIL_REFERENCE};
        VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        ds.dynamicStateCount=stencil_test?2:1;ds.pDynamicStates=dynamic_states;gp.pDynamicState=&ds;
#endif
        log("Dozen graphics PSO compilation: START");
        auto started=std::chrono::steady_clock::now();
        auto status=vkCreateGraphicsPipelines(device,cache,1,&gp,nullptr,&pipeline);
        auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
        char timing[128]; snprintf(timing,sizeof(timing),"Dozen graphics PSO creation time: %.3f ms",elapsed); log(timing);
        if(status!=VK_SUCCESS) { char msg[96]; snprintf(msg,sizeof(msg),"Graphics PSO VkResult %d",int(status)); log(msg); return 75; }
        log("Dozen graphics PSO compilation: PASS");
        VkImageViewCreateInfo iv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        iv.image=image; iv.viewType=VK_IMAGE_VIEW_TYPE_2D; iv.format=format;
        iv.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        if(vkCreateImageView(device,&iv,nullptr,&view)!=VK_SUCCESS) return 76;
        VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        attachment.imageView=view; attachment.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; attachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        attachment.clearValue.color.float32[1]=1; attachment.clearValue.color.float32[3]=1;
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea={{0,0},{width,height}}; ri.layerCount=1; ri.colorAttachmentCount=1; ri.pColorAttachments=&attachment;
#ifdef TLOU_FULL_COMPILER_PROBE
        VkRenderingAttachmentInfo depth_attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        if(depth_test) {
            depth_attachment.imageView=depth_view;
            depth_attachment.imageLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depth_attachment.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth_attachment.storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth_attachment.clearValue.depthStencil={1.f,0};
            ri.pDepthAttachment=&depth_attachment;
            if(stencil_test)ri.pStencilAttachment=&depth_attachment;
        }
#endif
        log("Dozen dynamic rendering and vkCmdDraw: START");
#ifdef TLOU_FULL_COMPILER_PROBE
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT;host.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,1,&host,0,nullptr,0,nullptr);
#endif
        vkCmdBeginRenderingKHR(cmd,&ri);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
#ifdef TLOU_FULL_COMPILER_PROBE
        vkCmdPushConstants(cmd,layout,push.stageFlags,0,sizeof(aux),aux);
        if(indexed_test) {
            vkCmdBindIndexBuffer(cmd,staging,index_offset,VK_INDEX_TYPE_UINT16);
            // A degenerate triangle must leave the right half untouched.
            VkRect2D sentinel{{static_cast<int32_t>(width/2),0},{width/2,height}};
            vkCmdSetScissor(cmd,0,1,&sentinel);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&flat_sets[0],0,nullptr);
            if(stencil_test)vkCmdSetStencilReference(cmd,VK_STENCIL_FACE_FRONT_AND_BACK,0);
            vkCmdDrawIndexed(cmd,3,1,0,0,0);
            if(stencil_test) {
                // Nondegenerate near triangle on untouched right half must
                // fail stencil EQUAL (clear 0 versus reference 1).
                vkCmdSetStencilReference(cmd,VK_STENCIL_FACE_FRONT_AND_BACK,1);
                vkCmdDrawIndexed(cmd,3,1,3,-5,0);
            }
        }
        for(unsigned i=0;i<2;++i) {
            VkRect2D quarter{{static_cast<int32_t>(i*width/4),0},{width/4,height}};
            vkCmdSetScissor(cmd,0,1,&quarter);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&flat_sets[i],0,nullptr);
            if(depth_test) {
                // Draw farther geometry with opposite texture, then the near
                // geometry, then the far geometry again. Correct LESS + write
                // must replace the first far draw and reject the final one.
                if(stencil_test)vkCmdSetStencilReference(cmd,VK_STENCIL_FACE_FRONT_AND_BACK,0);
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&flat_sets[1-i],0,nullptr);
                vkCmdDrawIndexed(cmd,3,1,3,-2,0);
                // The near draw passes only if the far draw incremented stencil to 1.
                if(stencil_test)vkCmdSetStencilReference(cmd,VK_STENCIL_FACE_FRONT_AND_BACK,1);
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&flat_sets[i],0,nullptr);
                vkCmdDrawIndexed(cmd,3,1,3,-5,0);
                if(stencil_test)vkCmdSetStencilReference(cmd,VK_STENCIL_FACE_FRONT_AND_BACK,2);
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&flat_sets[1-i],0,nullptr);
                vkCmdDrawIndexed(cmd,3,1,3,-2,0);
            } else if(indexed_test)vkCmdDrawIndexed(cmd,3,1,3,-5,0);
            else vkCmdDraw(cmd,3,1,0,0);
        }
        if(indexed_test)log("Original GCN indexed draw commands recorded: PASS");
        if(depth_test)log("Original GCN overlapping near/far depth draws recorded: PASS");
        if(stencil_test)log("Original GCN stencil EQUAL/increment and rejection draws recorded: PASS");
#else
        vkCmdDraw(cmd,3,1,0,0);
#endif
        vkCmdEndRenderingKHR(cmd);
        return 0;
    }
};
#endif

// Validate real GPU execution without a surface or shader compiler. A 720p
// optimal-tiled RGBA image is cleared, copied to a host-visible buffer,
// then every pixel is checked after fence completion.
static int clear_readback(VkPhysicalDevice physical,VkDevice device,VkQueue queue,uint32_t family,
    PFN_vkGetInstanceProcAddr get,VkInstance instance,PFN_vkGetDeviceProcAddr proc,
    void (*log)(const char*),bool& pending,IUnknown* window=nullptr,const wchar_t* cache_path=nullptr,bool offscreen_draw=false,bool texture_test=false,bool sampler_test=false,bool indexed_test=false,bool vertex_fetch=false,bool depth_test=false,bool stencil_test=false) {
    const bool external=window!=nullptr;
    constexpr uint32_t width=1280,height=720;
    constexpr VkDeviceSize bytes=VkDeviceSize(width)*height*4;
#define LOAD(name) auto name=reinterpret_cast<PFN_##name>(proc(device,#name)); if(!name) return 20
    LOAD(vkCreateImage); LOAD(vkDestroyImage); LOAD(vkGetImageMemoryRequirements);
    LOAD(vkCreateBuffer); LOAD(vkDestroyBuffer); LOAD(vkGetBufferMemoryRequirements);
    LOAD(vkAllocateMemory); LOAD(vkFreeMemory); LOAD(vkBindImageMemory); LOAD(vkBindBufferMemory);
    LOAD(vkCreateCommandPool); LOAD(vkDestroyCommandPool); LOAD(vkAllocateCommandBuffers);
    LOAD(vkBeginCommandBuffer); LOAD(vkEndCommandBuffer); LOAD(vkCmdPipelineBarrier);
    LOAD(vkCmdClearColorImage); LOAD(vkCmdCopyImageToBuffer);
    LOAD(vkCreateFence); LOAD(vkDestroyFence); LOAD(vkQueueSubmit); LOAD(vkWaitForFences);
    LOAD(vkMapMemory); LOAD(vkUnmapMemory); LOAD(vkInvalidateMappedMemoryRanges);
#undef LOAD
    auto memory_props=reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        get(instance,"vkGetPhysicalDeviceMemoryProperties"));
    if(!memory_props) return 21;
    VkPhysicalDeviceMemoryProperties props{};
    memory_props(physical,&props);
    auto choose=[&](uint32_t bits,VkMemoryPropertyFlags required,VkMemoryPropertyFlags preferred) {
        uint32_t fallback=UINT32_MAX;
        for(uint32_t i=0;i<props.memoryTypeCount;++i) {
            const auto flags=props.memoryTypes[i].propertyFlags;
            if(!(bits&(uint32_t(1)<<i))||(flags&required)!=required) continue;
            if((flags&preferred)==preferred) return i;
            if(fallback==UINT32_MAX) fallback=i;
        }
        return fallback;
    };
    VkImage image=VK_NULL_HANDLE;
    VkBuffer buffer=VK_NULL_HANDLE;
    VkDeviceMemory image_mem=VK_NULL_HANDLE,buffer_mem=VK_NULL_HANDLE;
    VkCommandPool pool=VK_NULL_HANDLE;
    VkFence fence=VK_NULL_HANDLE;
    void *mapped=nullptr;
#ifdef TLOU_DOZEN_SHADERS
    ProbeDraw draw{device,proc};
    draw.cache_path=cache_path;
#ifdef TLOU_FULL_COMPILER_PROBE
    draw.memory_properties=props;
    draw.texture_test=texture_test;
    draw.sampler_test=sampler_test;
    draw.indexed_test=indexed_test;
    draw.vertex_fetch=vertex_fetch;
    draw.depth_test=depth_test;
    draw.stencil_test=stencil_test;
#endif
    auto get_props=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(get(instance,"vkGetPhysicalDeviceProperties"));
    if(!get_props) return 21;
    get_props(physical,&draw.properties);
    const bool use_draw=external||offscreen_draw;
#else
    const bool use_draw=false;
#endif
    int result=[&]() -> int {
        log("Dozen 720p image allocation: START");
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType=VK_IMAGE_TYPE_2D; ii.format=VK_FORMAT_R8G8B8A8_UNORM;
        ii.extent={width,height,1}; ii.mipLevels=1; ii.arrayLayers=1;
        ii.samples=VK_SAMPLE_COUNT_1_BIT; ii.tiling=VK_IMAGE_TILING_OPTIMAL;
        ii.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        ii.sharingMode=VK_SHARING_MODE_EXCLUSIVE; ii.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        VkExternalMemoryImageCreateInfo external_info{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        external_info.handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        if(external) ii.pNext=&external_info;
        if(vkCreateImage(device,&ii,nullptr,&image)!=VK_SUCCESS) return 22;
        VkMemoryRequirements ir{}; vkGetImageMemoryRequirements(device,image,&ir);
        uint32_t it=choose(ir.memoryTypeBits,0,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if(it==UINT32_MAX) return 23;
        VkMemoryAllocateInfo ia{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ia.allocationSize=ir.size; ia.memoryTypeIndex=it;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO}; dedicated.image=image;
        VkExportMemoryAllocateInfo export_info{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO}; export_info.pNext=&dedicated;
        export_info.handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        if(external) ia.pNext=&export_info;
        if(vkAllocateMemory(device,&ia,nullptr,&image_mem)!=VK_SUCCESS) return 24;
        if(vkBindImageMemory(device,image,image_mem,0)!=VK_SUCCESS) return 25;
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size=bytes;
        bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        if(vkCreateBuffer(device,&bi,nullptr,&buffer)!=VK_SUCCESS) return 26;
        VkMemoryRequirements br{}; vkGetBufferMemoryRequirements(device,buffer,&br);
        uint32_t bt=choose(br.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if(bt==UINT32_MAX) return 27;
        VkMemoryAllocateInfo ba{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ba.allocationSize=br.size; ba.memoryTypeIndex=bt;
        if(vkAllocateMemory(device,&ba,nullptr,&buffer_mem)!=VK_SUCCESS) return 28;
        if(vkBindBufferMemory(device,buffer,buffer_mem,0)!=VK_SUCCESS) return 29;
        log("Dozen 720p image allocation: PASS");
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.queueFamilyIndex=family;
        if(vkCreateCommandPool(device,&pi,nullptr,&pool)!=VK_SUCCESS) return 30;
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool=pool; ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount=1;
        VkCommandBuffer cmd=VK_NULL_HANDLE;
        if(vkAllocateCommandBuffers(device,&ca,&cmd)!=VK_SUCCESS) return 31;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if(vkBeginCommandBuffer(cmd,&begin)!=VK_SUCCESS) return 32;
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=image; barrier.subresourceRange=range;
#ifdef TLOU_DOZEN_SHADERS
        if(use_draw) {
            barrier.newLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,0,nullptr,0,nullptr,1,&barrier);
            int draw_result=draw.record(cmd,image,width,height,log);
            if(draw_result) return draw_result;
            barrier.oldLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        } else
#endif
        {
            barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
            VkClearColorValue color{}; color.float32[1]=1.f; color.float32[3]=1.f;
            vkCmdClearColorImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&color,1,&range);
            barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        }
        VkBufferImageCopy copy{}; copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageExtent={width,height,1};
        vkCmdCopyImageToBuffer(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer,1,&copy);
        VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        host.buffer=buffer; host.offset=0; host.size=VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&host,0,nullptr);
        if(external) {
            barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
            barrier.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=0;
            barrier.srcQueueFamilyIndex=family; barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_EXTERNAL;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        }
        if(vkEndCommandBuffer(cmd)!=VK_SUCCESS) return 33;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if(vkCreateFence(device,&fi,nullptr,&fence)!=VK_SUCCESS) return 34;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount=1; submit.pCommandBuffers=&cmd;
        log("Dozen 720p clear and GPU submission: START");
        if(vkQueueSubmit(queue,1,&submit,fence)!=VK_SUCCESS) return 35;
        pending=true;
        VkResult wait=vkWaitForFences(device,1,&fence,VK_TRUE,UINT64_C(10000000000));
        if(wait!=VK_SUCCESS) return 36;
        pending=false;
        log("Dozen 720p GPU fence: PASS");
        if(vkMapMemory(device,buffer_mem,0,VK_WHOLE_SIZE,0,&mapped)!=VK_SUCCESS) return 37;
        if(!(props.memoryTypes[bt].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            VkMappedMemoryRange mr{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE}; mr.memory=buffer_mem; mr.size=VK_WHOLE_SIZE;
            if(vkInvalidateMappedMemoryRanges(device,1,&mr)!=VK_SUCCESS) return 38;
        }
        auto pixels=static_cast<const unsigned char*>(mapped);
        for(VkDeviceSize i=0;i<bytes;i+=4) {
            const bool blue=use_draw && ((i/4)%width)<width/2;
#ifdef TLOU_FULL_COMPILER_PROBE
            const unsigned red=use_draw && ((i/4)%width)<width/4?255:0;
#else
            const unsigned red=0;
#endif
            const unsigned green=texture_test?255:(blue?0:255);
            const unsigned b=texture_test?(use_draw && ((i/4)%width)>=width/4 && ((i/4)%width)<width/2?255:0):(blue?255:0);
            // Normalized (0.5,0.5) samples the center of the 2x2 image.
            // Three red sentinels + one yellow/cyan texel: linear average.
            const auto x=(i/4)%width;
            const unsigned expected_r=sampler_test&&x<width/2?(x<width/4?255:191):red;
            const unsigned expected_g=sampler_test&&x<width/2?64:green;
            const unsigned expected_b=sampler_test&&x<width/2?(x<width/4?0:64):b;
            const auto equal=[&](unsigned a,unsigned e){return a==e||(sampler_test&&x<width/2&&(a+1==e||e+1==a));};
            if(!equal(pixels[i],expected_r)||!equal(pixels[i+1],expected_g)||!equal(pixels[i+2],expected_b)||pixels[i+3]!=255) {
                char msg[160]; snprintf(msg,sizeof(msg),"Dozen readback mismatch at pixel %llu: %u,%u,%u,%u",
                    static_cast<unsigned long long>(i/4),pixels[i],pixels[i+1],pixels[i+2],pixels[i+3]);
                log(msg); return 39;
            }
        }
        log(use_draw ? "Dozen shader draw and 921600-pixel readback: PASS" : "Dozen 1280x720 image clear and 921600-pixel readback: PASS");
#ifdef TLOU_FULL_COMPILER_PROBE
        if(use_draw&&sampler_test)log("Original GCN vertex triangle rasterization and fragment output: PASS (921600 pixels)");
        if(use_draw&&depth_test)log(stencil_test?"Original GCN depth occlusion with D32S8: PASS (921600 pixels)":"Original GCN depth occlusion: PASS (D32, LESS, depth write, near wins over far before and after; 921600 pixels)");
        if(use_draw&&stencil_test)log("Original GCN stencil mask and increment: PASS (921600 pixels; right half rejection; EQUAL 0 then 1)");
        if(use_draw&&vertex_fetch)log("Original GCN V# vertex buffer geometry: PASS (921600 pixels, indexed MUBUF loads, stride 32, offset 8)");
        if(use_draw&&indexed_test)log("Original GCN indexed geometry: PASS (921600 pixels; uint16; firstIndex=3; vertexOffset=-5; degenerate sentinel untouched)");
        if(use_draw) log(sampler_test?"Original GCN bilinear texture output: PASS (230400 orange; 230400 muted red; 460800 green pixels; same PSO; tolerance 1)":texture_test?"Original GCN texture output: PASS (230400 yellow; 230400 cyan; 460800 green pixels; same PSO)":"Original GCN resource-backed output: PASS (230400 magenta; 230400 blue; 460800 green pixels; same PSO)");
#endif
#ifdef TLOU_DOZEN_SHADERS
        if(use_draw) draw.save(log);
#endif
        if(external) {
            vkUnmapMemory(device,buffer_mem); mapped=nullptr;
            log("Dozen shared image presentation: START");
            return present_shared(physical,device,image_mem,get,instance,proc,window,log,pending);
        }
        return 0;
    }();
    // If the fence did not finish, retain resources/device until process exit.
    // Destroying a command pool or memory while GPU work is pending is invalid.
    if(!pending) {
        if(mapped) vkUnmapMemory(device,buffer_mem);
        if(fence) vkDestroyFence(device,fence,nullptr);
        if(pool) vkDestroyCommandPool(device,pool,nullptr);
#ifdef TLOU_DOZEN_SHADERS
        draw.destroy();
#endif
        if(buffer) vkDestroyBuffer(device,buffer,nullptr);
        if(image) vkDestroyImage(device,image,nullptr);
        if(buffer_mem) vkFreeMemory(device,buffer_mem,nullptr);
        if(image_mem) vkFreeMemory(device,image_mem,nullptr);
    }
    return result;
}

extern "C" int tlou_dozen_probe(IUnknown* window,const wchar_t* cache_path,void (*log)(const char*)) noexcept {
    HMODULE driver=LoadPackagedLibrary(L"vulkan_dzn.dll",0);
    if(!driver) {
        char msg[128];
        snprintf(msg,sizeof(msg),"Dozen packaged driver unavailable (Win32 %lu)",GetLastError());
        log(msg);
        return 1;
    }
    VkInstance instance=VK_NULL_HANDLE;
    VkDevice device=VK_NULL_HANDLE;
    PFN_vkDestroyInstance destroy_instance=nullptr;
    PFN_vkDestroyDevice destroy_device=nullptr;
    int stage=2;
    bool pending=false;
    try {
        auto run=[&]() -> int {
            auto get=reinterpret_cast<PFN_vkGetInstanceProcAddr>(
                GetProcAddress(driver,"vk_icdGetInstanceProcAddr"));
            if(!get) return 2;
            auto negotiate=reinterpret_cast<VkResult(VKAPI_PTR*)(uint32_t*)>(
                GetProcAddress(driver,"vk_icdNegotiateLoaderICDInterfaceVersion"));
            if(negotiate) {
                uint32_t version=5;
                if(negotiate(&version)!=VK_SUCCESS || version<4) return 3;
            }
            auto create=reinterpret_cast<PFN_vkCreateInstance>(get(nullptr,"vkCreateInstance"));
            if(!create) return 4;
            VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
            app.pApplicationName="TLOU Xbox Dozen diagnostic";
            app.apiVersion=VK_API_VERSION_1_2;
            VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
            ci.pApplicationInfo=&app;
            if(create(&ci,nullptr,&instance)!=VK_SUCCESS) return 5;
            destroy_instance=reinterpret_cast<PFN_vkDestroyInstance>(get(instance,"vkDestroyInstance"));
            auto enumerate=reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(get(instance,"vkEnumeratePhysicalDevices"));
            auto props=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(get(instance,"vkGetPhysicalDeviceProperties"));
            auto features=reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(get(instance,"vkGetPhysicalDeviceFeatures2"));
            auto queues=reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(get(instance,"vkGetPhysicalDeviceQueueFamilyProperties"));
            auto make_device=reinterpret_cast<PFN_vkCreateDevice>(get(instance,"vkCreateDevice"));
            auto device_proc=reinterpret_cast<PFN_vkGetDeviceProcAddr>(get(instance,"vkGetDeviceProcAddr"));
            if(!destroy_instance||!enumerate||!props||!features||!queues||!make_device||!device_proc) return 6;
            uint32_t count=0;
            if(enumerate(instance,&count,nullptr)!=VK_SUCCESS||!count||count>64) return 7;
            std::vector<VkPhysicalDevice> physical(count);
            if(enumerate(instance,&count,physical.data())!=VK_SUCCESS||!count) return 8;
            for(uint32_t i=0;i<count;++i) {
                VkPhysicalDeviceProperties info{};
                props(physical[i],&info);
                char msg[384];
                snprintf(msg,sizeof(msg),"Dozen device: %s Vulkan %u.%u.%u",info.deviceName,
                    VK_VERSION_MAJOR(info.apiVersion),VK_VERSION_MINOR(info.apiVersion),VK_VERSION_PATCH(info.apiVersion));
                log(msg);
                if(info.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
                VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
                VkPhysicalDeviceDynamicRenderingFeatures dynamic{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
                VkPhysicalDeviceSynchronization2Features sync{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES};
                VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
                f.pNext=&f12; f12.pNext=&dynamic; dynamic.pNext=&sync;
                features(physical[i],&f);
                snprintf(msg,sizeof(msg),"Dozen features: BDA=%u sparse=%u robust=%u dynamic=%u sync2=%u",
                    f12.bufferDeviceAddress,f.features.sparseBinding,f.features.robustBufferAccess,
                    dynamic.dynamicRendering,sync.synchronization2);
                log(msg);
                uint32_t n=0; queues(physical[i],&n,nullptr);
                if(!n||n>256) continue;
                std::vector<VkQueueFamilyProperties> families(n); queues(physical[i],&n,families.data());
                for(uint32_t q=0;q<n;++q) {
                    if((families[q].queueFlags&(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT))!=(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT)||!families[q].queueCount) continue;
                    float priority=1;
                    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
                    qi.queueFamilyIndex=q; qi.queueCount=1; qi.pQueuePriorities=&priority;
                    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
                    di.queueCreateInfoCount=1; di.pQueueCreateInfos=&qi;
                    auto enumerate_extensions=reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(get(instance,"vkEnumerateDeviceExtensionProperties"));
                    bool external_supported=false,dynamic_supported=false;
                    if(enumerate_extensions) {
                        uint32_t ext_count=0;
                        if(enumerate_extensions(physical[i],nullptr,&ext_count,nullptr)==VK_SUCCESS && ext_count<=4096) {
                            std::vector<VkExtensionProperties> extensions(ext_count);
                            if(enumerate_extensions(physical[i],nullptr,&ext_count,extensions.data())==VK_SUCCESS)
                                for(uint32_t e=0;e<ext_count;++e) {
                                    if(std::strcmp(extensions[e].extensionName,VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME)==0) external_supported=true;
                                    if(std::strcmp(extensions[e].extensionName,VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)==0) dynamic_supported=true;
                                }
                        }
                    }
                    const char *enabled[2]{};
                    if(external_supported) enabled[di.enabledExtensionCount++]=VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME;
#ifdef TLOU_DOZEN_SHADERS
                    VkPhysicalDeviceDynamicRenderingFeatures enable_dynamic{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
                    if(!dynamic_supported||!dynamic.dynamicRendering) { log("Dynamic rendering unavailable"); return 41; }
                    enabled[di.enabledExtensionCount++]=VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME;
                    enable_dynamic.dynamicRendering=VK_TRUE;
                    di.pNext=&enable_dynamic;
#endif
#ifdef TLOU_FULL_COMPILER_PROBE
                    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
                    VkPhysicalDeviceVulkan12Features supported12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
                    VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
                    supported.pNext=&f11; f11.pNext=&supported12; features(physical[i],&supported);
                    bool full_compiler_features=supported.features.shaderInt16&&supported.features.shaderInt64&&
                        supported12.shaderInt8&&supported12.storageBuffer8BitAccess&&f11.storageBuffer16BitAccess;
                    VkPhysicalDeviceFeatures core{};
                    VkPhysicalDeviceVulkan11Features enable11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
                    VkPhysicalDeviceVulkan12Features enable12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
                    snprintf(msg,sizeof(msg),"Full compiler features: int8=%u int16=%u int64=%u storage8=%u storage16=%u",
                        supported12.shaderInt8,supported.features.shaderInt16,supported.features.shaderInt64,
                        supported12.storageBuffer8BitAccess,f11.storageBuffer16BitAccess); log(msg);
                    if(full_compiler_features) {
                        core.shaderInt16=VK_TRUE;core.shaderInt64=VK_TRUE;
                        enable11.storageBuffer16BitAccess=VK_TRUE;enable12.shaderInt8=VK_TRUE;
                        enable12.storageBuffer8BitAccess=VK_TRUE;
                        enable11.pNext=&enable12;enable12.pNext=const_cast<void*>(di.pNext);di.pNext=&enable11;
                        di.pEnabledFeatures=&core;
                    }
#endif
                    di.ppEnabledExtensionNames=enabled;
                    if(make_device(physical[i],&di,nullptr,&device)!=VK_SUCCESS) return 9;
                    destroy_device=reinterpret_cast<PFN_vkDestroyDevice>(device_proc(device,"vkDestroyDevice"));
                    if(!destroy_device) return 10;
                    auto get_queue=reinterpret_cast<PFN_vkGetDeviceQueue>(device_proc(device,"vkGetDeviceQueue"));
                    if(!get_queue) return 11;
                    VkQueue queue=VK_NULL_HANDLE; get_queue(device,q,0,&queue);
                    if(!queue) return 12;
                    log("Dozen hardware graphics queue: PASS");
                    int clear=clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending);
                    if(clear) return clear;
#ifdef TLOU_DOZEN_SHADERS
                    int compute=original_buffer_copy(physical[i],device,queue,q,get,instance,device_proc,log,pending);
                    if(compute) return compute;
#ifdef TLOU_FULL_COMPILER_PROBE
                    int full=full_compiler_dispatch(device,queue,q,device_proc,log,pending,full_compiler_features);
                    if(full) return full;
                    if(!full_compiler_features) {log("Original GCN fragment: UNSUPPORTED required capabilities"); return 121;}
#endif
#endif
                    if(!external_supported || !window) { log("CoreWindow interop unavailable: external memory Win32 extension or window missing"); return 40; }
#ifdef TLOU_FULL_COMPILER_PROBE
                    int resource_draw=clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending,nullptr,cache_path,true,false);
                    if(resource_draw)return resource_draw;
                    int texel_draw=clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending,nullptr,cache_path,true,true);
                    if(texel_draw)return texel_draw;
                    int vertex_draw=clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending,nullptr,cache_path,true,true,true);
                    if(vertex_draw)return vertex_draw;
                    int indexed_draw=clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending,nullptr,cache_path,true,true,true,true);
                    if(indexed_draw)return indexed_draw;
                    int fetch_draw=clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending,nullptr,cache_path,true,true,true,true,true);
                    if(fetch_draw)return fetch_draw;
                    int depth_draw=clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending,nullptr,cache_path,true,true,true,true,true,true);
                    if(depth_draw)return depth_draw;
                    return clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending,window,cache_path,false,true,true,true,true,true,true);
#else
                    return clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending,window,cache_path);
#endif
                }
            }
            return 13;
        };
        stage=run();
    } catch(...) { stage=14; }
    if(pending) { log("Dozen fence did not complete; retaining in-flight resources until process exit"); return stage; }
    if(device&&destroy_device) destroy_device(device,nullptr);
    if(instance&&destroy_instance) destroy_instance(instance,nullptr);
    // Retain library if an invalid driver failed to expose a required destructor.
    if((!device||destroy_device)&&(!instance||destroy_instance)) FreeLibrary(driver);
    return stage;
}
