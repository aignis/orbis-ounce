"""Generate full portable SRT overlay; retain x86 walker for diagnostic parity."""
from pathlib import Path

def generate(u, save):
 rel='shader_recompiler/ir/passes/srt.h';x=(u/'src'/rel).read_text().replace('#include <boost/container/set.hpp>','#include <vector>\n#include <boost/container/set.hpp>')
 x=x.replace('struct PersistentSrtInfo {','enum class SrtOp : u32 { End, PushPtrUd, PushPtrImm, CopyImm, PopPtr };\nvoid RunSrtProgram(const std::vector<u32>&, const u32*, u32*, u32);\nstruct PersistentSrtInfo {\n    std::vector<u32> program;')
 save(rel,x)
 rel='shader_recompiler/ir/passes/flatten_extended_userdata_pass.cpp';x=(u/'src'/rel).read_text()
 for header in ['<xbyak/xbyak.h>','<xbyak/xbyak_util.h>','"common/decoder.h"','"common/signal_context.h"','"core/signals.h"']:
  x=x.replace('#include '+header,'#ifdef ARCH_X86_64\n#include '+header+'\n#endif')
 x=x.replace('#include <unordered_map>','#include "common/arch.h"\n#include <unordered_map>')
 x=x.replace('using namespace Shader;','#endif\nnamespace {\nusing namespace Shader;',1)
 # close anonymous namespace before architecture boundary
 x=x.replace('#endif\nnamespace {\nusing namespace Shader;','} // namespace\n#endif\nnamespace {\nusing namespace Shader;',1)
 a=x.index('static inline void PushPtr(');b=x.index('}; // namespace',a)
 old=x[a:b]
 portable='''static void VisitPortable(u32 off, IR::Inst* subtree, PassInfo& p, std::vector<u32>& code, bool root) {
    code.insert(code.end(), {u32(root ? SrtOp::PushPtrUd : SrtOp::PushPtrImm), off});
    auto* uses = p.GetUsesAsPointer(subtree); ASSERT(uses);
    for (auto [src, use] : *uses) {
        code.insert(code.end(), {u32(SrtOp::CopyImm), src, p.dst_off_dw});
        use->SetFlags<u32>(p.dst_off_dw++);
    }
    for (auto [src, use] : *uses) if (p.GetUsesAsPointer(use)) VisitPortable(src,use,p,code,false);
    code.push_back(u32(SrtOp::PopPtr));
}
static void GenerateSrtProgram(Info& info, PassInfo& p) {
#ifdef ARCH_X86_64
    GenerateX86SrtProgram(info,p);
#endif
    p.dst_off_dw = NUM_USER_DATA_REGS;
    auto& code = info.srt_info.program; code.clear();
    for (auto [reg,root] : p.srt_roots) VisitPortable(u32(reg),root,p,code,true);
    code.push_back(u32(SrtOp::End));
    info.srt_info.flattened_bufsize_dw = p.dst_off_dw;
#ifndef __SWITCH__
    if (std::getenv("T8_SRT_PORTABLE_ONLY")) info.srt_info.walker_func = nullptr;
#endif
}
'''
 x=x[:a]+'#ifdef ARCH_X86_64\n'+old.replace('static void GenerateSrtProgram(','static void GenerateX86SrtProgram(')+'#endif\n'+portable+x[b:]
 a=x.index('\n#else\n\nnamespace Shader {',x.index('void FlattenExtendedUserdataPass'))
 x=x[:a]+'\n'
 save(rel,x)
 rel='shader_recompiler/info.h';x=(u/'src'/rel).read_text()
 a=x.index('        T data;',x.index('T ReadUdReg'));b=x.index('\n    }',a)
 x=x[:a]+'''        T data{};
        if (ptr_index == IR::NumScalarRegs) {
            if (u64(dword_offset)*4 + sizeof(T) <= user_data.size_bytes())
                memcpy(&data, user_data.data()+dword_offset, sizeof(T));
        } else if (ptr_index + 1 < user_data.size()) {
            u64 base{}; memcpy(&base, user_data.data()+ptr_index, 8);
            data = SrtSafeRead<T>((base & 0xFFFFFFFFFFFFULL) + u64(dword_offset)*4);
        }
        return data;'''+x[b:]
 a=x.index('        if (srt_info.walker_func) {');b=x.index('\n    }',a)
 x=x[:a]+'''        RefreshSrt(srt_info, user_data.data(), flattened_ud_buf.data());'''+x[b:]
 a=x.index('        memcpy(&tess_constants,');b=x.index('\n    }',a)
 x=x[:a]+'''        tess_constants = SrtSafeRead<TessellationDataConstantBuffer>(tess_constants_addr);'''+x[b:]
 x=x.replace('#include <span>','#include "shader_recompiler/ir/passes/srt_runtime.h"\n#include <span>')
 save(rel,x)
 rel='video_core/renderer_vulkan/vk_pipeline_serialization.cpp';x=(u/'src'/rel).read_text()
 a=x.index('    srt.Write(this, sizeof(*this));');b=x.index('\nvoid StageSpecialization::Serialize',a)
 x=x[:a]+'''    srt.Write(flattened_bufsize_dw);
    srt.Write(program);
}
bool PersistentSrtInfo::Deserialize(Serialization::Archive& ar) {
    Serialization::Reader srt{ar};
    srt.Read(flattened_bufsize_dw); srt.Read(program);
    walker_func = nullptr; walker_func_size = 0;
    return true;
}
'''+x[b:]
 save(rel,x)
 runtime=Path(__file__).with_name('t8_srt_runtime.h').read_text();save('shader_recompiler/ir/passes/srt_runtime.h',runtime)
