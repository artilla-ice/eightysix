#include <Capture/CaptureStream.hpp>
#include <Capture/DxgiScreenCapture.hpp>
#include <Threading/ThreadRegistry.hpp>
#include <spdlog/spdlog.h>
#include <cstring>
#include <algorithm>

namespace eighty
{

    // ================================================================
    // Wire format v2:
    //   ScreenFrame: [msgType:1][seq:4][timestamp:8][width:2][height:2][codec:1][flags:1][dataLen:4][data:N]
    //   AudioChunk:  [msgType:1][seq:4][timestamp:8][sampleRate:2][channels:1][codec:1][dataLen:4][data:N]
    // ================================================================

    CaptureStream::CaptureStream()
    {
        InitBackend();
    }

    CaptureStream::~CaptureStream()
    {
        StopCapture();
        UnbindClient();
    }

    void CaptureStream::SetThreadRegistry(ThreadRegistry* reg)
    {
        threadRegistry_ = reg;
    }

    void CaptureStream::InitBackend()
    {
        auto dxgi = std::make_unique<DxgiScreenCapture>();
        if (dxgi->IsAvailable())
        {
            capture_ = std::move(dxgi);
            spdlog::info("[CaptureStream] Using DXGI capture backend");
        }
        else
        {
            capture_ = std::make_unique<GdiScreenCapture>();
            spdlog::info("[CaptureStream] Using GDI capture backend (DXGI unavailable)");
        }
    }

    bool CaptureStream::CaptureActiveWindow(CapturedFrame& frame)
    {
        std::lock_guard<std::mutex> lock(captureMutex_);
        return capture_ && capture_->CaptureActiveWindow(frame);
    }

    std::string CaptureStream::GetBackendName() const
    {
        std::lock_guard<std::mutex> lock(captureMutex_);
        return capture_ ? capture_->Name() : "None";
    }

    void CaptureStream::SetBackend(const std::string& name)
    {
        std::unique_ptr<IScreenCapture> newBackend;

        if (name == "DXGI")
        {
            auto dxgi = std::make_unique<DxgiScreenCapture>();
            if (dxgi->IsAvailable())
                newBackend = std::move(dxgi);
            else
            {
                spdlog::warn("[CaptureStream] DXGI not available, keeping current backend");
                return;
            }
        }
        else if (name == "GDI")
        {
            newBackend = std::make_unique<GdiScreenCapture>();
        }
        else
        {
            spdlog::warn("[CaptureStream] Unknown backend: {}", name);
            return;
        }

        {
            std::lock_guard<std::mutex> lock(captureMutex_);
            capture_ = std::move(newBackend);
        }
        spdlog::info("[CaptureStream] Switched to {} backend", name);
    }

    void CaptureStream::SetConfig(const CaptureStreamConfig& cfg)
    {
        CaptureStreamConfig oldCfg;
        {
            std::lock_guard<std::mutex> lock(configMutex_);
            oldCfg = config_;
            config_ = cfg;
            config_.targetFps = std::clamp(config_.targetFps, 1, 144);
        }

        // Reset H264 state when codec or backend changes so the new codec takes effect.
        // Wait for any pending encode to finish first to avoid use-after-free on the pool thread.
        if (cfg.videoCodec != oldCfg.videoCodec || cfg.h264Backend != oldCfg.h264Backend)
        {
            for (int i = 0; i < 500 && encodePending_.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));

            h264Failed_ = false;
            h264Encoder_.reset();
            oh264Encoder_.reset();
            encoderInitW_ = encoderInitH_ = 0;
            spdlog::info("[CaptureStream] Codec config changed (video={}, backend={}), encoders reset",
                         cfg.videoCodec == VideoCodec::H264 ? "H264" : "JPEG",
                         cfg.h264Backend == H264Backend::OpenH264 ? "OpenH264" : "MF");
        }

