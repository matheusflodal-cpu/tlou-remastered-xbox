// See Textures.h. Adapted from XStation UWP's tlou_assets.cpp (BBCPrince, GPL-2.0-or-later): the archive
// reader, the choice of textures and the new archive's layout are its work. Changed here: any version of the
// archive whose structure checks out (not one known hash), a milder level, zlib from the package's libz-1.dll,
// and a copy of its own instead of replacing the game's file.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "pch.h"
#include "Textures.h"
#include "Files.h"

namespace fs = std::filesystem;

namespace tlou {

namespace {

using Bytes = std::vector<uint8_t>;
[[noreturn]] void Stop(const std::string& why) { throw std::runtime_error(why); }

constexpr wchar_t kArchive[] = L"build\\ps4\\main\\world-home-textures.psarc";

fs::path Source(const fs::path& root) {
    const fs::path update = root / L"CUSA00552-patch" / kArchive;
    return files::IsFile(update) ? update : root / L"CUSA00552" / kArchive;
}

std::string Mark(const fs::path& root) {
    const fs::path source = Source(root);
    return "light-textures 1\n" + winrt::to_string(source.wstring()) + "\n" + std::to_string(files::Stamp(source)) + "\n";
}

using UncompressFn = int(__cdecl*)(uint8_t*, unsigned long*, const uint8_t*, unsigned long);
UncompressFn Uncompress() {
    static const UncompressFn fn = [] {
        const HMODULE module = LoadPackagedLibrary(L"libz-1.dll", 0);
        return module ? reinterpret_cast<UncompressFn>(GetProcAddress(module, "uncompress")) : nullptr;
    }();
    if (!fn) Stop("libz-1.dll is not available");
    return fn;
}

struct Input {
    HANDLE h = INVALID_HANDLE_VALUE;
    uint64_t size = 0;
    explicit Input(const fs::path& path) {
        h = CreateFile2FromAppW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
        if (h == INVALID_HANDLE_VALUE) h = CreateFile2(path.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
        if (h == INVALID_HANDLE_VALUE) Stop("cannot open the archive, error " + std::to_string(GetLastError()));
        LARGE_INTEGER s{};
        if (GetFileSizeEx(h, &s)) size = uint64_t(s.QuadPart);
    }
    ~Input() { CloseHandle(h); }
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;
    void ReadAt(uint64_t at, uint8_t* p, size_t n) {
        LARGE_INTEGER pos;
        pos.QuadPart = LONGLONG(at);
        if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) Stop("seek, error " + std::to_string(GetLastError()));
        while (n) {
            DWORD got = 0;
            if (!ReadFile(h, p, DWORD(std::min<size_t>(n, 4u << 20)), &got, nullptr) || !got)
                Stop("read, error " + std::to_string(GetLastError()));
            p += got;
            n -= got;
        }
    }
};

struct Output {
    fs::path path;
    HANDLE h = INVALID_HANDLE_VALUE;
    uint64_t written = 0;
    explicit Output(const fs::path& path_) : path(path_) {
        h = CreateFile2(path.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
        if (h == INVALID_HANDLE_VALUE) Stop("cannot create the copy, error " + std::to_string(GetLastError()));
    }
    ~Output() { Close(); }
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;
    void Close() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    // Small pieces: a 35 MB write in one call never came back on a Series S.
    void Write(const uint8_t* p, size_t n) {
        while (n) {
            const DWORD want = DWORD(std::min<size_t>(n, 1u << 20));
            DWORD wrote = 0;
            if (!WriteFile(h, p, want, &wrote, nullptr) || wrote != want)
                Stop("write, error " + std::to_string(GetLastError()) + " (storage full?)");
            p += wrote;
            n -= wrote;
            written += wrote;
        }
    }
};

uint32_t BE32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t BE40(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 5; ++i) v = v << 8 | p[i];
    return v;
}

struct Psarc {
    struct Entry {
        uint8_t md5[16];
        uint32_t first;
        uint64_t size, offset;
    };
    Input file;
    uint32_t block = 0;
    std::vector<Entry> entries;
    std::vector<uint32_t> stored_sizes;

