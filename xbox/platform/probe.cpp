// SPDX-License-Identifier: GPL-2.0-or-later
// Diagnostic host only: no game code is loaded.
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <sstream>
#include <string>
#include <cstring>
#include <thread>
using namespace winrt;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::UI::Core;

// Open, write, flush and close at each checkpoint so that a later crash
// or blocked graphics call cannot hide the last completed step.
extern "C" int tlou_probe_cpu(char* missing, size_t capacity);
extern "C" int tlou_probe_abi(void);
static std::wstring log_path;
static void checkpoint(std::string const& line, bool reset = false) {
    const auto text = line + "\r\n";
    OutputDebugStringA(text.c_str());
    if (log_path.empty()) return;
    HANDLE file = CreateFile2(log_path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, reset ? CREATE_ALWAYS : OPEN_ALWAYS, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        OutputDebugStringA(("probe.log open failed: " + std::to_string(GetLastError()) + "\n").c_str());
        return;
    }
    LARGE_INTEGER zero{};
    DWORD written = 0;
    if (!SetFilePointerEx(file, zero, nullptr, FILE_END) ||
        !WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) ||
        written != text.size() || !FlushFileBuffers(file)) {
        OutputDebugStringA("probe.log write or flush failed\n");
    }
    CloseHandle(file);
}

// Synthetic x64 test only; no game code or external data is loaded.
static bool test_executable_memory() {
    checkpoint("Executable memory: START");
    constexpr SIZE_T page_size = 4096;
    const unsigned char code[] = {0xb8, 0x2a, 0x00, 0x00, 0x00, 0xc3};
    void* page = VirtualAllocFromApp(nullptr, page_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!page) {
        checkpoint("VirtualAllocFromApp failed: " + std::to_string(GetLastError()));
        return false;
    }
    checkpoint("VirtualAllocFromApp: PASS");
    std::memcpy(page, code, sizeof(code));
    DWORD previous{};
    if (!VirtualProtectFromApp(page, page_size, PAGE_EXECUTE_READ, &previous)) {
        checkpoint("VirtualProtectFromApp failed: " + std::to_string(GetLastError()));
        VirtualFree(page, 0, MEM_RELEASE);
        return false;
    }
    checkpoint("VirtualProtectFromApp: PASS");
    if (!FlushInstructionCache(GetCurrentProcess(), page, sizeof(code))) {
        checkpoint("FlushInstructionCache failed: " + std::to_string(GetLastError()));
        VirtualFree(page, 0, MEM_RELEASE);
        return false;
    }
    checkpoint("Synthetic native call: START");
    using TestFunction = int (*)();
    int result = reinterpret_cast<TestFunction>(page)();
    checkpoint("Synthetic native call result: " + std::to_string(result));
    bool freed = VirtualFree(page, 0, MEM_RELEASE) != 0;
    if (!freed) checkpoint("VirtualFree failed: " + std::to_string(GetLastError()));
    const bool ok = result == 42 && freed;
    checkpoint(ok ? "Executable memory: PASS" : "Executable memory: FAILED");
    return ok;
}

static void run_diagnostics() {
    checkpoint("Worker: START");
    try {
        init_apartment(apartment_type::multi_threaded);
        checkpoint("Worker: apartment initialized");
        checkpoint("Memory query: START");
        checkpoint("Memory limit MiB: " + std::to_string(
            winrt::Windows::System::MemoryManager::AppMemoryUsageLimit() >> 20));
        checkpoint("D3D12CreateDevice: START");
        Microsoft::WRL::ComPtr<ID3D12Device> device;
        HRESULT hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
            IID_PPV_ARGS(device.GetAddressOf()));
        std::ostringstream result;
        result << "D3D12CreateDevice: 0x" << std::hex << static_cast<unsigned>(hr);
        checkpoint(result.str());
        const bool executable = test_executable_memory();
        checkpoint("Original TLOU CPU check: START");
        char missing[256]{};
        const int cpu = tlou_probe_cpu(missing, sizeof(missing));
        checkpoint(cpu == 0 ? "Original TLOU CPU check: PASS" : std::string("Original TLOU CPU check: missing ") + missing);
        checkpoint("System V ABI: START");
        const int abi = tlou_probe_abi();
        checkpoint(abi == 0 ? "System V ABI integer, float, callback: PASS" : "System V ABI: FAILED stage " + std::to_string(abi));
        checkpoint(SUCCEEDED(hr) && executable && cpu == 0 && abi == 0 ? "Diagnostics: PASS" : "Diagnostics: FAILED");
        device.Reset();
        uninit_apartment();
    } catch (hresult_error const& e) {
        checkpoint("Worker WinRT exception: " + to_string(e.message()));
    } catch (std::exception const& e) {
        checkpoint(std::string("Worker exception: ") + e.what());
    }
}

struct ProbeView : implements<ProbeView, IFrameworkView> {
    bool closed = false;
    CoreWindow window{nullptr};
    void Initialize(CoreApplicationView const& view) {
        checkpoint("Initialize");
        view.Activated([](auto const&, auto const&) {
            checkpoint("Activated: START");
            CoreWindow::GetForCurrentThread().Activate();
            checkpoint("Activated: window active");
        });
    }
    void SetWindow(CoreWindow const& value) {
        checkpoint("SetWindow");
        window = value;
        window.Closed([this](auto const&, auto const&) { closed = true; });
    }
    void Load(hstring const&) { checkpoint("Load"); }
    void Run() {
        checkpoint("Run: START");
        try {
            std::thread(run_diagnostics).detach();
        } catch (std::exception const& e) {
            checkpoint(std::string("Thread start failed: ") + e.what());
        }
        while (!closed) window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessOneAndAllPending);
    }
    void Uninitialize() {}
};
struct ProbeSource : implements<ProbeSource, IFrameworkViewSource> {
    IFrameworkView CreateView() { checkpoint("CreateView"); return make<ProbeView>(); }
};
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    // Xbox CoreApplication uses MTA, as in the working gow3_xbox host.
    // The crash dump of build #8 contains RPC_E_CHANGED_MODE (0x80010106).
    try {
        init_apartment(apartment_type::multi_threaded);
    } catch (hresult_error const& e) {
        OutputDebugStringW(e.message().c_str());
        return static_cast<int>(e.code().value);
    }
    try {
        auto folder = winrt::Windows::Storage::ApplicationData::Current().LocalFolder();
        log_path = std::wstring(folder.Path().c_str()) + L"\\probe.log";
        checkpoint("TLOU Xbox diagnostic: startup checkpoints v4 (no game loaded)", true);
    } catch (hresult_error const& e) {
        OutputDebugStringW(e.message().c_str());
    }
    CoreApplication::Run(make<ProbeSource>());
    return 0;
}
