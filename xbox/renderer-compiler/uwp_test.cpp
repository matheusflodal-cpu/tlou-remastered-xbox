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

extern "C" int tlou_full_compiler_texture(uint32_t* code,size_t capacity,size_t* count,int sample,void (*log)(const char*)) noexcept {
    if(!log||!code||!count) return 1;
    *count=0;
    try {
        // Synthetic GCN IMAGE_LOAD v[4:7], v[0:3], s[0:7], dmask=15.
        // Four zero coordinate registers select texel (0,0), mip 0.
        constexpr auto mov=[](u32 dst,u32 src){return 0x7e000200u|(dst<<17)|src;};
        const std::array<u32,12> words{
            0xbeeb03ffu,0u,
            mov(0,sample?240:128),mov(1,sample?240:128),mov(2,128),mov(3,128),
            sample?(0xf0000f00u|(39u<<18)):0xf0000f00u,
            sample?0x00400400u:0x00000400u,0xbf8c0000u,
            0xf800080fu,0x07060504u,0xbf810000u};
        // Use the original T# descriptor type, not a hard-coded Vulkan
        // image layout. The address is a synthetic guest address and is
        // never dereferenced by this translation-only test.
        AmdGpu::Image image=AmdGpu::Image::Null(false);
        // The original GetSharp rejects tiling_index > 26 as a garbage
        // descriptor, including DisplayLinearGeneral (31). Use the supported
        // aligned linear mode (8), with a 64-texel row pitch.
        image.base_address=0x10000;image.width=1;image.height=1;image.pitch=63;
        image.tiling_index=u64(AmdGpu::TileMode::DisplayLinearAligned);
        std::array<u32,16> ud{};
        static_assert(sizeof(image)==8*sizeof(u32));
        std::memcpy(ud.data(),&image,sizeof(image));
        AmdGpu::Sampler sampler{};
        if(sample) {
            sampler.clamp_x.Assign(AmdGpu::ClampMode::ClampLastTexel);
            sampler.clamp_y.Assign(AmdGpu::ClampMode::ClampLastTexel);
            sampler.clamp_z.Assign(AmdGpu::ClampMode::ClampLastTexel);
            sampler.xy_mag_filter.Assign(AmdGpu::Filter::Bilinear);
            sampler.xy_min_filter.Assign(AmdGpu::Filter::Bilinear);
            static_assert(sizeof(sampler)==4*sizeof(u32));
            std::memcpy(ud.data()+8,&sampler,sizeof(sampler));
        }
        Shader::Info info{};
        info.hw_stage=Shader::HwStage::Fragment;info.sw_stage=Shader::SwStage::Fragment;
        info.pgm_base=reinterpret_cast<VAddr>(words.data());info.user_data=ud;
        Shader::RuntimeInfo runtime{};
        runtime.Initialize(info.hw_stage,info.sw_stage);
        runtime.props.num_allocated_vgprs=8;runtime.props.num_user_data=sample?12:8;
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
        log(sample?"Original GCN IMAGE_SAMPLE_LZ translation: START":"Original GCN IMAGE_LOAD translation: START");
        Shader::Pools pools;
        auto program=Shader::TranslateProgram(words,pools,info,runtime,profile);
        if(info.translation_failed||program.blocks.empty()||info.uses_dma||
           info.images.size()!=1||info.samplers.size()!=size_t(sample?1:0)||info.mrt_mask!=1) {
            char msg[180];std::snprintf(msg,sizeof(msg),
                "Original texture metadata: failed=%u dma=%u images=%zu samplers=%zu mrt=%u",
                unsigned(info.translation_failed),unsigned(info.uses_dma),
                info.images.size(),info.samplers.size(),unsigned(info.mrt_mask));log(msg);
            return 2;
        }
        const auto& resource=info.images[0];
        const auto sharp=resource.GetSharp(info);
        AmdGpu::Image raw{};
        const bool fetched=resource.Fetch(info.FlatUserData().data(),&raw);
        char descriptor[320];
        std::snprintf(descriptor,sizeof(descriptor),
            "Original texture T# metadata: fetched=%u raw_addr=%llx addr=%llx raw_tile=%u tile=%u type=%u format=%u number=%u size=%ux%u pitch=%u written=%u atomic=%u",
            unsigned(fetched),static_cast<unsigned long long>(raw.Address()),
            static_cast<unsigned long long>(sharp.Address()),unsigned(raw.tiling_index),
            unsigned(sharp.tiling_index),unsigned(sharp.type),unsigned(sharp.GetDataFmt()),
            unsigned(sharp.GetNumberFmt()),unsigned(sharp.width+1),unsigned(sharp.height+1),
            unsigned(sharp.Pitch()),unsigned(resource.is_written),unsigned(resource.is_atomic));
        log(descriptor);
        if(!fetched||resource.is_written||resource.is_atomic||!sharp.Valid()||
           sharp.Address()!=image.Address()||sharp.GetType()!=AmdGpu::ImageType::Color2D||
           sharp.GetDataFmt()!=AmdGpu::DataFormat::Format8_8_8_8||
           sharp.GetNumberFmt()!=AmdGpu::NumberFormat::Unorm||
           sharp.tiling_index!=image.tiling_index||sharp.Pitch()!=64||
           sharp.width!=1||sharp.height!=1) return 3;
        for(u32 c=0;c<4;++c)
            if(!info.stores.Get(Shader::IR::Attribute::RenderTarget0,c)) return 4;
        if(sample) {
            const auto actual=info.samplers[0].GetSharp(info);
            if(!(actual==sampler)||actual.force_unnormalized.Value()!=0||resource.needs_native) {
                char msg[128];std::snprintf(msg,sizeof(msg),"Original sampler mismatch raw=%llx/%llx",static_cast<unsigned long long>(actual.raw0),static_cast<unsigned long long>(actual.raw1));log(msg);return 11;
            }
            log("Original GCN IMAGE_SAMPLE_LZ and T#/S# linear clamp sampler discovery: PASS");
        } else log("Original GCN IMAGE_LOAD and T# resource discovery: PASS");
        Shader::Backend::Bindings bindings{};
        // The sampler draw follows the translated vertex stage, whose clip
        // plane buffer consumes set 0 binding 0. Match the real renderer's
        // cumulative stage binding allocation.
        if(sample){bindings.buffer=sample;bindings.unified=sample;}
        auto binary=Shader::Backend::SPIRV::EmitSPIRV(profile,runtime,program,bindings);
        if(binary.size()<5||binary[0]!=0x07230203u||bindings.unified!=bindings.buffer+(sample?2u:1u)||
           bindings.buffer!=info.buffers.size()+unsigned(sample)) return 5;
        // Check actual emitted OpImageFetch (SPIR-V opcode 95), not merely
        // the presence of an image resource or a successful compiler return.
        size_t fetches=0;
        for(size_t i=5;i<binary.size();) {
            const u32 header=binary[i];const size_t length=header>>16;
            if(!length||length>binary.size()-i)return 6;
            if((header&0xffffu)==(sample?88u:95u))++fetches;
            i+=length;
        }
        if(fetches!=1)return 7;
        if(bindings.buffer!=unsigned(sample)||bindings.user_data||bindings.unified!=(sample?unsigned(sample)+2u:1u)||binary.size()>capacity)return 10;
        std::memcpy(code,binary.data(),binary.size()*sizeof(u32));
        *count=binary.size();
        char msg[180];std::snprintf(msg,sizeof(msg),
            sample?"Original texture SPIR-V OpImageSampleExplicitLod: PASS (%zu words; images=1 buffers=%u user_data=%u)":"Original texture SPIR-V OpImageFetch: PASS (%zu words; images=1 buffers=%u user_data=%u)",
            binary.size(),unsigned(bindings.buffer),unsigned(bindings.user_data));log(msg);
        return 0;
    } catch(const std::exception& e) {log(e.what());return 8;}
    catch(...) {return 9;}
}

