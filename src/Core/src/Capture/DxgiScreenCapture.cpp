#include <Capture/DxgiScreenCapture.hpp>
#include "ActiveWindow.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cstring>

#ifdef _WIN32
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#endif

namespace eighty
{

    bool DxgiScreenCapture::IsAvailable() const
    {
#ifdef _WIN32
        // Try creating a temporary duplication to test availability
        if (initialized_) return true;

        Microsoft::WRL::ComPtr<ID3D11Device> testDevice;
        D3D_FEATURE_LEVEL featureLevel;
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            0, nullptr, 0, D3D11_SDK_VERSION,
            &testDevice, &featureLevel, nullptr);
        if (FAILED(hr)) return false;

        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        hr = testDevice.As(&dxgiDevice);
        if (FAILED(hr)) return false;

        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        hr = dxgiDevice->GetParent(__uuidof(IDXGIAdapter), &adapter);
        if (FAILED(hr)) return false;

        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        hr = adapter->EnumOutputs(0, &output);
        if (FAILED(hr)) return false;

        Microsoft::WRL::ComPtr<IDXGIOutput1> output1;
        hr = output.As(&output1);
        if (FAILED(hr)) return false;

        Microsoft::WRL::ComPtr<IDXGIOutputDuplication> testDup;
        hr = output1->DuplicateOutput(testDevice.Get(), &testDup);
        return SUCCEEDED(hr);
#else
        return false;
#endif
    }

    bool DxgiScreenCapture::Init()
    {
#ifdef _WIN32
        if (initialized_) return true;

        D3D_FEATURE_LEVEL featureLevel;
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            0, nullptr, 0, D3D11_SDK_VERSION,
            &device_, &featureLevel, &context_);
        if (FAILED(hr))
        {
            spdlog::error("[DxgiCapture] D3D11CreateDevice failed: 0x{:08X}", (unsigned)hr);
            return false;
        }

        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        hr = device_.As(&dxgiDevice);
        if (FAILED(hr)) return false;

        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        hr = dxgiDevice->GetParent(__uuidof(IDXGIAdapter), &adapter);
        if (FAILED(hr)) return false;

        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        hr = adapter->EnumOutputs(0, &output);
        if (FAILED(hr))
        {
            spdlog::error("[DxgiCapture] EnumOutputs failed: 0x{:08X}", (unsigned)hr);
            return false;
        }

        return Duplicate(output.Get());
#else
        return false;
#endif
    }

#ifdef _WIN32
    bool DxgiScreenCapture::Duplicate(IDXGIOutput* output)
    {
        DXGI_OUTPUT_DESC desc{};
        if (FAILED(output->GetDesc(&desc))) return false;
        screenW_ = desc.DesktopCoordinates.right  - desc.DesktopCoordinates.left;
        screenH_ = desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top;

        Microsoft::WRL::ComPtr<IDXGIOutput1> output1;
        HRESULT hr = output->QueryInterface(IID_PPV_ARGS(&output1));
        if (FAILED(hr)) return false;

        hr = output1->DuplicateOutput(device_.Get(), &duplication_);
        if (FAILED(hr))
        {
            spdlog::error("[DxgiCapture] DuplicateOutput failed: 0x{:08X}", (unsigned)hr);
            return false;
        }

        initialized_ = true;
        spdlog::info("[DxgiCapture] Initialized ({}x{})", screenW_, screenH_);
        return true;
    }
#endif

    bool DxgiScreenCapture::CaptureActiveWindow(CapturedFrame& frame)
    {
#ifdef _WIN32
        HWND foreground{};
        RECT bounds{};
        if (!ResolveActiveWindow(foreground, bounds)) return false;

        // Desktop duplication uses output-local coordinates. A window can
        // straddle displays, including displays attached to different GPUs.
        using Microsoft::WRL::ComPtr;
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
        CapturedFrame result;
        result.width = bounds.right - bounds.left;
        result.height = bounds.bottom - bounds.top;
        result.pixels.resize(static_cast<size_t>(result.width) * result.height * 3);
        bool captured = false;
        for (UINT i = 0; ; ++i)
        {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(factory->EnumAdapters1(i, &adapter))) break;
            for (UINT j = 0; ; ++j)
            {
                ComPtr<IDXGIOutput> output;
                if (FAILED(adapter->EnumOutputs(j, &output))) break;
                DXGI_OUTPUT_DESC desc{};
                RECT part{};
                if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop ||
                    !IntersectRect(&part, &bounds, &desc.DesktopCoordinates)) continue;
                // Never crop a rotated texture with unrotated coordinates.
                if (desc.Rotation != DXGI_MODE_ROTATION_IDENTITY) return false;

                DxgiScreenCapture shot;
                if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                        0, nullptr, 0, D3D11_SDK_VERSION, &shot.device_, nullptr, &shot.context_)) ||
                    !shot.Duplicate(output.Get())) return false;

                CaptureRect region;
                region.x = part.left - desc.DesktopCoordinates.left;
                region.y = part.top - desc.DesktopCoordinates.top;
                region.width = part.right - part.left;
                region.height = part.bottom - part.top;
                CapturedFrame tile;
                if (!shot.AcquireFrame(tile, &region, true) ||
                    tile.width != region.width || tile.height != region.height) return false;
                for (int y = 0; y < tile.height; ++y)
                {
                    const size_t row = part.top - bounds.top + y;
                    const size_t offset = row * result.width + part.left - bounds.left;
                    std::memcpy(result.pixels.data() + offset * 3,
                                tile.pixels.data() + y * tile.width * 3, tile.width * 3);
                }
                captured = true;
            }
        }
        if (!captured || GetForegroundWindow() != foreground) return false;
        frame = std::move(result);
        return true;
