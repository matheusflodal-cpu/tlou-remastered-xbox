// SPDX-License-Identifier: GPL-2.0-or-later
// Included inside dozen_probe.cpp after Vulkan definitions and SPIR-V arrays.
// Execute the original TLOU renderer's buffer_multi_copy.comp unchanged.
static int original_buffer_copy(VkPhysicalDevice physical,VkDevice device,VkQueue queue,uint32_t family,
    PFN_vkGetInstanceProcAddr get,VkInstance instance,PFN_vkGetDeviceProcAddr proc,
    void (*log)(const char*),bool& pending) {
#define LOAD(name) auto name=reinterpret_cast<PFN_##name>(proc(device,#name)); if(!name) return 80
    LOAD(vkCreateBuffer); LOAD(vkDestroyBuffer); LOAD(vkGetBufferMemoryRequirements);
    LOAD(vkAllocateMemory); LOAD(vkFreeMemory); LOAD(vkBindBufferMemory);
    LOAD(vkMapMemory); LOAD(vkUnmapMemory); LOAD(vkFlushMappedMemoryRanges); LOAD(vkInvalidateMappedMemoryRanges);
    LOAD(vkCreateDescriptorSetLayout); LOAD(vkDestroyDescriptorSetLayout);
    LOAD(vkCreateDescriptorPool); LOAD(vkDestroyDescriptorPool); LOAD(vkAllocateDescriptorSets); LOAD(vkUpdateDescriptorSets);
    LOAD(vkCreatePipelineLayout); LOAD(vkDestroyPipelineLayout); LOAD(vkCreateShaderModule); LOAD(vkDestroyShaderModule);
    LOAD(vkCreateComputePipelines); LOAD(vkDestroyPipeline);
    LOAD(vkCreateCommandPool); LOAD(vkDestroyCommandPool); LOAD(vkAllocateCommandBuffers);
    LOAD(vkBeginCommandBuffer); LOAD(vkEndCommandBuffer); LOAD(vkCmdPipelineBarrier);
    LOAD(vkCmdBindPipeline); LOAD(vkCmdBindDescriptorSets); LOAD(vkCmdPushConstants); LOAD(vkCmdDispatch);
    LOAD(vkCreateFence); LOAD(vkDestroyFence); LOAD(vkQueueSubmit); LOAD(vkWaitForFences);
#undef LOAD
    auto memory_props=reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(get(instance,"vkGetPhysicalDeviceMemoryProperties"));
    if(!memory_props) return 81;
    VkPhysicalDeviceMemoryProperties props{}; memory_props(physical,&props);
    struct Buffer { VkBuffer buffer=VK_NULL_HANDLE; VkDeviceMemory memory=VK_NULL_HANDLE; void* map=nullptr; bool coherent=false; };
    Buffer buffers[3]{};
    VkDescriptorSetLayout set_layout=VK_NULL_HANDLE;
    VkDescriptorPool descriptors=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkShaderModule module=VK_NULL_HANDLE;
    VkPipeline pipeline=VK_NULL_HANDLE;
    VkCommandPool commands=VK_NULL_HANDLE;
    VkFence fence=VK_NULL_HANDLE;
    constexpr uint32_t count=256, marker=0xdeadbeef;
    const uint32_t regions[3][4]={{3,7,70,0},{100,110,65,0},{220,230,12,0}};
    VkDeviceSize sizes[3]={count*4,count*4,sizeof(regions)};
    auto transfer=[&](Buffer& b,bool flush) {
        if(b.coherent) return true;
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory=b.memory; range.size=VK_WHOLE_SIZE;
        return (flush?vkFlushMappedMemoryRanges(device,1,&range):vkInvalidateMappedMemoryRanges(device,1,&range))==VK_SUCCESS;
    };
    int result=[&]() -> int {
        log("Original renderer buffer_multi_copy.comp: START");
        for(uint32_t i=0;i<3;++i) {
            auto& b=buffers[i];
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bi.size=sizes[i]; bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT; bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
            if(vkCreateBuffer(device,&bi,nullptr,&b.buffer)!=VK_SUCCESS) return 82;
            VkMemoryRequirements req{}; vkGetBufferMemoryRequirements(device,b.buffer,&req);
            uint32_t type=UINT32_MAX;
            for(uint32_t j=0;j<props.memoryTypeCount;++j) {
                if(!(req.memoryTypeBits&(1u<<j))||!(props.memoryTypes[j].propertyFlags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) continue;
                if(type==UINT32_MAX) type=j;
                if(props.memoryTypes[j].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) { type=j; break; }
            }
            if(type==UINT32_MAX) return 83;
            b.coherent=(props.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)!=0;
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size; ai.memoryTypeIndex=type;
            if(vkAllocateMemory(device,&ai,nullptr,&b.memory)!=VK_SUCCESS||
               vkBindBufferMemory(device,b.buffer,b.memory,0)!=VK_SUCCESS||
               vkMapMemory(device,b.memory,0,VK_WHOLE_SIZE,0,&b.map)!=VK_SUCCESS) return 84;
        }
        auto* src=static_cast<uint32_t*>(buffers[0].map);
        auto* dst=static_cast<uint32_t*>(buffers[1].map);
        for(uint32_t i=0;i<count;++i) { src[i]=0x12340000u+i; dst[i]=marker; }
        std::memcpy(buffers[2].map,regions,sizeof(regions));
        for(auto& b:buffers) if(!transfer(b,true)) return 85;
        VkDescriptorSetLayoutBinding bindings[3]{};
        for(uint32_t i=0;i<3;++i) { bindings[i].binding=i; bindings[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; bindings[i].descriptorCount=1; bindings[i].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT; }
        VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; si.bindingCount=3; si.pBindings=bindings;
        if(vkCreateDescriptorSetLayout(device,&si,nullptr,&set_layout)!=VK_SUCCESS) return 86;
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,3};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pi.maxSets=1; pi.poolSizeCount=1; pi.pPoolSizes=&ps;
        if(vkCreateDescriptorPool(device,&pi,nullptr,&descriptors)!=VK_SUCCESS) return 87;
        VkDescriptorSetAllocateInfo sa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; sa.descriptorPool=descriptors; sa.descriptorSetCount=1; sa.pSetLayouts=&set_layout;
        VkDescriptorSet set=VK_NULL_HANDLE;
        if(vkAllocateDescriptorSets(device,&sa,&set)!=VK_SUCCESS) return 88;
        VkDescriptorBufferInfo infos[3]{};
        VkWriteDescriptorSet writes[3]{};
        for(uint32_t i=0;i<3;++i) {
            infos[i]={buffers[i].buffer,0,sizes[i]};
            writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; writes[i].dstSet=set; writes[i].dstBinding=i;
            writes[i].descriptorCount=1; writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[i].pBufferInfo=&infos[i];
        }
        vkUpdateDescriptorSets(device,3,writes,0,nullptr);
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT,0,4};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount=1; li.pSetLayouts=&set_layout; li.pushConstantRangeCount=1; li.pPushConstantRanges=&push;
        if(vkCreatePipelineLayout(device,&li,nullptr,&layout)!=VK_SUCCESS) return 89;
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize=sizeof(probe_copy_spv); sm.pCode=probe_copy_spv;
        if(vkCreateShaderModule(device,&sm,nullptr,&module)!=VK_SUCCESS) return 90;
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module=module; ci.stage.pName="main"; ci.layout=layout;
        log("Original renderer compute PSO: START");
        if(vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&ci,nullptr,&pipeline)!=VK_SUCCESS) return 91;
        log("Original renderer compute PSO: PASS");
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; cp.queueFamilyIndex=family;
        if(vkCreateCommandPool(device,&cp,nullptr,&commands)!=VK_SUCCESS) return 92;
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ca.commandPool=commands; ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount=1;
        VkCommandBuffer cmd=VK_NULL_HANDLE;
        if(vkAllocateCommandBuffers(device,&ca,&cmd)!=VK_SUCCESS) return 93;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if(vkBeginCommandBuffer(cmd,&begin)!=VK_SUCCESS) return 94;
        VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; before.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT; before.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&before,0,nullptr,0,nullptr);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        uint32_t ranges=3; vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,4,&ranges);
        // Deliberately dispatch one excess group to exercise the shader's count guard.
        vkCmdDispatch(cmd,4,1,1);
        VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; after.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; after.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&after,0,nullptr,0,nullptr);
        if(vkEndCommandBuffer(cmd)!=VK_SUCCESS) return 95;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if(vkCreateFence(device,&fi,nullptr,&fence)!=VK_SUCCESS) return 96;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount=1; submit.pCommandBuffers=&cmd;
        log("Original renderer compute dispatch: START");
        if(vkQueueSubmit(queue,1,&submit,fence)!=VK_SUCCESS) return 97;
        pending=true;
        if(vkWaitForFences(device,1,&fence,VK_TRUE,UINT64_C(10000000000))!=VK_SUCCESS) return 98;
        pending=false;
        if(!transfer(buffers[1],false)) return 99;
        for(uint32_t i=0;i<count;++i) {
            uint32_t expected=marker;
            for(const auto& r:regions) if(i>=r[1]&&i-r[1]<r[2]) expected=0x12340000u+r[0]+i-r[1];
            if(dst[i]!=expected) { char msg[128]; snprintf(msg,sizeof(msg),"Original compute mismatch at %u: %08x expected %08x",i,dst[i],expected); log(msg); return 100; }
        }
        log("Original TLOU renderer buffer_multi_copy: PASS (147 copied dwords; 109 untouched)");
        return 0;
    }();
    if(!pending) {
        if(fence) vkDestroyFence(device,fence,nullptr);
        if(commands) vkDestroyCommandPool(device,commands,nullptr);
        if(pipeline) vkDestroyPipeline(device,pipeline,nullptr);
        if(module) vkDestroyShaderModule(device,module,nullptr);
        if(layout) vkDestroyPipelineLayout(device,layout,nullptr);
        if(descriptors) vkDestroyDescriptorPool(device,descriptors,nullptr);
        if(set_layout) vkDestroyDescriptorSetLayout(device,set_layout,nullptr);
        for(auto& b:buffers) {
            if(b.map) vkUnmapMemory(device,b.memory);
            if(b.buffer) vkDestroyBuffer(device,b.buffer,nullptr);
            if(b.memory) vkFreeMemory(device,b.memory,nullptr);
        }
    }
    return result;
}
