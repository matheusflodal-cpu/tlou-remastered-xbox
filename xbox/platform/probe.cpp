// SPDX-License-Identifier: GPL-2.0-or-later
// Diagnostic host only: no game code is loaded.
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>
#include <windows.h>
#include <memoryapi.h>
#include <cstdint>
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
extern "C" int tlou_uwp_memory_snapshot(uint64_t*, uint64_t*) noexcept;
extern "C" int tlou_probe_cpu(char* missing, size_t capacity);
extern "C" int tlou_probe_abi(void);
extern "C" int tlou_probe_region_lock(void);
extern "C" int tlou_boot_header_selftest(void);
extern "C" int tlou_boot_image_selftest(void);
extern "C" int tlou_boot_linked_selftest(void);
extern "C" int tlou_red_zone_selftest(void);
extern "C" int tlou_guest_tls_selftest(void);
extern "C" int tlou_runtime_thread_selftest(void);
#ifdef TLOU_ORIGINAL_GCN
extern "C" int tlou_original_gcn_selftest() noexcept;
#endif
#ifdef TLOU_ORIGINAL_DEVICE_PROBE
extern "C" int tlou_renderer_device_selftest(void (*log)(const char*)) noexcept;
#endif
#ifdef TLOU_DOZEN_PROBE
extern "C" int tlou_dozen_probe(IUnknown* window,const wchar_t* cache_path,void (*log)(const char*)) noexcept;
static winrt::agile_ref<CoreWindow> presentation_window;
#endif
extern "C" int tlou_memory_selftest(void (*log)(const char*));
extern "C" void* tlou_uwp_low_map(size_t size, int prot);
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

// Exercise the UWP mapping primitives used by the reference port, without
// loading any guest binary or reserving its entire virtual address space.
static bool test_guest_mapping() {
    checkpoint("Guest fixed mapping: START");
    constexpr SIZE_T span = 65536, page_size = 16384;
    constexpr uintptr_t base = 0x1000000000ULL;
    void* address[2] = {reinterpret_cast<void*>(base), reinterpret_cast<void*>(base + span)};
    bool reserved[2]{}, split[2]{}, mapped[2]{};
    HANDLE section = nullptr;
    bool ok = [&]() -> bool {
        for (int i = 0; i < 2; ++i) {
            if (VirtualAlloc2FromApp(nullptr, address[i], span, MEM_RESERVE | MEM_RESERVE_PLACEHOLDER,
                    PAGE_NOACCESS, nullptr, 0) != address[i]) {
                checkpoint("Fixed placeholder failed: " + std::to_string(GetLastError()));
                return false;
            }
            reserved[i] = true;
            if (!VirtualFree(address[i], page_size, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER)) {
                checkpoint("Placeholder split failed: " + std::to_string(GetLastError()));
                return false;
            }
            split[i] = true;
        }
        checkpoint("Fixed 64 GiB placeholders and 16 KiB split: PASS");
        section = CreateFileMappingFromApp(INVALID_HANDLE_VALUE, nullptr,
            PAGE_READWRITE | SEC_COMMIT, page_size, nullptr);
        if (!section) {
            checkpoint("Alias section failed: " + std::to_string(GetLastError()));
            return false;
        }
        for (int i = 0; i < 2; ++i) {
            if (MapViewOfFile3FromApp(section, GetCurrentProcess(), address[i], 0, page_size,
                    MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0) != address[i]) {
                checkpoint("Fixed alias map failed: " + std::to_string(GetLastError()));
                return false;
            }
            mapped[i] = true;
        }
        auto* a = static_cast<volatile unsigned*>(address[0]);
        auto* b = static_cast<volatile unsigned*>(address[1]);
        if (a[0] != 0 || b[0] != 0) return false;
        a[0] = 0x12345678;
        if (b[0] != 0x12345678) return false;
        b[1024] = 0x87654321;
        if (a[1024] != 0x87654321) return false;
        checkpoint("Live physical aliases: PASS");
        DWORD old{};
        auto* middle = static_cast<unsigned char*>(address[0]) + 4096;
        if (!VirtualProtectFromApp(middle, 4096, PAGE_READONLY, &old)) {
            checkpoint("Alias subpage protect failed: " + std::to_string(GetLastError()));
            return false;
        }
        MEMORY_BASIC_INFORMATION first{}, second{};
        if (!VirtualQuery(address[0], &first, sizeof(first)) ||
            !VirtualQuery(middle, &second, sizeof(second)) ||
            first.Protect != PAGE_READWRITE || second.Protect != PAGE_READONLY) return false;
        if (!VirtualProtectFromApp(middle, 4096, PAGE_READWRITE, &old)) return false;
        checkpoint("4 KiB subpage protection: PASS");
        if (!UnmapViewOfFile2(GetCurrentProcess(), address[0], MEM_PRESERVE_PLACEHOLDER)) {
            checkpoint("Preserve placeholder failed: " + std::to_string(GetLastError()));
            return false;
        }
        mapped[0] = false;
        if (MapViewOfFile3FromApp(section, GetCurrentProcess(), address[0], 0, page_size,
                MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE, nullptr, 0) != address[0]) {
            checkpoint("Alias remap failed: " + std::to_string(GetLastError()));
            return false;
        }
        mapped[0] = true;
        if (a[0] != 0x12345678 || a[1024] != 0x87654321) return false;
        checkpoint("Alias remap preserves contents: PASS");
        return true;
    }();
    for (int i = 0; i < 2; ++i) {
        if (mapped[i] && !UnmapViewOfFile2(GetCurrentProcess(), address[i], MEM_PRESERVE_PLACEHOLDER)) {
            checkpoint("Alias cleanup unmap failed: " + std::to_string(GetLastError()));
            ok = false;
            continue;
        }
        if (reserved[i]) {
            if (split[i] && !VirtualFree(address[i], span, MEM_RELEASE | MEM_COALESCE_PLACEHOLDERS)) {
                checkpoint("Placeholder coalesce failed: " + std::to_string(GetLastError()));
                ok = false;
                // Each isolated placeholder can still be released separately.
                VirtualFree(address[i], 0, MEM_RELEASE);
                VirtualFree(static_cast<unsigned char*>(address[i]) + page_size, 0, MEM_RELEASE);
            } else if (!VirtualFree(address[i], 0, MEM_RELEASE)) {
                checkpoint("Placeholder release failed: " + std::to_string(GetLastError()));
                ok = false;
            }
        }
    }
    if (section) CloseHandle(section);
    checkpoint(ok ? "Guest fixed mapping: PASS" : "Guest fixed mapping: FAILED");
    return ok;
}

