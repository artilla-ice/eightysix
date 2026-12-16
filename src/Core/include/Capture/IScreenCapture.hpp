#pragma once

#include <cstdint>
#include <vector>
#include <string>

namespace eighty
{

    struct CaptureRect
    {
        int x = 0;
        int y = 0;
        int width  = 0;   // 0 = full screen
        int height = 0;   // 0 = full screen
    };

    struct CapturedFrame
    {
        int width  = 0;
        int height = 0;
        std::vector<uint8_t> pixels;   // RGB, 3 bytes per pixel, top-to-bottom
    };

    class IScreenCapture
    {
    public:
        virtual ~IScreenCapture() = default;

        // Identity
        virtual std::string Name() const = 0;
        virtual bool IsAvailable() const = 0;

        // Capture the entire primary monitor.
        virtual bool CaptureFrame(CapturedFrame& frame) = 0;

        // Capture a sub-region of the screen.
        // Implementations that don't support region capture should fall back
        // to full capture + crop.
        virtual bool CaptureRegion(CapturedFrame& frame, const CaptureRect& region) = 0;

        // Capture only the visible bounds of the active external window.
        virtual bool CaptureActiveWindow(CapturedFrame& frame) = 0;

        // Release any held resources (GDI handles, DXGI interfaces, etc.)
        virtual void Release() = 0;

        // Screen dimensions (may be cached from last capture)
        virtual int ScreenWidth() const = 0;
        virtual int ScreenHeight() const = 0;
    };

} // namespace eighty
