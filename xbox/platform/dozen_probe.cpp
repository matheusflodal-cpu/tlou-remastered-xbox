// SPDX-License-Identifier: GPL-2.0-or-later
// Direct packaged ICD loading follows Cosmo/gow3_xbox's UWP present_bridge.cpp.
// No desktop Vulkan loader, registry ICD discovery, or software fallback.
#include <windows.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vector>
#include <string>
#include <cstdio>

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
                    return 0;
                }
            }
            return 13;
        };
        stage=run();
    } catch(...) { stage=14; }
    if(device&&destroy_device) destroy_device(device,nullptr);
    if(instance&&destroy_instance) destroy_instance(instance,nullptr);
    // Retain library if an invalid driver failed to expose a required destructor.
    if((!device||destroy_device)&&(!instance||destroy_instance)) FreeLibrary(driver);
    return stage;
}
