#include "pch.h"
#include "Prepare.h"
#include "Files.h"

#include "tlou_prep.h"

namespace fs = std::filesystem;

namespace tlou {

namespace {

fs::path Update(const fs::path& root) {
    const fs::path update = root / L"CUSA00552-patch";
    return files::IsFile(update / L"eboot.bin") && files::IsFile(update / L"sce_sys" / L"param.sfo") ? update : fs::path();
}

std::string Now() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char text[32];
    sprintf_s(text, "%04d-%02d-%02d %02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return text;
}

} // namespace

std::string Preparer::Fingerprint(const fs::path& root) {
    // What the preparation reads: the executable and the modules it links (the update's first).
    const fs::path update = Update(root);
    std::ostringstream s;
    s << "tlou-prep 1\n" << winrt::to_string(root.wstring()) << "\n";
    for (const fs::path& folder : {root / L"CUSA00552", update}) {
        if (folder.empty()) continue;
        for (const wchar_t* name : {L"eboot.bin", L"sce_module\\libc.prx", L"sce_module\\libSceFios2.prx",
                                    L"sce_sys\\param.sfo"})
            s << winrt::to_string(name) << " " << files::Stamp(folder / name) << "\n";
    }
    return s.str();
}

bool Preparer::UpToDate(const fs::path& root, const fs::path& out) {
    const auto made = files::Read(out / L"prepared-from.txt");
    return made && files::IsFile(out / L"boot.json") && *made == Fingerprint(root);
}

void Preparer::Start(const fs::path& root, const fs::path& out, std::function<void(const std::string&)> log) {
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
    thread_ = std::thread([this, root, out, log] {
        const auto start = std::chrono::steady_clock::now();
        auto step = [&](const std::string& line) {
            if (log) log("prepare: " + line);
            std::scoped_lock lock{mutex_};
            status_.step = line;
        };
        // The dump may be on a USB drive: read it with the *FromApp calls.
        tlouprep::FileAccess access;
        access.read = [](const fs::path& file) {
            auto data = files::Read(file);
            if (!data) throw tlouprep::Error("cannot read " + winrt::to_string(file.wstring()));
            return tlouprep::Bytes(data->begin(), data->end());
        };
        access.list = [](const fs::path& folder) {
            std::vector<std::pair<std::string, bool>> out;
            for (const auto& [name, is_folder] : files::List(folder)) out.emplace_back(winrt::to_string(name), is_folder);
            return out;
        };
        access.is_file = [](const fs::path& file) { return files::IsFile(file); };
        // A 35 MB write in one call never came back on a Series S: small pieces, a time limit, retries.
        access.write = [&step](const fs::path& file, const tlouprep::Bytes& data) {
            std::string error;
            if (!files::Write(file, data.data(), data.size(), step, error))
                throw tlouprep::Error("cannot write " + winrt::to_string(file.wstring()) + ": " + error);
        };
        tlouprep::SetFileAccess(access);
        bool ok = false;
        std::string error;
        try {
            std::error_code ignored;
            fs::remove(out / L"prepared-from.txt", ignored);
            tlouprep::StageOptions options;
            options.made = Now();
            const fs::path game = root / L"CUSA00552", update = Update(root);
            step("reading " + winrt::to_string(game.wstring()) +
                 (update.empty() ? std::string(" (no update)") : " and " + winrt::to_string(update.wstring())));
            tlouprep::Stage(game, update, out, options, step);
            const std::string fingerprint = Fingerprint(root);
            tlouprep::WriteFile(out / L"prepared-from.txt", tlouprep::Bytes(fingerprint.begin(), fingerprint.end()));
            ok = true;
        } catch (const std::exception& e) {
            error = e.what();
            if (log) log(std::string("prepare: failed: ") + e.what());
        }
        std::scoped_lock lock{mutex_};
        status_.running = false;
        status_.finished = true;
        status_.ok = ok;
        status_.error = error;
        status_.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    });
}

Preparer::Status Preparer::Snapshot() const {
    std::scoped_lock lock{mutex_};
    return status_;
}

Preparer::~Preparer() {
    if (thread_.joinable()) thread_.join();
}

} // namespace tlou
