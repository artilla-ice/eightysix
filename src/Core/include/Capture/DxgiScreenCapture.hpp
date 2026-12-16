#pragma once

#include <Capture/IScreenCapture.hpp>

#ifdef _WIN32
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#endif

#include <vector>

namespace eighty
{

    // ================================================================
    // DXGI Desktop Duplication capture (Windows 10+)
    // Much faster than GDI — directly copies the GPU desktop texture.
    // ================================================================

    class DxgiScreenCapture : public IScreenCapture
    {
    public:
        DxgiScreenCapture() = default;
        ~DxgiScreenCapture() override { Release(); }

        DxgiScreenCapture(const DxgiScreenCapture&) = delete;
        DxgiScreenCapture& operator=(const DxgiScreenCapture&) = delete;

        std::string Name() const override { return "DXGI"; }
        bool IsAvailable() const override;

        bool CaptureFrame(CapturedFrame& frame) override;
        bool CaptureRegion(CapturedFrame& frame, const CaptureRect& region) override;
        bool CaptureActiveWindow(CapturedFrame& frame) override;
        void Release() override;

        int ScreenWidth() const override { return screenW_; }
        int ScreenHeight() const override { return screenH_; }

    private:
        bool Init();
        bool AcquireFrame(CapturedFrame& frame, const CaptureRect* region, bool singleShot = false);

#ifdef _WIN32
        bool Duplicate(IDXGIOutput* output);
        Microsoft::WRL::ComPtr<ID3D11Device>            device_;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext>      context_;
        Microsoft::WRL::ComPtr<IDXGIOutputDuplication>   duplication_;
        Microsoft::WRL::ComPtr<ID3D11Texture2D>          stagingTex_;

        int stagingW_ = 0;
        int stagingH_ = 0;
#endif

        int  screenW_ = 0;
        int  screenH_ = 0;
        bool initialized_ = false;
    };

} // namespace eighty
