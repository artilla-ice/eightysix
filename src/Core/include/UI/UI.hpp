#pragma once

#include <Engine.hpp>
#include <App/ExecutionPipeline.hpp>
#include <Http/HttpClient.hpp>
#include <AI/ClaudeChat.hpp>
#include <UI/UIContext.hpp>
#include <UI/UIConstants.hpp>
#include <UI/DashboardPanel.hpp>
#include <UI/ServerLauncherPanel.hpp>
#include <UI/ChatHistory.hpp>
#include <UI/ChatPanel.hpp>
#include <UI/ChatHistoryPanel.hpp>
#include <UI/AppConfig.hpp>
#include <UI/KeybindingPanel.hpp>
#include <UI/ScreenViewerPanel.hpp>
#include <UI/StatsPanel.hpp>
#include <Capture/CaptureStream.hpp>
#include <Service/IAppService.hpp>
#include <Service/LocalAppService.hpp>
#include <Service/RemoteAppService.hpp>
#include <Audio/AudioService.hpp>
#include <Audio/AudioPlaybackService.hpp>
#include <Speech/SpeechService.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <future>

namespace eighty
{
    enum class ViewMode { Normal, ChatOnly, Hidden };

    class UI : public ExecutionPipeline
    {
    public:
        explicit UI(const std::shared_ptr<Engine>& engine);
        ~UI();

        void Init() override;
        void UpdateUI() override;
        void Update() override;

        AppConfig& GetConfig() { return config_; }

    private:
        void ShowDockSpace();
        void ShowMenuBar();
        void ShowOptions();
        void ShowThreadsDebugger();

        void TickUI();

        void DrawChannelTimingsTable(const ThreadDebugInfo& td, float avail);
        void DrawFrameTimeline(const ThreadDebugInfo& td, float avail);
        void DrawHistoryPlots(const ThreadDebugInfo& td, int off, float avail);

        void PushToast(const std::string& msg, const ImVec4& color, float duration = 5.f);
        void RenderToasts();
        void ShowAudioSpeechSettings();
        void ShowAudioPlaybackSettings();
        void ShowStreamSettings();
        void PollSpeechResults();
        void PollInterviewee(bool active);
        void ToggleListening();
        void SelectAudioDevice(int device);

        std::shared_ptr<Engine> engine_;
        AppConfig config_;

        bool showDashboard_       = false;
        bool showChat_            = true;
        bool showThreadsDebugger_ = false;
        bool showStyleEditor_     = false;
        bool showOptions_         = false;
        bool showKeybindings_     = false;
        bool showChatHistory_     = true;
        bool showServerLauncher_  = false;
        bool showScreenViewer_    = false;
        bool showStats_           = false;
        bool dockLayoutBuilt_     = false;

        std::unique_ptr<HttpClient>   httpClient_;
        std::unique_ptr<ClaudeChat>   chat_;

        std::vector<Toast>  toasts_;
        Telemetry           telemetry_;
        EnvOverrides        envOverrides_;
        SystemToggles       systemToggles_;
        ProcessingMode      processingMode_ = ProcessingMode::Local;

        UIContext ctx_;
        void BuildContext();
        void SetupConfigCallbacks();

        ChatHistory                          chatHistory_;
        std::unique_ptr<DashboardPanel>      dashboardPanel_;
        std::unique_ptr<ServerLauncherPanel> serverLauncherPanel_;
        std::unique_ptr<ChatPanel>           chatPanel_;
        std::unique_ptr<ChatHistoryPanel>    chatHistoryPanel_;
        std::unique_ptr<KeybindingPanel>     keybindingPanel_;
        std::unique_ptr<ScreenViewerPanel>   screenViewerPanel_;
        std::unique_ptr<StatsPanel>          statsPanel_;

        // Service layer (local or remote)
        std::unique_ptr<LocalAppService>     localService_;
        std::unique_ptr<RemoteAppService>    remoteService_;
        IAppService*                         activeService_ = nullptr;

        // Audio & Speech services
        std::unique_ptr<AudioService>          audioService_;
        std::unique_ptr<AudioPlaybackService>  playbackService_;
        std::unique_ptr<SpeechService>         speechService_;
        std::unique_ptr<AudioService>          micAudio_;
        std::unique_ptr<SpeechService>         micSpeech_;
        std::unique_ptr<CaptureStream>         captureStream_;

        // Clipboard-to-chat: sends copied text to chat while app is unfocused
        std::string lastClipboard_;
        uint32_t    lastClipboardSeq_   = 0;
        std::future<std::string> clipboardRead_;
        void PollClipboard();

        // Audio device selection (moved from static local)
        int selectedAudioDevice_    = -1;
        bool autoSendOutput_ = false;
        bool outputSession_ = false;
        std::string pendingOutput_;
        double outputReadyAt_ = 0;
        int selectedPlaybackDevice_ = -1;
        float smoothedPlaybackLevel_ = 0.f;

        // View mode: Normal / ChatOnly / Hidden (Ctrl+Shift to cycle)
        ViewMode viewMode_          = ViewMode::Normal;
        bool     ctrlShiftWasDown_  = false;
        void     ApplyViewMode(ViewMode mode);
        void     DrawOverlayStatus(ImGuiViewport* vp);
        // Saved window geometry for restoring Normal mode
        int savedWinX_ = 0, savedWinY_ = 0, savedWinW_ = 0, savedWinH_ = 0;
        bool savedGeometry_ = false;

    };

} // namespace eighty
