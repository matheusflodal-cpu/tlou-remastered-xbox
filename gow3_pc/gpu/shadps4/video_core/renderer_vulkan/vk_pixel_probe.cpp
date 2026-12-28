// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/vk_pixel_probe.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include "common/path_util.h"
#include "core/memory.h"
#include "shader_recompiler/info.h"
#include "video_core/renderer_vulkan/vk_frame_capture.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/image_info.h"
#include "video_core/texture_cache/sampler.h"

namespace Vulkan {

namespace {

constexpr u32 MaxDraws = 4096;
constexpr u64 MaxTextureBytes = 24ull << 20;
constexpr u64 MaxFileTextures = 96ull << 20;

struct Texture {
    AmdGpu::Image sharp;
    VideoCore::ImageInfo info;
    bool written;
};
struct Constants {
    AmdGpu::Buffer sharp;
    std::vector<u8> bytes;
};
struct DrawRecord {
    u64 vs, ps;
    u32 indices, instances, width, height, colors;
    std::vector<Texture> textures;
    std::vector<AmdGpu::Sampler> samplers;
    std::vector<Constants> vs_buffers, ps_buffers;
    std::vector<u32> ps_user_data;
    std::vector<std::pair<VideoCore::ImageId, VAddr>> images;
    u64 samples{};
};
struct Session {
    std::vector<DrawRecord> draws;
    std::set<u64> dispatches;
    struct Readback {
        std::string name, layout;
        std::vector<u8> bytes;
    };
    std::vector<Readback> readbacks;
};

std::unique_ptr<Session> session;
vk::UniqueQueryPool pool;
std::chrono::steady_clock::time_point first_draw;
u64 done_tick;
std::atomic<int> writer_state{0}; ///< 1 writing, 2 written
std::chrono::steady_clock::time_point mode_since;
size_t experiment;
std::vector<std::pair<VideoCore::ImageId, VAddr>> scene_images;
enum { Idle, Recording, Waiting, Experiments, Writing } stage = Idle;

std::vector<Constants> Copy(const Shader::Info& info) {
    std::vector<Constants> out;
    auto* memory = Core::Memory::Instance();
    for (const auto& resource : info.buffers) {
        Constants c{};
        if (!resource.IsSpecial()) {
            c.sharp = resource.GetSharp(info);
            const u64 size = std::min<u64>(c.sharp.GetSize(), 2048);
            if (c.sharp.base_address && size) {
                c.bytes.resize(size);
                if (!memory->TryReadBacking(c.sharp.base_address, c.bytes.data(), size)) {
                    c.bytes.clear();
                }
            }
        }
        out.push_back(std::move(c));
    }
    return out;
}

void Put(std::ofstream& file, const std::string& name, const void* data, u64 size) {
    const u32 length = static_cast<u32>(name.size());
    file.write(reinterpret_cast<const char*>(&length), sizeof(length));
    file.write(reinterpret_cast<const char*>(&size), sizeof(size));
    file.write(name.data(), length);
    file.write(static_cast<const char*>(data), std::streamsize(size));
}

void Write(std::unique_ptr<Session> done) {
    const char* user = std::getenv("GOW3_GPU_USER_DIR");
    const auto path = std::filesystem::path(user && user[0] ? user : "user") / "probe.bin";
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write("TLOUPROBE1\n", 11);
    std::string text;
    std::set<u64> shaders;
    std::set<std::pair<VAddr, u32>> textures;
    auto* memory = Core::Memory::Instance();
    size_t visible = 0;
    for (const auto& d : done->draws) {
        visible += d.samples != 0;
    }
    std::printf("Pixel probe: %zu of %zu draws reach the centre of the picture\n", visible,
                done->draws.size());
    size_t n = 0;
    for (const auto& d : done->draws) {
        const size_t index = n++;
        if (!d.samples) {
            continue;
        }
        text += fmt::format("draw {} vs {:016x} ps {:016x} indices {} x{} samples {} target {}x{} colors {}\n",
                            index, d.vs, d.ps, d.indices, d.instances, d.samples, d.width, d.height,
                            d.colors);
        shaders.insert(d.vs);
        shaders.insert(d.ps);
        for (size_t i = 0; i < d.textures.size(); ++i) {
            const auto& t = d.textures[i];
            std::array<u32, 8> words;
            std::memcpy(words.data(), &t.sharp, sizeof(words));
            text += fmt::format("  image {} {:#x} {} {}x{}x{} mips {} layers {} tile {} size {:#x}{} T#",
                                i, t.info.guest_address, vk::to_string(t.info.pixel_format),
                                t.info.size.width, t.info.size.height, t.info.size.depth,
                                t.info.resources.levels, t.info.resources.layers,
                                u32(t.info.tile_mode), t.info.guest_size, t.written ? " written" : "");
            for (const u32 w : words) {
                text += fmt::format(" {:08x}", w);
            }
            text += "\n";
            for (u32 m = 0; m < t.info.resources.levels && m < t.info.mips_layout.size(); ++m) {
                const auto& mip = t.info.mips_layout[m];
                text += fmt::format("    mip {} offset {:#x} size {:#x} pitch {} height {}\n", m,
                                    mip.offset, mip.size, mip.pitch, mip.height);
            }
        }
        for (size_t i = 0; i < d.samplers.size(); ++i) {
            std::array<u32, 4> words;
            std::memcpy(words.data(), &d.samplers[i], sizeof(words));
            text += fmt::format("  sampler {} {:08x} {:08x} {:08x} {:08x}\n", i, words[0], words[1],
                                words[2], words[3]);
        }
        const auto constants = [&](const char* kind, const std::vector<Constants>& list) {
            for (size_t i = 0; i < list.size(); ++i) {
                text += fmt::format("  {} buffer {} {:#x} size {:#x}\n", kind, i,
                                    u64(list[i].sharp.base_address), u64(list[i].sharp.GetSize()));
                if (!list[i].bytes.empty()) {
                    Put(file, fmt::format("draw{}_{}_buffer{}.bin", index, kind, i),
                        list[i].bytes.data(), list[i].bytes.size());
                }
            }
        };
        constants("vs", d.vs_buffers);
        constants("ps", d.ps_buffers);
        Put(file, fmt::format("draw{}_ps_flat.bin", index), d.ps_user_data.data(),
            d.ps_user_data.size() * sizeof(u32));
    }
    // The last draws first: what is seen.
    u64 total = 0;
    for (auto d = done->draws.rbegin(); d != done->draws.rend(); ++d) {
        for (const auto& t : d->textures) {
            const u64 size = std::min<u64>(t.info.guest_size, MaxTextureBytes);
            if (!d->samples || !t.info.guest_address || !size || total + size > MaxFileTextures ||
                !textures.emplace(t.info.guest_address, t.info.guest_size).second) {
                continue;
            }
            std::vector<u8> bytes(size);
            if (memory->TryReadBacking(t.info.guest_address, bytes.data(), size)) {
                Put(file, fmt::format("texture_{:x}_{:x}.bin", t.info.guest_address, t.info.guest_size),
                    bytes.data(), size);
                total += size;
            }
        }
    }
    for (const auto& r : done->readbacks) {
        text += r.name + ": " + r.layout + "\n";
        Put(file, r.name, r.bytes.data(), r.bytes.size());
    }
    text += "dispatches";
    for (const u64 cs : done->dispatches) {
        text += fmt::format(" {:016x}", cs);
        shaders.insert(cs);
    }
    text += "\n";
    // The translated shaders, as the cache keeps them.
    std::error_code ec;
    std::set<std::string> wanted;
    for (const u64 hash : shaders) {
        wanted.insert(fmt::format("{:#018x}", hash));
    }
    for (std::filesystem::recursive_directory_iterator
             it(Common::FS::GetUserPath(Common::FS::PathType::CacheDir), ec), end;
         !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        const auto at = name.find("0x");
        if (at == std::string::npos || !wanted.contains(name.substr(at, 18)) ||
            !it->is_regular_file(ec)) {
            continue;
        }
        std::ifstream in(it->path(), std::ios::binary);
        const std::vector<char> bytes{std::istreambuf_iterator<char>(in), {}};
        Put(file, "shader_" + name, bytes.data(), bytes.size());
    }
    Put(file, "info.txt", text.data(), text.size());
    file.close();
    std::printf("Pixel probe: written (%.1f MB of textures)%s\n", total / 1e6, file ? "" : ", with errors");
    std::fflush(stdout);
    writer_state.store(2, std::memory_order_release);
}

} // namespace

PixelProbe::Slot PixelProbe::Draw(const Instance& instance, const RenderState& state,
                                  const Shader::Info& vs, const Shader::Info* ps, u32 num_indices,
                                  u32 num_instances,
                                  std::vector<std::pair<VideoCore::ImageId, VAddr>> images) {
    if (stage != Recording || !session || !ps || !state.num_color_attachments || state.width < 1280 ||
        num_indices <= 6 || session->draws.size() >= MaxDraws) {
        return {};
    }
    if (session->draws.empty()) {
        first_draw = std::chrono::steady_clock::now();
    }
    DrawRecord d{.vs = vs.pgm_hash,
                 .ps = ps->pgm_hash,
                 .indices = num_indices,
                 .instances = num_instances,
                 .width = state.width,
                 .height = state.height,
                 .colors = state.num_color_attachments};
    for (const auto& resource : ps->images) {
        Texture t{.sharp = resource.GetSharp(*ps), .written = resource.is_written};
        t.info = VideoCore::ImageInfo{t.sharp, resource};
        d.textures.push_back(t);
    }
    for (const auto& resource : ps->samplers) {
        d.samplers.push_back(resource.GetSharp(*ps));
    }
    d.vs_buffers = Copy(vs);
    d.ps_buffers = Copy(*ps);
    const auto flat = ps->FlatUserData();
    d.ps_user_data.assign(flat.begin(), flat.end());
    d.images = std::move(images);
    session->draws.push_back(std::move(d));
    return {*pool, static_cast<u32>(session->draws.size() - 1),
            vk::Rect2D{{state.width / 2 - 4, state.height / 2 - 4}, {8, 8}}};
}

void PixelProbe::Dispatch(u64 cs_hash) {
    if (stage == Recording && session) {
        session->dispatches.insert(cs_hash);
    }
}

void PixelProbe::Poll(const Instance& instance, Scheduler& scheduler, const ReadImage& read,
                      const CheckImages& check, const Refresh& refresh) {
    using namespace std::chrono_literals;
    const auto now = std::chrono::steady_clock::now();
    const auto device = instance.GetDevice();
    switch (stage) {
    case Idle: {
        static const char* trigger = std::getenv("GOW3_PROBE_FILE");
        static auto polled = now;
        if (!trigger || !trigger[0] || now - polled < 250ms) {
            return;
        }
        polled = now;
        std::error_code ec;
        if (!std::filesystem::exists(trigger, ec)) {
            return;
        }
        std::filesystem::remove(trigger, ec);
        if (!pool) {
            auto created = device.createQueryPoolUnique(
                {.queryType = vk::QueryType::eOcclusion, .queryCount = MaxDraws});
            if (created.result != vk::Result::eSuccess) {
                std::printf("Pixel probe: no query pool\n");
                return;
            }
            pool = std::move(created.value);
        }
        device.resetQueryPool(*pool, 0, MaxDraws);
        session = std::make_unique<Session>();
        first_draw = {};
        stage = Recording;
        active.store(true, std::memory_order_relaxed);
        FrameCapture::Request();
        std::printf("Pixel probe: started\n");
        return;
    }
    case Recording:
        // Long enough for a whole frame, whichever submission it began in.
        if (session->draws.empty() ||
            (now - first_draw < 200ms && session->draws.size() < MaxDraws)) {
            return;
        }
        active.store(false, std::memory_order_relaxed);
        done_tick = scheduler.CurrentTick();
        stage = Waiting;
        return;
    case Waiting:
        if (done_tick >= scheduler.CurrentTick() || !scheduler.IsFree(done_tick)) {
            return;
        }
        for (u32 i = 0; i < session->draws.size(); ++i) {
            u64 samples = 0;
            if (device.getQueryPoolResults(*pool, i, 1, sizeof(samples), &samples, sizeof(samples),
                                           vk::QueryResultFlagBits::e64) == vk::Result::eSuccess) {
                session->draws[i].samples = samples;
            }
        }
        // The light picture first, then the experiments, a few frames each: the player stands still.
        scene_images.clear();
        for (auto d = session->draws.rbegin(); d != session->draws.rend(); ++d) {
            if (!d->samples) {
                continue;
            }
            for (const auto& [id, address] : d->images) {
                const auto same = [&](const auto& other) { return other.second == address; };
                const bool sampled = std::ranges::any_of(d->textures, [&](const Texture& t) {
                    return t.info.guest_address == address;
                });
                if (!sampled && std::ranges::none_of(scene_images, same)) {
                    scene_images.emplace_back(id, address);
                }
            }
        }
        experiment = 0;
        mode_since = now;
        stage = Experiments;
        return;
    case Experiments: {
        // The same picture with other samplers, lookups, views and textures: which of them cures it.
        struct Experiment {
            const char* name;
            int sampler, refresh;
        };
        static constexpr std::array list{
            Experiment{"0_as_is", 0, -1},      Experiment{"1_no_aniso", 1, -1},
            Experiment{"2_max_lod2", 2, -1},   Experiment{"3_lod0", 16, -1},
            Experiment{"4_lod3", 19, -1},      Experiment{"5_lod5", 21, -1},
            Experiment{"6_lod7", 23, -1},      Experiment{"7_as_is", 0, -1},
            Experiment{"8_lookups", 0, 0},     Experiment{"9_views", 0, 1},
            Experiment{"A_images", 0, 2},      Experiment{"B_as_is", 0, -1},
        };
        if (now - mode_since < 200ms) {
            return;
        }
        for (const auto& [id, address] : scene_images) {
            Session::Readback r{.name = fmt::format("mode{}_{:x}.bin", list[experiment].name, address)};
            if (read(id, address, r.bytes, r.layout) &&
                r.layout.find("16Sfloat 1920x1080") != std::string::npos) {
                session->readbacks.push_back(std::move(r));
            }
        }
        if (++experiment < list.size()) {
            VideoCore::sampler_experiment.store(list[experiment].sampler);
            if (list[experiment].refresh >= 0) {
                refresh(list[experiment].refresh);
            }
            mode_since = std::chrono::steady_clock::now();
            return;
        }
        VideoCore::sampler_experiment.store(0);
        {
            // The same images on the GPU: with the bytes above it shows which side is wrong.
            std::set<VAddr> seen;
            u64 total = 0;
            for (auto d = session->draws.rbegin(); d != session->draws.rend(); ++d) {
                for (const auto& [id, address] : d->images) {
                    if (!d->samples || total > (48ull << 20) || !seen.insert(address).second) {
                        continue;
                    }
                    Session::Readback r{.name = fmt::format("gpu_{:x}.bin", address)};
                    if (read(id, address, r.bytes, r.layout)) {
                        total += r.bytes.size();
                        session->readbacks.push_back(std::move(r));
                    }
                }
            }
        }
        for (auto& [name, bytes] : check()) {
            session->readbacks.push_back({.name = std::move(name), .layout = "checked", .bytes = std::move(bytes)});
        }
        writer_state.store(1, std::memory_order_relaxed);
        std::thread(Write, std::move(session)).detach();
        stage = Writing;
        return;
    }
    case Writing:
        if (writer_state.load(std::memory_order_acquire) == 2) {
            stage = Idle;
        }
        return;
    }
}

} // namespace Vulkan