static bool test_loader_low_map() {
    checkpoint("Loader low-address allocator: START");
    auto* image = static_cast<unsigned char*>(tlou_uwp_low_map(16384, 3));
    auto* stack = static_cast<unsigned char*>(tlou_uwp_low_map(32768, 3));
    const uintptr_t a = reinterpret_cast<uintptr_t>(image);
    const uintptr_t b = reinterpret_cast<uintptr_t>(stack);
    bool ok = image && stack && a >= 0x0800000000ULL &&
        b < 0x1000000000ULL && (a % 65536 == 0) && (b % 65536 == 0) &&
        b >= a + 16384 + 65536;
    if (ok) {
        image[0] = 0x42; image[16383] = 0x43;
        stack[0] = 0x55; stack[32767] = 0x56;
        MEMORY_BASIC_INFORMATION gap{};
        ok = image[0] == 0x42 && image[16383] == 0x43 &&
            stack[0] == 0x55 && stack[32767] == 0x56 &&
            VirtualQuery(image + 16384, &gap, sizeof(gap)) && gap.State == MEM_FREE;
    }
    if (image && !VirtualFree(image, 0, MEM_RELEASE)) ok = false;
    if (stack && !VirtualFree(stack, 0, MEM_RELEASE)) ok = false;
    if (tlou_uwp_low_map(0, 3) || tlou_uwp_low_map(16384, 7)) ok = false;
    checkpoint(ok ? "Loader low-address allocator: PASS" : "Loader low-address allocator: FAILED");
    return ok;
}

extern "C" int tlou_temp0_mount(const wchar_t*);
void inspect_game_image(const std::wstring&, void (*)(const std::string&));