    explicit Psarc(const fs::path& path) : file(path) {
        uint8_t head[32];
        if (file.size < sizeof head) Stop("the archive is too small");
        file.ReadAt(0, head, sizeof head);
        if (memcmp(head, "PSAR", 4) || memcmp(head + 8, "zlib", 4)) Stop("not a zlib archive");
        const uint32_t toc = BE32(head + 12), stride = BE32(head + 16), count = BE32(head + 20);
        block = BE32(head + 24);
        if (stride != 30 || count != 2 || block != 65536 || toc < 32 + stride * count || toc > file.size || toc > (64u << 20))
            Stop("unexpected archive layout");
        Bytes t(toc - 32);
        file.ReadAt(32, t.data(), t.size());
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* e = &t[i * stride];
            Entry en{};
            memcpy(en.md5, e, 16);
            en.first = BE32(e + 16);
            en.size = BE40(e + 20);
            en.offset = BE40(e + 25);
            entries.push_back(en);
        }
        for (size_t at = size_t(stride) * count; at + 2 <= t.size(); at += 2)
            stored_sizes.push_back(uint32_t(t[at]) << 8 | t[at + 1]);
    }

    Bytes Block(const Entry& e, uint64_t i, uint64_t& file_at) {
        const uint64_t expected = std::min<uint64_t>(block, e.size - i * block);
        if (e.first + i >= stored_sizes.size()) Stop("the archive's block table is too short");
        const uint64_t stored = stored_sizes[size_t(e.first + i)] ? stored_sizes[size_t(e.first + i)] : block;
        Bytes raw(static_cast<size_t>(stored));
        file.ReadAt(file_at, raw.data(), raw.size());
        file_at += stored;
        if (stored == expected) return raw;
        Bytes out(static_cast<size_t>(expected));
        unsigned long got = static_cast<unsigned long>(expected);
        if (Uncompress()(out.data(), &got, raw.data(), static_cast<unsigned long>(raw.size())) != 0 || got != expected)
            Stop("a compressed block could not be read");
        return out;
    }

    Bytes ReadAll(const Entry& e) {
        if (e.size > (1u << 20)) Stop("unexpected name table");
        Bytes out;
        uint64_t at = e.offset;
        for (uint64_t i = 0; i * block < e.size; ++i) {
            const Bytes b = Block(e, i, at);
            out.insert(out.end(), b.begin(), b.end());
        }
        return out;
    }
};

// Front to back through one entry.
struct EntryStream {
    Psarc& arc;
    const Psarc::Entry& e;
    uint64_t next_block = 0, file_at, start = 0;
    Bytes current;
    EntryStream(Psarc& a, const Psarc::Entry& en) : arc(a), e(en), file_at(en.offset) {}
    void Read(uint64_t at, uint8_t* p, size_t n) {
        while (n) {
            while (at >= start + current.size()) {
                if (next_block * arc.block >= e.size) Stop("read past the end");
                start = next_block * arc.block;
                current = arc.Block(e, next_block, file_at);
                ++next_block;
            }
            if (at < start) Stop("read went backwards");
            const size_t k = size_t(std::min<uint64_t>(n, start + current.size() - at));
            memcpy(p, current.data() + (at - start), k);
            p += k;
            at += k;
            n -= k;
        }
    }
};

// The block compressed formats (their number in the descriptor -> bytes per 4x4 block).
const std::map<uint32_t, uint32_t> kBlockBytes = {{71, 8},  {72, 8},  {74, 16}, {75, 16}, {77, 16}, {78, 16},
                                                  {80, 8},  {81, 8},  {83, 16}, {84, 16}, {98, 16}, {99, 16}};
const char* const kLeftAlone[] = {"/characters/", "/ui/", "/fonts/", "/effects/", "/fx/", "/cinematics/", "/menus/"};

struct Texture {
    uint32_t at, data, size, type, format, mips, width, height;
    std::string path;
};

uint32_t U32(const Bytes& d, uint64_t o) {
    if (o + 4 > d.size()) Stop("texture list out of range");
    uint32_t v;
    memcpy(&v, &d[size_t(o)], 4);
    return v;
}
uint64_t U64(const Bytes& d, uint64_t o) {
    if (o + 8 > d.size() || o + 8 < o) Stop("texture list out of range");
    uint64_t v;
    memcpy(&v, &d[size_t(o)], 8);
    return v;
}
std::string Text(const Bytes& d, uint64_t o) {
    if (o >= d.size()) Stop("texture name out of range");
    const uint64_t end = std::min<uint64_t>(o + 4096, d.size());
    for (uint64_t i = o; i < end; ++i)
        if (!d[size_t(i)]) return std::string(reinterpret_cast<const char*>(&d[size_t(o)]), size_t(i - o));
    Stop("texture name without an end");
}
std::string Lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}
bool PowerOfTwo(uint32_t v) { return v && !(v & (v - 1)); }

