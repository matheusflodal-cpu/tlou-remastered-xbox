// Compile/link-only milestone. No guest code or game assets.
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    HRESULT hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
                                  IID_PPV_ARGS(device.GetAddressOf()));
    return SUCCEEDED(hr) ? 0 : 1;
}
