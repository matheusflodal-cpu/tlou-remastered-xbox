// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/types.h"

namespace Shader {
struct Info;
}

namespace Vulkan {

class Instance;
class Scheduler;
struct RenderState;

/// Diagnostics: which draws made the picture's centre (a player looks at a defect and asks). For one
/// frame every scene draw first runs with a scissor of 8x8 pixels there under an occlusion query; the
/// ones that passed go to <user>/probe.bin with their shaders, constants and textures. The file is the
/// player's own copy of game data: it stays on their machines.
class PixelProbe {
public:
    struct Slot {
        vk::QueryPool pool{};
        u32 index{};
        vk::Rect2D rect{};
        explicit operator bool() const {
            return bool(pool);
        }
    };

    static bool Active() {
        return active.load(std::memory_order_relaxed);
    }
    /// The draw recording thread, before the draw is recorded.
    static Slot Draw(const Instance& instance, const RenderState& state, const Shader::Info& vs,
                     const Shader::Info* ps, u32 num_indices, u32 num_instances,
                     std::vector<std::pair<VideoCore::ImageId, VAddr>> images);
    static void Dispatch(u64 cs_hash);
    /// Reads an image back from the GPU: bytes and a description of their layout.
    using ReadImage = std::function<bool(VideoCore::ImageId, VAddr, std::vector<u8>&, std::string&)>;
    /// Named blobs of the textures that were compared with guest memory.
    using CheckImages = std::function<std::vector<std::pair<std::string, std::vector<u8>>>()>;
    /// TextureCache::DebugRefresh.
    using Refresh = std::function<void(int)>;
    /// Once per guest submission, with nothing left to record.
    static void Poll(const Instance& instance, Scheduler& scheduler, const ReadImage& read,
                     const CheckImages& check, const Refresh& refresh);

private:
    static inline std::atomic<bool> active{false};
};

} // namespace Vulkan
