#include <Speech/SpeechService.hpp>
#include <Paths.hpp>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <chrono>
#include <thread>
#include <filesystem>

namespace eighty
{

    SpeechService::SpeechService(AudioService& audio, ThreadRegistry& threads)
        : audio_(audio), threads_(threads)
    {}

    SpeechService::~SpeechService()
    {
        StopListening();
    }

    void SpeechService::RegisterEngine(std::unique_ptr<ISpeechRecognizer> engine)
    {
        if (!engine) return;
        spdlog::info("[SpeechService] Registered engine '{}' (available={})",
                     engine->Name(), engine->IsAvailable());
        engines_.push_back(std::move(engine));

        // Auto-select first available engine
        if (activeIndex_ < 0)
        {
            for (int i = 0; i < (int)engines_.size(); ++i)
            {
                if (engines_[i]->IsAvailable())
                {
                    activeIndex_ = i;
                    spdlog::info("[SpeechService] Auto-selected engine '{}'", engines_[i]->Name());
                    break;
                }
            }
        }
    }

    bool SpeechService::SetActiveEngine(const std::string& name)
    {
        for (int i = 0; i < (int)engines_.size(); ++i)
        {
            if (engines_[i]->Name() == name)
            {
                if (!engines_[i]->IsAvailable())
                {
                    spdlog::warn("[SpeechService] Engine '{}' is not available", name);
                    return false;
                }
                // Shutdown previous if different
                if (activeIndex_ >= 0 && activeIndex_ != i)
                    engines_[activeIndex_]->Shutdown();
                activeIndex_ = i;
                spdlog::info("[SpeechService] Switched to engine '{}'", name);
                return true;
            }
        }
        return false;
    }

    ISpeechRecognizer* SpeechService::GetActiveEngine() const
    {
        if (activeIndex_ >= 0 && activeIndex_ < (int)engines_.size())
            return engines_[activeIndex_].get();
        return nullptr;
    }

    std::string SpeechService::ActiveEngineName() const
    {
        auto* e = GetActiveEngine();
        return e ? e->Name() : "(none)";
    }

    std::vector<std::string> SpeechService::AvailableEngineNames() const
    {
        std::vector<std::string> names;
        for (auto& e : engines_)
            if (e->IsAvailable())
                names.push_back(e->Name());
        return names;
    }

    bool SpeechService::InitializeEngine(const SpeechConfig& config)
    {
        auto* e = GetActiveEngine();
        if (!e) return false;
        bool ok = e->Initialize(config);
        if (!ok)
            spdlog::error("[SpeechService] Failed to initialize '{}': {}", e->Name(), e->GetError());
        return ok;
    }

    std::vector<std::string> SpeechService::EnumerateModels() const
    {
        std::vector<std::string> models;
        auto* engine = GetActiveEngine();
        if (!engine) return models;

        std::string engineLower = engine->Name();
        std::transform(engineLower.begin(), engineLower.end(), engineLower.begin(), ::tolower);
        std::string modelsDir = paths::CONFIG_DEFAULT + "models/" + engineLower;

        namespace fs = std::filesystem;
        if (!fs::exists(modelsDir)) return models;

        for (auto& entry : fs::directory_iterator(modelsDir))
        {
            if (entry.is_directory())
                models.push_back(entry.path().string());
        }
        std::sort(models.begin(), models.end());
        return models;
    }

    bool SpeechService::SwitchModel(const std::string& modelPath)
    {
        bool wasListening = listening_.load();
        if (wasListening)
            StopListening();

        auto* engine = GetActiveEngine();
        if (!engine)
        {
            spdlog::error("[SpeechService] No active engine to switch model on");
            return false;
        }

        engine->Shutdown();
        modelPath_ = modelPath;

        SpeechConfig cfg;
        cfg.modelPath = modelPath_;
        cfg.sampleRate = 16000;

        spdlog::info("[SpeechService] Switching model to '{}'", modelPath_);

        if (!engine->Initialize(cfg))
        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_.state = SpeechServiceState::Error;
            status_.error = "Failed to load model: " + engine->GetError();
            spdlog::error("[SpeechService] {}", status_.error);
            return false;
        }

