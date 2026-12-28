// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>

#include <boost/container/static_vector.hpp>
#include <xxhash.h>

#include "shader_recompiler/frontend/fetch_shader.h"
#include "video_core/amdgpu/regs.h"
#include "video_core/amdgpu/regs_color.h"
#include "video_core/amdgpu/regs_depth.h"
#include "video_core/amdgpu/regs_primitive.h"
#include "video_core/renderer_vulkan/vk_pipeline_common.h"

namespace VideoCore {
class BufferCache;
class TextureCache;
} // namespace VideoCore

namespace Vulkan {

static constexpr u32 MaxShaderStages = static_cast<u32>(Shader::SwStage::NumLogicalStages);
static constexpr u32 MaxVertexBufferCount = 32;

class Instance;
class Scheduler;
class DescriptorHeap;

template <typename T>
using VertexInputs = boost::container::static_vector<T, MaxVertexBufferCount>;

struct GraphicsPipelineKey {
    std::array<size_t, MaxShaderStages> stage_hashes;
    std::array<vk::Format, MaxVertexBufferCount> vertex_buffer_formats;
    u32 patch_control_points;
    u32 num_color_attachments;
    std::array<Shader::PsColorBuffer, AmdGpu::NUM_COLOR_BUFFERS> color_buffers;
    std::array<AmdGpu::BlendControl, AmdGpu::NUM_COLOR_BUFFERS> blend_controls;
    std::array<vk::ColorComponentFlags, AmdGpu::NUM_COLOR_BUFFERS> write_masks;
    AmdGpu::ColorBufferMask cb_shader_mask;
    AmdGpu::ColorControl::LogicOp logic_op;
    u8 num_samples;
    u8 depth_samples;
    std::array<u8, AmdGpu::NUM_COLOR_BUFFERS> color_samples;
    u32 mrt_mask;
    u32 motion_vectors = 0;
    struct {
        AmdGpu::DepthBuffer::ZFormat z_format : 2;
        AmdGpu::DepthBuffer::StencilFormat stencil_format : 1;
        u32 depth_clamp_enable : 1;
    };
    struct {
        AmdGpu::PrimitiveType prim_type : 5;
        AmdGpu::PolygonMode polygon_mode : 2;
        AmdGpu::ClipSpace clip_space : 1;
        AmdGpu::ProvokingVtxLast provoking_vtx_last : 1;
        u32 depth_clip_enable : 1;
    };

    GraphicsPipelineKey() {
        std::memset(this, 0, sizeof(*this));
    }

    using Words = std::array<u64, 44>;
    /// The key's bytes without the bits that belong to no field. Those hold whatever was there (the
    /// game's blend registers, a copy's leftovers): compared and hashed, one pipeline had several keys,
    /// was built again for each, and the one loaded from the store was not found.
    static Words Used(const void* key) noexcept;

    bool operator==(const GraphicsPipelineKey& key) const noexcept {
        return Used(this) == Used(&key);
    }

    void Serialize(Serialization::Archive& ar) const;
    bool Deserialize(Serialization::Archive& ar);
};
static_assert(sizeof(GraphicsPipelineKey) == sizeof(GraphicsPipelineKey::Words));
static_assert(sizeof(Shader::PsColorBuffer) == 8 && sizeof(AmdGpu::CompMapping) == 4);

namespace key_bits {
constexpr GraphicsPipelineKey::Words UsedKeyBits() {
    std::array<u32, sizeof(GraphicsPipelineKey) / 4> words{};
    words.fill(~0u);
    for (u32 cb = 0; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
        words[offsetof(GraphicsPipelineKey, color_buffers) / 4 + cb * 2] = (1u << 18) - 1;
        words[offsetof(GraphicsPipelineKey, blend_controls) / 4 + cb] = ~(7u << 13);
    }
    words[offsetof(GraphicsPipelineKey, mrt_mask) / 4 - 1] = 0xffffu; // the last two color_samples
    const size_t bits = offsetof(GraphicsPipelineKey, motion_vectors) / 4 + 1;
    words[bits] = 0xfu;
    words[bits + 1] = 0x3ffu;
    words[bits + 2] = 0; // the end
    GraphicsPipelineKey::Words mask{};
    for (size_t i = 0; i < mask.size(); ++i) {
        mask[i] = words[i * 2] | u64(words[i * 2 + 1]) << 32;
    }
    return mask;
}
static_assert(offsetof(GraphicsPipelineKey, motion_vectors) + 16 == sizeof(GraphicsPipelineKey));
static_assert(offsetof(GraphicsPipelineKey, color_samples) + 10 == offsetof(GraphicsPipelineKey, mrt_mask));
} // namespace key_bits

inline GraphicsPipelineKey::Words GraphicsPipelineKey::Used(const void* key) noexcept {
    static constexpr Words mask = key_bits::UsedKeyBits();
    Words words;
    std::memcpy(words.data(), key, sizeof(words));
    for (size_t i = 0; i < words.size(); ++i) {
        words[i] &= mask[i];
    }
    return words;
}

/// The dynamic state of the draw a pipeline is built for. The console's native pipelines hold it, and
/// Dozen built every one at its first draw, on the recording thread, for up to half a second; told the
/// state (dzn_draw_state_hint in uwp-app/mesa: the same layout), it builds it with the pipeline.
struct DrawStateHint {
    VkStructureType type = VkStructureType(0x7d5a0001);
    const void* next = nullptr;
    VkCullModeFlags cull_mode{};
    VkFrontFace front_face{};
    VkBool32 depth_test{}, depth_write{}, depth_bounds_test{}, stencil_test{};
    VkBool32 discard{}, depth_bias_enable{}, restart{}, index32{};
    VkCompareOp depth_compare{};
    VkStencilOpState front{}, back{};
    float bias_constant{}, bias_clamp{}, bias_slope{};
    u32 binding_count{}, attribute_count{};
    const VkVertexInputBindingDescription2EXT* bindings = nullptr;
    const VkVertexInputAttributeDescription2EXT* attributes = nullptr;
};
/// A draw state kept with what its pointers point at (vk_pipeline_serialization.cpp keeps it on disk).
struct SavedDrawState {
    DrawStateHint hint{};
    std::vector<VkVertexInputBindingDescription2EXT> bindings;
    std::vector<VkVertexInputAttributeDescription2EXT> attributes;
};
/// As Rasterizer::UpdateDynamicState sets it.
DrawStateHint MakeDrawStateHint(const AmdGpu::Regs& regs, const Instance& instance);

class GraphicsPipeline : public Pipeline {
public:
    struct SerializationSupport {
        VertexInputs<vk::VertexInputAttributeDescription> vertex_attributes{};
        VertexInputs<vk::VertexInputBindingDescription> vertex_bindings{};
        VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors{};
        vk::PipelineMultisampleStateCreateInfo multisampling{};
        std::vector<u32> tcs{};
        std::vector<u32> tes{};
        std::vector<u32> fragment{};
        std::optional<DrawStateHint> draw_state{}; ///< not serialized
        /// Not serialized here: a warmed-up pipeline's from an earlier session, else (UWP) filled by the
        /// constructor with the one it built the native pipeline for.
        std::shared_ptr<const SavedDrawState> saved_state{};

