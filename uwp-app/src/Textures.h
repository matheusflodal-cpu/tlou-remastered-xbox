// A lighter copy of the game's always loaded texture archive (world-home-textures.psarc), made on the
// console from the player's own files into LocalState\light-textures-<level>, which the runtime puts over
// the game (--app0-overlay). The game's files are only read. Adapted from XStation UWP's tlou_assets.cpp
// (https://github.com/BBCPrince/XStation-UWP, BBCPrince, GPL-2.0-or-later).
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "pch.h"

namespace tlou {

class TextureMaker {
public:
    struct Status {
        bool running = false, finished = false, ok = false;
        std::string step, error;
        double seconds = 0;
    };
    // `level` 1: the largest size of each big texture goes; 2: the two largest of those over 512 pixels.
    void Start(const std::filesystem::path& root, const std::filesystem::path& local_state, int level,
               std::function<void(const std::string&)> log);
    Status Snapshot() const;
    ~TextureMaker();

    static std::filesystem::path Folder(const std::filesystem::path& local_state, int level);
    // Made from the archive as it is now.
    static bool Ready(const std::filesystem::path& root, const std::filesystem::path& local_state, int level);
    // Tried on this archive before and not possible: not tried at every start.
    static bool Failed(const std::filesystem::path& root, const std::filesystem::path& local_state, int level);

private:
    mutable std::mutex mutex_;
    Status status_;
    std::thread thread_;
};

} // namespace tlou
