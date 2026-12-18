// SPDX-License-Identifier: GPL-2.0-or-later
// ps4gpu step-2 harness: runs shadPS4's shader recompiler (arm64 build, portable SRT walker) on
// the VS/PS programs a captured P3D submission reaches, and writes SPIR-V per program.
//
// Inputs are read at run time from ignored local captures; no game bytes are embedded:
//   sr_harness boot   <graphics-dir> <out-dir>
//       graphics-dir: local/p3d/boot/attempt-N/graphics (first-dcb-000.bin, shader-<addr>.bin,
//       draw-NNNN.txt and draw-NNNN-{ud,psud}K.bin dumps). Guest memory is only the dumped
//       ranges; any other read fails closed.
//   sr_harness replay <replay-dir> <event> <out-dir>
//       replay-dir: local/p3d/replay/<name> (ps4-gpu-replay-v1: delta-*.bin pages, regs-*.bin,
//       submit-*.bin). Guest memory is every captured page up to and including the event.
//
// The DCB is walked for SET_{CONFIG,CONTEXT,SH,UCONFIG}_REG state; at each draw the VS and PS
// are compiled with shadPS4's BuildRuntimeInfo logic (copied below) and a KosmicKrisp-like
// Profile. Each distinct (stage, program, runtime info) compiles once in a forked child so an
// ASSERT/UNREACHABLE (abort) is reported per program instead of ending the run.
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "common/logging/log.h"
#include "guest_memory.h"
#include "sharp_oracle.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/frontend/fetch_shader.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/recompiler.h"
#include "shader_recompiler/runtime_info.h"
#include "shader_recompiler/specialization.h"
#include "video_core/amdgpu/regs.h"

namespace fs = std::filesystem;
using Shader::HwStage;
using Shader::SwStage;

