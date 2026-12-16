#pragma once

#include <Capture/IScreenCapture.hpp>

#include <cstdint>
#include <vector>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace eighty
{

    enum class VideoCodec : uint8_t { JPEG = 0, H264 = 1 };
    enum class AudioCodec : uint8_t { PCM = 0, Opus = 1 };

    // Which H.264 encoder implementation to use
    enum class H264Backend : uint8_t
    {
        MF       = 0,   // Windows Media Foundation (HW then SW fallback)
        OpenH264 = 1,   // Cisco OpenH264 (pure software, cross-platform)
    };

    struct CompressedFrame
    {
        uint32_t   seq       = 0;
        int64_t    timestamp = 0;
        uint16_t   width     = 0;
        uint16_t   height    = 0;
        VideoCodec codec     = VideoCodec::JPEG;
        uint8_t    flags     = 0;   // bit0 = keyframe (H264)
        std::vector<uint8_t> data;  // JPEG or H.264 bytes
    };

    struct AudioChunk
    {
        uint32_t seq        = 0;
        int64_t  timestamp  = 0;
        uint16_t sampleRate = 16000;
        uint8_t  channels   = 1;
        std::vector<int16_t> samples;  // PCM 16-bit signed (always decoded)
    };

    // ================================================================
    // GDI Screen Capture (Windows fallback)
    // Reuses GDI objects across calls for speed.
    // ================================================================

    class GdiScreenCapture : public IScreenCapture
    {
    public:
        GdiScreenCapture() = default;
        ~GdiScreenCapture() override { Release(); }

        GdiScreenCapture(const GdiScreenCapture&) = delete;
        GdiScreenCapture& operator=(const GdiScreenCapture&) = delete;

        std::string Name() const override { return "GDI"; }
        bool IsAvailable() const override
        {
#ifdef _WIN32
            return true;
#else
            return false;
#endif
        }

        bool CaptureFrame(CapturedFrame& frame) override;
        bool CaptureRegion(CapturedFrame& frame, const CaptureRect& region) override;
        bool CaptureActiveWindow(CapturedFrame& frame) override;
        void Release() override;

        int ScreenWidth() const override { return cachedW_; }
        int ScreenHeight() const override { return cachedH_; }

    private:
        bool CaptureFullScreen(CapturedFrame& frame);
        bool CaptureArea(CapturedFrame& frame, int x, int y, int w, int h);
        void BgraToRgb(const uint8_t* bgra, uint8_t* rgb, int pixelCount);

#ifdef _WIN32
        HDC             hdcScreen_ = nullptr;
        HDC             hdcMem_    = nullptr;
        HBITMAP         hBmp_      = nullptr;
        HGDIOBJ         hOld_      = nullptr;
        BITMAPINFOHEADER bi_{};
        std::vector<uint8_t> bgraBuffer_;
#endif
        int             cachedW_   = 0;
        int             cachedH_   = 0;
    };

    // ================================================================
    // JPEG encode / decode (uses stb — impl in StbImpl.cpp)
    // ================================================================

    namespace jpeg
    {
        // Encode RGB pixels to JPEG. Returns compressed bytes.
        std::vector<uint8_t> Encode(const uint8_t* rgb, int w, int h, int quality = 75);

        // Decode JPEG to RGB pixels. Sets w/h. Returns empty on failure.
        std::vector<uint8_t> Decode(const uint8_t* data, int len, int& w, int& h);
    }

} // namespace eighty
