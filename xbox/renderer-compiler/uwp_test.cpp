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

extern "C" int tlou_full_compiler_fragment(uint32_t* out,size_t capacity,size_t* count,
    void (*log)(const char*)) noexcept {
    if(!out||!count||!log) return 1;
    *count=0;
    try {
        // Hand-authored GCN, not extracted from a game: the original compiler
        // must export RGBA=(1,0,1,1) to MRT0. Inline float 1.0 = 242,
        // inline integer zero = 128. VOP1 V_MOV_B32 opcode = 1.
        constexpr auto mov=[](u32 dst,u32 src){return 0x7e000200u|(dst<<17)|src;};
        const std::array<u32,9> words{
            0xbeeb03ffu,0u,
            mov(0,242),mov(1,128),mov(2,242),mov(3,242),
            0xf800080fu,0x03020100u, // exp mrt0 v0,v1,v2,v3 done, en=15
            0xbf810000u};
        const std::array<u32,16> ud{};
        Shader::Info info{};
        info.hw_stage=Shader::HwStage::Fragment; info.sw_stage=Shader::SwStage::Fragment;
        info.pgm_base=reinterpret_cast<VAddr>(words.data()); info.user_data=ud;
        Shader::RuntimeInfo runtime{};
        runtime.Initialize(info.hw_stage,info.sw_stage);
        runtime.props.num_allocated_vgprs=4;
        auto& cb=runtime.hw.fs.color_buffers[0];
        cb.data_format=AmdGpu::DataFormat::Format8_8_8_8;
        cb.num_format=AmdGpu::NumberFormat::Unorm;
        cb.num_conversion=AmdGpu::NumberConversion::None;
        cb.export_format=AmdGpu::ShaderExportFormat::ABGR_32;
        cb.swizzle.array={AmdGpu::CompSwizzle::Red,AmdGpu::CompSwizzle::Green,
                          AmdGpu::CompSwizzle::Blue,AmdGpu::CompSwizzle::Alpha};
        Shader::Profile profile{};
        profile.supported_spirv=0x00010300; profile.subgroup_size=64;
        profile.max_shared_memory_size=32768;
        profile.max_viewport_width=1280; profile.max_viewport_height=720;
        log("Original GCN fragment TranslateProgram: START");
        Shader::Pools pools;
        auto program=Shader::TranslateProgram(words,pools,info,runtime,profile);
        if(info.translation_failed||program.blocks.empty()||program.ins_list.size()!=7||
           info.srt_info.walker_func||info.uses_dma||!info.buffers.empty()||
           !info.images.empty()||!info.samplers.empty()||info.ud_mask.mask||info.mrt_mask!=1) return 2;
        for(u32 c=0;c<4;++c)
            if(!info.stores.Get(Shader::IR::Attribute::RenderTarget0,c)) return 6;
        log("Original GCN fragment TranslateProgram and MRT0 export: PASS");
        Shader::Backend::Bindings bindings{};
        auto binary=Shader::Backend::SPIRV::EmitSPIRV(profile,runtime,program,bindings);
        if(binary.size()<5||binary[0]!=0x07230203u||binary[1]!=0x00010300u||
           binary.size()>capacity||bindings.unified||bindings.buffer||bindings.user_data) return 3;
        std::memcpy(out,binary.data(),binary.size()*4);
        *count=binary.size();
        char msg[100]; std::snprintf(msg,sizeof(msg),"Original GCN fragment EmitSPIRV: PASS (%zu words)",*count); log(msg);
        return 0;
    } catch(const std::exception& e) { log(e.what()); return 4; }
    catch(...) { return 5; }
}