namespace {

constexpr u64 kWindow = 0x8000000000ULL; // 512 GiB, as the runtime
constexpr u64 kPage = 16384;

// ---------------------------------------------------------------- guest memory
u8* g_base = nullptr;
std::vector<std::pair<u64, u64>> g_ranges; // sorted, merged [begin, end)

void AddRange(u64 b, u64 e) {
    g_ranges.emplace_back(b, e);
}
void MergeRanges() {
    std::sort(g_ranges.begin(), g_ranges.end());
    std::vector<std::pair<u64, u64>> m;
    for (auto r : g_ranges) {
        if (!m.empty() && r.first <= m.back().second) {
            m.back().second = std::max(m.back().second, r.second);
        } else {
            m.push_back(r);
        }
    }
    g_ranges = std::move(m);
}
bool IsReadable(u64 addr, u64 size, void*) {
    auto it = std::upper_bound(g_ranges.begin(), g_ranges.end(), std::make_pair(addr, ~0ULL));
    if (it == g_ranges.begin()) {
        return false;
    }
    --it;
    return addr >= it->first && addr + size <= it->second;
}

bool ReadFile(const fs::path& p, std::vector<u8>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

void MapGuest() {
    void* p = mmap(nullptr, kWindow, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE,
                   -1, 0);
    if (p == MAP_FAILED) {
        std::perror("mmap guest window");
        std::exit(2);
    }
    g_base = static_cast<u8*>(p);
}

void Place(u64 addr, const u8* data, u64 size) {
    if (addr > kWindow || size > kWindow - addr) {
        std::fprintf(stderr, "capture range 0x%" PRIx64 "+0x%" PRIx64 " outside window\n", addr, size);
        std::exit(2);
    }
    std::memcpy(g_base + addr, data, size);
    AddRange(addr, addr + size);
}

// ---------------------------------------------------------------- register state
AmdGpu::Regs g_regs;

void SetReg(u32 index, u32 value) {
    if (index >= AmdGpu::Regs::NumRegs) {
        std::fprintf(stderr, "register index 0x%x out of range\n", index);
        std::exit(2);
    }
    g_regs.reg_array[index] = value;
}

// replay regs file keys: (opcode << 16) | offset, opcode 0x68/0x69/0x76/0x79 (see
// ps4_gnm_metal.mm); other keys are draw-packet state not needed for compilation.
bool BaseForOpcode(u32 op, u32& base) {
    switch (op) {
    case 0x68: base = AmdGpu::Regs::ConfigRegWordOffset; return true;
    case 0x69: base = AmdGpu::Regs::ContextRegWordOffset; return true;
    case 0x76: base = AmdGpu::Regs::ShRegWordOffset; return true;
    case 0x79: base = AmdGpu::Regs::UconfigRegWordOffset; return true;
    default: return false;
    }
}

// ---------------------------------------------------------------- runtime info (shadPS4 copy)
// From video_core/renderer_vulkan/vk_pipeline_cache.cpp (c9018ee) MapOutputs/BuildRuntimeInfo,
// reduced to the VS/PS hardware stages and without Vulkan instance queries
// (depth clip control is assumed supported, as on KosmicKrisp).
u32 MapOutputs(std::span<Shader::OutputMap, 3> outputs, const AmdGpu::VsOutputControl& ctl) {
    using Shader::Output;
    u32 num_outputs = 0;
    if (ctl.vs_out_misc_enable) {
        auto& misc_vec = outputs[num_outputs++];
        misc_vec[0] = ctl.use_vtx_point_size ? Output::PointSize : Output::None;
        misc_vec[1] = ctl.use_vtx_edge_flag
                          ? Output::EdgeFlag
                          : (ctl.use_vtx_gs_cut_flag ? Output::GsCutFlag : Output::None);
        misc_vec[2] = ctl.use_vtx_kill_flag
                          ? Output::KillFlag
                          : (ctl.use_vtx_render_target_idx ? Output::RenderTargetIndex
                                                           : Output::None);
        misc_vec[3] = ctl.use_vtx_viewport_idx ? Output::ViewportIndex : Output::None;
    }
    for (u32 set = 0; set < 2; ++set) {
        if (set == 0 ? !ctl.vs_out_ccdist0_enable : !ctl.vs_out_ccdist1_enable) {
            continue;
        }
        auto& v = outputs[num_outputs++];
        for (u32 i = 0; i < 4; ++i) {
            const u32 d = set * 4 + i;
            v[i] = ctl.IsClipDistEnabled(d)
                       ? Output(u32(Output::ClipDist0) + d)
                       : (ctl.IsCullDistEnabled(d) ? Output(u32(Output::CullDist0) + d) : Output::None);
        }
    }
    return num_outputs;
}

Shader::RuntimeInfo BuildRuntimeInfo(HwStage stage, SwStage l_stage, const Shader::Profile& profile) {
    Shader::RuntimeInfo info{};
    const auto& regs = g_regs;
    const auto BuildCommon = [&](const auto& program) {
        info.props.fp_denorm_mode32 = program.settings.fp_denorm_mode32;
        info.props.fp_denorm_mode16_64 = program.settings.fp_denorm_mode64;
        info.props.fp_round_mode32 = program.settings.fp_round_mode32;
        info.props.fp_round_mode16_64 = program.settings.fp_round_mode64;
        info.props.num_allocated_vgprs = program.NumVgprs();
        info.props.num_user_data = program.settings.num_user_regs;
        info.props.num_input_vgprs = program.settings.vgpr_comp_cnt;
        info.props.dx10_clamp = program.settings.dx10_clamp;
    };
    info.Initialize(stage, l_stage);
    if (stage == HwStage::Compute) {
        const auto& cs_pgm = regs.cs_program;
        info.props.num_user_data = cs_pgm.settings.num_user_regs;
        info.props.num_allocated_vgprs = cs_pgm.settings.num_vgprs * 4;
        info.props.fp_denorm_mode32 = cs_pgm.settings.fp_denorm_mode32;
        info.props.fp_denorm_mode16_64 = cs_pgm.settings.fp_denorm_mode64;
        info.props.fp_round_mode32 = cs_pgm.settings.fp_round_mode32;
        info.props.fp_round_mode16_64 = cs_pgm.settings.fp_round_mode64;
        info.props.dx10_clamp = cs_pgm.settings.dx10_clamp;
        info.hw.cs.workgroup_size = {cs_pgm.num_thread_x.full, cs_pgm.num_thread_y.full,
                                     cs_pgm.num_thread_z.full};
        info.hw.cs.tgid_enable = {cs_pgm.IsTgidEnabled(0), cs_pgm.IsTgidEnabled(1),
                                  cs_pgm.IsTgidEnabled(2)};
        info.hw.cs.shared_memory_size = cs_pgm.SharedMemSize();
    } else if (stage == HwStage::Vertex) {
        BuildCommon(regs.vs_program);
        info.hw.vs.user_clip_plane_mask = regs.clipper_control.user_clip_plane_enable;
        info.hw.vs.num_outputs = MapOutputs(info.hw.vs.outputs, regs.vs_output_control);
        info.hw.vs.emulate_depth_negative_one_to_one = false;
        info.hw.vs.clip_disable = regs.IsClipDisabled();
        info.sw.vs.step_rate_0 = regs.vgt_instance_step_rate_0;
        info.sw.vs.step_rate_1 = regs.vgt_instance_step_rate_1;
        info.sw.vs.tess_emulated_primitive =
            regs.primitive_type == AmdGpu::PrimitiveType::RectList ||
            regs.primitive_type == AmdGpu::PrimitiveType::QuadList;
    } else {
        BuildCommon(regs.ps_program);
        info.hw.fs.en_flags = regs.ps_input_ena;
        info.hw.fs.addr_flags = regs.ps_input_addr;
        info.hw.fs.num_inputs = regs.num_interp;
        info.hw.fs.front_face_all_bits = regs.barycentric_control.front_face_all_bits;
        info.hw.fs.depth_before_shader = regs.depth_shader_control.depth_before_shader;
        info.hw.fs.num_samples =
            regs.ps_input_addr.sample_coverage_ena && regs.ps_input_ena.sample_coverage_ena
                ? regs.aa_config.NumSamples()
                : 1;
        info.hw.fs.z_export_format = regs.z_export_format;
        const u8 stencil_ref_export_enable = regs.depth_shader_control.stencil_op_val_export_enable |
                                             regs.depth_shader_control.stencil_test_val_export_enable;
        info.hw.fs.mrtz_mask = regs.depth_shader_control.z_export_enable |
                               (stencil_ref_export_enable << 1) |
                               (regs.depth_shader_control.mask_export_enable << 2) |
                               (regs.depth_shader_control.coverage_to_mask_enable << 3);
        info.hw.fs.dual_source_blending = false; // P3D boot frames: no dual-source factors
        for (u32 i = 0; i < regs.num_interp; i++) {
            info.hw.fs.inputs[i] = {
                .param_index = u16(regs.ps_inputs[i].input_offset),
                .is_default = u16(regs.ps_inputs[i].use_default),
                .is_flat = u16(regs.ps_inputs[i].flat_shade),
                .default_value = u16(regs.ps_inputs[i].default_value),
            };
        }
        // RefreshGraphicsKey first pass (color target information for the recompiler).
        for (u32 cb = 0; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
            const auto& col_buf = regs.color_buffers[cb];
            if (!col_buf || !regs.color_target_mask.GetMask(cb)) {
                continue;
            }
            auto& c = info.hw.fs.color_buffers[cb];
            c.data_format = col_buf.GetDataFmt();
            c.num_format = col_buf.GetNumberFmt();
            c.num_conversion = col_buf.GetNumberConversion();
            c.export_format = regs.color_export_format.GetFormat(cb);
            c.swizzle = col_buf.Swizzle();
            const auto& bc = regs.blend_control[cb];
            c.blend_self_scale =
                bc.enable && !col_buf.info.blend_bypass &&
                (bc.color_func == AmdGpu::BlendControl::BlendFunc::Min ||
                 bc.color_func == AmdGpu::BlendControl::BlendFunc::Max) &&
                bc.color_src_factor == AmdGpu::BlendControl::BlendFactor::SrcColor &&
                bc.color_dst_factor == AmdGpu::BlendControl::BlendFactor::DstColor;
        }
        info.hw.fs.clip_distance_emulation = false; // profile.needs_clip_distance_emulation=0
    }
    (void)profile;
    return info;
}

// KosmicKrisp-like profile (driver id 28; values from vkprobe2 on this M1 Pro where the
// probe reports them, shadPS4 defaults otherwise).
Shader::Profile MakeProfile() {
    return Shader::Profile{
        .max_viewport_width = 16384,
        .max_viewport_height = 16384,
        .max_shared_memory_size = 32768,
        .supported_spirv = 0x00010600,
        .subgroup_size = 32,
        .sparse_page_shift = 14,
        .support_int8 = true,
        .support_int16 = true,
        .support_int64 = true,
        .support_float16 = true,
        .support_float64 = false,
        .supports_image_load_store_lod = true,
        .supports_native_cube_calc = false,
        .supports_trinary_minmax = false,
        .supports_buffer_int64_atomics = false,
        .supports_shared_int64_atomics = false,
        .supports_fragment_shader_barycentric = false,
        .needs_lds_barriers = true,
        .needs_buffer_offsets = true,
        .needs_unorm_fixup = true,
        .supports_shader_stencil_export = true,
    };
}

// ---------------------------------------------------------------- compile
struct Job {
    HwStage hw{};
    SwStage sw{};
    u64 addr{};
    Shader::RuntimeInfo rt{};
    std::array<u32, 16> user_data{};
    u32 first_draw{};
    u32 draws = 0;
    u32 perm = 0; // distinct runtime info index for this program
};

const char* StageName(HwStage s) {
    return s == HwStage::Vertex ? "vs" : (s == HwStage::Compute ? "cs" : "ps");
}

// Child: compile and write <out>/<stage>-<addr>.spv and a .txt with resource summary.
int CompileChild(const Job& job, const fs::path& out_dir, const Shader::Profile& profile) {
    AmdGpu::ShaderProgram sh{};
    sh.address = job.addr >> 8;
    sh.user_data = job.user_data;
    const auto params = AmdGpu::GetParams(sh);
    Shader::Info info(job.hw, job.sw, params);
    Shader::RuntimeInfo rt = job.rt;
    Shader::Pools pools;
    auto program = Shader::TranslateProgram(params.code, pools, info, rt, profile);
    Shader::Backend::Bindings binding{};
    auto spv = Shader::Backend::SPIRV::EmitSPIRV(profile, rt, program, binding);
    Shader::Backend::Bindings start{};
    Shader::StageSpecialization spec(info, rt, profile, start);

    char name[96];
    std::snprintf(name, sizeof name, "%s-%010" PRIx64 "-p%u", StageName(job.hw), job.addr, job.perm);
    {
        std::ofstream f(out_dir / (std::string(name) + ".spv"), std::ios::binary);
        f.write(reinterpret_cast<const char*>(spv.data()), spv.size() * 4);
    }
    std::ofstream t(out_dir / (std::string(name) + ".txt"));
    t << "stage=" << StageName(job.hw) << " addr=0x" << std::hex << job.addr << std::dec
      << " hash=0x" << std::hex << params.hash << std::dec << " code_dw=" << params.code.size()
      << " spirv_words=" << spv.size() << " first_draw=" << job.first_draw << "\n";
    t << "buffers=" << info.buffers.size() << " images=" << info.images.size()
      << " samplers=" << info.samplers.size() << " has_fetch_shader=" << info.has_fetch_shader
      << " srt_walker_words=" << info.srt_info.walker_program.size()
      << " flat_ud_dw=" << info.srt_info.flattened_bufsize_dw
      << " has_discard=" << info.has_discard << " uses_fp16=" << info.uses_fp16 << "\n";
    for (size_t i = 0; i < spec.vs_attribs.size(); ++i) {
        t << "vs_attrib[" << i << "] num_class=" << u32(spec.vs_attribs[i].num_class) << "\n";
    }
    for (size_t i = 0; i < spec.images.size(); ++i) {
        const auto img = info.images[i].GetSharp(info);
        t << "image[" << i << "] type=" << u32(spec.images[i].type)
          << " srgb=" << spec.images[i].is_srgb << " storage=" << spec.images[i].is_storage
          << " T#addr=0x" << std::hex << img.Address() << std::dec << " " << (img.width + 1) << "x"
          << (img.height + 1) << " dfmt=" << u32(img.data_format) << " nfmt=" << u32(img.num_format)
          << " tile=" << u32(img.tiling_index) << "\n";
    }
    t << "flat_ud:";
    for (u32 v : info.flattened_ud_buf) {
        t << " " << std::hex << v << std::dec;
    }
    t << "\n";
    for (size_t i = 0; i < spec.buffers.size(); ++i) {
        t << "buffer[" << i << "] stride=" << spec.buffers[i].stride
          << " formatted=" << spec.buffers[i].is_formatted << "\n";
    }
    // Independent check of the flattened sharps (portable SRT walker + resource tracking)
    // against a straight-line scalar evaluation of the program (sharp_oracle.cpp).
    const auto ores = Ps4Gpu::EvaluateScalarPrologue(params.code.data(), params.code.size(),
                                                    job.user_data, rt.props.num_user_data);
    const auto compare = [&](std::ostream* log) {
        u32 matched = 0, mismatched = 0;
        std::set<std::vector<u32>> flat_images, flat_samplers, flat_buffers;
        for (const auto& r : info.images) {
            const auto img = r.GetSharp(info);
            const u32* d = reinterpret_cast<const u32*>(&img);
            flat_images.insert(std::vector<u32>(d, d + 8));
            flat_images.insert(std::vector<u32>(d, d + 4));
        }
        for (const auto& r : info.samplers) {
            const auto smp = r.GetSharp(info);
            const u32* d = reinterpret_cast<const u32*>(&smp);
            flat_samplers.insert(std::vector<u32>(d, d + 4));
        }
        for (const auto& r : info.buffers) {
            const auto buf = r.GetSharp(info);
            const u32* d = reinterpret_cast<const u32*>(&buf);
            flat_buffers.insert(std::vector<u32>(d, d + 4));
        }
        for (const auto& o : ores.sharps) {
            const auto& set = o.kind == Ps4Gpu::OracleSharp::Image
                                  ? flat_images
                                  : (o.kind == Ps4Gpu::OracleSharp::Sampler ? flat_samplers
                                                                            : flat_buffers);
            const bool ok = set.count(o.dwords) != 0;
            ok ? ++matched : ++mismatched;
            if (log) {
                *log << "oracle " << (o.kind == 0 ? "T#" : (o.kind == 1 ? "S#" : "V#"))
                     << " pc=" << o.pc_dw << " s" << o.sgpr << (ok ? " MATCH" : " MISMATCH") << " :";
                for (u32 v : o.dwords) {
                    *log << " " << std::hex << v << std::dec;
                }
                *log << "\n";
            }
        }
        return std::make_pair(matched, mismatched);
    };
    const auto [matched, mismatched] = compare(&t);
    for (const auto& u : ores.unknown) {
        t << "oracle unverifiable " << u << "\n";
    }
    t << "oracle_summary matched=" << matched << " mismatched=" << mismatched
      << " unverifiable=" << ores.unknown.size() << " stopped_at_dw=" << ores.stopped_at_dw << " ("
      << ores.stop_reason << ")\n";
    // Sensitivity: corrupt every dword the walker produced and confirm the oracle notices.
    if (!info.srt_info.walker_program.empty()) {
        for (size_t i = 16; i < info.flattened_ud_buf.size(); ++i) {
            info.flattened_ud_buf[i] ^= 0x100;
        }
        const auto [m2, mm2] = compare(nullptr);
        t << "oracle_sensitivity walker_dwords_corrupted matched=" << m2 << " mismatched=" << mm2
          << "\n";
        for (size_t i = 16; i < info.flattened_ud_buf.size(); ++i) {
            info.flattened_ud_buf[i] ^= 0x100;
        }
    }
    if (job.hw == HwStage::Fragment) {
        for (u32 cb = 0; cb < 8; ++cb) {
            const auto& c = rt.hw.fs.color_buffers[cb];
            if (u32(c.data_format) == 0) {
                continue;
            }
            t << "mrt" << cb << " dfmt=" << u32(c.data_format) << " nfmt=" << u32(c.num_format)
              << " export=" << u32(c.export_format) << "\n";
        }
        t << "num_interp=" << rt.hw.fs.num_inputs << " ps_input_ena=0x" << std::hex
          << std::bit_cast<u32>(rt.hw.fs.en_flags) << std::dec << "\n";
    }
    return 0;
}

// ---------------------------------------------------------------- PM4 walk
struct Walk {
    std::map<std::tuple<u32, u64, std::vector<u8>>, Job> jobs;
    u32 draws = 0;
    u32 dispatches = 0;
    std::map<u32, u32> unhandled;
    std::map<std::pair<u32, u64>, u32> perms;
};

void OnDispatch(Walk& w, const Shader::Profile& profile) {
    ++w.dispatches;
    const auto& cs = g_regs.cs_program;
    const u64 addr = u64(cs.address) << 8;
    Shader::RuntimeInfo rt = BuildRuntimeInfo(HwStage::Compute, SwStage::Compute, profile);
    std::vector<u8> key(reinterpret_cast<const u8*>(&rt), reinterpret_cast<const u8*>(&rt) + sizeof(rt));
    auto [it, fresh] = w.jobs.try_emplace({u32(HwStage::Compute), addr, key});
    if (fresh) {
        Job& j = it->second;
        j.perm = w.perms[{u32(HwStage::Compute), addr}]++;
        j.hw = HwStage::Compute;
        j.sw = SwStage::Compute;
        j.addr = addr;
        j.rt = rt;
        j.user_data = cs.user_data;
        j.first_draw = w.dispatches;
    }
    it->second.draws++;
}

void OnDraw(Walk& w, const Shader::Profile& profile) {
    ++w.draws;
    for (HwStage hw : {HwStage::Vertex, HwStage::Fragment}) {
        const auto& sh = hw == HwStage::Vertex ? g_regs.vs_program : g_regs.ps_program;
        const u64 addr = sh.template Address<u64>();
        if (addr == 0) {
            continue;
        }
        const SwStage sw = hw == HwStage::Vertex ? SwStage::Vertex : SwStage::Fragment;
        Shader::RuntimeInfo rt = BuildRuntimeInfo(hw, sw, profile);
        std::vector<u8> key(reinterpret_cast<const u8*>(&rt),
                            reinterpret_cast<const u8*>(&rt) + sizeof(rt));
        auto [it, fresh] = w.jobs.try_emplace({u32(hw), addr, key});
        if (fresh) {
            it->second.perm = w.perms[{u32(hw), addr}]++;
            Job& j = it->second;
            j.hw = hw;
            j.sw = sw;
            j.addr = addr;
            j.rt = rt;
            j.user_data = sh.user_data;
            j.first_draw = w.draws;
        }
        it->second.draws++;
    }
}

void WalkPm4(Walk& w, const u32* dw, size_t count, const Shader::Profile& profile, int depth) {
    size_t i = 0;
    while (i < count) {
        const u32 header = dw[i];
        const u32 type = header >> 30;
        if (type == 2) {
            ++i;
            continue;
        }
        if (type != 3) {
            std::fprintf(stderr, "PM4 type %u packet at dword %zu (0x%08x); stopping walk\n", type, i,
                         header);
            std::exit(3);
        }
        const u32 n = ((header >> 16) & 0x3fff) + 1;
        const u32 op = (header >> 8) & 0xff;
        if (i + 1 + n > count) {
            std::fprintf(stderr, "PM4 packet at dword %zu overruns the buffer\n", i);
            std::exit(3);
        }
        const u32* p = dw + i + 1;
        u32 base;
        if (BaseForOpcode(op, base)) {
            const u32 off = p[0] & 0xffff;
            for (u32 k = 1; k < n; ++k) {
                SetReg(base + off + k - 1, p[k]);
            }
        } else {
            switch (op) {
            case 0x10: // NOP (incl. Sony markers)
            case 0x26: // INDEX_BASE
            case 0x2a: // INDEX_TYPE
            case 0x2f: // NUM_INSTANCES
            case 0x13: // INDEX_BUFFER_SIZE
            case 0x46: // EVENT_WRITE
            case 0x47: // EVENT_WRITE_EOP
            case 0x49: // EVENT_WRITE_EOS
            case 0x3c: // WAIT_REG_MEM
            case 0x37: // WRITE_DATA
            case 0x50: // DMA_DATA
            case 0x58: // ACQUIRE_MEM
            case 0x43: // SURFACE_SYNC
            case 0x12: // CLEAR_STATE
            case 0x11: // SET_BASE
            case 0x28: // CONTEXT_CONTROL
            case 0x4a: // PREAMBLE_CNTL / misc
            case 0x22: // COND_EXEC
                ++w.unhandled[op];
                break;
            case 0x27: case 0x2d: case 0x35: case 0x24: case 0x25: case 0x2c: case 0x38:
                OnDraw(w, profile);
                break;
            case 0x15: case 0x16:
                OnDispatch(w, profile);
                break;
            case 0x3f: case 0x33: {
                if (depth > 4) {
                    std::fprintf(stderr, "INDIRECT_BUFFER nesting too deep\n");
                    std::exit(3);
                }
                const u64 ib = (u64(p[1] & 0xffff) << 32) | (p[0] & ~3u);
                const u32 ib_dw = p[2] & 0xfffff;
                if (!Ps4Gpu::GuestRangeReadable(ib, u64(ib_dw) * 4)) {
                    std::fprintf(stderr, "INDIRECT_BUFFER 0x%" PRIx64 " (%u dw) not captured\n", ib,
                                 ib_dw);
                    std::exit(3);
                }
                if (op == 0x3f) {
                    WalkPm4(w, reinterpret_cast<const u32*>(g_base + ib), ib_dw, profile, depth + 1);
                }
                break;
            }
            default:
                ++w.unhandled[op];
                break;
            }
        }
        i += 1 + n;
    }
}

int RunJobs(Walk& w, const fs::path& out_dir, const Shader::Profile& profile) {
    fs::create_directories(out_dir);
    std::FILE* summary = std::fopen((out_dir / "summary.tsv").c_str(), "w");
    std::fprintf(summary, "stage\taddr\tperm\tfirst_use\tuses\tresult\n");
    int failures = 0;
    for (auto& [key, job] : w.jobs) {
        std::fflush(nullptr);
        const pid_t pid = fork();
        if (pid == 0) {
            char log[128];
            std::snprintf(log, sizeof log, "%s-%010" PRIx64 "-p%u.log", StageName(job.hw), job.addr,
                          job.perm);
            std::freopen((out_dir / log).c_str(), "w", stderr);
            std::_Exit(CompileChild(job, out_dir, profile));
        }
        int status = 0;
        waitpid(pid, &status, 0);
        const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
        failures += !ok;
        char res[64];
        if (ok) {
            std::snprintf(res, sizeof res, "compiled");
        } else if (WIFSIGNALED(status)) {
            std::snprintf(res, sizeof res, "FAILED(signal %d)", WTERMSIG(status));
        } else {
            std::snprintf(res, sizeof res, "FAILED(exit %d)", WEXITSTATUS(status));
        }
        std::fprintf(summary, "%s\t0x%010" PRIx64 "\t%u\t%u\t%u\t%s\n", StageName(job.hw), job.addr,
                     job.perm, job.first_draw, job.draws, res);
        std::printf("%s 0x%010" PRIx64 " p%u first_use=%u uses=%u %s\n", StageName(job.hw), job.addr,
                    job.perm, job.first_draw, job.draws, res);
    }
    std::fclose(summary);
    std::printf("draws=%u dispatches=%u programs=%zu failures=%d\n", w.draws, w.dispatches,
                w.jobs.size(), failures);
    for (auto [op, c] : w.unhandled) {
        std::printf("  skipped PM4 opcode 0x%02x x%u (no shader state)\n", op, c);
    }
    return failures ? 1 : 0;
}

// ---------------------------------------------------------------- inputs
int RunBoot(const fs::path& dir, const fs::path& out) {
    for (const auto& e : fs::directory_iterator(dir)) {
        const std::string n = e.path().filename().string();
        std::vector<u8> data;
        if (n.rfind("shader-", 0) == 0 && n.size() > 11 && n.substr(n.size() - 4) == ".bin") {
            const u64 addr = std::stoull(n.substr(7, n.size() - 11), nullptr, 16);
            ReadFile(e.path(), data);
            Place(addr, data.data(), data.size());
        } else if (n.rfind("draw-", 0) == 0 && n.size() == 13 && n.substr(9) == ".txt") {
            // "vs user_data[0..1] addr=0x... file=draw-NNNN-ud0.bin"
            std::ifstream f(e.path());
            std::string line;
            while (std::getline(f, line)) {
                const auto a = line.find(" addr=0x");
                const auto fpos = line.find(" file=");
                if (a == std::string::npos || fpos == std::string::npos ||
                    line.find("user_data[") == std::string::npos) {
                    continue;
                }
                const u64 addr = std::stoull(line.substr(a + 8), nullptr, 16);
                const std::string file = line.substr(fpos + 6);
                if (ReadFile(dir / file, data)) {
                    Place(addr, data.data(), data.size());
                }
            }
        }
    }
    MergeRanges();
    std::vector<u8> dcb;
    if (!ReadFile(dir / "first-dcb-000.bin", dcb)) {
        std::fprintf(stderr, "missing first-dcb-000.bin\n");
        return 2;
    }
    std::printf("boot capture: %zu captured guest ranges, DCB %zu bytes\n", g_ranges.size(),
                dcb.size());
    const auto profile = MakeProfile();
    Walk w;
    WalkPm4(w, reinterpret_cast<const u32*>(dcb.data()), dcb.size() / 4, profile, 0);
    return RunJobs(w, out, profile);
}

int RunReplay(const fs::path& dir, u32 event, const fs::path& out) {
    // pages: every delta up to and including the event (later deltas overwrite)
    for (u32 e = 0; e <= event; ++e) {
        char name[64];
        std::snprintf(name, sizeof name, "delta-%06u.bin", e);
        std::vector<u8> d;
        if (!ReadFile(dir / name, d) || d.size() < 24 || std::memcmp(d.data(), "P4RPAGE1", 8)) {
            std::fprintf(stderr, "bad or missing %s\n", name);
            return 2;
        }
        u64 page, n;
        std::memcpy(&page, d.data() + 8, 8);
        std::memcpy(&n, d.data() + 16, 8);
        if (page != kPage) {
            std::fprintf(stderr, "unexpected page size %" PRIu64 "\n", page);
            return 2;
        }
        size_t off = 24;
        for (u64 k = 0; k < n; ++k) {
            if (off + 12 > d.size()) {
                std::fprintf(stderr, "%s truncated\n", name);
                return 2;
            }
            u64 addr;
            u32 kind;
            std::memcpy(&addr, d.data() + off, 8);
            std::memcpy(&kind, d.data() + off + 8, 4);
            off += 12;
            if (kind == 1) {
                if (off + kPage > d.size()) {
                    std::fprintf(stderr, "%s truncated\n", name);
                    return 2;
                }
                Place(addr, d.data() + off, kPage);
                off += kPage;
            } else {
                Place(addr, std::vector<u8>(kPage).data(), kPage);
            }
        }
    }
    MergeRanges();
    char name[64];
    std::snprintf(name, sizeof name, "regs-%06u.bin", event);
    std::vector<u8> r;
    if (!ReadFile(dir / name, r) || r.size() < 16 || std::memcmp(r.data(), "P4RREGS1", 8)) {
        std::fprintf(stderr, "bad or missing %s\n", name);
        return 2;
    }
    u64 nregs;
    std::memcpy(&nregs, r.data() + 8, 8);
    for (u64 k = 0; k < nregs && 16 + k * 8 + 8 <= r.size(); ++k) {
        u32 key, value, base;
        std::memcpy(&key, r.data() + 16 + k * 8, 4);
        std::memcpy(&value, r.data() + 16 + k * 8 + 4, 4);
        if (BaseForOpcode(key >> 16, base)) {
            SetReg(base + (key & 0xffff), value);
        }
    }
    std::snprintf(name, sizeof name, "submit-%06u.bin", event);
    std::vector<u8> s;
    if (!ReadFile(dir / name, s) || s.size() < 16 || std::memcmp(s.data(), "P4RSUBM1", 8)) {
        std::fprintf(stderr, "bad or missing %s\n", name);
        return 2;
    }
    u32 count, has_ccb;
    std::memcpy(&count, s.data() + 8, 4);
    std::memcpy(&has_ccb, s.data() + 12, 4);
    size_t off = 16;
    std::vector<std::pair<u32, u32>> sizes;
    for (u32 k = 0; k < count; ++k) {
        u32 dcb_bytes, ccb_bytes;
        std::memcpy(&dcb_bytes, s.data() + off + 8, 4);
        std::memcpy(&ccb_bytes, s.data() + off + 20, 4);
        sizes.emplace_back(dcb_bytes, ccb_bytes);
        off += 24;
    }
    std::printf("replay event %u: %zu captured guest ranges, %u submission(s)\n", event,
                g_ranges.size(), count);
    const auto profile = MakeProfile();
    Walk w;
    for (auto [dcb_bytes, ccb_bytes] : sizes) {
        if (off + dcb_bytes + ccb_bytes > s.size()) {
            std::fprintf(stderr, "submit file truncated\n");
            return 2;
        }
        WalkPm4(w, reinterpret_cast<const u32*>(s.data() + off), dcb_bytes / 4, profile, 0);
        off += dcb_bytes + ccb_bytes;
    }
    return RunJobs(w, out, profile);
}

} // namespace

int main(int argc, char** argv) {
    MapGuest();
    Ps4Gpu::GuestMemoryConfig cfg;
    cfg.guest_base = g_base;
    cfg.guest_size = kWindow;
    cfg.is_readable = IsReadable;
    Ps4Gpu::InitGuestMemory(cfg);
    std::memset(&g_regs, 0, sizeof(g_regs));
    if (argc == 4 && std::string(argv[1]) == "boot") {
        return RunBoot(argv[2], argv[3]);
    }
    if (argc == 5 && std::string(argv[1]) == "replay") {
        return RunReplay(argv[2], u32(std::stoul(argv[3])), argv[4]);
    }
    std::fprintf(stderr, "usage: sr_harness boot <graphics-dir> <out> | replay <dir> <event> <out>\n");
    return 2;
}
