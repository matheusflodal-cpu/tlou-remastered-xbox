#include "pch.h"
#include "Stage.h"
#include "Files.h"
#include "Prepare.h"

using namespace winrt;
using namespace winrt::Windows::Data::Json;
namespace fs = std::filesystem;

namespace tlou {

std::string Utf8(const std::wstring& text) {
    return winrt::to_string(text);
}

std::wstring Wide(const std::string& text) {
    return std::wstring(winrt::to_hstring(text));
}

namespace {

std::optional<std::string> ReadText(const fs::path& file) { return files::Read(file); }

bool Exists(const fs::path& path) { return files::Exists(path); }

std::string Replace(std::string text, const std::string& from, const std::string& to) {
    for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}

} // namespace

Settings Settings::Load(const fs::path& file) {
    Settings s;
    const auto text = ReadText(file);
    if (!text) return s;
    JsonObject json{nullptr};
    if (!JsonObject::TryParse(winrt::to_hstring(*text), json)) return s;
    s.motion_blur = json.GetNamedBoolean(L"motion_blur", s.motion_blur);
    s.background_shaders = json.GetNamedBoolean(L"background_shaders", s.background_shaders);
    s.draw_pipe = json.GetNamedBoolean(L"draw_pipe", s.draw_pipe);
    s.frame_stats = json.GetNamedBoolean(L"frame_stats", s.frame_stats);
    s.cheat_items = json.GetNamedBoolean(L"cheat_items", s.cheat_items);
    s.cheat_tools = json.GetNamedBoolean(L"cheat_tools", s.cheat_tools);
    s.cheat_dev_menu = json.GetNamedBoolean(L"cheat_dev_menu", s.cheat_dev_menu);
    s.light_textures = std::clamp(int(json.GetNamedNumber(L"light_textures", s.light_textures)), 0, 2);
    s.new_paths = json.GetNamedBoolean(L"new_paths", s.new_paths);
    s.early_room = json.GetNamedBoolean(L"early_room", s.early_room);
    s.whole_pipelines = json.GetNamedBoolean(L"whole_pipelines", s.whole_pipelines);
    s.keep_models = json.GetNamedBoolean(L"keep_models", s.keep_models);
    s.cheaper_draws = json.GetNamedBoolean(L"cheaper_draws", s.cheaper_draws);
    s.view_slots = json.GetNamedBoolean(L"view_slots", s.view_slots);
    s.split_fetch = json.GetNamedBoolean(L"split_fetch", s.split_fetch);
    s.page_pool = json.GetNamedBoolean(L"page_pool", s.page_pool);
    s.copy_engine = json.GetNamedBoolean(L"copy_engine", s.copy_engine);
    s.limit_30 = json.GetNamedBoolean(L"limit_30", s.limit_30);
    s.quarter_depth = json.GetNamedBoolean(L"quarter_depth", s.quarter_depth);
    s.vulkan_driver = int(json.GetNamedNumber(L"vulkan_driver", s.vulkan_driver));
    s.root = std::wstring(json.GetNamedString(L"root", L""));
    return s;
}

void Settings::Save(const fs::path& file) const {
    JsonObject json;
    json.SetNamedValue(L"motion_blur", JsonValue::CreateBooleanValue(motion_blur));
    json.SetNamedValue(L"background_shaders", JsonValue::CreateBooleanValue(background_shaders));
    json.SetNamedValue(L"draw_pipe", JsonValue::CreateBooleanValue(draw_pipe));
    json.SetNamedValue(L"frame_stats", JsonValue::CreateBooleanValue(frame_stats));
    json.SetNamedValue(L"cheat_items", JsonValue::CreateBooleanValue(cheat_items));
    json.SetNamedValue(L"cheat_tools", JsonValue::CreateBooleanValue(cheat_tools));
    json.SetNamedValue(L"cheat_dev_menu", JsonValue::CreateBooleanValue(cheat_dev_menu));
    json.SetNamedValue(L"light_textures", JsonValue::CreateNumberValue(light_textures));
    json.SetNamedValue(L"new_paths", JsonValue::CreateBooleanValue(new_paths));
    json.SetNamedValue(L"early_room", JsonValue::CreateBooleanValue(early_room));
    json.SetNamedValue(L"whole_pipelines", JsonValue::CreateBooleanValue(whole_pipelines));
    json.SetNamedValue(L"keep_models", JsonValue::CreateBooleanValue(keep_models));
    json.SetNamedValue(L"cheaper_draws", JsonValue::CreateBooleanValue(cheaper_draws));
    json.SetNamedValue(L"view_slots", JsonValue::CreateBooleanValue(view_slots));
    json.SetNamedValue(L"split_fetch", JsonValue::CreateBooleanValue(split_fetch));
    json.SetNamedValue(L"page_pool", JsonValue::CreateBooleanValue(page_pool));
    json.SetNamedValue(L"copy_engine", JsonValue::CreateBooleanValue(copy_engine));
    json.SetNamedValue(L"limit_30", JsonValue::CreateBooleanValue(limit_30));
    json.SetNamedValue(L"quarter_depth", JsonValue::CreateBooleanValue(quarter_depth));
    json.SetNamedValue(L"vulkan_driver", JsonValue::CreateNumberValue(vulkan_driver));
    json.SetNamedValue(L"root", JsonValue::CreateStringValue(root));
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << winrt::to_string(json.Stringify());
}

std::vector<fs::path> CandidateRoots(const fs::path& local_state) {
    std::vector<fs::path> roots{local_state / L"TLOU"};
    for (wchar_t drive = L'D'; drive <= L'Z'; ++drive) {
        roots.emplace_back(std::wstring{drive, L':', L'\\', L'T', L'L', L'O', L'U'});
    }
    return roots;
}

SfoInfo ReadSfo(const fs::path& file) {
    // PSF: magic "\0PSF", version, key table offset, data table offset, entry count; then
    // 16-byte entries (key offset u16, format u16, length u32, max length u32, data offset u32).
    SfoInfo info;
    const auto bytes = ReadText(file);
    if (!bytes || bytes->size() < 20 || bytes->compare(0, 4, std::string("\0PSF", 4)) != 0) return info;
    const std::string& b = *bytes;
    auto u16 = [&](size_t at) { return at + 2 <= b.size() ? uint32_t(uint8_t(b[at]) | uint8_t(b[at + 1]) << 8) : 0u; };
    auto u32 = [&](size_t at) { return at + 4 <= b.size() ? u16(at) | u16(at + 2) << 16 : 0u; };
    const uint32_t keys = u32(8), data = u32(12), count = u32(16);
    for (uint32_t i = 0; i < count && 20 + i * 16 + 16 <= b.size(); ++i) {
        const size_t entry = 20 + size_t(i) * 16;
        const size_t key_at = keys + u16(entry), data_at = data + u32(entry + 12);
        const uint32_t format = u16(entry + 2), length = u32(entry + 4);
        if (key_at >= b.size() || data_at + length > b.size() || format != 0x0204) continue; // UTF-8 strings only
        const std::string key = b.c_str() + key_at;
        std::string value = b.substr(data_at, length);
        value = value.c_str(); // up to the terminator
        if (key == "TITLE_ID") info.title_id = value;
        else if (key == "APP_VER") info.app_ver = value;
        else if (key == "VERSION") info.version = value;
        else if (key == "CATEGORY") info.category = value;
    }
    info.ok = !info.title_id.empty();
    return info;
}

StageInfo ReadStage(const fs::path& root, const fs::path& prepared) {
    StageInfo info;
    info.root = root;
    info.has_game = Exists(root / L"CUSA00552" / L"eboot.bin");
    info.has_update = Exists(root / L"CUSA00552-patch" / L"eboot.bin");
    // The file check: the right game, the right update, a stage made for that update.
    info.game_sfo = ReadSfo(root / L"CUSA00552" / L"sce_sys" / L"param.sfo");
    info.update_sfo = ReadSfo(root / L"CUSA00552-patch" / L"sce_sys" / L"param.sfo");
    if (Exists(root / L"CUSA00552")) {
        if (!info.has_game) info.problems.push_back("CUSA00552 has no eboot.bin (copy still running?)");
        else if (!info.game_sfo.ok) info.problems.push_back("CUSA00552 has no readable sce_sys/param.sfo");
        else if (info.game_sfo.title_id != "CUSA00552")
            info.problems.push_back("CUSA00552 holds " + info.game_sfo.title_id + ", not CUSA00552");
    }
    if (Exists(root / L"CUSA00552-patch")) {
        if (!info.has_update) info.problems.push_back("CUSA00552-patch has no eboot.bin (copy still running?)");
        else if (info.update_sfo.ok && info.update_sfo.title_id != "CUSA00552")
            info.problems.push_back("CUSA00552-patch holds " + info.update_sfo.title_id + ", not CUSA00552");
        else if (info.update_sfo.ok && info.update_sfo.app_ver != "01.11")
            info.problems.push_back("the update is " + info.update_sfo.app_ver + "; this build needs 01.11");
    }
    // The app's own preparation when it was made from these files; else the PC's stage.
    info.prepared_here = info.has_game && Preparer::UpToDate(root, prepared);
    info.stage_dir = info.prepared_here ? prepared : root / L"stage";
    const fs::path boot = info.stage_dir / L"boot.json";
    if (!Exists(boot)) {
        info.error = "not prepared yet: Play prepares the game here (once, about a minute)";
        return info;
    }
    const auto text = ReadText(boot);
    JsonObject json{nullptr};
    if (!text || !JsonObject::TryParse(winrt::to_hstring(*text), json)) {
        info.error = "stage/boot.json could not be read";
        return info;
    }
    try {
        info.game_version = winrt::to_string(json.GetNamedString(L"game_version", L"?"));
        info.made = winrt::to_string(json.GetNamedString(L"made", L""));
        for (const auto& value : json.GetNamedArray(L"args")) {
            info.args.push_back(winrt::to_string(value.GetString()));
        }
        for (const auto& pair : json.GetNamedObject(L"env")) {
            info.env[winrt::to_string(pair.Key())] = winrt::to_string(pair.Value().GetString());
        }
        info.has_stage = info.args.size() >= 2;
        if (!info.has_stage) info.error = "stage/boot.json has no command line";
        const std::string console_version = info.has_update && info.update_sfo.ok ? info.update_sfo.app_ver
                                            : info.game_sfo.ok ? info.game_sfo.app_ver : "";
        if (info.has_stage && !console_version.empty() && !info.game_version.empty() && info.game_version != "?" &&
            info.game_version != console_version) {
            // A PC stage for other files: Play prepares the game again here instead.
            info.has_stage = false;
            info.error = "the PC's stage was made for game " + info.game_version + ", the console has " + console_version +
                         ": Play prepares it again here";
        }
    } catch (const winrt::hresult_error& e) {
        info.error = "stage/boot.json: " + winrt::to_string(e.message());
    }
    return info;
}

Launch BuildLaunch(const StageInfo& stage, const Settings& settings, const fs::path& user_dir,
                   const fs::path& install_dir, void* core_window) {
    const std::map<std::string, std::string> places{
        {"${STAGE}", Utf8(stage.stage_dir.wstring())},
        {"${GAME}", Utf8((stage.root / L"CUSA00552").wstring())},
        {"${UPDATE}", Utf8((stage.root / L"CUSA00552-patch").wstring())},
        {"${USER}", Utf8(user_dir.wstring())},
    };
    auto fill = [&](std::string text) {
        for (const auto& [token, path] : places) text = Replace(std::move(text), token, path);
        return text;
    };
    Launch launch;
    for (const auto& arg : stage.args) launch.args.push_back(fill(arg));

    std::map<std::string, std::string> env;
    for (const auto& [name, value] : stage.env) env[name] = fill(value);
    // Always the app's own storage for saves, settings and the shader cache.
    env["GOW3_GPU_USER_DIR"] = Utf8(user_dir.wstring());
    env["GOW3_CONFIG"] = Utf8((user_dir / L"tlou.ini").wstring());
    env["GOW3_GPU_CACHE_DIR"] = Utf8((user_dir / L"cache").wstring());
    // The launcher's switches (launcher/tlou_launcher.pyw game_env on the PC).
    env["GOW3_NO_MOTION_BLUR"] = settings.motion_blur ? "0" : "1";
    if (settings.background_shaders) {
        env["GOW3_ASYNC_SHADERS"] = "1";
        env["GOW3_ASYNC_SHADERS_LOCKED"] = "0";
    }
    env["GOW3_DRAW_PIPE"] = settings.draw_pipe ? "1" : "0";
    env["GOW3_FRAME_STATS"] = settings.frame_stats ? "1" : "0";
    env["GOW3_TLOU_CHEATS"] = std::string(settings.cheat_items ? "items," : "") +
                              (settings.cheat_tools ? "tools," : "") + (settings.cheat_dev_menu ? "devmenu" : "");
    env["GOW3_QUARTER_DEPTH"] = settings.quarter_depth ? "1" : "0";
    // A packaged app has no installed Vulkan driver: the package's. Mesa's Dozen (Vulkan on Direct3D 12,
    // the Xbox UWP build of mesa-uwp) hands its swapchain to the app, which shows it (App.cpp).
    (void)core_window;
    const bool dozen = Exists(install_dir / L"vulkan_dzn.dll");
    if (settings.vulkan_driver == 0 && dozen) env["GOW3_VULKAN_DLL"] = "vulkan_dzn.dll";
    env["MESA_SHADER_CACHE_DIR"] = Utf8((user_dir / L"cache" / L"mesa").wstring());
    if (Exists(install_dir / L"vulkan_icd.json")) {
        env["VK_DRIVER_FILES"] = Utf8((install_dir / L"vulkan_icd.json").wstring());
        env["VK_ICD_FILENAMES"] = env["VK_DRIVER_FILES"];
    }
    // GPU memory is part of the app's 5 GiB on the console: smaller upload rings than the PC's 512 MiB
    // each, and no temporal upscaler (its images and passes) until the game itself runs.
    env.emplace("GOW3_STREAM_MB", "96");
    env.emplace("GOW3_STAGING_LARGE_MB", "0");
    env.emplace("GOW3_SPARE_IMAGE_BLOCK", "0");
    env.emplace("GOW3_IMAGE_RECYCLE", settings.early_room ? "1" : "0");
    // The game's memory that does not fit goes to a temporary file on the SSD (uwp/guest_swap.inc).
    env.emplace("GOW3_UWP_SWAP", "1");
    env["GOW3_UWP_SWAP_FILE"] = Utf8((user_dir / L"swap.bin").wstring());
    env.emplace("GOW3_STAGING_KEEP_MB", "32");
    env.emplace("GOW3_UPSCALER", "off");
    env["GOW3_PROBE_FILE"] = Utf8((user_dir / L"probe-now.txt").wstring());
    // (GOW3_PROFILE_STACKS=20: where the drawing threads spend their time. It stops them ~180 times a second
    // each, so only for a build that looks for that.)
    env["GOW3_MEMORY_LOCK"] = settings.new_paths ? "1" : "0";
    env["GOW3_FLIP_WAIT_DRAIN"] = settings.new_paths ? "0" : "1";
    env["GOW3_EARLY_ROOM"] = settings.early_room ? "1" : "0";
    env["GOW3_WHOLE_PIPELINES"] = settings.whole_pipelines ? "1" : "0";
    env["GOW3_KEEP_MODELS"] = settings.keep_models ? "1" : "0";
    env["GOW3_CHEAPER_DRAWS"] = settings.cheaper_draws ? "1" : "0";
    env["DZN_VIEW_SLOTS"] = settings.view_slots ? "1" : "0";
    env["GOW3_SPLIT_FETCH"] = settings.split_fetch ? "1" : "0";
    env["GOW3_PAGE_POOL"] = settings.page_pool ? "1" : "0";
    env["GOW3_COPY_ENGINE"] = settings.copy_engine ? "1" : "0";
    // Where the drawing threads spend their time, for two minutes of a session (tools read it).
    env.emplace("GOW3_PROFILE_STACKS", "28");
    env.emplace("GOW3_PROFILE_WHEN", "270-330,540-600");
    if (settings.limit_30) env["GOW3_FPS_LIMIT"] = "30";
    for (auto& entry : env) launch.env.emplace_back(entry.first, entry.second);
    return launch;
}

std::vector<std::string> TailLines(const fs::path& file, size_t count) {
    std::vector<std::string> lines;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        if (lines.size() > count) lines.erase(lines.begin());
    }
    return lines;
}

} // namespace tlou
