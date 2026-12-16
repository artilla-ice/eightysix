#pragma once

#include <Capture/IScreenCapture.hpp>
#include <Capture/ScreenCapture.hpp>
#include <Capture/H264Codec.hpp>
#include <Capture/OpenH264Codec.hpp>
#include <Audio/OpusCodec.hpp>
#include <Net/UdpFeed.hpp>
#include <Audio/AudioService.hpp>
#include <Audio/AudioPlaybackService.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <functional>
#include <memory>
#include <cstdint>
#include <vector>

namespace eighty
{
    class ThreadRegistry;
    class WorkerThread;

    struct CaptureStreamConfig
    {
        bool       screenEnabled = true;
        bool       audioEnabled  = true;
        int        targetFps     = 30;
        int        jpegQuality   = 60;         // 1-100, JPEG only
        float      scaleFactor   = 0.5f;
        int        maxFrameAge   = 500;        // ms
        int        audioChunkMs  = 100;
        bool       regionCapture = false;
        VideoCodec  videoCodec    = VideoCodec::H264;
        H264Backend h264Backend  = H264Backend::MF;
        AudioCodec  audioCodec   = AudioCodec::Opus;
        int         h264Bitrate  = 2000000;    // 2 Mbps default
        int         opusBitrate  = 32000;      // 32 kbps default
    };

    class CaptureStream
    {
    public:
        CaptureStream();
        ~CaptureStream();

        // --- Thread registry (enables async decode + parallel downscale) ---
        void SetThreadRegistry(ThreadRegistry* reg);

        // --- Configuration ---
        void SetConfig(const CaptureStreamConfig& cfg);
        CaptureStreamConfig GetConfig() const;

        // --- Capture backend ---
        bool CaptureActiveWindow(CapturedFrame& frame);
        std::string GetBackendName() const;
        void SetBackend(const std::string& name);

        // --- Region of interest ---
        void SetViewportRegion(const CaptureRect& region);

        // --- Local capture (host side) ---
        void StartCapture(FeedServer* server, AudioService* audio = nullptr,
                          FeedClient* hostClient = nullptr);
        void StopCapture();
        bool IsCapturing() const { return capturing_.load(); }

        // --- Remote receive (client side) ---
        void BindClient(FeedClient* client);
        void UnbindClient();

        // --- Access latest frame ---
        CompressedFrame GetLatestFrame() const;
        std::vector<uint8_t> GetLatestRawRGB(int& w, int& h);
        // Zero-copy access: swaps caller's buffer with decoded data, returns data size (0 if no frame)
        size_t GetLatestRawRGBInto(std::vector<uint8_t>& buf, int& w, int& h);
        uint32_t GetFrameSeq() const { return frameSeq_.load(); }
        // Seq updated only after decode completes (use this for display, not GetFrameSeq)
        uint32_t GetDecodedSeq() const { return decodedSeq_.load(); }
        float GetCaptureFps() const { return captureFps_.load(); }

        // --- Audio playback (receiver side) ---
        void SetPlaybackService(AudioPlaybackService* svc);

        // --- Access latest audio chunk ---
        AudioChunk GetLatestAudioChunk() const;

        // --- Stats ---
        int GetDroppedFrames() const { return droppedFrames_.load(); }
        int GetSentFrames() const { return sentFrames_.load(); }
        int GetAdaptiveBitrate() const { return adaptiveBitrate_.load(); }
        VideoCodec GetLastReceivedCodec() const { return lastReceivedCodec_.load(); }
        VideoCodec GetLastSentCodec() const { return lastSentCodec_.load(); }
        int GetLastFrameBytes() const { return lastFrameBytes_.load(); }
        // Seconds since last audio chunk received (receiver side). Returns -1 if none received.
        float GetTimeSinceLastAudio() const;
        uint32_t GetAudioSeq() const { return audioSeq_.load(); }
        AudioCodec GetLastReceivedAudioCodec() const { return lastReceivedAudioCodec_.load(); }
        int GetLastAudioChunkBytes() const { return lastAudioChunkBytes_.load(); }

        // --- Diagnostic counters ---
        int GetNetworkSentFrames() const { return networkSentFrames_.load(); }
        int GetEncodeSkips() const { return encodeSkips_.load(); }
        int GetDecodeSkips() const { return decodeSkips_.load(); }
        int GetDecodeCount() const { return decodeCount_.load(); }
        float GetNetworkSendFps() const { return networkSendFps_.load(); }
        // Receive-side: ms from frame arrival to decode complete (processing delay)
        float GetDecodeDelayMs() const { return decodeDelayMs_.load(); }
        // Receive-side: seconds since the last frame was received (stale = no new frames)
        float GetTimeSinceLastFrame() const;
        // Seq gap: how many frames behind the latest received (0 = up to date)
        uint32_t GetSeqGap() const;

        int GetScreenWidth() const;
        int GetScreenHeight() const;

    private:
        void InitBackend();
        void CaptureLoop();
        void CaptureOnce();
        void AudioLoop();
        void AudioOnce();
        void AdaptBitrate();
        void SubmitDecode();

        void SerializeFrameInto(const CompressedFrame& frame);
        void SerializeAudioInto(
            uint32_t seq, int64_t timestamp, uint16_t sampleRate,
            uint8_t channels, AudioCodec codec,
            const uint8_t* data, size_t dataLen);
        void SendSerializedPacket();