extern "C" int tlou_full_compiler_vertex(uint32_t* code,size_t capacity,size_t* count,int fetch,void (*log)(const char*)) noexcept {
    if(!code||!count||!log)return 1;
    *count=0;
    try {
        // Original GCN vertex stage: x=(vertex_id&1)*4-1,
        // y=(vertex_id&2)*2-1, z=0.5, w=1.
        // Produces a full-screen triangle (-1,-1),(3,-1),(-1,3).
        constexpr auto vop1=[](u32 op,u32 dst,u32 src){return 0x7e000000u|(dst<<17)|(op<<9)|src;};
        constexpr auto vop2=[](u32 op,u32 dst,u32 src0,u32 src1){return (op<<25)|(dst<<17)|(src1<<9)|src0;};
        const std::array<u32,15> words{
            0xbeeb03ffu,0u,
            vop2(27,1,129,0),vop2(27,2,130,0),
            vop1(6,1,257),vop1(6,2,258),
            vop2(8,1,246,1),vop2(8,2,244,2),
            vop2(3,1,243,1),vop2(3,2,243,2),
            vop1(1,3,240),vop1(1,4,242),
            0xf80008cfu,0x04030201u,0xbf810000u};
        // MUBUF BUFFER_LOAD_DWORDX4 v[1:4], v0, s[0:3], 0 idxen
        // with byte offset 8 into each 32-byte vertex record.
        const std::array<u32,7> load_words{
            0xbeeb03ffu,0u,0xe0382008u,0x80000100u,
            0xbf8c0000u,0xf80008cfu,0x04030201u};
        const std::array<u32,8> fetch_words{
            load_words[0],load_words[1],load_words[2],load_words[3],
            load_words[4],load_words[5],load_words[6],0xbf810000u};
        const auto shader=fetch?std::span<const u32>(fetch_words):std::span<const u32>(words);
        std::array<u32,16> ud{};
        AmdGpu::Buffer descriptor{};
        if(fetch) {
            descriptor.base_address=0x1000000;
            descriptor.stride=32;descriptor.num_records=fetch==2?6:3;
            descriptor.data_format=u32(AmdGpu::DataFormat::Format32_32_32_32);
            descriptor.num_format=u32(AmdGpu::NumberFormat::Float);
            static_assert(sizeof(descriptor)==4*sizeof(u32));
            std::memcpy(ud.data(),&descriptor,sizeof(descriptor));
        }
        Shader::Info info{};
        info.hw_stage=Shader::HwStage::Vertex;info.sw_stage=Shader::SwStage::Vertex;
        info.pgm_base=reinterpret_cast<VAddr>(shader.data());info.user_data=ud;
        Shader::RuntimeInfo runtime{};
        runtime.Initialize(info.hw_stage,info.sw_stage);
        runtime.props.num_allocated_vgprs=8;runtime.props.num_user_data=fetch?4:0;
        Shader::Profile profile{};
        profile.supported_spirv=0x00010300;profile.subgroup_size=64;
        profile.max_shared_memory_size=32768;
        profile.max_viewport_width=1280;profile.max_viewport_height=720;
        log(fetch?"Original GCN vertex MUBUF TranslateProgram: START":"Original GCN vertex TranslateProgram: START");
        Shader::Pools pools;
        auto program=Shader::TranslateProgram(shader,pools,info,runtime,profile);
        char metadata[240];
        std::snprintf(metadata,sizeof(metadata),"Original vertex metadata: failed=%u blocks=%zu dma=%u buffers=%zu images=%zu samplers=%zu ud=%08x vertex_id=%u",
            unsigned(info.translation_failed),program.blocks.size(),unsigned(info.uses_dma),
            info.buffers.size(),info.images.size(),info.samplers.size(),unsigned(info.ud_mask.mask),
            unsigned(info.loads.Get(Shader::IR::Attribute::VertexId)));log(metadata);
        if(info.translation_failed||program.blocks.empty()||info.uses_dma||
           !info.images.empty()||!info.samplers.empty()||
           info.ud_mask.mask||!info.loads.Get(Shader::IR::Attribute::VertexId))return 2;
        // LowerUserClipPlanes always declares a storage buffer, even for
        // the zero-mask permutation. Preserve the original stage ABI.
        const unsigned guest_count=fetch?1u:0u;
        if(info.buffers.size()!=guest_count+1||info.buffers[guest_count].buffer_type!=Shader::BufferType::ClipPlanes||
           runtime.hw.vs.user_clip_plane_mask!=0)return 9;
        if(fetch) {
            const auto& res=info.buffers[0];
            const auto sharp=res.GetSharp(info);
            if(res.buffer_type!=Shader::BufferType::Guest||res.is_written||res.is_formatted||
               res.used_types!=Shader::IR::Type::U32||!(sharp==descriptor)||
               res.access_extent!=24)return 10;
            log(fetch==2?"Original vertex V# resource and stride/offset: PASS (6 records, stride 32, offset 8, 16 bytes)":"Original vertex V# resource and stride/offset: PASS (3 records, stride 32, offset 8, 16 bytes)");
        }
        log("Original vertex clip-plane storage binding: PASS (disabled planes)");
        for(u32 c=0;c<4;++c)
            if(!info.stores.Get(Shader::IR::Attribute::Position0,c))return 3;
        log("Original GCN vertex ID and POS0 export: PASS");
        Shader::Backend::Bindings bindings{};
        auto binary=Shader::Backend::SPIRV::EmitSPIRV(profile,runtime,program,bindings);
        if(binary.size()<5||binary[0]!=0x07230203u||binary.size()>capacity||
           bindings.buffer!=guest_count+1||bindings.unified!=guest_count+1||bindings.user_data)return 4;
        bool entry=false,position=false,vertex_index=false;
        for(size_t i=5;i<binary.size();) {
            const u32 header=binary[i];const size_t n=header>>16;
            if(!n||n>binary.size()-i)return 5;
            const u32 op=header&0xffffu;
            // OpEntryPoint Vertex=0; OpDecorate BuiltIn=11;
            // Position=0, VertexIndex=42.
            if(op==15&&n>=4&&binary[i+1]==0)entry=true;
            if(op==71&&n>=4&&binary[i+2]==11) {
                if(binary[i+3]==0)position=true;
                if(binary[i+3]==42)vertex_index=true;
            }
            i+=n;
        }
        if(!entry||!position||!vertex_index)return 6;
        std::memcpy(code,binary.data(),binary.size()*sizeof(u32));*count=binary.size();
        char msg[128];std::snprintf(msg,sizeof(msg),"Original vertex SPIR-V VertexIndex and Position: PASS (%zu words)",binary.size());log(msg);
        return 0;
    } catch(const std::exception& e) {log(e.what());return 7;}
    catch(...) {return 8;}
}