        void Serialize(Serialization::Archive& ar) const;
        bool Deserialize(Serialization::Archive& ar);
    };

    GraphicsPipeline(const Instance& instance, Scheduler& scheduler, DescriptorHeap& desc_heap,
                     const Shader::Profile& profile, const GraphicsPipelineKey& key,
                     vk::PipelineCache pipeline_cache,
                     std::span<const Shader::Info*, MaxShaderStages> stages,
                     std::span<const Shader::RuntimeInfo, MaxShaderStages> runtime_infos,
                     std::optional<const Shader::Gcn::FetchShaderData> fetch_shader,
                     std::span<const vk::ShaderModule> modules, SerializationSupport& sdata,
                     bool preloading);
    ~GraphicsPipeline();

    // gow3: switch from compiler-owned snapshots to live stage data on publication.
    void PublishStages(std::span<const Shader::Info*, MaxShaderStages> infos) {
        std::ranges::copy(infos, stages.begin());
    }

    const std::optional<const Shader::Gcn::FetchShaderData>& GetFetchShader() const noexcept {
        return fetch_shader;
    }

    /// The state of the draw about to be made with this pipeline (GPU thread, stages up to date).
    std::shared_ptr<const SavedDrawState> CaptureDrawState(const DrawStateHint& hint, u32 step_rate_0,
                                                           u32 step_rate_1) const;
    mutable bool state_known = false; ///< its draw state is on disk or on its way there

    const GraphicsPipelineKey& GetGraphicsKey() const {
        return key;
    }

    /// gow3: second draw squaring a self-scaled MIN/MAX blend, or null (vk_blend_rewrite.h).
    vk::Pipeline SquarePassHandle() const noexcept {
        return *square_pipeline;
    }

    /// Gets the attributes and bindings for vertex inputs.
    template <typename Attribute, typename Binding>
    void GetVertexInputs(VertexInputs<Attribute>& attributes, VertexInputs<Binding>& bindings,
                         VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
                         VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0,
                         u32 step_rate_1) const;

public:
    /// gow3 (#40): the driver refused this pipeline, even without the pipeline cache: draws that
    /// need it are skipped (PipelineCache hands out nullptr for it).
    bool Failed() const {
        return !pipeline;
    }

private:
    void BuildDescSetLayout(bool preloading);

private:
    GraphicsPipelineKey key;
    std::optional<const Shader::Gcn::FetchShaderData> fetch_shader{};
    vk::UniquePipeline square_pipeline;
};

struct ClipDistanceShaderKey {
    std::array<std::tuple<u8, u8>, 8> clip_locations;

    bool operator==(const ClipDistanceShaderKey& key) const noexcept {
        return std::memcmp(this, &key, sizeof(key)) == 0;
    }
};

} // namespace Vulkan

template <>
struct std::hash<Vulkan::GraphicsPipelineKey> {
    std::size_t operator()(const Vulkan::GraphicsPipelineKey& key) const noexcept {
        const auto words = Vulkan::GraphicsPipelineKey::Used(&key);
        return XXH3_64bits(words.data(), sizeof(words));
    }
};

template <>
struct std::hash<Vulkan::ClipDistanceShaderKey> {
    std::size_t operator()(const Vulkan::ClipDistanceShaderKey& key) const noexcept {
        return XXH3_64bits(&key, sizeof(key));
    }
};
