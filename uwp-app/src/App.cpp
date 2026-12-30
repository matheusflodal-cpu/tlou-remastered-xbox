// TLOU.Uwp: the launcher (drawn with Direct2D, driven by the controller) and the host of
// gow3-runtime.dll, which runs the game in this app's CoreWindow.
#include "pch.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include "Host.h"
#include "Stage.h"
#include "Receiver.h"
#include "Prepare.h"
#include "Textures.h"
#include "Files.h"

using namespace winrt;
using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::ApplicationModel::Activation;
using namespace winrt::Windows::ApplicationModel::Core;

using namespace winrt::Windows::Graphics::Display;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::UI::ViewManagement;
namespace fs = std::filesystem;

namespace {

// ICoreWindowInterop (corewindow.h), declared here: some SDK headers keep it desktop-only.
struct __declspec(uuid("45D64A29-A63E-4CB6-B498-5781D298CB4F")) ICoreWindowInteropLocal : ::IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_WindowHandle(HWND* hwnd) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_MessageHandled(unsigned char value) = 0;
};

// LocalState\app.log: every start, each step and what failed (Device Portal > File explorer).
std::mutex g_log_mutex;
fs::path LogFile() {
    static const fs::path file = [] {
        try {
            return fs::path(std::wstring(winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path())) /
                   L"app.log";
        } catch (...) {
            return fs::path();
        }
    }();
    return file;
}
void AppLog(const std::string& line) {
    OutputDebugStringA(("TLOU.Uwp: " + line + "\n").c_str());
    const fs::path file = LogFile();
    if (file.empty()) return;
    std::scoped_lock lock{g_log_mutex};
    std::ofstream out(file, std::ios::binary | std::ios::app);
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char stamp[32];
    sprintf_s(stamp, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    out << stamp << line << "\n";
}

constexpr wchar_t AppTitle[] = L"The Last of Us Remastered — UWP";
constexpr wchar_t AppBuild[] = L"0.3.84 (njb-base, D3D12 launcher)";

enum class Item { Play, Prepare, WifiReceive, Location, MotionBlur, ContactShadows, LightTextures, NewPaths, EarlyRoom, WholePipelines, KeepModels, CheaperDraws, ViewSlots, SplitFetch, CopyEngine, PagePool, Limit30, BackgroundShaders, DrawPipe, FrameStats, VulkanDriver, CheatItems, CheatTools, CheatDevMenu, Exit, Count };

// Which system DLLs and functions the packaged DLLs want and this system does not have. Windows only
// says 126 or 127 for the whole chain; this names every one of them in app.log.
int LogMissingImports(const fs::path& folder) {
    using LoadFn = HMODULE(WINAPI*)(LPCWSTR, HANDLE, DWORD);
    const HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    const auto load = base ? reinterpret_cast<LoadFn>(GetProcAddress(base, "LoadLibraryExW")) : nullptr;
    if (!load) {
        AppLog("imports: LoadLibraryExW is not available");
        return -1;
    }
    std::error_code ignored;
    int missing = 0;
    for (const auto& entry : fs::directory_iterator(folder, ignored)) {
        if (_wcsicmp(entry.path().extension().c_str(), L".dll") != 0) continue;
        const std::string owner = tlou::Utf8(entry.path().filename().wstring());
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto read = [&](size_t at, size_t size) -> uint64_t {
            uint64_t value = 0;
            if (at <= b.size() && size <= b.size() - at) memcpy(&value, b.data() + at, size);
            return value;
        };
        auto text = [&](size_t at) { return at < b.size() ? std::string(b.c_str() + at) : std::string(); };
        const size_t pe = size_t(read(0x3c, 4));
        if (read(pe, 4) != 0x4550 || read(pe + 24, 2) != 0x20b) continue; // PE32+
        const size_t sections = pe + 24 + size_t(read(pe + 20, 2)), count = size_t(read(pe + 6, 2));
        auto offset = [&](uint64_t rva) -> size_t {
            for (size_t i = 0; i < count; ++i) {
                const size_t s = sections + i * 40;
                const uint64_t start = read(s + 12, 4), size = read(s + 16, 4);
                if (rva >= start && rva < start + size) return size_t(rva - start + read(s + 20, 4));
            }
            return b.size();
        };
        const uint64_t imports = read(pe + 24 + 112 + 8, 4);
        if (!imports) continue;
        for (size_t d = offset(imports); read(d + 12, 4) != 0; d += 20) {
            const std::string name = text(offset(read(d + 12, 4)));
            const std::wstring wide = tlou::Wide(name);
            if (fs::exists(folder / wide, ignored)) continue; // packaged: checked on its own
            const HMODULE module = load(wide.c_str(), nullptr, 0x00000800 /* LOAD_LIBRARY_SEARCH_SYSTEM32 */);
            if (!module) {
                ++missing;
                AppLog("imports: " + owner + " needs " + name + ": not on this system (error " +
                       std::to_string(GetLastError()) + ")");
            }
            const uint64_t names = read(d, 4) ? read(d, 4) : read(d + 16, 4);
            std::string absent;
            for (size_t t = offset(names); const uint64_t thunk = read(t, 8); t += 8) {
                const bool ordinal = thunk >> 63;
                const std::string symbol = ordinal ? "#" + std::to_string(thunk & 0xffff) : text(offset(thunk) + 2);
                const char* query = ordinal ? reinterpret_cast<const char*>(uintptr_t(thunk & 0xffff)) : symbol.c_str();
                if (!module || !GetProcAddress(module, query)) absent += " " + symbol;
            }
            if (!absent.empty()) {
                if (module) ++missing;
                AppLog("imports: " + owner + " <- " + name + ", missing functions:" + absent);
            }
        }
    }
    AppLog("imports: " + std::to_string(missing) + " problem(s) in the packaged DLLs");
    return missing;
}

// An address as module+offset, for the symbols of the same build.
std::string Where(const void* address) {
    using HandleFn = BOOL(WINAPI*)(DWORD, LPCWSTR, HMODULE*);
    using NameFn = DWORD(WINAPI*)(HMODULE, LPWSTR, DWORD);
    static const HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    static const auto handle = reinterpret_cast<HandleFn>(GetProcAddress(base, "GetModuleHandleExW"));
    static const auto name = reinterpret_cast<NameFn>(GetProcAddress(base, "GetModuleFileNameW"));
    char text[320];
    HMODULE module = nullptr;
    wchar_t path[260] = L"?";
    if (handle && name && handle(6 /* from address, no reference */, static_cast<LPCWSTR>(address), &module) && module) {
        name(module, path, 260);
        const wchar_t* file = wcsrchr(path, L'\\');
        sprintf_s(text, "%ls+0x%llx", file ? file + 1 : path,
                  static_cast<unsigned long long>(uintptr_t(address) - uintptr_t(module)));
    } else {
        sprintf_s(text, "%p", address);
    }
    return text;
}

// Every exception while a DLL loads: Windows only reports 1114 for the whole load.
std::atomic<int> g_load_exceptions{0};
LONG CALLBACK LoadException(EXCEPTION_POINTERS* info) {
    const auto* r = info->ExceptionRecord;
    // Debug messages travel as exceptions too, AppLog's own among them.
    if (r->ExceptionCode == 0x40010006 || r->ExceptionCode == 0x4001000A || r->ExceptionCode == 0x406D1388)
        return EXCEPTION_CONTINUE_SEARCH;
    if (++g_load_exceptions > 12) return EXCEPTION_CONTINUE_SEARCH;
    char code[96];
    sprintf_s(code, "load: exception 0x%08lX (%llx %llx) at ", r->ExceptionCode,
              static_cast<unsigned long long>(r->NumberParameters > 0 ? r->ExceptionInformation[0] : 0),
              static_cast<unsigned long long>(r->NumberParameters > 1 ? r->ExceptionInformation[1] : 0));
    std::string line = code + Where(r->ExceptionAddress) + ", from";
    void* frames[24];
    using CaptureFn = USHORT(WINAPI*)(ULONG, ULONG, void**, ULONG*);
    static const auto capture =
        reinterpret_cast<CaptureFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlCaptureStackBackTrace"));
    const USHORT count = capture ? capture(0, 24, frames, nullptr) : 0;
    for (USHORT i = 0; i < count; ++i) line += " " + Where(frames[i]);
    AppLog(line);
    return EXCEPTION_CONTINUE_SEARCH;
}

// What occupies the game's fixed addresses.
void LogGuestRange(const char* when) {
    const uintptr_t first = 0x1000000000, end = 0xfc00000000;
    int used = 0;
    for (uintptr_t at = first; at < end;) {
        MEMORY_BASIC_INFORMATION m{};
        if (!VirtualQuery(reinterpret_cast<void*>(at), &m, sizeof(m))) break;
        const uintptr_t next = uintptr_t(m.BaseAddress) + m.RegionSize;
        if (m.State != MEM_FREE && ++used <= 24) {
            char line[256];
            sprintf_s(line, "address range %s: %llx+%llx allocation %llx state %lx type %lx protect %lx ", when,
                      static_cast<unsigned long long>(uintptr_t(m.BaseAddress)), static_cast<unsigned long long>(m.RegionSize),
                      static_cast<unsigned long long>(uintptr_t(m.AllocationBase)), m.State, m.Type, m.Protect);
            AppLog(line + (m.Type == MEM_IMAGE ? Where(m.BaseAddress) : std::string()));
        }
        if (next <= at) break;
        at = next;
    }
    AppLog(std::string("address range ") + when + ": " + std::to_string(used) + " occupied region(s)");
}

// One controller button press per edge, with auto-repeat for the d-pad.
struct PadNav {
    uint32_t last = 0;
    std::chrono::steady_clock::time_point repeat_at{};
    uint32_t Pressed(uint32_t buttons) {
        constexpr uint32_t Repeating = GOW3_UWP_PAD_DPAD_UP | GOW3_UWP_PAD_DPAD_DOWN |
                                       GOW3_UWP_PAD_DPAD_LEFT | GOW3_UWP_PAD_DPAD_RIGHT;
        const auto now = std::chrono::steady_clock::now();
        uint32_t pressed = buttons & ~last;
        if (buttons & last & Repeating) {
            if (now >= repeat_at) {
                pressed |= buttons & last & Repeating;
                repeat_at = now + std::chrono::milliseconds(120);
            }
        } else if (pressed) {
            repeat_at = now + std::chrono::milliseconds(400);
        }
        last = buttons;
        return pressed;
    }
};

std::string Hex(HRESULT hr) {
    char text[16];
    sprintf_s(text, "0x%08lX", static_cast<unsigned long>(hr));
    return text;
}

// Direct2D draws in software into a bitmap in memory; Direct3D 12 copies it to the CoreWindow's swap
// chain. The earlier Direct3D 11 swap chain left a Series S black without any error in app.log.
class Launcher {
public:
    static constexpr UINT Width = 1920, Height = 1080, Buffers = 2;

    bool Create(const CoreWindow& window) {
        Destroy();
        if (CreateCanvas() && CreateDisplay(window)) return true;
        Destroy();
        return false;
    }

    void Destroy() {
        if (queue && fence) WaitForGpu();
        text_brush.Reset(); dim_brush.Reset(); accent_brush.Reset(); warn_brush.Reset(); panel_brush.Reset();
        title_font.Reset(); item_font.Reset(); small_font.Reset(); dwrite.Reset();
        d2d.Reset(); bitmap.Reset(); d2d_factory.Reset();
        list.Reset(); allocator.Reset(); upload.Reset();
        for (auto& buffer : back) buffer.Reset();
        swap_chain.Reset(); fence.Reset(); queue.Reset(); device.Reset();
        if (fence_event) CloseHandle(fence_event);
        fence_event = nullptr;
        fence_value = 0;
        frames = 0;
    }

    bool Valid() const { return swap_chain != nullptr; }
    uint64_t Frames() const { return frames; }
    std::string LastResults() const {
        return "draw " + Hex(last_draw) + ", present " + Hex(last_present) + ", device " +
               Hex(device ? device->GetDeviceRemovedReason() : E_POINTER);
    }

    struct View {
        int selected = 0;
        std::vector<std::pair<std::wstring, std::wstring>> items; // label, value
        std::vector<std::wstring> info;                           // right panel
        std::vector<std::wstring> log;                            // bottom panel
        std::wstring status;
        bool status_warn = false;
    };

    void Draw(const View& view) {
        if (!d2d || !swap_chain) return;
        d2d->BeginDraw();
        d2d->Clear(D2D1::ColorF(0.09f, 0.15f, 0.20f)); // not black: a black TV means no picture arrived
        const D2D1_SIZE_F size = d2d->GetSize();
        const float margin = size.width * 0.06f, top = size.height * 0.07f;
        Text(AppTitle, title_font.Get(), text_brush.Get(), margin, top, size.width - 2 * margin, 70);
        d2d->FillRectangle(D2D1::RectF(margin, top + 72, margin + 220, top + 76), accent_brush.Get());

        const float list_w = size.width * 0.46f;
        float y = top + 110;
        // Every line stays on the screen, with room for the status below.
        const float row = std::clamp((size.height - y - 70) / float(std::max<size_t>(view.items.size(), 1)), 30.0f, 48.0f);
        for (size_t i = 0; i < view.items.size(); ++i) {
            const bool on = int(i) == view.selected;
            if (on) {
                d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(margin - 14, y - 4, margin + list_w, y + row - 6), 8, 8),
                                          accent_brush.Get());
            }
            Text(view.items[i].first, item_font.Get(), text_brush.Get(), margin, y, list_w * 0.62f, row);
            Text(view.items[i].second, item_font.Get(), on ? text_brush.Get() : dim_brush.Get(),
                 margin + list_w * 0.62f, y, list_w * 0.38f - 10, row);
            y += row;
        }
        const float px = margin + list_w + 40, pw = size.width - px - margin;
        d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, top + 106, px + pw, y), 10, 10), panel_brush.Get());
        float iy = top + 122;
        for (const auto& line : view.info) {
            Text(line, small_font.Get(), dim_brush.Get(), px + 18, iy, pw - 36, 24);
            iy += 26;
        }
        if (!view.status.empty()) {
            Text(view.status, item_font.Get(), view.status_warn ? warn_brush.Get() : accent_brush.Get(), margin, y + 16,
                 size.width - 2 * margin, 40);
        }
        float ly = y + 70;
        for (const auto& line : view.log) {
            if (ly > size.height - 40) break;
            Text(line, small_font.Get(), dim_brush.Get(), margin, ly, size.width - 2 * margin, 22);
            ly += 22;
        }
        Text(L"A  select / change      ← →  change      Menu  play", small_font.Get(), dim_brush.Get(), margin,
             size.height - 34, size.width - 2 * margin, 24);
        last_draw = d2d->EndDraw();
        Show();
        ++frames;
    }