extern "C" int tlou_full_compiler_srt(uint32_t* code,size_t capacity,size_t* count,
    uint32_t* flat_a,uint32_t* flat_b,uint32_t* aux,void (*log)(const char*)) noexcept {
    if(!code||!count||!flat_a||!flat_b||!aux||!log) return 1;
    *count=0;
    try {
        // Hand-authored GCN: load s2 from [s0:s1 + 4], use it as red
        // in MRT0. The original pass must generate a real SRT walker.
        constexpr auto mov=[](u32 dst,u32 src){return 0x7e000200u|(dst<<17)|src;};
        const std::array<u32,11> words{
            0xbeeb03ffu,0u,0xc0010101u,0xbf8c0000u,
            mov(0,2),mov(1,128),mov(2,242),mov(3,242),
            0xf800080fu,0x03020100u,0xbf810000u};
        std::array<u32,3> table{0x11223344u,0x3f800000u,0x55667788u};
        std::array<u32,16> ud{};
        const auto address=reinterpret_cast<uintptr_t>(table.data());
        ud[0]=static_cast<u32>(address);ud[1]=static_cast<u32>(address>>32);
        Shader::Info info{};
        info.hw_stage=Shader::HwStage::Fragment;info.sw_stage=Shader::SwStage::Fragment;
        info.pgm_base=reinterpret_cast<VAddr>(words.data());info.user_data=ud;
        Shader::RuntimeInfo runtime{};
        runtime.Initialize(info.hw_stage,info.sw_stage);
        runtime.props.num_allocated_vgprs=4;runtime.props.num_user_data=2;
        auto& cb=runtime.hw.fs.color_buffers[0];
        cb.data_format=AmdGpu::DataFormat::Format8_8_8_8;
        cb.num_format=AmdGpu::NumberFormat::Unorm;
        cb.num_conversion=AmdGpu::NumberConversion::None;
        cb.export_format=AmdGpu::ShaderExportFormat::ABGR_32;
        cb.swizzle.array={AmdGpu::CompSwizzle::Red,AmdGpu::CompSwizzle::Green,
                          AmdGpu::CompSwizzle::Blue,AmdGpu::CompSwizzle::Alpha};
        Shader::Profile profile{};
        profile.supported_spirv=0x00010300;profile.subgroup_size=64;
        profile.max_shared_memory_size=32768;
        profile.max_viewport_width=1280;profile.max_viewport_height=720;
        log("Original GCN scalar load and SRT generation: START");
        Shader::Pools pools;
        auto program=Shader::TranslateProgram(words,pools,info,runtime,profile);
        if(info.translation_failed||!info.srt_info.walker_func||
           !info.srt_info.walker_func_size||info.srt_info.flattened_bufsize_dw!=17||
           info.flattened_ud_buf.size()!=17||info.flattened_ud_buf[16]!=table[1]||
           info.uses_dma) return 2;
        log("Original SRT walker generated and first table read: PASS");
        table[1]=0x3f000000u;
        info.RefreshFlatBuf();
        if(info.flattened_ud_buf[16]!=table[1]) return 3;
        log("Original SRT walker refresh after table change: PASS");
        auto old=info.srt_info.walker_func;
        auto copy=Shader::RegisterWalkerCode(reinterpret_cast<const u8*>(old),info.srt_info.walker_func_size);
        if(!copy||copy==old) return 4;
        info.srt_info.walker_func=copy;
        table[1]=0x3e800000u;
        info.RefreshFlatBuf();
        if(info.flattened_ud_buf[16]!=table[1]) return 5;
        log("Original SRT walker bytecode registration and execution: PASS");
        Shader::Backend::Bindings bindings{};
        auto binary=Shader::Backend::SPIRV::EmitSPIRV(profile,runtime,program,bindings);
        char detail[256];
        std::snprintf(detail,sizeof(detail),
            "Original SRT binding metadata: words=%zu buffers=%zu buffer=%u unified=%u user_data=%u mask=%08x uniform=%u",
            binary.size(),info.buffers.size(),unsigned(bindings.buffer),unsigned(bindings.unified),
            unsigned(bindings.user_data),unsigned(info.ud_mask.mask),unsigned(Shader::FlatbufUniform()));
        log(detail);
        if(binary.size()<5||binary[0]!=0x07230203u||binary.size()>capacity) return 11;
        if(bindings.buffer!=1||bindings.unified!=1||info.buffers.size()!=1||
           info.buffers[0].buffer_type!=Shader::BufferType::Flatbuf) return 12;
        if(Shader::FlatbufUniform()) return 13;
        // Scalar-load address operands may still occupy user-data slots in
        // the original IR even when the backend reads from the flat buffer.
        // Preserve the actual original push-data ABI, not an all-zero block.
        if(bindings.user_data!=info.ud_mask.NumRegs()||bindings.user_data>16||
           (info.ud_mask.mask&0xffff0000u)) return 14;
        Shader::PushData push{};
        Shader::Backend::Bindings push_binding{};
        info.PushUd(push_binding,push);
        if(push_binding.user_data!=bindings.user_data) return 15;
        static_assert(sizeof(push)<=128);
        std::memset(aux,0,128);
        std::memcpy(aux,&push,sizeof(push));
        log("Original SRT push-data packing: PASS");
        char msg[120];std::snprintf(msg,sizeof(msg),"Original resource-backed SPIR-V generation: PASS (%zu words; 1 flat buffer)",binary.size());log(msg);
        // Two actual walker snapshots for the same translated shader. Do not
        // synthesize or patch the SPIR-V or its flattened constant offset.
        table[1]=0x3f800000u;
        info.RefreshFlatBuf();
        if(info.flattened_ud_buf[16]!=table[1]) return 9;
        std::memcpy(flat_a,info.flattened_ud_buf.data(),17*sizeof(u32));
        table[1]=0;
        info.RefreshFlatBuf();
        if(info.flattened_ud_buf[16]!=0) return 10;
        std::memcpy(flat_b,info.flattened_ud_buf.data(),17*sizeof(u32));
        std::memcpy(code,binary.data(),binary.size()*sizeof(u32));
        *count=binary.size();
        return 0;
    } catch(const std::exception& e) {log(e.what());return 7;}
    catch(...) {return 8;}
}