#else
        (void)frame;
        return false;
#endif
    }

    bool DxgiScreenCapture::CaptureFrame(CapturedFrame& frame)
    {
        return AcquireFrame(frame, nullptr);
    }

    bool DxgiScreenCapture::CaptureRegion(CapturedFrame& frame, const CaptureRect& region)
    {
        if (region.width <= 0 || region.height <= 0)
            return AcquireFrame(frame, nullptr);
        return AcquireFrame(frame, &region);
    }

    bool DxgiScreenCapture::AcquireFrame(CapturedFrame& frame, const CaptureRect* region, bool singleShot)
    {
#ifdef _WIN32
        if (!Init()) return false;

        DXGI_OUTDUPL_FRAME_INFO frameInfo{};
        Microsoft::WRL::ComPtr<IDXGIResource> desktopResource;

        // A fresh output can take longer than one refresh to deliver its first frame.
        HRESULT hr = duplication_->AcquireNextFrame(singleShot ? 250 : 16, &frameInfo, &desktopResource);

        if (hr == DXGI_ERROR_WAIT_TIMEOUT)
            return false;  // No new frame yet

        if (hr == DXGI_ERROR_ACCESS_LOST)
        {
            if (singleShot) return false; // Never retry a different monitor.
            // Desktop switch, UAC, etc. — reinitialize
            spdlog::warn("[DxgiCapture] Access lost, reinitializing");
            Release();
            if (!Init()) return false;
            hr = duplication_->AcquireNextFrame(16, &frameInfo, &desktopResource);
            if (FAILED(hr)) return false;
        }

        if (FAILED(hr))
        {
            spdlog::error("[DxgiCapture] AcquireNextFrame failed: 0x{:08X}", (unsigned)hr);
            return false;
        }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> desktopTex;
        hr = desktopResource.As(&desktopTex);
        if (FAILED(hr))
        {
            duplication_->ReleaseFrame();
            return false;
        }

        D3D11_TEXTURE2D_DESC texDesc;
        desktopTex->GetDesc(&texDesc);

        // Determine the region to copy
        int srcX = 0, srcY = 0;
        int copyW = static_cast<int>(texDesc.Width);
        int copyH = static_cast<int>(texDesc.Height);

        if (region)
        {
            srcX = std::clamp(region->x, 0, copyW - 1);
            srcY = std::clamp(region->y, 0, copyH - 1);
            copyW = std::min(region->width,  copyW - srcX);
            copyH = std::min(region->height, copyH - srcY);
        }

        // Create or recreate staging texture if size changed
        if (copyW != stagingW_ || copyH != stagingH_ || !stagingTex_)
        {
            stagingTex_.Reset();

            D3D11_TEXTURE2D_DESC stagingDesc{};
            stagingDesc.Width              = copyW;
            stagingDesc.Height             = copyH;
            stagingDesc.MipLevels          = 1;
            stagingDesc.ArraySize          = 1;
            stagingDesc.Format             = texDesc.Format;  // typically DXGI_FORMAT_B8G8R8A8_UNORM
            stagingDesc.SampleDesc.Count   = 1;
            stagingDesc.Usage              = D3D11_USAGE_STAGING;
            stagingDesc.CPUAccessFlags     = D3D11_CPU_ACCESS_READ;

            hr = device_->CreateTexture2D(&stagingDesc, nullptr, &stagingTex_);
            if (FAILED(hr))
            {
                duplication_->ReleaseFrame();
                return false;
            }
            stagingW_ = copyW;
            stagingH_ = copyH;
        }

        // Copy the region from desktop texture to staging texture
        D3D11_BOX srcBox;
        srcBox.left   = srcX;
        srcBox.top    = srcY;
        srcBox.right  = srcX + copyW;
        srcBox.bottom = srcY + copyH;
        srcBox.front  = 0;
        srcBox.back   = 1;

        context_->CopySubresourceRegion(stagingTex_.Get(), 0, 0, 0, 0,
                                         desktopTex.Get(), 0, &srcBox);

        // Map the staging texture to CPU memory
        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = context_->Map(stagingTex_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr))
        {
            duplication_->ReleaseFrame();
            return false;
        }

        // Convert BGRA → RGB
        frame.width  = copyW;
        frame.height = copyH;
        frame.pixels.resize(copyW * copyH * 3);

        const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
        uint8_t* dst = frame.pixels.data();

        for (int y = 0; y < copyH; ++y)
        {
            const uint8_t* row = src + y * mapped.RowPitch;
            for (int x = 0; x < copyW; ++x)
            {
                dst[0] = row[2]; // R
                dst[1] = row[1]; // G
                dst[2] = row[0]; // B
                row += 4;
                dst += 3;
            }
        }

        context_->Unmap(stagingTex_.Get(), 0);
        duplication_->ReleaseFrame();

        // Update screen dimensions
        screenW_ = static_cast<int>(texDesc.Width);
        screenH_ = static_cast<int>(texDesc.Height);

        return true;
#else
        (void)frame;
        (void)region;
        return false;
#endif
    }

    void DxgiScreenCapture::Release()
    {
#ifdef _WIN32
        if (duplication_)
        {
            // Try releasing any held frame
            duplication_->ReleaseFrame();
        }
        stagingTex_.Reset();
        duplication_.Reset();
        context_.Reset();
        device_.Reset();
        stagingW_ = 0;
        stagingH_ = 0;
#endif
        initialized_ = false;
    }

} // namespace eighty
