#include <Capture/ScreenCapture.hpp>
#include <algorithm>
#include "ActiveWindow.hpp"

namespace eighty
{

    bool GdiScreenCapture::CaptureFrame(CapturedFrame& frame)
    {
        return CaptureFullScreen(frame);
    }

    bool GdiScreenCapture::CaptureRegion(CapturedFrame& frame, const CaptureRect& region)
    {
        // GDI: capture full screen then crop
        CapturedFrame full;
        if (!CaptureFullScreen(full))
            return false;

        if (region.width <= 0 || region.height <= 0 ||
            region.x < 0 || region.y < 0)
        {
            frame = std::move(full);
            return true;
        }

        int rx = std::clamp(region.x, 0, full.width - 1);
        int ry = std::clamp(region.y, 0, full.height - 1);
        int rw = std::min(region.width,  full.width  - rx);
        int rh = std::min(region.height, full.height - ry);

        frame.width  = rw;
        frame.height = rh;
        frame.pixels.resize(rw * rh * 3);

        for (int y = 0; y < rh; ++y)
        {
            const uint8_t* src = full.pixels.data() + ((ry + y) * full.width + rx) * 3;
            uint8_t* dst = frame.pixels.data() + y * rw * 3;
            std::memcpy(dst, src, rw * 3);
        }
        return true;
    }

    bool GdiScreenCapture::CaptureFullScreen(CapturedFrame& frame)
    {
#ifdef _WIN32
        return CaptureArea(frame, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
#else
        (void)frame;
        return false;
#endif
    }

    bool GdiScreenCapture::CaptureActiveWindow(CapturedFrame& frame)
    {
#ifdef _WIN32
        HWND foreground{};
        RECT bounds{};
        if (!ResolveActiveWindow(foreground, bounds)) return false;
        return CaptureArea(frame, bounds.left, bounds.top, bounds.right - bounds.left,
                           bounds.bottom - bounds.top) && GetForegroundWindow() == foreground;
#else
        (void)frame;
        return false;
#endif
    }

    bool GdiScreenCapture::CaptureArea(CapturedFrame& frame, int x, int y, int w, int h)
    {
#ifdef _WIN32
        if (w <= 0 || h <= 0) return false;

        // Reallocate GDI objects only when resolution changes
        if (w != cachedW_ || h != cachedH_)
        {
            Release();
            hdcScreen_ = GetDC(nullptr);
            if (!hdcScreen_) return false;
            hdcMem_ = CreateCompatibleDC(hdcScreen_);
            hBmp_ = CreateCompatibleBitmap(hdcScreen_, w, h);
            if (!hdcMem_ || !hBmp_)
            {
                Release();
                return false;
            }
            hOld_ = SelectObject(hdcMem_, hBmp_);
            bi_ = {};
            bi_.biSize        = sizeof(bi_);
            bi_.biWidth       = w;
            bi_.biHeight      = -h;  // top-down
            bi_.biPlanes      = 1;
            bi_.biBitCount    = 32;  // BGRA — faster than 24-bit (aligned)
            bi_.biCompression = BI_RGB;
            cachedW_ = w;
            cachedH_ = h;
            bgraBuffer_.resize(w * h * 4);
        }

        // CAPTUREBLT includes layered / transparent windows
        if (!BitBlt(hdcMem_, 0, 0, w, h, hdcScreen_, x, y, SRCCOPY | CAPTUREBLT))
            return false;

        SelectObject(hdcMem_, hOld_);
        const auto rows = GetDIBits(hdcMem_, hBmp_, 0, h, bgraBuffer_.data(),
                                    reinterpret_cast<BITMAPINFO*>(&bi_), DIB_RGB_COLORS);
        SelectObject(hdcMem_, hBmp_);
        if (rows != h) return false;

        // Convert BGRA -> RGB
        frame.width  = w;
        frame.height = h;
        frame.pixels.resize(w * h * 3);
        BgraToRgb(bgraBuffer_.data(), frame.pixels.data(), w * h);
        return true;
#else
        (void)frame;
        (void)x; (void)y; (void)w; (void)h;
        return false;
#endif
    }

    void GdiScreenCapture::BgraToRgb(const uint8_t* bgra, uint8_t* rgb, int pixelCount)
    {
        for (int i = 0; i < pixelCount; ++i)
        {
            rgb[0] = bgra[2]; // R
            rgb[1] = bgra[1]; // G
            rgb[2] = bgra[0]; // B
            bgra += 4; // holy fucking unsafe lol
            rgb += 3;
        }
    }

    void GdiScreenCapture::Release()
    {
#ifdef _WIN32
        if (hOld_ && hdcMem_) SelectObject(hdcMem_, hOld_);
        if (hBmp_) DeleteObject(hBmp_);
        if (hdcMem_) DeleteDC(hdcMem_);
        if (hdcScreen_) ReleaseDC(nullptr, hdcScreen_);
        hdcScreen_ = nullptr;
        hdcMem_ = nullptr;
        hBmp_ = nullptr;
        hOld_ = nullptr;
#endif
        cachedW_ = 0;
        cachedH_ = 0;
    }

} // namespace eighty
