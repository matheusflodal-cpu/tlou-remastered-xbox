// SPDX-License-Identifier: GPL-2.0-or-later
// Links the original TLOU renderer's GCN decoder, instruction tables,
// control-flow instruction helpers and IR type implementation unchanged.
// Diagnostic-only log sink; real renderer builds use their own logger.
#include <optional>
#include <stdexcept>
#include "shader_recompiler/frontend/decode.h"
#include "shader_recompiler/ir/type.h"

namespace Common::Log {
bool ShouldLog(Level) { return false; }
void Write(std::string_view,Level,const char*,int,const char*,std::string&&) {}
}
void assert_fail_impl() { throw std::runtime_error("original GCN assertion"); }
[[noreturn]] void unreachable_impl() { throw std::runtime_error("original GCN unreachable"); }

extern "C" int tlou_original_gcn_selftest() noexcept {
    using namespace Shader::Gcn;
    try {
        // Synthetic GCN machine words, not taken from a game binary.
        const u32 words[]={0x80020100u,0xbf820002u,0xbf810000u};
        GcnCodeSlice slice(words,words+3);
        GcnDecodeContext decoder;
        if(GetInstructionEncoding(words[0])!=InstEncoding::SOP2 ||
           GetInstructionEncoding(words[1])!=InstEncoding::SOPP) return 1;
        auto add=decoder.decodeInstruction(slice);
        if(add.opcode!=Opcode::S_ADD_U32||add.src_count!=2||add.dst_count!=1||
           add.src[0].code!=0||add.src[1].code!=1||add.dst[0].code!=2||
           add.src[0].type!=ScalarType::Uint32||add.dst[0].type!=ScalarType::Uint32) return 2;
        auto branch=decoder.decodeInstruction(slice);
        if(branch.opcode!=Opcode::S_BRANCH||!branch.IsUnconditionalBranch()||
           !branch.IsTerminateInstruction()||branch.BranchTarget(4)!=16) return 3;
        auto end=decoder.decodeInstruction(slice);
        if(end.opcode!=Opcode::S_ENDPGM||!end.IsTerminateInstruction()||!slice.atEnd()) return 4;
        using Shader::IR::Type;
        if(Shader::IR::NameOf(Type::U32)!="U32"||
           !Shader::IR::AreTypesCompatible(Type::Opaque,Type::F32)||
           Shader::IR::AreTypesCompatible(Type::U32,Type::F32)) return 5;
        return 0;
    } catch(...) { return 6; }
}
