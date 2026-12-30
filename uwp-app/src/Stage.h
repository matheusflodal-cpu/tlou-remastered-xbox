// The game on the console: where the TLOU folder is, the prepared files the runtime starts from
// (made by the app itself in LocalState\prepared, Prepare.h, or by the PC's staging step in
// TLOU/stage, tools/probe_tlou.py --stage) and the launcher's saved switches.
#pragma once
#include "pch.h"

namespace tlou {

struct Settings {
    bool motion_blur = false;
    bool background_shaders = true;
    bool draw_pipe = true;
    bool frame_stats = true;
    // Cheats (GoldHEN repository, by Celogamez), off unless turned on here.
    bool cheat_items = false, cheat_tools = false, cheat_dev_menu = false;
    int light_textures = 1; // Textures.h: 0 the game's own, 1 medium, 2 strong
    bool new_paths = true; // the shorter waits since 0.3.75: the game's memory lock and the display wait
    bool early_room = true; // 0.3.77: memory for big guest buffers made in advance, coldest pages first
    bool whole_pipelines = true; // 0.3.78: no pipeline loaded without its state; the rest built while playing
    bool keep_models = true; // 0.3.80: buffers that stopped changing stay in GPU memory again
    bool cheaper_draws = true; // 0.3.82: descriptors in fewer bytes, one Direct3D view for buffers only read
    bool view_slots = true; // 0.3.82: Direct3D image views made once
    bool page_pool = true; // 0.3.84: pages of the game that just left memory stay compressed in what lies free
    bool copy_engine = true; // 0.3.84: urgent copies of GPU data on the copy engine's queue
    bool split_fetch = true; // 0.3.83: the game's threads wait for their copies of GPU data, not the drawing one
    bool limit_30 = false; // hold the game to 30 FPS: even frames where it cannot keep more
    bool quarter_depth = true; // v0.2.2: align contact shadows with object edges
    int vulkan_driver = 0; // 0: auto (Mesa Dozen when the package has it), 1: the Khronos loader (vulkan-1.dll)
    std::wstring root;     // the chosen TLOU folder; empty: the first one found

    static Settings Load(const std::filesystem::path& file);
    void Save(const std::filesystem::path& file) const;
};

// A PS4 param.sfo: what game, which version, base game ("gd") or update ("gp").
struct SfoInfo {
    bool ok = false;
    std::string title_id, app_ver, version, category;
};
SfoInfo ReadSfo(const std::filesystem::path& file);

struct StageInfo {
    std::filesystem::path root;     // ...\TLOU
    std::filesystem::path stage_dir; // the folder of boot.json (${STAGE})
    bool has_game = false, has_update = false, has_stage = false;
    bool prepared_here = false;     // made by this app (not by the PC)
    std::string game_version, made;
    std::vector<std::string> args;  // with ${...} placeholders
    std::map<std::string, std::string> env;
    std::string error;              // why boot.json could not be read
    SfoInfo game_sfo, update_sfo;   // sce_sys/param.sfo of the game and the update
    std::vector<std::string> problems; // what the file check found wrong (empty: all good)
};

// Folders that may hold TLOU: the app's LocalState, then the drives' roots (the external drive
// is usually E:).
std::vector<std::filesystem::path> CandidateRoots(const std::filesystem::path& local_state);
// `prepared` is the app's own preparation folder (LocalState\prepared): used when it was made
// from this root's files as they are now, else TLOU\stage from the PC.
StageInfo ReadStage(const std::filesystem::path& root, const std::filesystem::path& prepared);

// The runtime's command line and environment for this stage and these switches.
struct Launch {
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> env;
};
Launch BuildLaunch(const StageInfo& stage, const Settings& settings, const std::filesystem::path& user_dir,
                   const std::filesystem::path& install_dir, void* core_window);

std::string Utf8(const std::wstring& text);
std::wstring Wide(const std::string& text);
std::vector<std::string> TailLines(const std::filesystem::path& file, size_t count);

} // namespace tlou
