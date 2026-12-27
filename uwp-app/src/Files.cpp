#include "pch.h"
#include "Files.h"

#include <fileapifromapp.h>

namespace fs = std::filesystem;

namespace tlou::files {

namespace {

bool Attributes(const fs::path& path, WIN32_FILE_ATTRIBUTE_DATA& data) {
    if (GetFileAttributesExFromAppW(path.c_str(), GetFileExInfoStandard, &data)) return true;
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) != 0;
}

} // namespace

bool Exists(const fs::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    return Attributes(path, data);
}

bool IsFile(const fs::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    return Attributes(path, data) && !(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool IsFolder(const fs::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    return Attributes(path, data) && (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}

uint64_t Stamp(const fs::path& file) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!Attributes(file, data)) return 0;
    const uint64_t size = uint64_t(data.nFileSizeHigh) << 32 | data.nFileSizeLow;
    const uint64_t time = uint64_t(data.ftLastWriteTime.dwHighDateTime) << 32 | data.ftLastWriteTime.dwLowDateTime;
    return size * 0x9E3779B97F4A7C15ull ^ time;
}

std::optional<std::string> Read(const fs::path& file) {
    HANDLE h = CreateFileFromAppW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        CREATEFILE2_EXTENDED_PARAMETERS p{sizeof p};
        p.dwFileFlags = FILE_FLAG_SEQUENTIAL_SCAN;
        h = CreateFile2(file.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, &p);
    }
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    LARGE_INTEGER size{};
    std::optional<std::string> out;
    if (GetFileSizeEx(h, &size) && size.QuadPart < (1ll << 31)) {
        std::string data(size_t(size.QuadPart), '\0');
        size_t done = 0;
        while (done < data.size()) {
            DWORD got = 0;
            const DWORD want = DWORD(std::min<size_t>(data.size() - done, 64u << 20));
            if (!ReadFile(h, data.data() + done, want, &got, nullptr) || got == 0) break;
            done += got;
        }
        if (done == data.size()) out = std::move(data);
    }
    CloseHandle(h);
    return out;
}

namespace {

// One attempt: 1 MiB overlapped writes, each with a time limit, so a stuck device cannot hold the app.
bool WriteOnce(const fs::path& part, const uint8_t* data, size_t size, std::string& error) {
    CREATEFILE2_EXTENDED_PARAMETERS p{sizeof p};
    p.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
    p.dwFileFlags = FILE_FLAG_OVERLAPPED;
    const HANDLE h = CreateFile2(part.c_str(), GENERIC_WRITE, FILE_SHARE_READ, CREATE_ALWAYS, &p);
    if (h == INVALID_HANDLE_VALUE) {
        error = "create, error " + std::to_string(GetLastError());
        return false;
    }
    // Owned by the request: a write that cannot even be cancelled may still use them later.
    struct Request { OVERLAPPED io{}; std::vector<uint8_t> bytes; };
    auto request = std::make_unique<Request>();
    const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = event != nullptr, stuck = false;
    if (!ok) error = "event, error " + std::to_string(GetLastError());
    for (size_t done = 0; ok && done < size;) {
        const DWORD want = DWORD(std::min<size_t>(size - done, 1u << 20));
        request->bytes.assign(data + done, data + done + want);
        request->io = OVERLAPPED{};
        request->io.Offset = DWORD(done);
        request->io.OffsetHigh = DWORD(uint64_t(done) >> 32);
        request->io.hEvent = event;
        DWORD got = 0;
        const std::string at = " at " + std::to_string(done) + " of " + std::to_string(size) + " bytes";
        if (!WriteFile(h, request->bytes.data(), want, nullptr, &request->io) && GetLastError() != ERROR_IO_PENDING) {
            error = "write, error " + std::to_string(GetLastError()) + at;
            ok = false;
        } else if (WaitForSingleObject(event, 10000) != WAIT_OBJECT_0) {
            error = "write took over 10 s" + at;
            CancelIoEx(h, &request->io);
            stuck = WaitForSingleObject(event, 5000) != WAIT_OBJECT_0;
            ok = false;
        } else if (!GetOverlappedResult(h, &request->io, &got, FALSE) || got != want) {
            error = "write, error " + std::to_string(GetLastError()) + at;
            ok = false;
        } else {
            done += got;
        }
    }
    if (stuck) { // still in the system's hands: leave its memory and handles alone
        error += " (could not be cancelled)";
        request.release();
        return false;
    }
    if (event) CloseHandle(event);
    CloseHandle(h);
    return ok;
}

} // namespace

bool Write(const fs::path& file, const uint8_t* data, size_t size, const std::function<void(const std::string&)>& log,
           std::string& error) {
    const std::string name = winrt::to_string(file.filename().wstring());
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    for (int attempt = 1; attempt <= 3; ++attempt) {
        // A new name each time: an earlier attempt may still hold its file.
        const fs::path part = file.wstring() + L"." + std::to_wstring(GetTickCount64()) + L".part";
        const auto start = std::chrono::steady_clock::now();
        if (WriteOnce(part, data, size, error)) {
            if (MoveFileExW(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
                if (log) log("wrote " + name + ", " + std::to_string(size) + " bytes in " + std::to_string(ms.count()) + " ms");
                return true;
            }
            error = "rename, error " + std::to_string(GetLastError());
        }
        if (log) log("writing " + name + ", attempt " + std::to_string(attempt) + " failed: " + error);
        DeleteFileW(part.c_str());
    }
    return false;
}

std::vector<std::pair<std::wstring, bool>> List(const fs::path& folder) {
    std::vector<std::pair<std::wstring, bool>> out;
    WIN32_FIND_DATAW data{};
    const std::wstring pattern = (folder / L"*").wstring();
    HANDLE h = FindFirstFileExFromAppW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE)
        h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring name = data.cFileName;
        if (name == L"." || name == L"..") continue;
        out.emplace_back(name, (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    } while (FindNextFileW(h, &data));
    FindClose(h);
    return out;
}

} // namespace tlou::files
