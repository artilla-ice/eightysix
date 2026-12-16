#pragma once

#include <Speech/ISpeechRecognizer.hpp>
#include <Audio/AudioService.hpp>
#include <Threading/ThreadRegistry.hpp>
#include <Stopwatch.hpp>
#include <memory>
#include <mutex>
#include <atomic>
#include <string>
#include <vector>
#include <functional>
#include <future>

namespace eighty
{

    enum class SpeechServiceState
    {
        Idle,
        Listening,
        Processing,
        Error
    };

    struct SpeechServiceStatus
    {
        SpeechServiceState state   = SpeechServiceState::Idle;
        std::string        engineName;
        std::string        modelName;
        std::string        partialText;
        std::string        error;
        double             lastRecognitionMs = 0.0;  // latency of last final result
        double             avgRecognitionMs  = 0.0;  // rolling average
        int                totalRecognitions = 0;
    };

    class SpeechService
    {
    public:
        SpeechService(AudioService& audio, ThreadRegistry& threads);
        ~SpeechService();

        // Engine registration
        void RegisterEngine(std::unique_ptr<ISpeechRecognizer> engine);
        bool SetActiveEngine(const std::string& name);
        ISpeechRecognizer* GetActiveEngine() const;
        std::string ActiveEngineName() const;
        const std::vector<std::unique_ptr<ISpeechRecognizer>>& GetEngines() const { return engines_; }
        std::vector<std::string> AvailableEngineNames() const;

        // Initialize the active engine with given config
        bool InitializeEngine(const SpeechConfig& config);

        // Model management
        void SetModelPath(const std::string& path) { modelPath_ = path; }
        std::string GetModelPath() const { return modelPath_; }
        std::vector<std::string> EnumerateModels() const;
        bool SwitchModel(const std::string& modelPath);

        // Start/stop listening loop (captures audio + feeds to STT)
        void StartListening();
        void StopListening();
        bool IsListening() const { return listening_.load(); }

        // Poll for completed transcription (call from UI thread)
        // Returns empty string if no result ready
        std::string ConsumeResult();
        bool HasResult() const;

        // Current status (safe to call from UI thread)
        SpeechServiceStatus GetStatus() const;

    private:
        void ListenLoop();

        AudioService&   audio_;
        ThreadRegistry& threads_;

        std::vector<std::unique_ptr<ISpeechRecognizer>> engines_;
        int activeIndex_ = -1;

        std::atomic<bool> listening_{false};
        std::atomic<bool> stopRequested_{false};
        std::future<void> listeningTask_;

        mutable std::mutex statusMutex_;
        SpeechServiceStatus status_;

        mutable std::mutex resultMutex_;
        std::string pendingResult_;
        std::string modelPath_;  // current model path (persisted across start/stop)
    };

} // namespace eighty
