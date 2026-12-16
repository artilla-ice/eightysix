#pragma once

#include <Audio/IAudioCapture.hpp>

#ifdef _WIN32
#include <mutex>
#include <thread>
#include <atomic>
#include <memory>
#include <vector>
#include <string>
#include <cstdint>
// Forward-declare Windows/COM types to avoid pulling windows.h into the header
struct IAudioClient;
struct IAudioCaptureClient;
struct IMMDeviceEnumerator;
#endif

namespace eighty
{

    class WasapiCapture : public IAudioCapture
    {
    public:
        WasapiCapture();
        ~WasapiCapture() override;

        std::string Name() const override { return "WASAPI"; }
        bool IsAvailable() const override;
#ifdef _WIN32
        // Set before starting capture. Never route microphone samples to auto-send.
        void SetOutputOnly(bool enabled) { outputOnly_ = enabled; }
#endif

        bool Start(int deviceIndex = -1, int sampleRate = 16000) override;
        void Stop() override;
        bool IsCapturing() const override;

        std::vector<AudioDevice> EnumerateDevices() const override;
        size_t ReadSamples(std::vector<int16_t>& out, size_t maxSamples = 4096) override;

        AudioCaptureInfo GetInfo() const override;
        std::string GetError() const override;

    private:
#ifdef _WIN32
        // A single capture stream (one per device when capturing all inputs)
        struct CaptureStream
        {
            IAudioClient*        audioClient   = nullptr;
            IAudioCaptureClient* captureClient = nullptr;
            std::thread          thread;
            std::atomic<bool>    running{false};
            int                  nativeSampleRate = 0;
            int                  nativeChannels   = 0;
            std::string          deviceName;
            bool                 isLoopback = false;
        };

        void CaptureThreadFunc(CaptureStream& stream);
        bool StartSingleDevice(int deviceIndex);
        bool StartAllDevices();

        IMMDeviceEnumerator*   enumerator_    = nullptr;
        bool outputOnly_ = false;
        std::vector<std::unique_ptr<CaptureStream>> streams_;
        int                    sampleRate_    = 16000;
        std::string            deviceName_;  // summary name shown in UI
        std::string            error_;
        uint64_t               totalSamples_ = 0;

        // Shared ring buffer (all capture threads write here)
        mutable std::mutex       bufferMutex_;
        std::vector<int16_t>     ringBuffer_;
        size_t                   writePos_  = 0;
        size_t                   readPos_   = 0;
        size_t                   available_ = 0;
        static constexpr size_t  kRingSize  = 48000;
#else
        std::string error_ = "WASAPI is only available on Windows";
#endif
    };

} // namespace eighty
