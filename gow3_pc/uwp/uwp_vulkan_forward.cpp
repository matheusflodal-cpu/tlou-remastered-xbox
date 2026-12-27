// gow3 UWP: the Vulkan functions that FSR calls by name, sent to the renderer's own driver.
// On the desktop vulkan-1.dll provides them. An Xbox package has no loader: the renderer talks to
// Dozen (vulkan_dzn.dll) through its dispatcher, and handles made there are not a loader's handles.
// Linked as an object of gow3-runtime.dll, these come before vulkan-1's import library.
#ifdef GOW3_UWP
#include "video_core/renderer_vulkan/vk_common.h"

#define GOW3_FORWARDED(X) \
    X(vkGetPhysicalDeviceFormatProperties) \
    X(vkResetDescriptorPool) \
    X(vkAllocateCommandBuffers) \
    X(vkAllocateDescriptorSets) \
    X(vkAllocateMemory) \
    X(vkBeginCommandBuffer) \
    X(vkBindBufferMemory) \
    X(vkBindImageMemory) \
    X(vkCmdBindDescriptorSets) \
    X(vkCmdBindPipeline) \
    X(vkCmdClearColorImage) \
    X(vkCmdCopyBuffer) \
    X(vkCmdCopyBufferToImage) \
    X(vkCmdCopyImage) \
    X(vkCmdCopyImageToBuffer) \
    X(vkCmdDispatch) \
    X(vkCmdDispatchIndirect) \
    X(vkCmdFillBuffer) \
    X(vkCmdPipelineBarrier) \
    X(vkCmdResetQueryPool) \
    X(vkCmdWriteTimestamp) \
    X(vkCreateBuffer) \
    X(vkCreateBufferView) \
    X(vkCreateCommandPool) \
    X(vkCreateComputePipelines) \
    X(vkCreateDescriptorPool) \
    X(vkCreateDescriptorSetLayout) \
    X(vkCreateDevice) \
    X(vkCreateImage) \
    X(vkCreateImageView) \
    X(vkCreateInstance) \
    X(vkCreatePipelineLayout) \
    X(vkCreateQueryPool) \
    X(vkCreateSampler) \
    X(vkCreateShaderModule) \
    X(vkDestroyBuffer) \
    X(vkDestroyBufferView) \
    X(vkDestroyCommandPool) \
    X(vkDestroyDescriptorPool) \
    X(vkDestroyDescriptorSetLayout) \
    X(vkDestroyDevice) \
    X(vkDestroyImage) \
    X(vkDestroyImageView) \
    X(vkDestroyInstance) \
    X(vkDestroyPipeline) \
    X(vkDestroyPipelineLayout) \
    X(vkDestroyQueryPool) \
    X(vkDestroySampler) \
    X(vkDestroyShaderModule) \
    X(vkDeviceWaitIdle) \
    X(vkEndCommandBuffer) \
    X(vkEnumerateDeviceExtensionProperties) \
    X(vkEnumerateInstanceExtensionProperties) \
    X(vkEnumerateInstanceLayerProperties) \
    X(vkEnumerateInstanceVersion) \
    X(vkEnumeratePhysicalDevices) \
    X(vkFlushMappedMemoryRanges) \
    X(vkFreeDescriptorSets) \
    X(vkFreeMemory) \
    X(vkGetBufferMemoryRequirements) \
    X(vkGetBufferMemoryRequirements2) \
    X(vkGetDeviceProcAddr) \
    X(vkGetDeviceQueue) \
    X(vkGetImageMemoryRequirements) \
    X(vkGetInstanceProcAddr) \
    X(vkGetPhysicalDeviceFeatures) \
    X(vkGetPhysicalDeviceFeatures2) \
    X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceProperties2) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetQueryPoolResults) \
    X(vkInvalidateMappedMemoryRanges) \
    X(vkMapMemory) \
    X(vkQueueSubmit) \
    X(vkQueueWaitIdle) \
    X(vkResetCommandPool) \
    X(vkUnmapMemory) \
    X(vkUpdateDescriptorSets)

// Each function is one jump through a pointer: no arguments are touched, so no signatures are needed.
#define GOW3_FORWARD(name)                                                                        \
    extern "C" {                                                                                  \
    __attribute__((used)) PFN_##name gow3_forward_##name;                                         \
    __attribute__((naked, used)) void name() { __asm__("jmpq *gow3_forward_" #name "(%rip)"); }   \
    }
GOW3_FORWARDED(GOW3_FORWARD)
#undef GOW3_FORWARD

// After each dispatcher init (global, instance, device functions).
extern "C" void gow3_uwp_update_vulkan_forwards() {
#define GOW3_FORWARD(name) gow3_forward_##name = VULKAN_HPP_DEFAULT_DISPATCHER.name;
    GOW3_FORWARDED(GOW3_FORWARD)
#undef GOW3_FORWARD
}
#endif