std::vector<uint64_t> MipSizes(uint32_t format, uint32_t width, uint32_t height, uint32_t mips) {
    const uint64_t bytes = kBlockBytes.at(format);
    std::vector<uint64_t> out;
    for (uint32_t i = 0; i < mips; ++i)
        out.push_back(uint64_t((std::max(1u, width >> i) + 31) / 32) * ((std::max(1u, height >> i) + 31) / 32) * 64 * bytes);
    return out;
}

uint32_t Dropped(const Texture& t, int level) {
    if (t.type != 1 || !kBlockBytes.count(t.format) || t.width < 512 || t.height < 512 || !PowerOfTwo(t.width) ||
        !PowerOfTwo(t.height) || t.mips < 2)
        return 0;
    const std::string path = Lower(t.path);
    if (path.find("/characters/npc-normal/") != std::string::npos) return 1;
    for (const char* part : kLeftAlone)
        if (path.find(part) != std::string::npos) return 0;
    if (t.width != t.height) return 0;
    return level >= 2 && t.width > 512 && t.mips > 2 ? 2 : 1;
}

void Make(const fs::path& source, const fs::path& target, int level, const std::function<void(const std::string&)>& step) {
    Psarc arc(source);
    const Bytes names = arc.ReadAll(arc.entries[0]);
    const Psarc::Entry& pak = arc.entries[1];
    if (pak.size < 4096) Stop("the texture dictionary is too small");
    Bytes meta;
    uint32_t page = 0;
    uint64_t raw_start = 0;
    {
        EntryStream in(arc, pak);
        Bytes head(64);
        in.Read(0, head.data(), head.size());
        const uint32_t page_at = U32(head, 20);
        if (page_at > (16u << 20) || page_at < 24) Stop("unexpected texture dictionary");
        Bytes start(size_t(page_at) + 12);
        EntryStream again(arc, pak);
        again.Read(0, start.data(), start.size());
        page = U32(start, page_at);
        raw_start = uint64_t(page) + U32(start, page_at + 4);
        if (U32(start, page_at + 8) != 0 || raw_start > pak.size || raw_start > (256u << 20)) Stop("unexpected texture dictionary page");
        meta.resize(size_t(raw_start));
        EntryStream whole(arc, pak);
        whole.Read(0, meta.data(), meta.size());
    }
    if (U32(meta, 0) != 0x10a79 || U32(meta, 16) != 1 || raw_start + U32(meta, 32) != pak.size)
        Stop("unexpected texture dictionary header");
    if (uint64_t(page) + 20 > meta.size()) Stop("unexpected texture dictionary page");
    uint16_t count;
    memcpy(&count, &meta[page + 18], 2);
    std::vector<Texture> textures;
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t o = uint64_t(page) + U32(meta, uint64_t(page) + 20 + 16ull * i + 8);
        if (o >= raw_start) Stop("texture entry out of range");
        if (Text(meta, page + U64(meta, o + 8)) != "VRAM_DESC") continue;
        Texture t{uint32_t(o),          U32(meta, o + 40), U32(meta, o + 48), U32(meta, o + 56), U32(meta, o + 60),
                  U32(meta, o + 68), U32(meta, o + 72), U32(meta, o + 76), Text(meta, o + 96)};
        if (U32(meta, o + 84) != 2 || U32(meta, o + 80) != 0 || !t.size || t.mips < 1 || t.mips > 16 || t.width < 1 ||
            t.width > 8192 || t.height < 1 || t.height > 8192)
            Stop("unexpected texture entry");
        textures.push_back(t);
    }
    std::stable_sort(textures.begin(), textures.end(), [](const Texture& a, const Texture& b) { return a.data < b.data; });
    uint64_t at = 0;
    for (const auto& t : textures) {
        if (t.data != at) Stop("the texture data has gaps");
        at += t.size;
    }
    if (textures.empty() || at != U32(meta, 32)) Stop("the texture data has another size than listed");

    struct Range {
        uint64_t from, size;
    };
    std::vector<Range> kept;
    uint64_t new_data = 0, saved = 0;
    uint32_t one = 0, two = 0;
    const auto put = [&](uint64_t o, uint32_t v) { memcpy(&meta[size_t(o)], &v, 4); };
    for (const auto& t : textures) {
        const uint32_t levels = Dropped(t, level);
        uint64_t skip = 0;
        if (levels) {
            const auto sizes = MipSizes(t.format, t.width, t.height, t.mips);
            uint64_t sum = 0;
            for (const auto s : sizes) sum += s;
            if (sum != t.size) Stop("the sizes of " + t.path + " do not add up");
            const auto rest = MipSizes(t.format, t.width >> levels, t.height >> levels, t.mips - levels);
            if (!std::equal(rest.begin(), rest.end(), sizes.begin() + levels)) Stop("the layout of " + t.path + " would change");
            for (uint32_t i = 0; i < levels; ++i) skip += sizes[i];
            ++(levels == 2 ? two : one);
            saved += skip;
            put(t.at + 68ull, t.mips - levels);
            put(t.at + 72ull, t.width >> levels);
            put(t.at + 76ull, t.height >> levels);
        }
        put(t.at + 40ull, uint32_t(new_data));
        put(t.at + 48ull, uint32_t(t.size - skip));
        kept.push_back({raw_start + t.data + skip, t.size - skip});
        new_data += t.size - skip;
    }
    put(32, uint32_t(new_data));
    if (!saved) Stop("nothing to make lighter");
    step(std::to_string(textures.size()) + " textures, " + std::to_string(one) + " lose one size and " + std::to_string(two) +
         " two: " + std::to_string(saved >> 20) + " MiB less");

    // The new archive: the same two entries, every block stored as it is.
    const uint64_t length = raw_start + new_data, blocks = (length + 65535) / 65536;
    const uint64_t toc = 92 + (blocks + 2) * 2;
    const uint64_t pak_at = (toc + names.size() + 4095) & ~uint64_t(4095);
    const uint64_t pad = pak_at - toc - names.size();
    if (names.size() >= 65536 || names.empty()) Stop("unexpected name table");
    Bytes out;
    const auto be = [&](uint64_t v, int bytes) {
        for (int s = (bytes - 1) * 8; s >= 0; s -= 8) out.push_back(uint8_t(v >> s));
    };
    for (const char c : {'P', 'S', 'A', 'R'}) out.push_back(uint8_t(c));
    be(1, 2), be(4, 2);
    for (const char c : {'z', 'l', 'i', 'b'}) out.push_back(uint8_t(c));
    be(toc, 4), be(30, 4), be(2, 4), be(65536, 4), be(0, 4);
    out.insert(out.end(), 16, uint8_t(0));
    be(0, 4), be(names.size(), 5), be(toc, 5);
    out.insert(out.end(), pak.md5, pak.md5 + 16);
    be(2, 4), be(length, 5), be(pak_at, 5);
    be(names.size(), 2), be(pad, 2);
    for (uint64_t i = 0; i + 1 < blocks; ++i) be(0, 2);
    be(length % 65536, 2);
    if (out.size() != toc) Stop("the new archive's table has the wrong size");
    out.insert(out.end(), names.begin(), names.end());
    out.insert(out.end(), size_t(pad), uint8_t(0));
    out.insert(out.end(), meta.begin(), meta.end());

    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    const fs::path part = target.wstring() + L".part";
    try {
        Output w(part);
        w.Write(out.data(), out.size());
        EntryStream in(arc, pak);
        Bytes buffer;
        uint64_t next_report = 0;
        for (const auto& range : kept) {
            buffer.resize(size_t(range.size));
            in.Read(range.from, buffer.data(), buffer.size());
            w.Write(buffer.data(), buffer.size());
            if (range.from >= next_report) {
                next_report = range.from + pak.size / 20;
                step(std::to_string(range.from * 100 / pak.size) + "% done");
            }
        }
        if (w.written != pak_at + length) Stop("the copy has the wrong size");
        w.Close();
        if (!MoveFileExW(part.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
            Stop("rename, error " + std::to_string(GetLastError()));
    } catch (...) {
        DeleteFileW(part.c_str());
        throw;
    }
    step("the lighter copy is made, " + std::to_string((pak_at + length) >> 20) + " MiB instead of " +
         std::to_string(arc.file.size >> 20));
}

fs::path MarkFile(const fs::path& local_state, int level) {
    return local_state / (L"light-textures-" + std::to_wstring(level) + L".txt");
}
bool Marked(const fs::path& root, const fs::path& local_state, int level, const char* result) {
    const auto text = files::Read(MarkFile(local_state, level));
    return text && *text == Mark(root) + result;
}

} // namespace

