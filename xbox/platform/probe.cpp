// SPDX-License-Identifier: GPL-2.0-or-later
// Diagnostic host only: no game code is loaded.
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.System.Threading.h>
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <sstream>
using namespace winrt;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::UI::Core;
struct ProbeView : implements<ProbeView, IFrameworkView> {
    bool closed = false;
    CoreWindow window{nullptr};
    void Initialize(CoreApplicationView const& view) {
        view.Activated([](auto const&, auto const&) { CoreWindow::GetForCurrentThread().Activate(); });
    }
    void SetWindow(CoreWindow const& value) {
        window = value;
        window.Closed([this](auto const&, auto const&) { closed = true; });
    }
    void Load(hstring const&) {}
    void Run() {
        std::wostringstream report;
        report << L"TLOU Xbox diagnostic host (no game loaded)\n";
        try {
            report << L"Memory limit MiB: " << (winrt::Windows::System::MemoryManager::AppMemoryUsageLimit() >> 20) << L"\n";
            Microsoft::WRL::ComPtr<ID3D12Device> device;
            HRESULT hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(device.GetAddressOf()));
            report << L"D3D12CreateDevice: 0x" << std::hex << static_cast<unsigned>(hr) << L"\n";
        } catch (hresult_error const& e) {
            report << L"Probe exception: " << e.message().c_str() << L"\n";
        }
        auto text = report.str();
        OutputDebugStringW(text.c_str());
        try {
            // Synchronous wait on an MTA worker, not the UI thread.
            auto worker = winrt::Windows::System::Threading::ThreadPool::RunAsync([text](auto const&) {
                try {
                    auto folder = winrt::Windows::Storage::ApplicationData::Current().LocalFolder();
                    auto file = folder.CreateFileAsync(L"probe.log", winrt::Windows::Storage::CreationCollisionOption::ReplaceExisting).get();
                    winrt::Windows::Storage::FileIO::WriteTextAsync(file, hstring{text}).get();
                } catch (hresult_error const& e) { OutputDebugStringW(e.message().c_str()); }
            });
            (void)worker;
        } catch (hresult_error const& e) { OutputDebugStringW(e.message().c_str()); }
        while (!closed) window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessOneAndAllPending);
    }
    void Uninitialize() {}
};
struct ProbeSource : implements<ProbeSource, IFrameworkViewSource> {
    IFrameworkView CreateView() { return make<ProbeView>(); }
};
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    init_apartment(apartment_type::single_threaded);
    CoreApplication::Run(make<ProbeSource>());
    return 0;
}
