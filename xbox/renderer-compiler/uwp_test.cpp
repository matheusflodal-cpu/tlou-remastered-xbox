// SPDX-License-Identifier: GPL-2.0-or-later
// Full original compiler diagnostic, callable through the MSVC UWP host.
#include <array>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include "shader_recompiler/recompiler.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/runtime_info.h"
#include "common/path_util.h"
namespace Common::FS {
// No filesystem shader dumps in the resource-free diagnostic; fail closed
// rather than write into the package or pretend a dump was saved.
const std::filesystem::path& GetUserPath(PathType) {
    throw std::runtime_error("Compiler probe: shader dumps unavailable");
}
std::string PathToUTF8String(const std::filesystem::path& path) {
    auto u8=path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()),u8.size());
}
}
extern "C" int tlou_full_compiler_compute(uint32_t* out,size_t capacity,size_t* count,
    void (*log)(const char*)) noexcept {
    if(!out||!count||!log) return 1;
    *count=0;
    try {
        const std::array<u32,4> words{0xbeeb03ffu,0u,0x80020100u,0xbf810000u};
        const std::array<u32,16> ud{};
        Shader::Info info{};
        info.hw_stage=Shader::HwStage::Compute; info.sw_stage=Shader::SwStage::Compute;
        info.pgm_base=reinterpret_cast<VAddr>(words.data()); info.user_data=ud;
        Shader::RuntimeInfo runtime{};
        runtime.Initialize(info.hw_stage,info.sw_stage);
        runtime.hw.cs.workgroup_size={64,1,1};
        runtime.props.num_allocated_vgprs=4; runtime.props.num_user_data=2;
        Shader::Profile profile{};
        profile.supported_spirv=0x00010300; profile.subgroup_size=64;
        profile.max_shared_memory_size=32768;
        profile.max_viewport_width=1280; profile.max_viewport_height=720;
        log("Original full TranslateProgram: START");
        Shader::Pools pools;
        auto program=Shader::TranslateProgram(words,pools,info,runtime,profile);
        if(info.translation_failed||program.blocks.empty()||program.ins_list.size()!=3||
           info.srt_info.walker_func||info.uses_dma||!info.buffers.empty()||
           !info.images.empty()||!info.samplers.empty()||info.ud_mask.mask) return 2;
        log("Original full TranslateProgram: PASS");
        log("Original full EmitSPIRV: START");
        Shader::Backend::Bindings bindings{};
        auto binary=Shader::Backend::SPIRV::EmitSPIRV(profile,runtime,program,bindings);
        if(binary.size()<5||binary[0]!=0x07230203u||binary[1]!=0x00010300u||
           binary.size()>capacity||bindings.unified||bindings.buffer||bindings.user_data) return 3;
        std::memcpy(out,binary.data(),binary.size()*4);
        *count=binary.size();
        char msg[96]; std::snprintf(msg,sizeof(msg),"Original full EmitSPIRV: PASS (%zu words)",*count); log(msg);
        return 0;
    } catch(const std::exception& e) { log(e.what()); return 4; }
    catch(...) { return 5; }
}