        // Async encode: encode + serialize + send on pool thread
        void EncodeAndSend(std::vector<uint8_t> pixels, int w, int h,
                           CaptureStreamConfig cfg, uint32_t seq, int64_t timestamp);

        void HandleStreamPacket(const uint8_t* data, size_t len);
        void HandleScreenFrame(const uint8_t* data, size_t len);
        void HandleAudioChunk(const uint8_t* data, size_t len);

        std::vector<uint8_t> Downscale(const uint8_t* rgb, int srcW, int srcH,
                                        int dstW, int dstH);

        // Thread registry (optional, enables async decode + parallel ops)
        ThreadRegistry* threadRegistry_ = nullptr;

        CaptureStreamConfig config_;
        mutable std::mutex  configMutex_;

        CaptureRect viewportRegion_;
        mutable std::mutex regionMutex_;

        FeedServer*   server_ = nullptr;
        FeedClient*   client_ = nullptr;
        FeedClient*   hostClient_ = nullptr;
        AudioService*         audioService_ = nullptr;
        AudioPlaybackService* playbackService_ = nullptr;

        // Capture/audio threads (raw threads or WorkerThread via registry)
        std::thread         captureThread_;
        std::thread         audioThread_;
        WorkerThread*       captureWorker_ = nullptr;
        WorkerThread*       audioWorker_   = nullptr;
        std::atomic<bool>   capturing_{false};

        // Capture loop state (promoted from locals for CaptureOnce)
        uint32_t  captureSeq_        = 0;
        int       captureFrameCount_ = 0;
        std::atomic<bool> h264Failed_{false};  // written from pool thread, read from capture thread
        std::chrono::steady_clock::time_point captureLastFpsTime_;

        // Reusable capture buffer (avoids ~6MB alloc per frame)
        CapturedFrame rawFrame_;

        // Async encode pipeline
        std::atomic<bool> encodePending_{false};

        mutable std::mutex  frameMutex_;
        CompressedFrame     latestFrame_;
        std::vector<uint8_t> latestRawRGB_;
        int                  rawWidth_ = 0;
        int                  rawHeight_ = 0;
        bool                 needsDecode_ = false;
        std::chrono::steady_clock::time_point frameArrivalTime_;  // when HandleScreenFrame stored the frame
        std::atomic<uint32_t> frameSeq_{0};
        std::atomic<uint32_t> decodedSeq_{0};  // bumped after decode, not on compressed arrival

        // Async decode state
        std::mutex           decodeMutex_;
        std::atomic<bool>    decoding_{false};

        mutable std::mutex  audioMutex_;
        AudioChunk          latestAudio_;
        std::atomic<uint32_t> audioSeq_{0};

        std::atomic<float>  captureFps_{0.f};
        std::atomic<int>    droppedFrames_{0};
        std::atomic<int>    sentFrames_{0};

        // Diagnostic: actual network activity
        std::atomic<int>    networkSentFrames_{0};   // frames actually encoded+sent
        std::atomic<int>    encodeSkips_{0};          // frames skipped (encodePending)
        std::atomic<int>    decodeSkips_{0};          // frames skipped (decoding busy)
        std::atomic<int>    decodeCount_{0};           // frames actually decoded
        std::atomic<float>  networkSendFps_{0.f};
        int                 netSendFrameCount_ = 0;
        std::chrono::steady_clock::time_point netSendLastFpsTime_;
        std::chrono::steady_clock::time_point lastVideoArrival_;  // burst detection
        std::atomic<VideoCodec> lastReceivedCodec_{VideoCodec::JPEG};
        std::atomic<VideoCodec> lastSentCodec_{VideoCodec::JPEG};
        std::atomic<int>    lastFrameBytes_{0};
        std::atomic<int64_t> lastAudioChunkMs_{0};  // ms since epoch of last received audio chunk
        std::atomic<AudioCodec> lastReceivedAudioCodec_{AudioCodec::PCM};
        std::atomic<int>    lastAudioChunkBytes_{0};
        std::atomic<float>  decodeDelayMs_{0.f};  // ms from frame arrival to decode complete

        // Capture backend
        std::unique_ptr<IScreenCapture> capture_;
        mutable std::mutex captureMutex_;

        // Codec instances (lazy-initialized) — reset when dimensions change
        std::unique_ptr<H264Encoder>      h264Encoder_;
        std::unique_ptr<OpenH264Encoder>  oh264Encoder_;
        std::unique_ptr<H264Decoder>      h264Decoder_;
        int encoderInitW_ = 0, encoderInitH_ = 0;  // last dimensions encoder was Init'd with
        int decoderInitW_ = 0, decoderInitH_ = 0;  // last dimensions decoder was Init'd with
        std::unique_ptr<OpusAudioEncoder> opusEncoder_;
        std::unique_ptr<OpusAudioDecoder> opusDecoder_;

        // Adaptive bitrate
        std::atomic<int> adaptiveBitrate_{2000000};
        std::chrono::steady_clock::time_point lastAdaptTime_;

        // Reusable serialization buffer (avoids alloc per frame)
        std::vector<uint8_t> sendBuf_;

        // Reusable buffers to avoid per-frame allocations
        std::vector<int16_t> audioSampleBuf_;   // AudioOnce reusable sample buffer
        std::vector<uint8_t> encodeSendBuf_;    // EncodeAndSend reusable serialization buffer
    };

} // namespace eighty