static void run_diagnostics() {
    checkpoint("Worker: START");
    try {
        init_apartment(apartment_type::multi_threaded);
        checkpoint("Worker: apartment initialized");
        try {
            const auto local = winrt::Windows::Storage::ApplicationData::Current().LocalFolder();
            try {
                const auto scratch = winrt::Windows::Storage::ApplicationData::Current().TemporaryFolder();
                const auto temp = scratch.CreateFolderAsync(L"tlou-temp0",
                    winrt::Windows::Storage::CreationCollisionOption::OpenIfExists).get();
                const int err = tlou_temp0_mount(temp.Path().c_str());
                if (err) checkpoint("Guest /temp0 unavailable, host errno " + std::to_string(err));
                else checkpoint("Guest /temp0 mounted separately in TemporaryFolder/tlou-temp0");
            } catch (const winrt::hresult_error&) {
                checkpoint("Guest /temp0 unavailable, temporary folder creation failed");
            }
            inspect_game_image(std::wstring(local.Path().c_str()) + L"\\boot-linked.bin",
                               [](const std::string& message) { checkpoint(message); });
        } catch (const std::exception& e) {
            checkpoint(std::string("Game image: FAILED: ") + e.what());
        }
        checkpoint("Memory query: START");
        uint64_t memory_used = 0, memory_limit = 0;
        if (tlou_uwp_memory_snapshot(&memory_used, &memory_limit)) {
            checkpoint("Memory limit MiB: " + std::to_string(memory_limit >> 20));
            checkpoint("Memory used MiB: " + std::to_string(memory_used >> 20));
        } else {
            checkpoint("Memory snapshot: FAILED");
        }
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
        const bool guest_mapping = test_guest_mapping();
        const bool loader_mapping = test_loader_low_map();
        checkpoint("Original region lock: START");
        const int region_lock = tlou_probe_region_lock();
        checkpoint(region_lock == 0 ? "Original region lock: PASS" : "Original region lock: FAILED stage " + std::to_string(region_lock));
        checkpoint("Original TLOU memory backend: START");
        const int memory_test = tlou_memory_selftest([](const char* text) { checkpoint(text); });
        checkpoint(memory_test == 0 ? "Original TLOU memory backend: PASS" : "Original TLOU memory backend: FAILED stage " + std::to_string(memory_test));
        checkpoint("Original loader boot header: START");
        const int boot_header = tlou_boot_header_selftest();
        checkpoint(boot_header == 0 ? "Original loader boot header: PASS" : "Original loader boot header: FAILED stage " + std::to_string(boot_header));
        checkpoint("Prepared-image segments and relocations: START");
        const int boot_image = tlou_boot_image_selftest();
        checkpoint(boot_image == 0 ? "Prepared-image segments, relocations and native entry: PASS" : "Prepared-image loader: FAILED stage " + std::to_string(boot_image));
        checkpoint("Prepared-image linked module and runtime imports: START");
        const int boot_linked = tlou_boot_linked_selftest();
        checkpoint(boot_linked == 0 ? "Linked module and real memory import: PASS" : "Linked module/import loader: FAILED stage " + std::to_string(boot_linked));
        checkpoint("Original red-zone table and executable stub: START");
        const int red_zone_test = tlou_red_zone_selftest();
        checkpoint(red_zone_test == 0 ? "Original red-zone patch and executable stub: PASS" : "Red-zone loader: FAILED stage " + std::to_string(red_zone_test));
        checkpoint("Original guest TCB and TLS on host threads: START");
        const int tls_test=tlou_guest_tls_selftest();
        checkpoint(tls_test == 0 ? "Guest static and linked TLS across host threads: PASS" : "Guest TLS: FAILED stage " + std::to_string(tls_test));
        checkpoint("Original guest thread create/join/exit: START");
        const int thread_test=tlou_runtime_thread_selftest();
        checkpoint(thread_test == 0 ? "Guest thread create/join/exit, once and key cleanup: PASS" : "Original guest thread runtime: FAILED stage " + std::to_string(thread_test));
#ifdef TLOU_ORIGINAL_GCN
        checkpoint("Original TLOU GCN decoder, CFG and IR: START");
        const int gcn_test=tlou_original_gcn_selftest();
        checkpoint(gcn_test==0 ? "Original TLOU GCN decoder, CFG and IR: PASS" : "Original GCN frontend: FAILED stage "+std::to_string(gcn_test));
#else
        const int gcn_test=0;
#endif
        checkpoint(gcn_test==0 && SUCCEEDED(hr) && executable && cpu == 0 && abi == 0 && guest_mapping && loader_mapping && region_lock == 0 && memory_limit != 0 && memory_test == 0 && boot_header == 0 && boot_image == 0 && boot_linked == 0 && red_zone_test == 0 && tls_test == 0 && thread_test == 0 ? "Diagnostics: PASS" : "Diagnostics: FAILED");
#ifdef TLOU_DOZEN_PROBE
        checkpoint("Optional Dozen driver diagnostic: START");
        auto core_window=presentation_window.get();
        const auto folder=winrt::Windows::Storage::ApplicationData::Current().LocalFolder();
        const std::wstring cache_path=std::wstring(folder.Path().c_str())+L"\\tlou-probe-pso-v1.bin";
        const int dozen=tlou_dozen_probe(reinterpret_cast<IUnknown*>(winrt::get_abi(core_window)),cache_path.c_str(),[](const char* text) { checkpoint(text); });
        checkpoint(dozen==0 ? "Dozen initialization: PASS" :
            dozen==1 ? "Dozen initialization: FAILED (packaged driver absent or unloadable)" :
            "Dozen initialization: FAILED stage " + std::to_string(dozen));
#endif
#if defined(TLOU_ORIGINAL_DEVICE_PROBE) && defined(TLOU_DOZEN_PROBE)
        if(dozen==0) {
            const int original=tlou_renderer_device_selftest([](const char* text){checkpoint(text);});
            checkpoint(original==0?"Original renderer device integration: PASS":
                "Original renderer device integration: FAILED stage "+std::to_string(original));
        } else checkpoint("Original renderer device integration: SKIPPED (regression failed)");
#endif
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
#ifdef TLOU_DOZEN_PROBE
        presentation_window=winrt::agile_ref(value);
#endif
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
        checkpoint("TLOU Xbox diagnostic: startup checkpoints v82 (prepared game image diagnostic)", true);
    } catch (hresult_error const& e) {
        OutputDebugStringW(e.message().c_str());
    }
    CoreApplication::Run(make<ProbeSource>());
    return 0;
}
