// SPDX-License-Identifier: GPL-2.0-or-later
// The actual original compiler produces this resource-free compute shader on Xbox.
// Dispatch tests driver acceptance and completion, not numerical output (dead code).
extern "C" int tlou_full_compiler_compute(uint32_t*,size_t,size_t*,void (*)(const char*)) noexcept;
static int full_compiler_dispatch(VkDevice device,VkQueue queue,uint32_t family,
    PFN_vkGetDeviceProcAddr proc,void (*log)(const char*),bool& pending,bool features_ok) {
    std::vector<uint32_t> code(4096); size_t words=0;
    int tr=tlou_full_compiler_compute(code.data(),code.size(),&words,log);
    if(tr) {char msg[100];snprintf(msg,sizeof(msg),"Full original compiler FAILED stage %d",tr);log(msg);return 100+tr;}
    if(!features_ok) {log("Full original compute dispatch: UNSUPPORTED required integer/storage features");return 0;}
#define LOAD(name) auto name=reinterpret_cast<PFN_##name>(proc(device,#name)); if(!name) return 110
    LOAD(vkCreateShaderModule); LOAD(vkDestroyShaderModule); LOAD(vkCreatePipelineLayout); LOAD(vkDestroyPipelineLayout);
    LOAD(vkCreateComputePipelines); LOAD(vkDestroyPipeline); LOAD(vkCreateCommandPool); LOAD(vkDestroyCommandPool);
    LOAD(vkAllocateCommandBuffers); LOAD(vkBeginCommandBuffer); LOAD(vkEndCommandBuffer); LOAD(vkCmdBindPipeline);
    LOAD(vkCmdDispatch); LOAD(vkCreateFence); LOAD(vkDestroyFence); LOAD(vkQueueSubmit); LOAD(vkWaitForFences);
#undef LOAD
    VkShaderModule module=VK_NULL_HANDLE; VkPipelineLayout layout=VK_NULL_HANDLE; VkPipeline pipeline=VK_NULL_HANDLE;
    VkCommandPool pool=VK_NULL_HANDLE; VkFence fence=VK_NULL_HANDLE;
    int result=[&]()->int {
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize=words*4;sm.pCode=code.data();
        if(vkCreateShaderModule(device,&sm,nullptr,&module)!=VK_SUCCESS)return 111;
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT,0,128};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.pushConstantRangeCount=1;li.pPushConstantRanges=&push;
        if(vkCreatePipelineLayout(device,&li,nullptr,&layout)!=VK_SUCCESS)return 112;
        VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pi.layout=layout;pi.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pi.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;pi.stage.module=module;pi.stage.pName="main";
        log("Full original GCN compute PSO: START");
        if(vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&pi,nullptr,&pipeline)!=VK_SUCCESS)return 113;
        log("Full original GCN compute PSO: PASS");
        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};cp.queueFamilyIndex=family;
        if(vkCreateCommandPool(device,&cp,nullptr,&pool)!=VK_SUCCESS)return 114;
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool=pool;ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ai.commandBufferCount=1;
        VkCommandBuffer cmd=VK_NULL_HANDLE;
        if(vkAllocateCommandBuffers(device,&ai,&cmd)!=VK_SUCCESS)return 115;
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        if(vkBeginCommandBuffer(cmd,&bi)!=VK_SUCCESS)return 116;
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);vkCmdDispatch(cmd,1,1,1);
        if(vkEndCommandBuffer(cmd)!=VK_SUCCESS)return 117;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if(vkCreateFence(device,&fi,nullptr,&fence)!=VK_SUCCESS)return 118;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};si.commandBufferCount=1;si.pCommandBuffers=&cmd;
        if(vkQueueSubmit(queue,1,&si,fence)!=VK_SUCCESS)return 119;
        pending=true;
        if(vkWaitForFences(device,1,&fence,VK_TRUE,10000000000ULL)!=VK_SUCCESS)return 120;
        pending=false;
        log("Full original GCN compute dispatch and fence: PASS");
        return 0;
    }();
    if(!pending) {
        if(fence)vkDestroyFence(device,fence,nullptr);
        if(pool)vkDestroyCommandPool(device,pool,nullptr);
        if(pipeline)vkDestroyPipeline(device,pipeline,nullptr);
        if(layout)vkDestroyPipelineLayout(device,layout,nullptr);
        if(module)vkDestroyShaderModule(device,module,nullptr);
    }
    return result;
}
