// SPDX-License-Identifier: GPL-2.0-or-later
// Direct packaged ICD loading follows Cosmo/gow3_xbox's UWP present_bridge.cpp.
// No desktop Vulkan loader, registry ICD discovery, or software fallback.
#include <windows.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vector>
#include <string>
#include <cstdio>


// Validate real GPU execution without a surface or shader compiler. A 720p
// optimal-tiled RGBA image is cleared, copied to a host-visible buffer,
// then every pixel is checked after fence completion.
static int clear_readback(VkPhysicalDevice physical,VkDevice device,VkQueue queue,uint32_t family,
    PFN_vkGetInstanceProcAddr get,VkInstance instance,PFN_vkGetDeviceProcAddr proc,
    void (*log)(const char*),bool& pending) {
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
    int result=[&]() -> int {
        log("Dozen 720p image allocation: START");
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType=VK_IMAGE_TYPE_2D; ii.format=VK_FORMAT_R8G8B8A8_UNORM;
        ii.extent={width,height,1}; ii.mipLevels=1; ii.arrayLayers=1;
        ii.samples=VK_SAMPLE_COUNT_1_BIT; ii.tiling=VK_IMAGE_TILING_OPTIMAL;
        ii.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        ii.sharingMode=VK_SHARING_MODE_EXCLUSIVE; ii.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        if(vkCreateImage(device,&ii,nullptr,&image)!=VK_SUCCESS) return 22;
        VkMemoryRequirements ir{}; vkGetImageMemoryRequirements(device,image,&ir);
        uint32_t it=choose(ir.memoryTypeBits,0,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if(it==UINT32_MAX) return 23;
        VkMemoryAllocateInfo ia{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ia.allocationSize=ir.size; ia.memoryTypeIndex=it;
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
        barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=image; barrier.subresourceRange=range; barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        VkClearColorValue color{}; color.float32[1]=1.f; color.float32[3]=1.f;
        vkCmdClearColorImage(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&color,1,&range);
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        VkBufferImageCopy copy{}; copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageExtent={width,height,1};
        vkCmdCopyImageToBuffer(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer,1,&copy);
        VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        host.buffer=buffer; host.offset=0; host.size=VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&host,0,nullptr);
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
            if(pixels[i]!=0||pixels[i+1]!=255||pixels[i+2]!=0||pixels[i+3]!=255) {
                char msg[160]; snprintf(msg,sizeof(msg),"Dozen readback mismatch at pixel %llu: %u,%u,%u,%u",
                    static_cast<unsigned long long>(i/4),pixels[i],pixels[i+1],pixels[i+2],pixels[i+3]);
                log(msg); return 39;
            }
        }
        log("Dozen 1280x720 image clear and 921600-pixel readback: PASS");
        return 0;
    }();
    // If the fence did not finish, retain resources/device until process exit.
    // Destroying a command pool or memory while GPU work is pending is invalid.
    if(!pending) {
        if(mapped) vkUnmapMemory(device,buffer_mem);
        if(fence) vkDestroyFence(device,fence,nullptr);
        if(pool) vkDestroyCommandPool(device,pool,nullptr);
        if(buffer) vkDestroyBuffer(device,buffer,nullptr);
        if(image) vkDestroyImage(device,image,nullptr);
        if(buffer_mem) vkFreeMemory(device,buffer_mem,nullptr);
        if(image_mem) vkFreeMemory(device,image_mem,nullptr);
    }
    return result;
}

extern "C" int tlou_dozen_probe(void (*log)(const char*)) noexcept {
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
                    if(!(families[q].queueFlags&VK_QUEUE_GRAPHICS_BIT)||!families[q].queueCount) continue;
                    float priority=1;
                    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
                    qi.queueFamilyIndex=q; qi.queueCount=1; qi.pQueuePriorities=&priority;
                    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
                    di.queueCreateInfoCount=1; di.pQueueCreateInfos=&qi;
                    if(make_device(physical[i],&di,nullptr,&device)!=VK_SUCCESS) return 9;
                    destroy_device=reinterpret_cast<PFN_vkDestroyDevice>(device_proc(device,"vkDestroyDevice"));
                    if(!destroy_device) return 10;
                    auto get_queue=reinterpret_cast<PFN_vkGetDeviceQueue>(device_proc(device,"vkGetDeviceQueue"));
                    if(!get_queue) return 11;
                    VkQueue queue=VK_NULL_HANDLE; get_queue(device,q,0,&queue);
                    if(!queue) return 12;
                    log("Dozen hardware graphics queue: PASS");
                    return clear_readback(physical[i],device,queue,q,get,instance,device_proc,log,pending);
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
