// SPDX-License-Identifier: GPL-2.0-or-later
// Hosted Windows link/execution gate, not an Xbox or game executable.
// The full original translator and backend are linked, not reimplemented.
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <array>
#include "common/assert.h"
#include "common/ntapi.h"
#include "gow3_toggles.h"
#include "shader_recompiler/recompiler.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/runtime_info.h"
#include <spirv/unified1/spirv.hpp11>

namespace Common::Log {
bool ShouldLog(Level level) { return level >= Level::warn; }
void Write(std::string_view cls,Level,const char* file,int line,const char*,std::string&& msg) {
    std::fprintf(stderr,"%.*s %s:%d: %s\n",int(cls.size()),cls.data(),file,line,msg.c_str());
}
}
void assert_fail_impl() { std::abort(); }
[[noreturn]] void unreachable_impl() { std::abort(); }
extern "C" {
std::uint64_t runtime_disabled_optimizations=0;
__thread sigjmp_buf* runtime_fault_recover=nullptr;
// This test has no guest memory, movies or speculative recovery. Fail closed
// if a shader unexpectedly attempts to access these runtime-only services.
void* runtime_map_guest_memory(std::uint64_t) { std::abort(); }
}
int main() {
    try {
        Common::NtApi::Initialize();
        std::puts("Original TranslateProgram -> EmitSPIRV: START");
        std::fflush(stdout);
        // Hand-written, resource-free synthetic GCN compute program.
        // s_mov_b32 vcc_hi, literal 0; s_add_u32 s2,s0,s1; s_endpgm.
        const std::array<u32,4> words{0xbeeb03ffu,0u,0x80020100u,0xbf810000u};
        const std::array<u32,16> ud{};
        Shader::Info info{};
        info.hw_stage=Shader::HwStage::Compute;
        info.sw_stage=Shader::SwStage::Compute;
        info.pgm_base=reinterpret_cast<VAddr>(words.data());
        info.user_data=ud;
        Shader::RuntimeInfo runtime{};
        runtime.Initialize(info.hw_stage,info.sw_stage);
        runtime.hw.cs.workgroup_size={64,1,1};
        runtime.props.num_allocated_vgprs=4;
        runtime.props.num_user_data=2;
        Shader::Profile profile{};
        profile.supported_spirv=0x00010300;
        profile.subgroup_size=64;
        profile.max_shared_memory_size=32768;
        profile.max_viewport_width=1280;
        profile.max_viewport_height=720;
        Shader::Pools pools;
        auto program=Shader::TranslateProgram(words,pools,info,runtime,profile);
        if(info.translation_failed||program.blocks.empty()||program.ins_list.size()!=3) return 2;
        Shader::Backend::Bindings bindings{};
        auto binary=Shader::Backend::SPIRV::EmitSPIRV(profile,runtime,program,bindings);
        if(binary.size()<5||binary[0]!=0x07230203u||binary[1]!=0x00010300u||binary[3]==0) return 3;
        bool entry=false,local=false,fn=false,end=false;
        for(size_t i=5;i<binary.size();) {
            const unsigned n=binary[i]>>16, op=binary[i]&0xffffu;
            if(!n||n>binary.size()-i) return 4;
            if(op==static_cast<unsigned>(spv::Op::OpEntryPoint)&&n>=4&&
                binary[i+1]==static_cast<unsigned>(spv::ExecutionModel::GLCompute)) entry=true;
            if(op==static_cast<unsigned>(spv::Op::OpExecutionMode)&&n==6&&
                binary[i+2]==static_cast<unsigned>(spv::ExecutionMode::LocalSize)&&
                binary[i+3]==64&&binary[i+4]==1&&binary[i+5]==1) local=true;
            if(op==static_cast<unsigned>(spv::Op::OpFunction)) fn=true;
            if(op==static_cast<unsigned>(spv::Op::OpFunctionEnd)) end=true;
            i+=n;
        }
        if(!entry||!local||!fn||!end) return 5;
        std::printf("Original TranslateProgram -> EmitSPIRV: PASS (%zu words)\n",binary.size());
        return 0;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"Compiler exception: %s\n",e.what());
        return 6;
    }
}