fs::path TextureMaker::Folder(const fs::path& local_state, int level) {
    return local_state / (L"light-textures-" + std::to_wstring(level));
}

bool TextureMaker::Ready(const fs::path& root, const fs::path& local_state, int level) {
    return Marked(root, local_state, level, "made") && files::IsFile(Folder(local_state, level) / kArchive);
}

bool TextureMaker::Failed(const fs::path& root, const fs::path& local_state, int level) {
    return Marked(root, local_state, level, "failed");
}

void TextureMaker::Start(const fs::path& root, const fs::path& local_state, int level,
                         std::function<void(const std::string&)> log) {
    if (thread_.joinable()) {
        if (Snapshot().running) return;
        thread_.join();
    }
    {
        std::scoped_lock lock{mutex_};
        status_ = Status{};
        status_.running = true;
        status_.step = "starting";
    }
    thread_ = std::thread([this, root, local_state, level, log] {
        const auto start = std::chrono::steady_clock::now();
        const auto step = [&](const std::string& line) {
            if (log) log("textures: " + line);
            std::scoped_lock lock{mutex_};
            status_.step = line;
        };
        bool ok = false;
        std::string error;
        try {
            const fs::path source = Source(root);
            step("reading " + winrt::to_string(source.wstring()));
            Make(source, Folder(local_state, level) / kArchive, level, step);
            ok = true;
        } catch (const std::exception& e) {
            error = e.what();
            if (log) log("textures: failed: " + error);
        }
        std::string write_error;
        const std::string mark = Mark(root) + (ok ? "made" : "failed");
        if (!files::Write(MarkFile(local_state, level), reinterpret_cast<const uint8_t*>(mark.data()), mark.size(), {}, write_error)) {
            ok = false;
            if (error.empty()) error = write_error;
        }
        std::scoped_lock lock{mutex_};
        status_.running = false;
        status_.finished = true;
        status_.ok = ok;
        status_.error = error;
        status_.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    });
}

TextureMaker::Status TextureMaker::Snapshot() const {
    std::scoped_lock lock{mutex_};
    return status_;
}

TextureMaker::~TextureMaker() {
    if (thread_.joinable()) thread_.join();
}

} // namespace tlou
