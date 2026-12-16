#pragma once

#include <Speech/ISpeechRecognizer.hpp>
#include <memory>

namespace eighty
{

    // Vosk speech recognizer — default STT engine.
    // Requires: libvosk (download from alphacephei.com/vosk)
    //   - Set HAS_VOSK define and link libvosk
    //   - Download a model (e.g. vosk-model-small-en-us-0.15) to config/models/vosk/
    class VoskRecognizer : public ISpeechRecognizer
    {
    public:
        VoskRecognizer();
        ~VoskRecognizer() override;

        std::string Name() const override { return "Vosk"; }
        bool IsAvailable() const override;

        bool Initialize(const SpeechConfig& config) override;
        void Shutdown() override;

        SpeechResult FeedSamples(const int16_t* samples, size_t count) override;
        SpeechResult Flush() override;
        void Reset() override;

        SpeechRecognizerInfo GetInfo() const override;
        std::string GetError() const override;

    private:
#ifdef HAS_VOSK
        void* model_      = nullptr;   // VoskModel*
        void* recognizer_  = nullptr;   // VoskRecognizer*
        std::unique_ptr<VoskRecognizer> spanish_;
        SpeechResult FinishSegment(bool flush);
#endif
        SpeechEngineState state_ = SpeechEngineState::Uninitialized;
        std::string modelPath_;
        std::string error_;
    };

} // namespace eighty