private:
    static bool Check(HRESULT hr, const char* step) {
        if (SUCCEEDED(hr)) return true;
        AppLog(std::string("launcher: ") + step + " failed, " + Hex(hr));
        return false;
    }

    bool CreateCanvas() {
        // CLSID_WICImagingFactory, spelled out so no extra import library is needed.
        static const GUID WicFactoryClass = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
        ComPtr<IWICImagingFactory> wic;
        if (!Check(CoCreateInstance(WicFactoryClass, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                                    reinterpret_cast<void**>(wic.GetAddressOf())), "WIC factory")) return false;
        static const GUID Pbgra = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10}};
        if (!Check(wic->CreateBitmap(Width, Height, Pbgra, WICBitmapCacheOnLoad, &bitmap), "WIC bitmap")) return false;
        D2D1_FACTORY_OPTIONS options{};
        if (!Check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &options,
                                     reinterpret_cast<void**>(d2d_factory.GetAddressOf())), "Direct2D factory")) return false;
        const auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        if (!Check(d2d_factory->CreateWicBitmapRenderTarget(bitmap.Get(), props, &d2d), "Direct2D target")) return false;
        d2d->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        if (!Check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())), "DirectWrite")) return false;
        auto font = [&](const wchar_t* family, DWRITE_FONT_WEIGHT weight, float size, ComPtr<IDWriteTextFormat>& out) {
            return Check(dwrite->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                  DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &out), "font");
        };
        if (!font(L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 46.0f, title_font) ||
            !font(L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL, 24.0f, item_font) ||
            !font(L"Consolas", DWRITE_FONT_WEIGHT_NORMAL, 17.0f, small_font)) return false;
        auto brush = [&](D2D1_COLOR_F color, ComPtr<ID2D1SolidColorBrush>& out) {
            return Check(d2d->CreateSolidColorBrush(color, &out), "brush");
        };
        return brush(D2D1::ColorF(0.92f, 0.94f, 0.90f), text_brush) && brush(D2D1::ColorF(0.65f, 0.71f, 0.70f), dim_brush) &&
               brush(D2D1::ColorF(0.33f, 0.62f, 0.38f), accent_brush) && brush(D2D1::ColorF(0.95f, 0.50f, 0.38f), warn_brush) &&
               brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.07f), panel_brush);
    }

    bool CreateDisplay(const CoreWindow& window) {
        if (!Check(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)), "D3D12CreateDevice")) return false;
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (!Check(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)), "command queue") ||
            !Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence") ||
            !Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "command allocator") ||
            !Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                             IID_PPV_ARGS(&list)), "command list") ||
            !Check(list->Close(), "command list close")) return false;
        fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fence_event) return Check(HRESULT_FROM_WIN32(GetLastError()), "fence event");

        ComPtr<IDXGIFactory4> factory;
        if (!Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "DXGI factory")) return false;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = Width;
        desc.Height = Height;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = Buffers;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Scaling = DXGI_SCALING_STRETCH;
        ComPtr<IDXGISwapChain1> chain;
        if (!Check(factory->CreateSwapChainForCoreWindow(queue.Get(), winrt::get_unknown(window), &desc, nullptr, &chain),
                   "CreateSwapChainForCoreWindow")) return false;
        ComPtr<IDXGISwapChain3> chain3;
        if (!Check(chain.As(&chain3), "IDXGISwapChain3")) return false;
        for (UINT i = 0; i < Buffers; ++i) {
            if (!Check(chain3->GetBuffer(i, IID_PPV_ARGS(&back[i])), "back buffer")) return false;
        }

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = UINT64(Pitch) * Height;
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (!Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   nullptr, IID_PPV_ARGS(&upload)), "upload buffer")) return false;
        swap_chain = chain3;
        return true;
    }

    bool WaitForGpu() {
        const UINT64 value = ++fence_value;
        if (FAILED(queue->Signal(fence.Get(), value))) return false;
        if (fence->GetCompletedValue() >= value) return true;
        if (FAILED(fence->SetEventOnCompletion(value, fence_event))) return false;
        return WaitForSingleObject(fence_event, 2000) == WAIT_OBJECT_0;
    }

    void Show() {
        last_present = CopyAndPresent();
    }

    HRESULT CopyAndPresent() {
        {
            const WICRect all{0, 0, INT(Width), INT(Height)};
            ComPtr<IWICBitmapLock> lock;
            HRESULT hr = bitmap->Lock(&all, WICBitmapLockRead, &lock);
            if (FAILED(hr)) return hr;
            UINT stride = 0, bytes = 0;
            BYTE* pixels = nullptr;
            if (FAILED(hr = lock->GetStride(&stride)) || FAILED(hr = lock->GetDataPointer(&bytes, &pixels))) return hr;
            const D3D12_RANGE nothing{0, 0};
            void* mapped = nullptr;
            if (FAILED(hr = upload->Map(0, &nothing, &mapped))) return hr;
            for (UINT y = 0; y < Height; ++y) {
                const auto* from = reinterpret_cast<const uint32_t*>(pixels + size_t(y) * stride);
                auto* to = reinterpret_cast<uint32_t*>(static_cast<BYTE*>(mapped) + size_t(y) * Pitch);
                for (UINT x = 0; x < Width; ++x) { // BGRA to RGBA, opaque
                    const uint32_t c = from[x];
                    to[x] = 0xff000000u | (c & 0x0000ff00u) | ((c >> 16) & 0xffu) | ((c & 0xffu) << 16);
                }
            }
            upload->Unmap(0, nullptr);
        }
        HRESULT hr = allocator->Reset();
        if (FAILED(hr) || FAILED(hr = list->Reset(allocator.Get(), nullptr))) return hr;
        ID3D12Resource* const target = back[swap_chain->GetCurrentBackBufferIndex()].Get();
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = target;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        list->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = target;
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.pResource = upload.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, Width, Height, 1, Pitch};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
        if (FAILED(hr = list->Close())) return hr;
        ID3D12CommandList* const lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        hr = swap_chain->Present(1, 0);
        // One upload buffer and one allocator: the GPU has to be done before the next frame.
        if (!WaitForGpu() && SUCCEEDED(hr)) hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        return hr;
    }

    void Text(const std::wstring& text, IDWriteTextFormat* font, ID2D1Brush* brush, float x, float y, float w, float h) {
        d2d->DrawText(text.c_str(), UINT32(text.size()), font, D2D1::RectF(x, y, x + w, y + h), brush,
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    static constexpr UINT Pitch = (Width * 4 + 255) & ~255u;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> upload, back[Buffers];
    ComPtr<IDXGISwapChain3> swap_chain;
    HANDLE fence_event = nullptr;
    UINT64 fence_value = 0;
    uint64_t frames = 0;
    HRESULT last_draw = S_OK, last_present = S_OK;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1Factory> d2d_factory;
    ComPtr<ID2D1RenderTarget> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDWriteTextFormat> title_font, item_font, small_font;
    ComPtr<ID2D1SolidColorBrush> text_brush, dim_brush, accent_brush, warn_brush, panel_brush;
};

struct App : implements<App, IFrameworkViewSource, IFrameworkView> {
    IFrameworkView CreateView() { return *this; }

    void Initialize(const CoreApplicationView& view) {
        view.Activated([](const auto&, const IActivatedEventArgs&) { CoreWindow::GetForCurrentThread().Activate(); });
        // What the console does with the app, for the log: a game left paused was gone (28 Dec 2026).
        CoreApplication::Suspending([](const auto&, const auto&) { AppLog("console: the app is being suspended"); });
        CoreApplication::Resuming([](const auto&, const auto&) { AppLog("console: the app goes on"); });
        CoreApplication::EnteredBackground([](const auto&, const auto&) { AppLog("console: the app is in the background"); });
        CoreApplication::LeavingBackground([](const auto&, const auto&) { AppLog("console: the app is in the foreground"); });
        // The whole TV, in real pixels (Xbox scales apps to 1080p and keeps a TV-safe margin otherwise).
        try {
            ApplicationViewScaling::TrySetDisableLayoutScaling(true);
        } catch (...) {
        }
    }

    void SetWindow(const CoreWindow& window) {
        core_window = window;
        try {
            ApplicationView::GetForCurrentView().SetDesiredBoundsMode(ApplicationViewBoundsMode::UseCoreWindow);
        } catch (...) {
        }
        window.KeyDown([this](const auto&, const KeyEventArgs& e) {
            if (game_started) input->PushKey(e.VirtualKey(), true);
            else pending_keys.push_back(e.VirtualKey());
            e.Handled(true);
        });
        window.KeyUp([this](const auto&, const KeyEventArgs& e) {
            if (game_started) input->PushKey(e.VirtualKey(), false);
            e.Handled(true);
        });
        window.SizeChanged([this](const auto&, const WindowSizeChangedEventArgs&) { UpdateSize(); });
        window.VisibilityChanged([this](const auto&, const VisibilityChangedEventArgs& e) {
            state.visible = e.Visible();
            AppLog(e.Visible() ? "window: visible" : "window: hidden");
        });
        window.Activated([this](const auto&, const WindowActivatedEventArgs& e) {
            state.focused = e.WindowActivationState() != CoreWindowActivationState::Deactivated;
            AppLog(state.focused ? "window: in front" : "window: something else is in front");
        });
        window.Closed([this](const auto&, const auto&) {
            state.closed = true;
            closing = true;
        });
        // B on the controller is the system's Back: the game uses B, so it never leaves the app.
        winrt::Windows::UI::Core::SystemNavigationManager::GetForCurrentView().BackRequested(
            [](const auto&, const BackRequestedEventArgs& e) { e.Handled(true); });

        state.core_window = winrt::get_abi(window);
        if (auto unknown = winrt::get_unknown(window)) {
            ComPtr<ICoreWindowInteropLocal> interop;
            if (SUCCEEDED(unknown->QueryInterface(IID_PPV_ARGS(&interop)))) {
                HWND hwnd = nullptr;
                if (SUCCEEDED(interop->get_WindowHandle(&hwnd))) state.hwnd = hwnd;
            }
        }
        try {
            const auto display = DisplayInformation::GetForCurrentView();
            state.display_width = int32_t(display.ScreenWidthInRawPixels());
            state.display_height = int32_t(display.ScreenHeightInRawPixels());
        } catch (...) {
        }
        try {
            const auto hdmi = winrt::Windows::Graphics::Display::Core::HdmiDisplayInformation::GetForCurrentView();
            if (hdmi) state.refresh_rate = float(hdmi.GetCurrentDisplayMode().RefreshRate());
        } catch (...) {
        }
        UpdateSize();
    }

    void Load(const hstring&) {}

    void Uninitialize() {}

    void Run() {
        // Show the window at once (the system shows it only after Activate, and Activated is
        // delivered by ProcessEvents): before this, the TV keeps the splash screen whatever happens.
        try {
            core_window.Activate();
            core_window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
        } catch (...) {
        }
        std::wstring failure;
        try {
            RunLauncher();
            return;
        } catch (const winrt::hresult_error& e) {
            failure = std::wstring(e.message());
        } catch (const std::exception& e) {
            failure = tlou::Wide(e.what());
        } catch (...) {
            failure = L"unknown error";
        }
        // Stay on the TV with the reason instead of closing.
        AppLog("launcher stopped: " + tlou::Utf8(failure));
        Launcher::View view;
        view.status = L"The launcher stopped at \u201c" + startup_step + L"\u201d: " + failure;
        view.status_warn = true;
        view.info.push_back(L"Hold View + Menu for 3 seconds to quit.");
        view.info.push_back(L"Please send a photo of this screen.");
        while (!closing) {
            try {
                core_window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
            } catch (...) {
            }
            QuitComboCheck();
            if (launcher.Valid()) launcher.Draw(view);
            else std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }

    // The game needs fixed addresses (64 GiB to 1008 GiB). Held here from the start, before Direct3D and
    // its driver can put anything there, and handed to the runtime when it loads. (Loading the runtime
    // itself this early failed with error 1114 on a Series S.)
    static constexpr uintptr_t GuestFirst = 0x1000000000, GuestEnd = 0xfc00000000;
    // Windows puts this process's own stacks at a random place inside the range on the console, so it is
    // the free part below them that is held.
    void HoldGuestRange() {
        uintptr_t end = GuestFirst;
        while (end < GuestEnd) {
            MEMORY_BASIC_INFORMATION m{};
            if (!VirtualQuery(reinterpret_cast<void*>(end), &m, sizeof(m)) || m.State != MEM_FREE) break;
            end = std::min(uintptr_t(m.BaseAddress) + m.RegionSize, GuestEnd);
        }
        end &= ~uintptr_t(0xffff);
        if (end > GuestFirst)
            guest_range = VirtualAlloc2FromApp(GetCurrentProcess(), reinterpret_cast<void*>(GuestFirst), end - GuestFirst,
                                               MEM_RESERVE, PAGE_NOACCESS, nullptr, 0);
        char text[96];
        sprintf_s(text, "address range: %s up to %llx", guest_range ? "held" : "not held,", static_cast<unsigned long long>(end));
        AppLog(text);
    }
    void HandOverGuestRange() {
        const auto reserve = reinterpret_cast<gow3_uwp_reserve_fn>(GetProcAddress(runtime, "gow3_uwp_reserve"));
        char text[256] = "";
        if (guest_range) VirtualFree(guest_range, 0, MEM_RELEASE);
        guest_range = nullptr;
        const int32_t error = reserve ? reserve(text, sizeof(text)) : -1;
        AppLog(std::string("address range: ") + (error ? "too small, " : "reserved by the runtime, ") + text);
        if (error) LogGuestRange("at play");
    }

    // The runtime reads some settings while it loads (the PC version starts with them set), through the C
    // runtime's own copy of the environment. The app shares that C runtime, but its headers hide _putenv_s.
    void SetEnvironmentBeforeLoad() {
        using PutEnv = int(__cdecl*)(const char*, const char*);
        const HMODULE crt = GetModuleHandleW(L"ucrtbase.dll");
        const auto put = crt ? reinterpret_cast<PutEnv>(GetProcAddress(crt, "_putenv_s")) : nullptr;
        if (!put) AppLog("play: the C runtime's _putenv_s was not found");
        for (const auto& [name, value] : launch.env) {
            if (put) put(name.c_str(), value.c_str());
            SetEnvironmentVariableW(tlou::Wide(name).c_str(), tlou::Wide(value).c_str());
        }
    }

    // A startup step: on the TV and in app.log before it runs, so a stall shows where it is.
    void StartupStep(const std::wstring& name) {
        startup_step = name;
        AppLog("startup: " + tlou::Utf8(name));
        try {
            core_window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
        } catch (...) {
        }
        if (!launcher.Valid()) return;
        Launcher::View view;
        view.status = L"Starting: " + name + L"\u2026";
        view.info.push_back(std::wstring(L"Build ") + AppBuild);
        view.info.push_back(L"If this stays here, hold View + Menu for 3 seconds to quit");
        view.info.push_back(L"and send a photo of this screen.");
        if (!LogFile().empty()) view.info.push_back(L"Log: " + LogFile().wstring());
        launcher.Draw(view);
    }

    void RunLauncher() {
        AppLog(std::string("start, build ") + tlou::Utf8(AppBuild));
        HoldGuestRange();
        // Something on the TV first: every later step is shown before it runs.
        startup_step = L"Direct3D";
        if (launcher.Create(core_window)) AppLog("first frame ready");
        else AppLog("launcher: Direct3D failed at start");
        StartupStep(L"app folders");
        local_state = fs::path(std::wstring(winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path()));
        install_dir = fs::path(std::wstring(Package::Current().InstalledLocation().Path()));
        user_dir = local_state / L"user";
        prepared_dir = local_state / L"prepared";
        std::error_code ignored;
        fs::create_directories(user_dir / L"cache" / L"mesa", ignored);
        fs::create_directories(local_state / L"TLOU", ignored);
        StartupStep(L"settings");
        settings = tlou::Settings::Load(local_state / L"launcher.json");
        StartupStep(L"controller");
        input = std::make_unique<tlou::Input>();
        StartupStep(L"Wi-Fi receiver");
        receiver = std::make_unique<tlou::Receiver>(local_state / L"TLOU");
        StartupStep(L"audio");
        audio = std::make_unique<tlou::Audio>();
        StartupStep(L"looking for the game on the drives");
        FindGame();
        StartupStep(L"last run's boot.log");
        AppLog("game folders found: " + std::to_string(roots.size()) +
               (stage.has_stage ? ", stage ready" : ", no stage"));
        LogFolders();
        // The game closes the app when it stops with an error: show how the last run ended.
        if (fs::exists(local_state / L"boot.log", ignored)) {
            for (const auto& line : tlou::TailLines(local_state / L"boot.log", 14)) log_tail.push_back(tlou::Wide(line));
            if (!log_tail.empty()) status = L"The last game run ended like this (boot.log):";
        }

        if (!launcher.Valid() && !launcher.Create(core_window)) status = L"Direct3D could not start the launcher (see app.log)";
        else AppLog("launcher drawn");
        const auto dispatcher = core_window.Dispatcher();
        while (!closing) {
            dispatcher.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
            if (game_started) {
                // The game owns the window now; events still have to be pumped on this thread.
                if (game_done) {
                    game_started = false;
                    AfterGame();
                    continue;
                }
                QuitComboCheck();
                LogGameMemory();
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
                continue;
            }
            QuitComboCheck();
            HandleInput();
            AutoPlay();
            CheckPrepare();
            CheckTextures();
            // Files arrived over Wi-Fi: look at the folders again (at most every 2 seconds).
            const auto now = std::chrono::steady_clock::now();
            if (now - last_scan > std::chrono::seconds(2) && receiver && receiver->TakeChanged()) {
                FindGame();
                last_scan = now;
            }
            if (!game_started && launcher.Valid()) {
                launcher.Draw(MakeView());
                LogFrame();
            }
            else std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }

private:
    // What the TV should be showing: the first frames, then every 10 seconds or so for a minute.
    void LogFrame() {
        const uint64_t n = ++menu_frames;
        if (n != 1 && n != 60 && !(n % 600 == 0 && n <= 3600)) return;
        gow3_uwp_gamepad pad{};
        int pads = 0;
        for (int i = 0; i < 4; ++i) pads += input && input->Gamepad(i, pad) ? 1 : 0;
        AppLog("menu frame " + std::to_string(n) + ": " + launcher.LastResults() + ", window " +
               std::to_string(state.width) + "x" + std::to_string(state.height) + ", visible " +
               std::to_string(int(state.visible)) + ", focused " + std::to_string(int(state.focused)) +
               ", controllers " + std::to_string(pads));
    }

    // LocalState\\autoplay.txt (tools/xbox-autotest): Play by itself a few seconds after the start.
    void AutoPlay() {
        if (auto_played) return;
        if (selected != 0) { // somebody is using the menu: Play is theirs to press
            auto_played = true;
            AppLog("autoplay.txt: the menu is in use, not pressed");
            return;
        }
        if (menu_frames < 300) return;
        auto_played = true;
        std::error_code ignored;
        if (!fs::exists(local_state / L"autoplay.txt", ignored)) return;
        AppLog("autoplay.txt: Play");
        Play();
    }

    static std::string ConsoleMemory() {
        MEMORYSTATUSEX status{sizeof(status)};
        if (!GlobalMemoryStatusEx(&status)) return {};
        return ", console: " + std::to_string(status.ullAvailPhys >> 20) + " MiB free, " +
               std::to_string(status.ullAvailPageFile >> 20) + " to commit";
    }

    void LogMemory(const std::string& when) {
        using winrt::Windows::System::MemoryManager;
        try {
            AppLog("memory " + when + ": " + std::to_string(MemoryManager::AppMemoryUsage() >> 20) + " of " +
                   std::to_string(MemoryManager::AppMemoryUsageLimit() >> 20) + " MiB" + ConsoleMemory());
        } catch (...) {
        }
    }

    // While the game runs: every second for the first 20, then every 10 seconds.
    void LogGameMemory() {
        const auto now = std::chrono::steady_clock::now();
        if (now < next_memory_log) return;
        next_memory_log = now + std::chrono::seconds(++memory_logs < 20 ? 1 : 10);
        if (memory_logs < 400) LogMemory("in game");
    }

    // The game opens its files with plain Windows calls, not the *FromApp ones the launcher uses.
    void LogFileAccess(const fs::path& file) {
        const HANDLE h = CreateFile2(file.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
        const DWORD error = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        AppLog("play: plain access to the game's files: " + (error ? "refused, error " + std::to_string(error) : std::string("OK")));
    }

    void LogFolders() {
        for (size_t i = 0; i < roots.size(); ++i) {
            const auto info = tlou::ReadStage(roots[i], prepared_dir);
            AppLog(std::string(int(i) == root_index ? "folder (in use): " : "folder: ") + tlou::Utf8(roots[i].wstring()) +
                   ", game " + (info.has_game ? "found" : "missing") + " " + info.game_sfo.app_ver + ", update " +
                   (info.has_update ? "found" : "missing") + " " + info.update_sfo.app_ver);
            for (const auto& problem : info.problems) AppLog("  problem: " + problem);
        }
    }

    // LB + RB + D-pad down for a second: what is drawn at the centre of the picture goes to
    // LocalState\user\probe.bin (gow3_pc, vk_pixel_probe.cpp).
    void ProbeComboCheck(std::chrono::steady_clock::time_point now) {
        constexpr uint32_t combo = GOW3_UWP_PAD_LEFT_SHOULDER | GOW3_UWP_PAD_RIGHT_SHOULDER | GOW3_UWP_PAD_DPAD_DOWN;
        gow3_uwp_gamepad pad{};
        bool held = false;
        for (int i = 0; i < 4; ++i) held = held || (input->Gamepad(i, pad) && (pad.buttons & combo) == combo);
        if (!held) {
            probe_since = {};
            probe_asked = false;
            return;
        }
        if (probe_since == std::chrono::steady_clock::time_point{}) probe_since = now;
        if (probe_asked || now - probe_since < std::chrono::seconds(1)) return;
        probe_asked = true;
        std::ofstream(user_dir / L"probe-now.txt") << "1";
        AppLog("picture probe asked for");
    }

    // View + Menu held for 3 seconds: leave the app, whatever the game is doing. The next start
    // shows the end of boot.log on the TV.
    void QuitComboCheck() {
        if (!input) return;
        gow3_uwp_gamepad pad{};
        bool held = false;
        for (int i = 0; i < 4; ++i) {
            if (input->Gamepad(i, pad) && (pad.buttons & GOW3_UWP_PAD_VIEW) && (pad.buttons & GOW3_UWP_PAD_MENU)) held = true;
        }
        const auto now = std::chrono::steady_clock::now();
        ProbeComboCheck(now);
        if (!held) {
            quit_since = {};
            return;
        }
        if (quit_since == std::chrono::steady_clock::time_point{}) quit_since = now;
        if (now - quit_since > std::chrono::seconds(3)) {
            AppLog("View + Menu held: quitting");
            Sleep(300); // boot.log's own thread writes its last lines
            TerminateProcess(GetCurrentProcess(), 0);
        }
    }

    // ---- Dozen (vulkan_dzn.dll from mesa-uwp) hands its swapchain to the app; Windows.UI.Composition
    // shows it in the CoreWindow (no XAML). Called on the game's render thread.
    static long __cdecl AttachSwapChainThunk(void* context, void* swapchain) {
        return static_cast<App*>(context)->AttachSwapChain(swapchain);
    }
    static void __cdecl DozenLog(void*, const char* message) {
        if (!message) return;
        // On a thread of its own: a line was written by the thread that hands the game's commands to the
        // console, and with the disk busy that one write held the whole game for four seconds.
        static std::mutex mutex;
        static std::condition_variable ready;
        static std::deque<std::string> lines;
        static std::once_flag started;
        std::call_once(started, [] {
            std::thread([] {
                for (;;) {
                    std::string line;
                    {
                        std::unique_lock lock(mutex);
                        ready.wait(lock, [] { return !lines.empty(); });
                        line = std::move(lines.front());
                        lines.pop_front();
                    }
                    AppLog(line);
                }
            }).detach();
        });
        {
            std::lock_guard lock(mutex);
            if (lines.size() < 1000) lines.push_back(std::string("dozen: ") + message);
        }
        ready.notify_one();
    }

    long AttachSwapChain(void* swapchain) {
        if (!swapchain) return E_POINTER;
        struct Attachment {
            winrt::com_ptr<::IUnknown> chain;
            HRESULT result = E_PENDING;
            HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        };
        auto attachment = std::make_shared<Attachment>();
        attachment->chain.copy_from(static_cast<::IUnknown*>(swapchain));
        auto work = [this, attachment] {
            try {
                if (!compositor) {
                    compositor = winrt::Windows::UI::Composition::Compositor();
                    target = compositor.CreateTargetForCurrentView();
                    visual = compositor.CreateSpriteVisual();
                    visual.RelativeSizeAdjustment({1.0f, 1.0f});
                    target.Root(visual);
                }
                auto interop = compositor.as<ABI::Windows::UI::Composition::ICompositorInterop>();
                winrt::com_ptr<ABI::Windows::UI::Composition::ICompositionSurface> surface;
                attachment->result = interop->CreateCompositionSurfaceForSwapChain(attachment->chain.get(), surface.put());
                if (SUCCEEDED(attachment->result)) {
                    auto brush = compositor.CreateSurfaceBrush(
                        surface.as<winrt::Windows::UI::Composition::ICompositionSurface>());
                    brush.Stretch(winrt::Windows::UI::Composition::CompositionStretch::Fill);
                    visual.Brush(brush);
                }
            } catch (const winrt::hresult_error& e) {
                attachment->result = e.code();
            }
            AppLog("dozen: swapchain attached, hr=" + std::to_string(attachment->result));
            SetEvent(attachment->done);
        };
        if (core_window.Dispatcher().HasThreadAccess()) {
            work();
        } else {
            core_window.Dispatcher().RunAsync(CoreDispatcherPriority::High, work);
            if (WaitForSingleObject(attachment->done, 10000) != WAIT_OBJECT_0) {
                AppLog("dozen: swapchain attachment timed out");
                return E_ABORT;
            }
        }
        CloseHandle(attachment->done);
        return attachment->result;
    }

    // Ready Dozen for this window before the game starts (when the package has it).
    void PrepareDozen() {
        if (settings.vulkan_driver != 0) return;
        HMODULE dozen = LoadPackagedLibrary(L"vulkan_dzn.dll", 0);
        if (!dozen) {
            AppLog("dozen: vulkan_dzn.dll not loaded, error " + std::to_string(GetLastError()));
            return;
        }
        using SetWindow = void(__cdecl*)(void*, int, int);
        using SetAttach = void(__cdecl*)(long(__cdecl*)(void*, void*), void*);
        using SetLog = void(__cdecl*)(void (*)(void*, const char*), void*);
        auto set_window = reinterpret_cast<SetWindow>(GetProcAddress(dozen, "uwp_set_window_reference"));
        auto set_attach = reinterpret_cast<SetAttach>(GetProcAddress(dozen, "mesa_uwp_set_swapchain_attach_callback"));
        auto set_log = reinterpret_cast<SetLog>(GetProcAddress(dozen, "mesa_uwp_set_log_callback"));
        if (!set_window || !set_attach) {
            AppLog("dozen: this vulkan_dzn.dll has no UWP exports");
            return;
        }
        if (set_log) set_log(&App::DozenLog, nullptr);
        set_window(state.core_window, state.width, state.height);
        set_attach(&App::AttachSwapChainThunk, this);
        AppLog("dozen: ready for " + std::to_string(state.width) + "x" + std::to_string(state.height));
    }

    void UpdateSize() {
        if (!core_window) return;
        const auto bounds = core_window.Bounds();
        float scale = 1.0f;
        try {
            scale = float(DisplayInformation::GetForCurrentView().RawPixelsPerViewPixel());
        } catch (...) {
        }
        state.width = int32_t(bounds.Width * scale + 0.5f);
        state.height = int32_t(bounds.Height * scale + 0.5f);
    }

    void FindGame() {
        roots.clear();
        for (const auto& candidate : tlou::CandidateRoots(local_state)) {
            if (tlou::files::IsFolder(candidate)) roots.push_back(candidate);
        }
        root_index = 0;
        if (!settings.root.empty()) {
            for (size_t i = 0; i < roots.size(); ++i) {
                if (roots[i].wstring() == settings.root) root_index = int(i);
            }
        }
        // Prefer a folder that is complete.
        if (settings.root.empty()) {
            for (size_t i = 0; i < roots.size(); ++i) {
                const auto info = tlou::ReadStage(roots[i], prepared_dir);
                if (info.has_game) {
                    root_index = int(i);
                    break;
                }
            }
        }
        stage = roots.empty() ? tlou::StageInfo{} : tlou::ReadStage(roots[root_index], prepared_dir);
    }

    std::wstring OnOff(bool value) { return value ? L"On" : L"Off"; }

    Launcher::View MakeView() {
        Launcher::View v;
        v.selected = selected;
        for (int i = 0; i < int(Item::Count); ++i) {
            switch (Item(i)) {
            case Item::Play: v.items.push_back({played ? L"Restart the app to play again" : L"Play", L""}); break;
            case Item::Prepare: {
                const auto p = preparer.Snapshot();
                v.items.push_back({L"Prepare the game (on this console)",
                                   p.running ? L"working\u2026" : stage.prepared_here ? L"done" :
                                   stage.has_stage ? L"PC stage in use" : L"not yet"});
                break;
            }
            case Item::WifiReceive: {
                const auto rx = receiver ? receiver->Snapshot() : tlou::Receiver::Status{};
                v.items.push_back({L"Receive files over Wi-Fi", rx.running ? L"On" : L"Off"});
                break;
            }
            case Item::Location:
                v.items.push_back({L"Game folder", roots.empty() ? L"not found" : roots[root_index].wstring()});
                break;
            case Item::MotionBlur: v.items.push_back({L"Motion blur", OnOff(settings.motion_blur)}); break;
            case Item::ContactShadows: v.items.push_back({L"Align contact shadows", OnOff(settings.quarter_depth)}); break;
            case Item::NewPaths: v.items.push_back({L"Shorter waits (new, off if it freezes)", OnOff(settings.new_paths)}); break;
            case Item::EarlyRoom: v.items.push_back({L"Memory made ready early (new)", OnOff(settings.early_room)}); break;
            case Item::WholePipelines: v.items.push_back({L"Shaders finished early (new)", OnOff(settings.whole_pipelines)}); break;
            case Item::KeepModels: v.items.push_back({L"Models kept in new areas (new)", OnOff(settings.keep_models)}); break;
            case Item::CheaperDraws: v.items.push_back({L"Cheaper draws (new)", OnOff(settings.cheaper_draws)}); break;
            case Item::ViewSlots: v.items.push_back({L"Image views made once (new)", OnOff(settings.view_slots)}); break;
            case Item::CopyEngine: v.items.push_back({L"Copies on their own queue (new)", OnOff(settings.copy_engine)}); break;
            case Item::PagePool: v.items.push_back({L"Recent game memory kept (new)", OnOff(settings.page_pool)}); break;
            case Item::SplitFetch: v.items.push_back({L"Drawing does not wait for copies (new)", OnOff(settings.split_fetch)}); break;
            case Item::Limit30: v.items.push_back({L"Limit to 30 FPS", OnOff(settings.limit_30)}); break;
            case Item::LightTextures:
                v.items.push_back({L"Lighter textures (less memory)",
                                   settings.light_textures == 0 ? L"Off" : settings.light_textures == 1 ? L"Medium" : L"Strong"});
                break;
            case Item::BackgroundShaders: v.items.push_back({L"Shaders in background", OnOff(settings.background_shaders)}); break;
            case Item::DrawPipe: v.items.push_back({L"Draw pipeline", OnOff(settings.draw_pipe)}); break;
            case Item::FrameStats: v.items.push_back({L"Frame statistics", OnOff(settings.frame_stats)}); break;
            case Item::VulkanDriver:
                v.items.push_back({L"Vulkan driver", settings.vulkan_driver ? L"Khronos loader" : L"Auto (Mesa Dozen)"});
                break;
            case Item::CheatItems: v.items.push_back({L"Cheat: items x999 on use", OnOff(settings.cheat_items)}); break;
            case Item::CheatTools: v.items.push_back({L"Cheat: tools level 5", OnOff(settings.cheat_tools)}); break;
            case Item::CheatDevMenu: v.items.push_back({L"Cheat: developer menu", OnOff(settings.cheat_dev_menu)}); break;
            case Item::Exit: v.items.push_back({L"Exit", L""}); break;
            default: break;
            }
        }
        if (receiver) {
            const auto rx = receiver->Snapshot();
            if (rx.running || !rx.message.empty()) {
                v.info.push_back(L"Wi-Fi transfer (to " + (local_state / L"TLOU").wstring() + L")");
                if (rx.running) {
                    v.info.push_back(L"  On the PC, open:  " + tlou::Wide(rx.address));
                    v.info.push_back(L"  Code:  " + tlou::Wide(rx.code));
                }
                v.info.push_back(L"  " + std::to_wstring(rx.files_done) + L" files, " +
                                 std::to_wstring(rx.bytes / (1024 * 1024)) + L" MiB received  ·  " + tlou::Wide(rx.message));
                if (!rx.current.empty()) v.info.push_back(L"  " + tlou::Wide(rx.current));
                v.info.push_back(L"");
            }
        }
        auto yes = [](bool b) { return b ? L"found" : L"missing"; };
        v.info.push_back(L"Folder layout:  <drive>:\\TLOU  or  LocalState\\TLOU");
        v.info.push_back(std::wstring(L"  CUSA00552 (game) ........ ") + yes(stage.has_game));
        v.info.push_back(std::wstring(L"  CUSA00552-patch (1.11) .. ") + yes(stage.has_update));
        v.info.push_back(std::wstring(L"  prepared files .......... ") +
                         (stage.prepared_here ? L"made here" : stage.has_stage ? L"from the PC (TLOU\\stage)" : L"not yet"));
        {
            const auto p = preparer.Snapshot();
            if (p.running) v.info.push_back(L"  preparing: " + tlou::Wide(p.step));
            else if (p.finished && !p.ok) v.info.push_back(L"  ! preparation failed: " + tlou::Wide(p.error));
        }
        if (stage.has_stage) {
            v.info.push_back(L"  prepared " + tlou::Wide(stage.made) + L", game " + tlou::Wide(stage.game_version));
        } else if (!stage.error.empty()) {
            v.info.push_back(L"  " + tlou::Wide(stage.error));
        }
        if (stage.game_sfo.ok || stage.update_sfo.ok) {
            v.info.push_back(L"  versions: game " + tlou::Wide(stage.game_sfo.ok ? stage.game_sfo.app_ver : "?") +
                             L", update " + tlou::Wide(stage.update_sfo.ok ? stage.update_sfo.app_ver : "none"));
        }
        if (stage.has_game) {
            v.info.push_back(stage.problems.empty() ? L"  file check: OK" : L"  file check found problems:");
        }
        for (const auto& problem : stage.problems) v.info.push_back(L"  ! " + tlou::Wide(problem));
        v.info.push_back(L"");
        v.info.push_back(L"Saves, settings, shader cache, boot.log:");
        v.info.push_back(L"  " + local_state.wstring());
        {
            std::error_code e;
            const bool dozen = fs::exists(install_dir / L"vulkan_dzn.dll", e);
            v.info.push_back(std::wstring(L"Renderer: ") + (dozen ? L"Mesa Dozen (Vulkan on Direct3D 12)" : L"no Vulkan driver in this package"));
        }
        v.status = status;
        v.status_warn = status_warn;
        v.log = log_tail;
        return v;
    }

    void Change(Item item, int direction) {
        switch (item) {
        case Item::Location:
            if (!roots.empty()) {
                root_index = int((root_index + direction + int(roots.size())) % int(roots.size()));
                settings.root = roots[root_index].wstring();
                stage = tlou::ReadStage(roots[root_index], prepared_dir);
            } else {
                FindGame();
            }
            break;
        case Item::WifiReceive:
            if (receiver->Snapshot().running) receiver->Stop();
            else receiver->Start();
            return;
        case Item::MotionBlur: settings.motion_blur = !settings.motion_blur; break;
        case Item::ContactShadows: settings.quarter_depth = !settings.quarter_depth; break;
        case Item::NewPaths: settings.new_paths = !settings.new_paths; break;
        case Item::EarlyRoom: settings.early_room = !settings.early_room; break;
        case Item::WholePipelines: settings.whole_pipelines = !settings.whole_pipelines; break;
        case Item::KeepModels: settings.keep_models = !settings.keep_models; break;
        case Item::CheaperDraws: settings.cheaper_draws = !settings.cheaper_draws; break;
        case Item::ViewSlots: settings.view_slots = !settings.view_slots; break;
        case Item::CopyEngine: settings.copy_engine = !settings.copy_engine; break;
        case Item::PagePool: settings.page_pool = !settings.page_pool; break;
        case Item::SplitFetch: settings.split_fetch = !settings.split_fetch; break;
        case Item::Limit30: settings.limit_30 = !settings.limit_30; break;
        case Item::LightTextures: settings.light_textures = (settings.light_textures + direction + 3) % 3; break;
        case Item::BackgroundShaders: settings.background_shaders = !settings.background_shaders; break;
        case Item::DrawPipe: settings.draw_pipe = !settings.draw_pipe; break;
        case Item::FrameStats: settings.frame_stats = !settings.frame_stats; break;
        case Item::CheatItems: settings.cheat_items = !settings.cheat_items; break;
        case Item::CheatTools: settings.cheat_tools = !settings.cheat_tools; break;
        case Item::CheatDevMenu: settings.cheat_dev_menu = !settings.cheat_dev_menu; break;
        case Item::VulkanDriver: settings.vulkan_driver = settings.vulkan_driver ? 0 : 1; break;
        default: return;
        }
        settings.Save(local_state / L"launcher.json");
    }

    void Activate(Item item) {
        if (item == Item::Play) Play();
        else if (item == Item::Prepare) StartPrepare(false);
        else if (item == Item::Exit) CoreApplication::Exit();
        else Change(item, 1);
    }

    void HandleInput() {
        using winrt::Windows::System::VirtualKey;
        const int count = int(Item::Count);
        for (const VirtualKey key : pending_keys) {
            switch (key) {
            case VirtualKey::Up: selected = (selected + count - 1) % count; break;
            case VirtualKey::Down: selected = (selected + 1) % count; break;
            case VirtualKey::Left: Change(Item(selected), -1); break;
            case VirtualKey::Right: Change(Item(selected), 1); break;
            case VirtualKey::Enter: case VirtualKey::Space: Activate(Item(selected)); break;
            default: break;
            }
        }
        pending_keys.clear();
        gow3_uwp_gamepad pad{};
        uint32_t buttons = 0;
        for (int i = 0; i < 4; ++i) {
            if (input->Gamepad(i, pad)) {
                buttons |= pad.buttons;
                if (pad.left_y > 0.6f) buttons |= GOW3_UWP_PAD_DPAD_UP;
                if (pad.left_y < -0.6f) buttons |= GOW3_UWP_PAD_DPAD_DOWN;
                if (pad.left_x < -0.6f) buttons |= GOW3_UWP_PAD_DPAD_LEFT;
                if (pad.left_x > 0.6f) buttons |= GOW3_UWP_PAD_DPAD_RIGHT;
            }
        }
        const uint32_t pressed = nav.Pressed(buttons);
        if (pressed) AppLog("controller: buttons " + std::to_string(pressed) + ", item " + std::to_string(selected));
        if (pressed & GOW3_UWP_PAD_DPAD_UP) selected = (selected + count - 1) % count;
        if (pressed & GOW3_UWP_PAD_DPAD_DOWN) selected = (selected + 1) % count;
        if (pressed & GOW3_UWP_PAD_DPAD_LEFT) Change(Item(selected), -1);
        if (pressed & GOW3_UWP_PAD_DPAD_RIGHT) Change(Item(selected), 1);
        if (pressed & GOW3_UWP_PAD_A) Activate(Item(selected));
        if (pressed & GOW3_UWP_PAD_MENU) Activate(Item::Play);
    }

    // The preparation (Prepare.h) on its own thread; the launcher keeps drawing meanwhile.
    void StartPrepare(bool then_play) {
        if (roots.empty() || !stage.has_game) {
            Fail(L"Copy the game to <drive>:\\TLOU\\CUSA00552 (README) and choose that folder.");
            return;
        }
        if (preparer.Snapshot().running) return;
        if (receiver) receiver->Stop();
        play_after_prepare = then_play;
        status = L"Preparing the game on this console (once; about a minute)\u2026";
        status_warn = false;
        log_tail.clear();
        ULARGE_INTEGER free{};
        if (GetDiskFreeSpaceExW(local_state.c_str(), &free, nullptr, nullptr))
            AppLog("storage: " + std::to_string(free.QuadPart >> 20) + " MiB free for the app");
        // Left by a preparation that was stopped halfway.
        std::error_code ignored;
        for (const auto& entry : fs::directory_iterator(prepared_dir, ignored))
            if (entry.path().extension() == L".part") DeleteFileW(entry.path().c_str());
        AppLog("prepare: " + tlou::Utf8(roots[root_index].wstring()) + " -> " + tlou::Utf8(prepared_dir.wstring()));
        preparer.Start(roots[root_index], prepared_dir, [](const std::string& line) { AppLog(line); });
        preparing = true;
    }

    void CheckPrepare() {
        if (!preparing) return;
        const auto p = preparer.Snapshot();
        if (p.running || !p.finished) return;
        preparing = false;
        stage = tlou::ReadStage(roots[root_index], prepared_dir);
        if (!p.ok || !stage.has_stage) {
            play_after_prepare = false;
            Fail(L"The preparation failed: " + tlou::Wide(p.ok ? stage.error : p.error) + L" (LocalState\\app.log)");
            return;
        }
        wchar_t took[64];
        swprintf_s(took, L"The game is prepared (%.0f s).", p.seconds);
        status = took;
        status_warn = false;
        AppLog("prepare: done in " + std::to_string(int(p.seconds)) + " s");
        if (play_after_prepare) {
            play_after_prepare = false;
            Play();
        }
    }

    void CheckTextures() {
        if (!making_textures) return;
        const auto p = textures.Snapshot();
        if (p.running) {
            status = L"Making the lighter textures (once, a minute or two): " + tlou::Wide(p.step);
            return;
        }
        making_textures = false;
        AppLog("textures: " + std::string(p.ok ? "done" : "not possible") + " after " + std::to_string(int(p.seconds)) + " s");
        Play();
    }

    void Fail(const std::wstring& message) {
        AppLog("message: " + tlou::Utf8(message));
        status = message;
        status_warn = true;
    }

    void Play() {
        if (played) {
            Fail(L"The game ran once in this session: close the app (or restart it) to play again.");
            return;
        }
        if (roots.empty() || !stage.has_game) {
            Fail(L"Copy the game to <drive>:\\TLOU\\CUSA00552 (README) and choose that folder.");
            return;
        }
        if (!stage.problems.empty()) {
            Fail(L"The file check found a problem: " + tlou::Wide(stage.problems.front()));
            return;
        }
        if (making_textures) return; // it calls Play when done
        if (preparer.Snapshot().running) {
            play_after_prepare = true;
            status = L"Still preparing the game: it starts when that is done.";
            status_warn = false;
            return;
        }
        if (!stage.has_stage) {
            // Nothing prepared for these files yet: the app does it itself, then starts the game.
            StartPrepare(true);
            return;
        }
        if (receiver) receiver->Stop();
        const int light = settings.light_textures;
        if (light && !tlou::TextureMaker::Ready(roots[root_index], local_state, light) &&
            !tlou::TextureMaker::Failed(roots[root_index], local_state, light)) {
            making_textures = true;
            status = L"Making the lighter textures (once, a minute or two); the game starts by itself after that.";
            status_warn = false;
            ULARGE_INTEGER free{};
            if (GetDiskFreeSpaceExW(local_state.c_str(), &free, nullptr, nullptr))
                AppLog("textures: " + std::to_string(free.QuadPart >> 20) + " MiB of storage free for the app");
            textures.Start(roots[root_index], local_state, light, [](const std::string& line) { AppLog(line); });
            return;
        }
        LogMissingImports(install_dir);
        LogFileAccess(roots[root_index] / L"CUSA00552" / L"eboot.bin");
        LogMemory("before the runtime");
        launch = tlou::BuildLaunch(stage, settings, user_dir, install_dir, state.core_window);
        if (light && tlou::TextureMaker::Ready(roots[root_index], local_state, light)) {
            // Before the update's layer: the first one with the file wins.
            const auto update = std::find(launch.args.begin(), launch.args.end(), "--app0-overlay");
            launch.args.insert(update, {"--app0-overlay", tlou::Utf8(tlou::TextureMaker::Folder(local_state, light).wstring())});
            AppLog("textures: the lighter copy is used, level " + std::to_string(light));
        } else {
            AppLog(light ? "textures: the lighter copy could not be made, the game's own are used" : "textures: the game's own");
        }
        SetEnvironmentBeforeLoad();
        AppLog("play: loading gow3-runtime.dll");
        SetEnvironmentVariableW(L"GOW3_LOAD_LOG", (local_state / L"app.log").c_str());
        g_load_exceptions = 0;
        using AddFn = PVOID(WINAPI*)(ULONG, PVECTORED_EXCEPTION_HANDLER);
        using RemoveFn = ULONG(WINAPI*)(PVOID);
        const HMODULE kernel = GetModuleHandleW(L"kernelbase.dll");
        const auto add = reinterpret_cast<AddFn>(GetProcAddress(kernel, "AddVectoredExceptionHandler"));
        const auto remove = reinterpret_cast<RemoveFn>(GetProcAddress(kernel, "RemoveVectoredExceptionHandler"));
        const PVOID handler = add ? add(1, LoadException) : nullptr;
        for (const wchar_t* part : {L"libwinpthread-1.dll", L"libc++.dll", L"libz-1.dll", L"libxxhash.dll", L"libZydis.dll"}) {
            const auto start = GetTickCount64();
            const HMODULE module = LoadPackagedLibrary(part, 0);
            const DWORD part_error = module ? 0 : GetLastError();
            AppLog("load: " + tlou::Utf8(part) + (module ? " OK" : ", error " + std::to_string(part_error)) + ", " +
                   std::to_string(GetTickCount64() - start) + " ms");
        }
        runtime = LoadPackagedLibrary(L"gow3-runtime.dll", 0);
        const DWORD error = runtime ? 0 : GetLastError();
        if (handler && remove) remove(handler);
        if (!runtime) {
            AppLog("play: LoadPackagedLibrary failed, error " + std::to_string(error));
            Fail(L"gow3-runtime.dll could not be loaded (error " + std::to_wstring(error) +
                 L"; 126 = one of its DLLs is missing or refused on this system).");
            return;
        }
        AppLog("play: runtime loaded");
        HandOverGuestRange();
        auto version = reinterpret_cast<gow3_uwp_api_version_fn>(GetProcAddress(runtime, "gow3_uwp_api_version"));
        set_host = reinterpret_cast<gow3_uwp_set_host_fn>(GetProcAddress(runtime, "gow3_uwp_set_host"));
        set_env = reinterpret_cast<gow3_uwp_setenv_fn>(GetProcAddress(runtime, "gow3_uwp_setenv"));
        run = reinterpret_cast<gow3_uwp_run_fn>(GetProcAddress(runtime, "gow3_uwp_run"));
        if (!version || !set_host || !set_env || !run || version() != GOW3_UWP_HOST_VERSION) {
            Fail(L"gow3-runtime.dll does not match this app (rebuild both from the same commit).");
            return;
        }
        for (const auto& [name, value] : launch.env) set_env(name.c_str(), value.c_str());
        log_path = tlou::Utf8((local_state / L"boot.log").wstring());

        // The launcher's swap chain lets go of the window before the game's Vulkan surface takes it.
        launcher.Destroy();
        PrepareDozen();
        input->ClearKeys();
        host = tlou::MakeHostTable(state, *input, *audio);
        set_host(&host);
        played = true;
        game_done = false;
        game_started = true;
        // The guest main thread runs on this thread's stack: 16 MiB, as gow3-probe.exe's.
        HANDLE thread = CreateThread(nullptr, 16u << 20, &App::GameThread, this, 0, nullptr);
        if (!thread) {
            game_started = false;
            launcher.Create(core_window);
            Fail(L"The game thread could not start (error " + std::to_wstring(GetLastError()) + L").");
            return;
        }
        CloseHandle(thread);
        AppLog("play: game thread started; its output goes to boot.log");
        next_memory_log = std::chrono::steady_clock::now();
        memory_logs = 0;
    }

    static DWORD WINAPI GameThread(void* parameter) {
        auto* self = static_cast<App*>(parameter);
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        std::vector<const char*> argv;
        for (const auto& arg : self->launch.args) argv.push_back(arg.c_str());
        self->exit_code = self->run(int32_t(argv.size()), argv.data(), self->log_path.c_str());
        self->game_done = true;
        return 0;
    }

    void AfterGame() {
        if (target) target.Root(nullptr);
        visual = nullptr;
        target = nullptr;
        compositor = nullptr;
        launcher.Create(core_window);
        status = L"The game stopped (code " + std::to_wstring(exit_code) + L"). The end of boot.log:";
        status_warn = exit_code != 0;
        log_tail.clear();
        for (const auto& line : tlou::TailLines(local_state / L"boot.log", 18)) log_tail.push_back(tlou::Wide(line));
    }

    CoreWindow core_window{nullptr};
    tlou::WindowState state;
    std::unique_ptr<tlou::Input> input;
    std::unique_ptr<tlou::Audio> audio;
    std::unique_ptr<tlou::Receiver> receiver;
    std::chrono::steady_clock::time_point last_scan{};
    Launcher launcher;
    PadNav nav;
    std::vector<winrt::Windows::System::VirtualKey> pending_keys;
    int selected = 0;
    uint64_t menu_frames = 0;
    std::chrono::steady_clock::time_point next_memory_log{};
    int memory_logs = 0;
    bool auto_played = false;
    bool closing = false;
    std::atomic<bool> game_started{false}, game_done{false};
    bool played = false;
    int32_t exit_code = 0;
    std::wstring status;
    bool status_warn = false;
    std::vector<std::wstring> log_tail;
    std::wstring startup_step = L"start";

    fs::path local_state, install_dir, user_dir, prepared_dir;
    tlou::Preparer preparer;
    bool preparing = false, play_after_prepare = false;
    tlou::TextureMaker textures;
    bool making_textures = false;
    tlou::Settings settings;
    std::vector<fs::path> roots;
    int root_index = 0;
    tlou::StageInfo stage;

    HMODULE runtime = nullptr;
    void* guest_range = nullptr;
    std::chrono::steady_clock::time_point quit_since{}, probe_since{};
    bool probe_asked = false;
    winrt::Windows::UI::Composition::Compositor compositor{nullptr};
    winrt::Windows::UI::Composition::CompositionTarget target{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual visual{nullptr};
    gow3_uwp_set_host_fn set_host = nullptr;
    gow3_uwp_setenv_fn set_env = nullptr;
    gow3_uwp_run_fn run = nullptr;
    gow3_uwp_host host{};
    tlou::Launch launch;
    std::string log_path;
};

} // namespace

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    // No winrt::init_apartment here: CoreApplication::Run makes this thread the view's ASTA, and
    // fails (the app closes at once) when it is already in the multithreaded apartment.
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* info) -> LONG {
        char line[160];
        sprintf_s(line, "crash: exception 0x%08lX at %p", info->ExceptionRecord->ExceptionCode,
                  info->ExceptionRecord->ExceptionAddress);
        AppLog(line);
        return EXCEPTION_CONTINUE_SEARCH;
    });
    try {
        CoreApplication::Run(make<App>());
    } catch (const winrt::hresult_error& e) {
        AppLog("CoreApplication::Run failed: " + winrt::to_string(e.message()));
    } catch (const std::exception& e) {
        AppLog(std::string("CoreApplication::Run failed: ") + e.what());
    }
    return 0;
}
