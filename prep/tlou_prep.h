// The Last of Us Remastered (CUSA00552): the game preparation, in C++.
//
// A port of the PC's Python scripts (gow3_pc/scripts/prepare.py, link_modules.py,
// content_profile.py, red_zone_table.py + red_zone.py, and tools/probe_tlou.py's patches and
// --stage bundle) so that the Xbox app prepares the game itself from the raw dump, the way the
// Spider launcher does everything inside its app. The output files are byte-for-byte those of the
// Python scripts (prep/tests/diff_test.py checks it), so the runtime reads them unchanged.
//
// Portable C++17, no Windows API: the same code builds the UWP app, the PC command line tool
// (tlou-prep) and the Linux tests.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace tlouprep {

using Bytes = std::vector<uint8_t>;
namespace fs = std::filesystem;

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

using Log = std::function<void(const std::string&)>;

Bytes ReadFile(const fs::path& path);
void WriteFile(const fs::path& path, const Bytes& data);

// How the game folders are read (the dump may be on a USB drive): the standard library by
// default; the Xbox app sets the *FromApp calls, which broadFileSystemAccess opens up.
struct FileAccess {
    std::function<Bytes(const fs::path&)> read;
    std::function<std::vector<std::pair<std::string, bool>>(const fs::path&)> list;   // (name, is a folder)
    std::function<bool(const fs::path&)> is_file;
    std::function<void(const fs::path&, const Bytes&)> write; // whole file; throws Error
};
void SetFileAccess(FileAccess access);

std::string Sha256Hex(const uint8_t* data, size_t size);
void Sha256(const uint8_t* data, size_t size, uint8_t out[32]);
std::string Nid(const std::string& name);       // prepare.nid
std::string EncodeId(uint64_t value);           // link_libc.encode_id

// param.sfo: integers (format 0x404) and strings.
using SfoValue = std::variant<uint32_t, std::string>;
std::map<std::string, SfoValue> ParseSfo(const Bytes& data);
std::string SfoString(const std::map<std::string, SfoValue>& sfo, const std::string& key);

struct ProgramHeader {
    uint32_t type = 0, flags = 0;
    uint64_t offset = 0, vaddr = 0, paddr = 0, filesz = 0, memsz = 0, align = 0;
};

struct SelfFile {
    Bytes elf;
    uint64_t entry = 0, phoff = 0;
    std::vector<ProgramHeader> ph;
    std::vector<int> missing;
};
SelfFile ParseSelf(const Bytes& data);          // prepare.parse_self

// What the prepare scripts read (eboot.bin, sce_module, sce_sys): the update's over the game's
// (probe_tlou.boot_view), found whatever the letter case of the names.
struct GameView {
    fs::path game, update;                       // update empty: none
    std::map<std::string, fs::path> files;       // "eboot.bin", "sce_module/libc.prx", ... -> file
    static GameView Make(const fs::path& game, const fs::path& update);
    fs::path Find(const std::string& relative) const;   // throws Error when it is missing
};

// The update next to the game: <game>-patch or <game>-update with eboot.bin and sce_sys/param.sfo.
fs::path FindUpdate(const fs::path& game);

struct BootImage {                               // boot.bin (G3PROBE2)
    Bytes file;
    Bytes elf;                                   // eboot.elf
    std::vector<std::string> imports;
    size_t relocations = 0;
    bool init_env_is_ret = false;
};
BootImage Prepare(const GameView& view, const Log& log = {});

struct LinkedImage {                             // boot-linked.bin (G3PROBE5)
    Bytes file;
    size_t bindings = 0, unresolved = 0, fs_patched = 0;
};
LinkedImage Link(const GameView& view, const Bytes& boot_bin, const Log& log = {},
                 const std::vector<std::string>& modules = {"libc.prx", "libSceFios2.prx"});

Bytes ContentProfile(const GameView& view);      // content.bin (G3CONT01), SKU full

// The changes to the executable (probe_tlou.py): per change the image offset, the bytes that must
// be there and the bytes written (empty: only checked).
struct Change {
    uint64_t at;
    Bytes original, replacement;
    bool check_only = false;
};
struct PatchOptions {
    bool fixes = true, job_sleep = true, pro_shadows = true, ambient_shadows_half = true;
    bool aim_assist_off = false;
    int width = 1920, height = 1080;             // the render size (output_res)
    bool aspect = true;                          // Hor+ for another aspect ratio than 16:9
    std::vector<std::string> cheats = {"flashlight"};
};
struct PatchResult {
    Bytes file;                                  // patches.bin (G3PATCH2); empty: no changes
    std::vector<std::string> applied;
    int width = 1920, height = 1080, extra_mib = 0;
    bool aspect_applied = false;
};
PatchResult MakePatches(const Bytes& eboot_elf, const PatchOptions& options, const Log& log = {});
std::optional<std::pair<int, int>> ParseSize(const std::string& text);

// red-zone.bin (G3RZTAB1): the Windows red-zone protection of the linked image's code
// (red_zone_table.py, without the ISA emulation: the console's Zen 2 has every instruction).
struct RedZoneResult {
    Bytes file;
    std::string summary;
};
RedZoneResult RedZoneTable(const Bytes& boot_linked, const Log& log = {});

// Everything the Xbox app needs, in `out` (probe_tlou.py --stage): boot-linked.bin, content.bin,
// patches.bin, red-zone.bin and boot.json, with ${STAGE}, ${GAME}, ${UPDATE} and ${USER} in its
// command line and environment.
struct StageOptions {
    PatchOptions patches;
    bool red_zone = true;
    bool intermediate = false;                   // also boot.bin and eboot.elf (tests)
    std::string made;                            // the time stamp written in boot.json
};
struct StageResult {
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> env;   // sorted by name
    std::vector<std::string> files;
    std::string game_version;
    bool has_update = false;
};
StageResult Stage(const fs::path& game, const fs::path& update, const fs::path& out,
                  const StageOptions& options, const Log& log = {});

std::string JsonString(const std::string& text);

} // namespace tlouprep