        // Reset Opus encoder when audio codec changes
        if (cfg.audioCodec != oldCfg.audioCodec)
        {
            opusEncoder_.reset();
        }
    }

    void CaptureStream::SetPlaybackService(AudioPlaybackService* svc)
    {
        playbackService_ = svc;
    }

    CaptureStreamConfig CaptureStream::GetConfig() const
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        return config_;
    }

    void CaptureStream::SetViewportRegion(const CaptureRect& region)
    {
        std::lock_guard<std::mutex> lock(regionMutex_);
        viewportRegion_ = region;
    }

    int CaptureStream::GetScreenWidth() const
    {
        std::lock_guard<std::mutex> lock(captureMutex_);
        return capture_ ? capture_->ScreenWidth() : 0;
    }

    int CaptureStream::GetScreenHeight() const
    {
        std::lock_guard<std::mutex> lock(captureMutex_);
        return capture_ ? capture_->ScreenHeight() : 0;
    }

    // ------------------------------------------------------------------
    // Local capture (host side)
    // ------------------------------------------------------------------

    void CaptureStream::StartCapture(FeedServer* server, AudioService* audio,
                                      FeedClient* hostClient)
    {
        if (capturing_.load()) return;

        server_ = server;
        hostClient_ = hostClient;
        audioService_ = audio;
        capturing_ = true;
        droppedFrames_ = 0;
        sentFrames_ = 0;
        networkSentFrames_ = 0;
        encodeSkips_ = 0;
        decodeSkips_ = 0;
        decodeCount_ = 0;
        networkSendFps_ = 0.f;
        netSendFrameCount_ = 0;
        lastAdaptTime_ = std::chrono::steady_clock::now();

        // Reset per-session capture state
        captureSeq_ = 0;
        captureFrameCount_ = 0;
        h264Failed_ = false;
        encodePending_ = false;
        captureLastFpsTime_ = std::chrono::steady_clock::now();
        netSendLastFpsTime_ = std::chrono::steady_clock::now();

        CaptureStreamConfig cfg;
        {
            std::lock_guard<std::mutex> lock(configMutex_);
            cfg = config_;
        }

        adaptiveBitrate_ = cfg.h264Bitrate;

        if (cfg.screenEnabled)
        {
            if (threadRegistry_)
            {
                captureWorker_ = &threadRegistry_->StartWorker(
                    "CaptureStream.Video", [this]() { CaptureOnce(); });
            }
            else
            {
                captureThread_ = std::thread(&CaptureStream::CaptureLoop, this);
            }
        }

        // Always start the audio worker when audioService is available.
        // AudioOnce checks config.audioEnabled dynamically, allowing live toggle
        // without restarting capture.
        if (audioService_)
        {
            if (threadRegistry_)
            {
                audioWorker_ = &threadRegistry_->StartWorker(
                    "CaptureStream.Audio", [this]() { AudioOnce(); });
            }
            else
            {
                audioThread_ = std::thread(&CaptureStream::AudioLoop, this);
            }
        }

        spdlog::info("[CaptureStream] Started (backend={}, vcodec={}, acodec={}, fps={}, scale={:.2f}, registry={})",
                     GetBackendName(),
                     cfg.videoCodec == VideoCodec::H264 ? "H264" : "JPEG",
                     cfg.audioCodec == AudioCodec::Opus ? "Opus" : "PCM",
                     cfg.targetFps, cfg.scaleFactor,
                     threadRegistry_ != nullptr);
    }

    void CaptureStream::StopCapture()
    {
        capturing_ = false;

        if (captureWorker_)
        {
            captureWorker_->Stop();
            captureWorker_ = nullptr;
        }
        if (audioWorker_)
        {
            audioWorker_->Stop();
            audioWorker_ = nullptr;
        }
        if (captureThread_.joinable())
            captureThread_.join();
        if (audioThread_.joinable())
            audioThread_.join();

        // Wait for async encode to finish before destroying encoders
        // Bounded wait: if encode is stuck, give up after 500ms
        for (int i = 0; i < 500 && encodePending_.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));

        server_ = nullptr;
        hostClient_ = nullptr;
        audioService_ = nullptr;
        h264Encoder_.reset();
        oh264Encoder_.reset();
        opusEncoder_.reset();
    }

    // ------------------------------------------------------------------
    // CaptureOnce — single iteration for WorkerThread
    // ------------------------------------------------------------------

    void CaptureStream::CaptureOnce()
    {
        CaptureStreamConfig cfg;
        {
            std::lock_guard<std::mutex> lock(configMutex_);
            cfg = config_;
        }
        cfg.targetFps = std::clamp(cfg.targetFps, 1, 144);

        if (!cfg.screenEnabled)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            return;
        }

        auto frameStart = std::chrono::steady_clock::now();

        // 1. Capture screen (reuse rawFrame_ to avoid ~6MB alloc per frame)
        bool captured = false;

        // Read region outside captureMutex_ to avoid nested lock (captureMutex_ -> regionMutex_)
        CaptureRect region;
        if (cfg.regionCapture)
        {
            std::lock_guard<std::mutex> rlock(regionMutex_);
            region = viewportRegion_;
        }

        {
            std::lock_guard<std::mutex> lock(captureMutex_);
            if (cfg.regionCapture && region.width > 0 && region.height > 0)
                captured = capture_->CaptureRegion(rawFrame_, region);
            else
                captured = capture_->CaptureFrame(rawFrame_);
        }

        if (!captured || rawFrame_.pixels.empty())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return;
        }

        // 2. Downscale if needed (uses ParallelFor when threadRegistry available)
        float scale = std::clamp(cfg.scaleFactor, 0.1f, 1.0f);
        int dstW = static_cast<int>(rawFrame_.width * scale);
        int dstH = static_cast<int>(rawFrame_.height * scale);
        dstW = (dstW + 1) & ~1;
        dstH = (dstH + 1) & ~1;

        int encodeW = rawFrame_.width;
        int encodeH = rawFrame_.height;
        std::vector<uint8_t> scaled;

        if (dstW < rawFrame_.width || dstH < rawFrame_.height)
        {
            scaled = Downscale(rawFrame_.pixels.data(), rawFrame_.width, rawFrame_.height, dstW, dstH);
            encodeW = dstW;
            encodeH = dstH;
        }

        bool needsNetwork = (server_ != nullptr) || (hostClient_ != nullptr);

        auto now = std::chrono::steady_clock::now();
        int64_t timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()).count();

        // 3. Check frame age (capture + downscale time)
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - frameStart).count();
        if (elapsed > cfg.maxFrameAge)
        {
            droppedFrames_++;
            return;
        }

        ++captureSeq_;

        // 4. Store raw RGB for local UI immediately
        //    When we need to send to network, copy scaled for UI and move to encode.
        //    When no network, we can move directly.
        {
            std::lock_guard<std::mutex> lock(frameMutex_);
            latestFrame_.seq       = captureSeq_;
            latestFrame_.timestamp = timestamp;
            latestFrame_.width     = static_cast<uint16_t>(encodeW);
            latestFrame_.height    = static_cast<uint16_t>(encodeH);

            if (!scaled.empty())
            {
                // Both UI and encode need scaled data — assign for UI
                latestRawRGB_.assign(scaled.begin(), scaled.end());
            }
            else
            {
                latestRawRGB_.assign(rawFrame_.pixels.begin(), rawFrame_.pixels.end());
            }
            rawWidth_  = encodeW;
            rawHeight_ = encodeH;
        }
        frameSeq_ = captureSeq_;
        decodedSeq_ = captureSeq_;  // host has raw RGB immediately

        // 5. Submit encode+send to thread pool (don't block capture thread)
        if (needsNetwork && threadRegistry_ && !encodePending_.exchange(true))
        {
            // Move pixel data to the pool task — zero-copy handoff
            std::vector<uint8_t> encodePixels = !scaled.empty()
                ? std::move(scaled)
                : std::vector<uint8_t>(rawFrame_.pixels.begin(), rawFrame_.pixels.end());

            uint32_t seq = captureSeq_;
            threadRegistry_->Submit([this, pixels = std::move(encodePixels),
                                     w = encodeW, h = encodeH,
                                     c = cfg, s = seq, t = timestamp]() mutable {
                EncodeAndSend(std::move(pixels), w, h, c, s, t);
            });
        }
        else if (needsNetwork && threadRegistry_)
        {
            // encodePending_ was true — encode still running, frame skipped
            encodeSkips_++;
        }
        else if (needsNetwork && !threadRegistry_)
        {
            // Fallback: synchronous encode on capture thread (no pool available)
            std::vector<uint8_t> encodePixels = !scaled.empty()
                ? std::move(scaled)
                : std::vector<uint8_t>(rawFrame_.pixels.begin(), rawFrame_.pixels.end());
            EncodeAndSend(std::move(encodePixels), encodeW, encodeH, cfg, captureSeq_, timestamp);
        }

        sentFrames_++;
        captureFrameCount_++;

        // FPS tracking
        auto fpsDelta = std::chrono::duration<float>(now - captureLastFpsTime_).count();
        if (fpsDelta >= 1.0f)
        {
            captureFps_ = static_cast<float>(captureFrameCount_) / fpsDelta;
            captureFrameCount_ = 0;
            captureLastFpsTime_ = now;
        }

        // 6. Adaptive bitrate
        if (needsNetwork && cfg.videoCodec == VideoCodec::H264)
            AdaptBitrate();

        // 7. Yield-based FPS pacing (avoids sleep-granularity issues on Windows)
        if (cfg.targetFps > 0)
        {
            auto targetDur = std::chrono::microseconds(1'000'000 / cfg.targetFps);
            auto deadline = frameStart + targetDur;
            while (std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
        }
    }

    // ------------------------------------------------------------------
    // EncodeAndSend — encode + serialize + send (runs on pool thread or inline)
    // ------------------------------------------------------------------

    void CaptureStream::EncodeAndSend(std::vector<uint8_t> pixels, int w, int h,
                                       CaptureStreamConfig cfg, uint32_t seq, int64_t timestamp)
    {
        const uint8_t* encodePixels = pixels.data();
        CompressedFrame netFrame;
        netFrame.width  = static_cast<uint16_t>(w);
        netFrame.height = static_cast<uint16_t>(h);
        netFrame.seq    = seq;
        netFrame.timestamp = timestamp;

        bool encoded = false;

        if (cfg.videoCodec == VideoCodec::H264 && !h264Failed_)
        {
            // Reinit encoders when dimensions change (e.g., scale slider)
            if (w != encoderInitW_ || h != encoderInitH_)
            {
                if (h264Encoder_)  { h264Encoder_.reset();  spdlog::info("[CaptureStream] MF encoder reset ({}x{} -> {}x{})", encoderInitW_, encoderInitH_, w, h); }
                if (oh264Encoder_) { oh264Encoder_.reset(); spdlog::info("[CaptureStream] OpenH264 encoder reset ({}x{} -> {}x{})", encoderInitW_, encoderInitH_, w, h); }
                h264Failed_ = false;  // allow retry with new dimensions
            }

            bool isKey = false;
            std::vector<uint8_t> h264Data;
            int br = adaptiveBitrate_.load();

            if (cfg.h264Backend == H264Backend::OpenH264)
            {
                if (!oh264Encoder_)
                {
                    oh264Encoder_ = std::make_unique<OpenH264Encoder>();
                    if (!oh264Encoder_->Init(w, h, br, cfg.targetFps))
                    {
                        spdlog::warn("[CaptureStream] OpenH264 init failed");
                        oh264Encoder_.reset();
                    }
                    else
                        encoderInitW_ = w, encoderInitH_ = h;
                }
                if (oh264Encoder_ && oh264Encoder_->Encode(encodePixels, w, h, h264Data, isKey))
                    encoded = true;
            }

            if (!encoded && cfg.h264Backend == H264Backend::MF)
            {
                if (!h264Encoder_)
                {
                    h264Encoder_ = std::make_unique<H264Encoder>();
                    if (!h264Encoder_->Init(w, h, br, cfg.targetFps))
                    {
                        spdlog::warn("[CaptureStream] MF H264 init failed");
                        h264Encoder_.reset();
                    }
                    else
                        encoderInitW_ = w, encoderInitH_ = h;
                }
                if (h264Encoder_ && h264Encoder_->Encode(encodePixels, w, h, h264Data, isKey))
                    encoded = true;
            }

            if (encoded)
            {
                netFrame.codec = VideoCodec::H264;
                netFrame.flags = isKey ? 1 : 0;
                netFrame.data  = std::move(h264Data);
            }
            else
            {
                h264Failed_ = true;
                spdlog::warn("[CaptureStream] H264 failed, falling back to JPEG for this session");
            }
        }

        if (!encoded)
        {
            // JPEG adaptive quality: if frame exceeds 1MB, re-encode at lower quality.
            // Prevents massive packets that overwhelm unreliable UDP delivery.
            constexpr size_t kMaxJpegBytes = 1024 * 1024;  // 1MB max per frame
            int quality = std::clamp(cfg.jpegQuality, 1, 100);
            auto jpegData = jpeg::Encode(encodePixels, w, h, quality);

            // Auto-reduce quality if frame is too large for reliable UDP delivery
            while (jpegData.size() > kMaxJpegBytes && quality > 30)
            {
                quality = std::max(30, quality - 15);
                jpegData = jpeg::Encode(encodePixels, w, h, quality);
            }

            if (jpegData.empty())
            {
                encodePending_ = false;
                return;
            }
            netFrame.codec = VideoCodec::JPEG;
            netFrame.flags = 0;
            netFrame.data  = std::move(jpegData);
        }

        lastSentCodec_ = netFrame.codec;

        if (!netFrame.data.empty())
        {
            // Serialize into a LOCAL buffer — not sendBuf_ which is shared with AudioOnce
            constexpr size_t kHeader = 1 + 4 + 8 + 2 + 2 + 1 + 1 + 4;
            uint32_t dataLen = static_cast<uint32_t>(netFrame.data.size());
            std::vector<uint8_t> buf(kHeader + dataLen);
            uint8_t* ptr = buf.data();

            *ptr++ = static_cast<uint8_t>(NetMsgType::ScreenFrame);
            memcpy(ptr, &netFrame.seq, 4);       ptr += 4;
            memcpy(ptr, &netFrame.timestamp, 8); ptr += 8;
            memcpy(ptr, &netFrame.width, 2);     ptr += 2;
            memcpy(ptr, &netFrame.height, 2);    ptr += 2;
            *ptr++ = static_cast<uint8_t>(netFrame.codec);
            *ptr++ = netFrame.flags;
            memcpy(ptr, &dataLen, 4);            ptr += 4;
            memcpy(ptr, netFrame.data.data(), dataLen);

            // Send via thread-safe paths only
            if (server_)
                server_->QueueStreamPacket(buf.data(), buf.size());
            if (hostClient_)
                hostClient_->SendStreamPacket(std::move(buf));

            // Diagnostic: track actual network sends
            networkSentFrames_++;
            netSendFrameCount_++;
            auto now = std::chrono::steady_clock::now();
            float elapsed = std::chrono::duration<float>(now - netSendLastFpsTime_).count();
            if (elapsed >= 1.0f)
            {
                networkSendFps_ = static_cast<float>(netSendFrameCount_) / elapsed;
                netSendFrameCount_ = 0;
                netSendLastFpsTime_ = now;
            }
        }

        encodePending_ = false;
    }

    // CaptureLoop — fallback when no ThreadRegistry
    void CaptureStream::CaptureLoop()
    {
        while (capturing_.load())
            CaptureOnce();
    }

    // ------------------------------------------------------------------
    // AudioOnce — single iteration for WorkerThread
    // ------------------------------------------------------------------

    void CaptureStream::AudioOnce()
    {
        CaptureStreamConfig cfg;
        {
            std::lock_guard<std::mutex> lock(configMutex_);
            cfg = config_;
        }

        if (!cfg.audioEnabled || !audioService_)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            return;
        }

        // Auto-start audio capture when enabled via toggle (avoids requiring restart)
        if (!audioService_->IsCapturing())
        {
            audioService_->StartCapture();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            return;
        }

        int sampleRate = 16000;
        auto info = audioService_->GetInfo();
        if (info.sampleRate > 0) sampleRate = info.sampleRate;

        size_t samplesNeeded = static_cast<size_t>(sampleRate * cfg.audioChunkMs / 1000);
        audioSampleBuf_.clear();
        size_t read = audioService_->ReadSamples(audioSampleBuf_, samplesNeeded);

        if (read == 0)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return;
        }

        auto now = std::chrono::steady_clock::now();
        int64_t timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()).count();

        uint32_t seq = audioSeq_.load() + 1;

        AudioChunk chunk;
        chunk.seq        = seq;
        chunk.timestamp  = timestamp;
        chunk.sampleRate = static_cast<uint16_t>(sampleRate);
        chunk.channels   = 1;
        chunk.samples    = std::move(audioSampleBuf_);

        {
            std::lock_guard<std::mutex> lock(audioMutex_);
            latestAudio_ = chunk;
        }
        audioSeq_ = seq;

        if (server_ || hostClient_)
        {
            bool serialized = false;

            if (cfg.audioCodec == AudioCodec::Opus)
            {
                if (!opusEncoder_)
                {
                    opusEncoder_ = std::make_unique<OpusAudioEncoder>();
                    if (!opusEncoder_->Init(sampleRate, 1, cfg.opusBitrate))
                        opusEncoder_.reset();
                }

                if (opusEncoder_)
                {
                    auto encoded = opusEncoder_->Encode(chunk.samples.data(),
                                                         static_cast<int>(chunk.samples.size()));
                    if (!encoded.empty())
                    {
                        SerializeAudioInto(chunk.seq, chunk.timestamp,
                                           chunk.sampleRate, chunk.channels,
                                           AudioCodec::Opus,
                                           encoded.data(), encoded.size());
                        serialized = true;
                    }
                }
            }

            if (!serialized)
            {
                SerializeAudioInto(chunk.seq, chunk.timestamp,
                                   chunk.sampleRate, chunk.channels,
                                   AudioCodec::PCM,
                                   reinterpret_cast<const uint8_t*>(chunk.samples.data()),
                                   chunk.samples.size() * 2);
            }

            SendSerializedPacket();
        }
    }

    // AudioLoop — fallback when no ThreadRegistry
    void CaptureStream::AudioLoop()
    {
        while (capturing_.load())
            AudioOnce();
    }

    // ------------------------------------------------------------------
    // Adaptive bitrate
    // ------------------------------------------------------------------

    void CaptureStream::AdaptBitrate()
    {
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<float>(now - lastAdaptTime_).count() < 1.0f)
            return;
        lastAdaptTime_ = now;

        float rtt = -1.f;
        float loss = 0.f;

        if (hostClient_)
        {
            rtt  = hostClient_->GetLatencyMs();
            loss = hostClient_->GetPacketLoss();
        }

        if (rtt < 0.f) return;

        int bitrate = adaptiveBitrate_.load();
        constexpr int kMin = 200000;
        constexpr int kMax = 8000000;

        if (rtt > 150.f || loss > 0.05f)
        {
            bitrate = std::max(static_cast<int>(bitrate * 0.7), kMin);
        }
        else if (rtt < 50.f && loss < 0.01f)
        {
            bitrate = std::min(static_cast<int>(bitrate * 1.1), kMax);
        }

        adaptiveBitrate_ = bitrate;
        if (h264Encoder_ && h264Encoder_->IsInitialized())
            h264Encoder_->SetBitrate(bitrate);
        if (oh264Encoder_ && oh264Encoder_->IsInitialized())
            oh264Encoder_->SetBitrate(bitrate);
    }

    // ------------------------------------------------------------------
    // Remote receive (client side)
    // ------------------------------------------------------------------

    void CaptureStream::BindClient(FeedClient* client)
    {
        UnbindClient();

        // Reset receive state so a restarted sender isn't blocked by old seq
        {
            std::lock_guard<std::mutex> lock(frameMutex_);
            latestFrame_ = CompressedFrame{};
            latestRawRGB_.clear();
            rawWidth_ = rawHeight_ = 0;
            needsDecode_ = false;
        }
        frameSeq_ = 0;
        decodedSeq_ = 0;
        droppedFrames_ = 0;
        decodeSkips_ = 0;
        decodeCount_ = 0;
        decoding_ = false;
        lastAudioChunkMs_ = 0;
        h264Decoder_.reset();
        decoderInitW_ = decoderInitH_ = 0;

        client_ = client;
        if (client_)
        {
            client_->SetStreamPacketCallback([this](const uint8_t* data, size_t len)
            {
                HandleStreamPacket(data, len);
            });
        }
    }

    void CaptureStream::UnbindClient()
    {
        if (client_)
        {
            client_->SetStreamPacketCallback(nullptr);
            client_ = nullptr;
        }
    }

    // ------------------------------------------------------------------
    // Accessors
    // ------------------------------------------------------------------

    CompressedFrame CaptureStream::GetLatestFrame() const
    {
        std::lock_guard<std::mutex> lock(frameMutex_);
        return latestFrame_;
    }

    std::vector<uint8_t> CaptureStream::GetLatestRawRGB(int& w, int& h)
    {
        std::lock_guard<std::mutex> lock(frameMutex_);

        // Synchronous fallback: decode here if no ThreadRegistry for async decode
        if (!threadRegistry_ && needsDecode_ && !latestFrame_.data.empty())
        {
            int fw = latestFrame_.width, fh = latestFrame_.height;
            std::vector<uint8_t> rgb;

            if (h264Decoder_ && (fw != decoderInitW_ || fh != decoderInitH_))
                h264Decoder_.reset();

            if (latestFrame_.codec == VideoCodec::H264)
            {
                if (!h264Decoder_)
                {
                    h264Decoder_ = std::make_unique<H264Decoder>();
                    h264Decoder_->Init(fw, fh);
                    decoderInitW_ = fw;
                    decoderInitH_ = fh;
                }
                h264Decoder_->Decode(latestFrame_.data.data(), latestFrame_.data.size(), fw, fh, rgb);
            }
            else
            {
                rgb = jpeg::Decode(latestFrame_.data.data(),
                                   static_cast<int>(latestFrame_.data.size()), fw, fh);
            }

            if (!rgb.empty())
            {
                latestRawRGB_ = std::move(rgb);
                rawWidth_  = fw;
                rawHeight_ = fh;
                decodedSeq_ = latestFrame_.seq;
            }
            needsDecode_ = false;
        }

        w = rawWidth_;
        h = rawHeight_;
        return latestRawRGB_;
    }

    size_t CaptureStream::GetLatestRawRGBInto(std::vector<uint8_t>& buf, int& w, int& h)
    {
        std::lock_guard<std::mutex> lock(frameMutex_);

        // Synchronous fallback: decode here if no ThreadRegistry for async decode
        if (!threadRegistry_ && needsDecode_ && !latestFrame_.data.empty())
        {
            int fw = latestFrame_.width, fh = latestFrame_.height;
            std::vector<uint8_t> rgb;

            if (h264Decoder_ && (fw != decoderInitW_ || fh != decoderInitH_))
                h264Decoder_.reset();

            if (latestFrame_.codec == VideoCodec::H264)
            {
                if (!h264Decoder_)
                {
                    h264Decoder_ = std::make_unique<H264Decoder>();
                    h264Decoder_->Init(fw, fh);
                    decoderInitW_ = fw;
                    decoderInitH_ = fh;
                }
                h264Decoder_->Decode(latestFrame_.data.data(), latestFrame_.data.size(), fw, fh, rgb);
            }
            else
            {
                rgb = jpeg::Decode(latestFrame_.data.data(),
                                   static_cast<int>(latestFrame_.data.size()), fw, fh);
            }

            if (!rgb.empty())
            {
                latestRawRGB_ = std::move(rgb);
                rawWidth_  = fw;
                rawHeight_ = fh;
                decodedSeq_ = latestFrame_.seq;
            }
            needsDecode_ = false;
        }

        w = rawWidth_;
        h = rawHeight_;
        if (latestRawRGB_.empty()) return 0;
        size_t size = latestRawRGB_.size();
        // Swap instead of copy: caller gets decoded data, we get caller's old buffer for reuse
        buf.swap(latestRawRGB_);
        return size;
    }

    AudioChunk CaptureStream::GetLatestAudioChunk() const
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        return latestAudio_;
    }

    float CaptureStream::GetTimeSinceLastAudio() const
    {
        int64_t last = lastAudioChunkMs_.load();
        if (last == 0) return -1.f;
        auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        return static_cast<float>(nowMs - last) / 1000.f;
    }

    float CaptureStream::GetTimeSinceLastFrame() const
    {
        std::lock_guard<std::mutex> lock(frameMutex_);
        if (frameArrivalTime_.time_since_epoch().count() == 0) return -1.f;
        return std::chrono::duration<float>(
            std::chrono::steady_clock::now() - frameArrivalTime_).count();
    }

    uint32_t CaptureStream::GetSeqGap() const
    {
        uint32_t received = frameSeq_.load();
        uint32_t decoded  = decodedSeq_.load();
        return (received > decoded) ? (received - decoded) : 0;
    }

    // ------------------------------------------------------------------
    // Async decode via ThreadRegistry
    // ------------------------------------------------------------------

    void CaptureStream::SubmitDecode()
    {
        if (!threadRegistry_)
            return;

        // Only one decode at a time
        if (decoding_.exchange(true))
        {
            decodeSkips_++;
            return;
        }

        CompressedFrame frameCopy;
        std::chrono::steady_clock::time_point arrivalTime;
        {
            std::lock_guard<std::mutex> lock(frameMutex_);
            if (!needsDecode_ || latestFrame_.data.empty())
            {
                decoding_ = false;
                return;
            }
            frameCopy = std::move(latestFrame_);
            arrivalTime = frameArrivalTime_;
            needsDecode_ = false;
        }

        threadRegistry_->Submit([this, frame = std::move(frameCopy), arrivalTime]() mutable {
            int fw = frame.width, fh = frame.height;
            std::vector<uint8_t> rgb;

            {
                std::lock_guard<std::mutex> lock(decodeMutex_);

                // Reinit decoder when dimensions or codec change
                if (h264Decoder_ && (fw != decoderInitW_ || fh != decoderInitH_))
                {
                    h264Decoder_.reset();
                    spdlog::info("[CaptureStream] Decoder reset ({}x{} -> {}x{})", decoderInitW_, decoderInitH_, fw, fh);
                }

                if (frame.codec == VideoCodec::H264)
                {
                    if (!h264Decoder_)
                    {
                        h264Decoder_ = std::make_unique<H264Decoder>();
                        h264Decoder_->Init(fw, fh);
                        decoderInitW_ = fw;
                        decoderInitH_ = fh;
                    }
                    h264Decoder_->Decode(frame.data.data(), frame.data.size(), fw, fh, rgb);
                }
                else
                {
                    rgb = jpeg::Decode(frame.data.data(),
                                       static_cast<int>(frame.data.size()), fw, fh);
                }
            }

            if (!rgb.empty())
            {
                std::lock_guard<std::mutex> lock(frameMutex_);
                latestRawRGB_ = std::move(rgb);
                rawWidth_ = fw;
                rawHeight_ = fh;
            }

            decodeCount_++;
            decodedSeq_ = frame.seq;  // signal UI that decoded data is ready
            decodeDelayMs_ = std::chrono::duration<float, std::milli>(
                std::chrono::steady_clock::now() - arrivalTime).count();
            decoding_ = false;

            // If a newer frame arrived while decoding, chain next decode
            bool moreWork = false;
            {
                std::lock_guard<std::mutex> lock(frameMutex_);
                moreWork = needsDecode_;
            }
            if (moreWork)
                SubmitDecode();
        });
    }

    // ------------------------------------------------------------------
    // Serialization (v2 wire format) — writes into reusable sendBuf_
    // ------------------------------------------------------------------

    void CaptureStream::SerializeFrameInto(const CompressedFrame& frame)
    {
        // [msgType:1][seq:4][timestamp:8][width:2][height:2][codec:1][flags:1][dataLen:4][data:N]
        constexpr size_t kHeader = 1 + 4 + 8 + 2 + 2 + 1 + 1 + 4;
        uint32_t dataLen = static_cast<uint32_t>(frame.data.size());
        size_t total = kHeader + dataLen;

        sendBuf_.resize(total);
        uint8_t* ptr = sendBuf_.data();

        *ptr++ = static_cast<uint8_t>(NetMsgType::ScreenFrame);
        memcpy(ptr, &frame.seq, 4);       ptr += 4;
        memcpy(ptr, &frame.timestamp, 8); ptr += 8;
        memcpy(ptr, &frame.width, 2);     ptr += 2;
        memcpy(ptr, &frame.height, 2);    ptr += 2;
        *ptr++ = static_cast<uint8_t>(frame.codec);
        *ptr++ = frame.flags;
        memcpy(ptr, &dataLen, 4);         ptr += 4;
        memcpy(ptr, frame.data.data(), dataLen);
    }

    void CaptureStream::SerializeAudioInto(
        uint32_t seq, int64_t timestamp, uint16_t sampleRate,
        uint8_t channels, AudioCodec codec,
        const uint8_t* data, size_t dataLen)
    {
        // [msgType:1][seq:4][timestamp:8][sampleRate:2][channels:1][codec:1][dataLen:4][data:N]
        constexpr size_t kHeader = 1 + 4 + 8 + 2 + 1 + 1 + 4;
        size_t total = kHeader + dataLen;

        sendBuf_.resize(total);
        uint8_t* ptr = sendBuf_.data();

        *ptr++ = static_cast<uint8_t>(NetMsgType::AudioChunk);
        memcpy(ptr, &seq, 4);        ptr += 4;
        memcpy(ptr, &timestamp, 8);  ptr += 8;
        memcpy(ptr, &sampleRate, 2); ptr += 2;
        *ptr++ = channels;
        *ptr++ = static_cast<uint8_t>(codec);
        uint32_t len32 = static_cast<uint32_t>(dataLen);
        memcpy(ptr, &len32, 4);      ptr += 4;
        if (dataLen > 0)
            memcpy(ptr, data, dataLen);
    }

    void CaptureStream::SendSerializedPacket()
    {
        if (sendBuf_.empty()) return;
        if (server_)
            server_->QueueStreamPacket(sendBuf_.data(), sendBuf_.size());
        if (hostClient_)
        {
            // Move the buffer to avoid a full-frame copy into the send queue.
            // sendBuf_ will be resized (reusing capacity) on the next frame.
            hostClient_->SendStreamPacket(std::move(sendBuf_));
        }
    }

    // ------------------------------------------------------------------
    // Deserialization (v2 wire format)
    // ------------------------------------------------------------------

    void CaptureStream::HandleStreamPacket(const uint8_t* data, size_t len)
    {
        if (len < 1) return;
        auto msgType = static_cast<NetMsgType>(data[0]);

        switch (msgType)
        {
        case NetMsgType::ScreenFrame: HandleScreenFrame(data, len); break;
        case NetMsgType::AudioChunk:  HandleAudioChunk(data, len);  break;
        default: break;
        }
    }

    void CaptureStream::HandleScreenFrame(const uint8_t* data, size_t len)
    {
        // [msgType:1][seq:4][timestamp:8][width:2][height:2][codec:1][flags:1][dataLen:4][data:N]
        constexpr size_t kHeaderSize = 1 + 4 + 8 + 2 + 2 + 1 + 1 + 4;
        if (len < kHeaderSize) return;

        CompressedFrame frame;
        const uint8_t* ptr = data + 1;
        memcpy(&frame.seq, ptr, 4);       ptr += 4;
        memcpy(&frame.timestamp, ptr, 8); ptr += 8;
        memcpy(&frame.width, ptr, 2);     ptr += 2;
        memcpy(&frame.height, ptr, 2);    ptr += 2;
        frame.codec = static_cast<VideoCodec>(*ptr++);
        frame.flags = *ptr++;
        uint32_t dataLen;
        memcpy(&dataLen, ptr, 4);         ptr += 4;

        if (len < kHeaderSize + dataLen) return;

        lastReceivedCodec_ = frame.codec;
        lastFrameBytes_ = static_cast<int>(dataLen);

        // Drop old frames — but detect sender restart (seq jumps back to near 0)
        bool seqReset = false;
        {
            std::lock_guard<std::mutex> lock(frameMutex_);
            if (frame.seq <= latestFrame_.seq)
            {
                if (latestFrame_.seq - frame.seq < 1000)
                {
                    droppedFrames_++;
                    return;
                }
                spdlog::info("[CaptureStream] Sender seq reset detected ({} -> {})", latestFrame_.seq, frame.seq);
                seqReset = true;
            }
        }

        if (seqReset)
        {
            std::lock_guard<std::mutex> dlock(decodeMutex_);
            h264Decoder_.reset();
        }

        // Burst detection: if frames arrive much faster than the stream FPS,
        // we're draining a buffer backlog. Drop intermediate frames — only
        // decode the latest to catch up to real-time.
        auto now = std::chrono::steady_clock::now();
        float msSinceLastArrival = std::chrono::duration<float, std::milli>(
            now - lastVideoArrival_).count();
        lastVideoArrival_ = now;

        // If this frame arrived < 2ms after the previous one, it's part of a burst.
        // Don't decode it — just update the compressed frame for the next decode cycle.
        bool isBurst = (msSinceLastArrival < 2.0f) && (frameSeq_.load() > 0);

        frame.data.assign(ptr, ptr + dataLen);
        uint32_t seq = frame.seq;

        // Store compressed frame — decode is deferred (async via pool, or sync in GetLatestRawRGB)
        {
            std::lock_guard<std::mutex> lock(frameMutex_);
            latestFrame_ = std::move(frame);
            needsDecode_ = true;
            frameArrivalTime_ = now;
        }
        frameSeq_ = seq;

        // During bursts, skip decode to drain the backlog quickly.
        // The decode chain will pick up the latest frame when it finishes.
        if (isBurst && decoding_.load())
        {
            droppedFrames_++;
            return;
        }

        // Submit async decode to thread pool
        SubmitDecode();
    }

    void CaptureStream::HandleAudioChunk(const uint8_t* data, size_t len)
    {
        // [msgType:1][seq:4][timestamp:8][sampleRate:2][channels:1][codec:1][dataLen:4][data:N]
        constexpr size_t kHeaderSize = 1 + 4 + 8 + 2 + 1 + 1 + 4;
        if (len < kHeaderSize) return;

        lastAudioChunkMs_ = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

        AudioChunk chunk;
        const uint8_t* ptr = data + 1;
        memcpy(&chunk.seq, ptr, 4);        ptr += 4;
        memcpy(&chunk.timestamp, ptr, 8);  ptr += 8;
        memcpy(&chunk.sampleRate, ptr, 2); ptr += 2;
        chunk.channels = *ptr++;
        auto audioCodec = static_cast<AudioCodec>(*ptr++);
        uint32_t dataLen;
        memcpy(&dataLen, ptr, 4);          ptr += 4;

        if (len < kHeaderSize + dataLen) return;

        lastReceivedAudioCodec_ = audioCodec;
        lastAudioChunkBytes_ = static_cast<int>(dataLen);

        if (audioCodec == AudioCodec::Opus)
        {
            if (!opusDecoder_)
            {
                opusDecoder_ = std::make_unique<OpusAudioDecoder>();
                opusDecoder_->Init(chunk.sampleRate, chunk.channels);
            }
            chunk.samples = opusDecoder_->Decode(ptr, dataLen);
        }
        else
        {
            uint32_t sampleCount = dataLen / 2;
            chunk.samples.resize(sampleCount);
            if (sampleCount > 0)
                memcpy(chunk.samples.data(), ptr, sampleCount * 2);
        }

        // Feed decoded audio to playback service (receiver side)
        if (playbackService_ && !chunk.samples.empty())
        {
            if (!playbackService_->IsPlaying())
                playbackService_->StartPlayback(-1, chunk.sampleRate, chunk.channels);

            playbackService_->WriteSamples(chunk.samples.data(), chunk.samples.size());
        }

        uint32_t seq = chunk.seq;
        {
            std::lock_guard<std::mutex> lock(audioMutex_);
            latestAudio_ = std::move(chunk);
        }
        audioSeq_ = seq;
    }

    // ------------------------------------------------------------------
    // Downscale (uses ParallelFor when ThreadRegistry available)
    // ------------------------------------------------------------------

    std::vector<uint8_t> CaptureStream::Downscale(const uint8_t* rgb, int srcW, int srcH,
                                                    int dstW, int dstH)
    {
        size_t outSize = static_cast<size_t>(dstW) * dstH * 3;
        std::vector<uint8_t> out(outSize);

        if (threadRegistry_)
        {
            auto* outPtr = out.data();
            threadRegistry_->ParallelFor(static_cast<size_t>(dstH),
                [&, outPtr](size_t begin, size_t end)
                {
                    for (size_t y = begin; y < end; ++y)
                    {
                        int srcY = static_cast<int>(y) * srcH / dstH;
                        for (int x = 0; x < dstW; ++x)
                        {
                            int srcX = x * srcW / dstW;
                            const uint8_t* src = rgb + (srcY * srcW + srcX) * 3;
                            uint8_t* dst = outPtr + (y * dstW + x) * 3;
                            dst[0] = src[0];
                            dst[1] = src[1];
                            dst[2] = src[2];
                        }
                    }
                }, 64);  // min 64 rows per thread
        }
        else
        {
            for (int y = 0; y < dstH; ++y)
            {
                int srcY = y * srcH / dstH;
                for (int x = 0; x < dstW; ++x)
                {
                    int srcX = x * srcW / dstW;
                    const uint8_t* src = rgb + (srcY * srcW + srcX) * 3;
                    uint8_t* dst = out.data() + (y * dstW + x) * 3;
                    dst[0] = src[0];
                    dst[1] = src[1];
                    dst[2] = src[2];
                }
            }
        }

        return out;
    }

} // namespace eighty