        // Reset latency stats on model switch
        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_.lastRecognitionMs = 0.0;
            status_.avgRecognitionMs  = 0.0;
            status_.totalRecognitions = 0;
            status_.error.clear();
        }

        spdlog::info("[SpeechService] Model loaded: '{}'", modelPath_);

        if (wasListening)
            StartListening();

        return true;
    }

    void SpeechService::StartListening()
    {
        if (listening_.load()) return;

        auto* engine = GetActiveEngine();
        if (!engine || !engine->IsAvailable())
        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_.state = SpeechServiceState::Error;
            status_.error = engine ? "Engine not available" : "No STT engine selected";
            return;
        }

        // Auto-initialize if the engine hasn't been set up yet
        auto info = engine->GetInfo();
        if (info.state == SpeechEngineState::Uninitialized)
        {
            SpeechConfig cfg;
            cfg.sampleRate = 16000;

            if (!modelPath_.empty())
            {
                // Use previously selected model
                cfg.modelPath = modelPath_;
            }
            else
            {
                // Auto-detect: pick first directory in config/models/<engine>/
                auto models = EnumerateModels();
                if (!models.empty())
                    cfg.modelPath = models.front();
            }

            if (cfg.modelPath.empty())
            {
                std::lock_guard<std::mutex> lock(statusMutex_);
                status_.state = SpeechServiceState::Error;
                status_.error = "No model found";
                spdlog::error("[SpeechService] {}", status_.error);
                return;
            }

            modelPath_ = cfg.modelPath;

            spdlog::info("[SpeechService] Auto-initializing '{}' with model '{}'",
                         engine->Name(), cfg.modelPath);

            if (!engine->Initialize(cfg))
            {
                std::lock_guard<std::mutex> lock(statusMutex_);
                status_.state = SpeechServiceState::Error;
                status_.error = "Failed to initialize: " + engine->GetError();
                return;
            }
        }

        if (!audio_.IsCapturing())
        {
            if (!audio_.StartCapture())
            {
                std::lock_guard<std::mutex> lock(statusMutex_);
                status_.state = SpeechServiceState::Error;
                status_.error = "Failed to start audio capture: " + audio_.GetInfo().error;
                return;
            }
        }

        stopRequested_ = false;
        listening_ = true;

        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_.state = SpeechServiceState::Listening;
            status_.engineName = engine->Name();
            // Extract just the folder name from the full model path
            namespace fs = std::filesystem;
            status_.modelName = fs::path(modelPath_).filename().string();
            status_.error.clear();
            status_.partialText.clear();
        }

        listeningTask_ = threads_.Submit([this]() { ListenLoop(); });
        spdlog::info("[SpeechService] Started listening");
    }

    void SpeechService::StopListening()
    {
        if (!listeningTask_.valid()) return;

        stopRequested_ = true;

        // A recognizer must not be destroyed while its worker is still flushing.
        listeningTask_.wait();
        listeningTask_ = {};

        audio_.StopCapture();

        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            status_.state = SpeechServiceState::Idle;
            status_.partialText.clear();
        }

        spdlog::info("[SpeechService] Stopped listening");
    }

    std::string SpeechService::ConsumeResult()
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        std::string result = std::move(pendingResult_);
        pendingResult_.clear();
        return result;
    }

    bool SpeechService::HasResult() const
    {
        std::lock_guard<std::mutex> lock(resultMutex_);
        return !pendingResult_.empty();
    }

    SpeechServiceStatus SpeechService::GetStatus() const
    {
        std::lock_guard<std::mutex> lock(statusMutex_);
        return status_;
    }

    void SpeechService::ListenLoop()
    {
        auto* engine = GetActiveEngine();
        if (!engine)
        {
            listening_ = false;
            return;
        }

        // Larger buffer for Vosk — feed ~100ms chunks (1600 samples at 16kHz)
        // but read as much as available to avoid falling behind.
        std::vector<int16_t> samples;
        samples.reserve(8000);

        // Track latency: time from first audio of an utterance to final result
        Stopwatch utteranceSw;
        utteranceSw.Start();
        // WASAPI loopback stops delivering packets when playback ends. Feed
        // bounded silence so Vosk can finalize without waiting for more audio.
        const bool loopback = audio_.ActiveBackendName() == "WASAPI";
        int idleTicks = 0;

        while (!stopRequested_.load())
        {
            // Read as much as available, up to 8000 samples (~500ms)
            size_t read = audio_.ReadSamples(samples, 8000);
            if (read == 0)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                if (!loopback || idleTicks >= 220 || ++idleTicks < 10) continue;
                samples.assign(160, 0);
                read = samples.size();
            }
            else idleTicks = 0;

            {
                std::lock_guard<std::mutex> lock(statusMutex_);
                status_.state = SpeechServiceState::Processing;
            }

            SpeechResult result = engine->FeedSamples(samples.data(), read);

            if (!result.ok)
            {
                std::lock_guard<std::mutex> lock(statusMutex_);
                status_.state = SpeechServiceState::Error;
                status_.error = result.error;
                break;
            }

            {
                std::lock_guard<std::mutex> lock(statusMutex_);
                status_.state = SpeechServiceState::Listening;
                status_.partialText = result.isFinal ? std::string{} : result.text;
            }

            if (result.isFinal && !result.text.empty())
            {
                utteranceSw.Stop();
                double latencyMs = utteranceSw.ElapsedMs();

                {
                    std::lock_guard<std::mutex> lock(resultMutex_);
                    if (!pendingResult_.empty())
                        pendingResult_ += " ";
                    pendingResult_ += result.text;
                }

                {
                    std::lock_guard<std::mutex> lock(statusMutex_);
                    status_.lastRecognitionMs = latencyMs;
                    status_.totalRecognitions++;
                    // Exponential moving average (alpha=0.3)
                    if (status_.totalRecognitions == 1)
                        status_.avgRecognitionMs = latencyMs;
                    else
                        status_.avgRecognitionMs = status_.avgRecognitionMs * 0.7 + latencyMs * 0.3;
                }

                spdlog::info("[SpeechService] Recognized: {} chars ({})",
                             result.text.size(), Stopwatch::FormatElapsed(latencyMs));

                engine->Reset();
                utteranceSw.Start(); // restart for next utterance
            }
        }

        // Flush remaining audio
        if (engine && stopRequested_.load())
        {
            SpeechResult final_result = engine->Flush();
            if (final_result.ok && !final_result.text.empty())
            {
                std::lock_guard<std::mutex> lock(resultMutex_);
                if (!pendingResult_.empty())
                    pendingResult_ += " ";
                pendingResult_ += final_result.text;
            }
        }

        listening_ = false;
    }

} // namespace eighty
