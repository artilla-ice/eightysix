#include <UI/UI.hpp>
#include <Stopwatch.hpp>
#include <Net/UdpFeed.hpp>
#include <imgui_stdlib.h>
#include <App/SDL2App.hpp>
#include <Dependencies/Globals.hpp>
#include <GlobalKeys.hpp>
#include <Audio/SDL2AudioCapture.hpp>
#include <Audio/WasapiCapture.hpp>
#include <Audio/MiniAudioCapture.hpp>
#include <Audio/PortAudioCapture.hpp>
#include <Audio/SDL2AudioPlayback.hpp>
#include <Audio/WasapiPlayback.hpp>
#include <Speech/VoskRecognizer.hpp>
#include <Speech/WhisperRecognizer.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <cstdlib>
#include <filesystem>

namespace eighty
{
    UI::UI(const std::shared_ptr<Engine>& engine) : engine_(engine) {}
    UI::~UI() = default;

    void UI::BuildContext()
    {
        ctx_.engine          = engine_.get();
        ctx_.chat            = chat_.get();
        ctx_.service         = activeService_;
        ctx_.toasts          = &toasts_;
        ctx_.telemetry       = &telemetry_;
        ctx_.envOverrides    = &envOverrides_;
        ctx_.systemToggles   = &systemToggles_;
        ctx_.showDashboard   = &showDashboard_;
        ctx_.showServerLauncher = &showServerLauncher_;
        ctx_.processingMode  = &processingMode_;
        ctx_.remoteService   = remoteService_.get();  // may be null initially

        ctx_.connectToServer = [this](const std::string& url) {
            if (url.empty())
            {
                // Switch back to local — ScreenViewerPanel handles stream unbind
                if (remoteService_)
                    remoteService_->GetFeedClient().SetChatRequestCallback(nullptr);
                activeService_ = localService_.get();
                ctx_.service = activeService_;
                ctx_.remoteService = nullptr;
                ctx_.PushToast("Switched to local mode", ui::kToastInfo);
            }
            else
            {
                // Switch to remote
                if (!remoteService_)
                    remoteService_ = std::make_unique<RemoteAppService>(*httpClient_, engine_->threadRegistry_);
                // Identity depends on processing mode: host processes AI locally
                bool isHost = (processingMode_ == ProcessingMode::Local);
                remoteService_->GetFeedClient().SetIdentity(
                    isHost ? NetClientRole::HostClient : NetClientRole::UIClient,
                    isHost ? "Host Client" : "UI Client");
                // If host, wire up chat request handler: process with Claude and respond
                if (isHost && chat_)
                {
                    auto* ui = this;
                    remoteService_->GetFeedClient().SetChatRequestCallback(
                        [ui](uint32_t requestId, const std::string& message,
                             const std::string& /*systemPrompt*/)
                        {
                            ui->engine_->threadRegistry_.Submit(
                                [ui, requestId, message]()
                                {
                                    // Use SendMessageWithSystem to avoid Windows SendMessage macro
                                    auto resp = ui->chat_->SendMessageWithSystem(message, "", {});
                                    ui->remoteService_->GetFeedClient().SendChatResponse(
                                        requestId, resp.ok ? resp.content : resp.error, resp.ok);

                                    if (resp.ok)
                                        ui->remoteService_->GetFeedClient().SendChatSync(
                                            "assistant", resp.content, resp.timestamp);
                                });
                        });
                }

                remoteService_->Connect(url);
                activeService_ = remoteService_.get();
                ctx_.service = activeService_;
                ctx_.remoteService = remoteService_.get();
                // ScreenViewerPanel auto-binds stream on next CheckConnection()
                ctx_.PushToast("Connected to " + url, ui::kToastSuccess);
            }
        };

        ctx_.saveEnv = [this]() {
            if (engine_->globals_)
            {
                std::string envPath = engine_->globals_->GetWorkingFolder() + ".env";
                if (envOverrides_.SaveToFile(envPath))
                    spdlog::info("[UI] Saved .env to {}", envPath);
                else
                    spdlog::error("[UI] Failed to save .env to {}", envPath);
            }
        };

        ctx_.launchServer = [this]() {
            if (serverLauncherPanel_ && !serverLauncherPanel_->IsRunning())
            {
                showServerLauncher_ = true;
                serverLauncherPanel_->Launch();
            }
        };
    }

    void UI::SetupConfigCallbacks()
    {
        config_.RegisterDefaults();

        auto* app = engine_->appInstance_.get();

        // Wire onChange callbacks so toggling a config entry drives the app
        if (auto* e = config_.Find("click_through"))
        {
            e->value = app ? app->GetIgnoreFocus() : false;
            e->onChange = [this](bool v) {
                auto* a = engine_->appInstance_.get();
                if (a) a->SetIgnoreFocus(v);
            };
        }

        if (auto* e = config_.Find("keyboard_focus"))
        {
            e->value = app ? app->GetKeyboardCapture() : false;
            e->onChange = [this](bool v) {
                auto* a = engine_->appInstance_.get();
                if (a) a->SetKeyboardCapture(v);
            };
        }

        if (auto* e = config_.Find("always_on_top"))
        {
            e->value = app ? app->GetAlwaysOnTop() : true;
            e->onChange = [this](bool v) {
                auto* a = engine_->appInstance_.get();
                if (a) a->SetAlwaysOnTop(v);
                auto* g = engine_->globals_.get();
                if (g) g->Set(gk::prefix::APP, gk::key::ALWAYS_ON_TOP, v ? "1" : "0");
            };
        }

        if (auto* e = config_.Find("clipboard_watch"))
        {
            e->value = true;
            // No app-level side effect, PollClipboard reads this directly
        }

        if (auto* e = config_.Find("exclude_capture"))
        {
            e->value = app ? app->GetExcludeFromCapture() : true;
            e->onChange = [this](bool v) {
                auto* a = engine_->appInstance_.get();
                if (a) a->SetExcludeFromCapture(v);
                auto* g = engine_->globals_.get();
                if (g) g->Set(gk::prefix::APP, gk::key::EXCLUDE_CAPTURE, v ? "1" : "0");
            };
        }

        // View mode cycling via F9 (works globally via OS hotkey)
        if (auto* e = config_.Find("view_mode_cycle"))
        {
            e->onChange = [this, e](bool) {
                ViewMode next;
                switch (viewMode_)
                {
                case ViewMode::Normal:   next = ViewMode::ChatOnly; break;
                case ViewMode::ChatOnly: next = ViewMode::Hidden;   break;
                case ViewMode::Hidden:   next = ViewMode::Normal;   break;
                default:                 next = ViewMode::Normal;    break;
                }
                ApplyViewMode(next);
                // Reset to false so DispatchHotkey toggle always triggers
                e->value = false;
            };
        }

#ifdef _WIN32
        if (auto* entry = config_.Find("send_chat_draft"))
        {
            entry->onChange = [this, entry](bool pressed) {
                entry->value = false;
                if (!pressed || !chatPanel_) return;
                PollSpeechResults();
                if (chatPanel_->SendDraft())
                    showChat_ = true;
                else
                    PushToast("No draft to send, or a reply is still pending.", ui::kColorWarning);
            };
        }

        if (auto* entry = config_.Find("toggle_listening"))
        {
            entry->onChange = [this, entry](bool pressed) {
                entry->value = false;
                if (pressed) ToggleListening();
            };
        }

        if (auto* e = config_.Find("capture_to_chat"))
        {
            e->onChange = [this, e](bool pressed) {
                e->value = false;
                if (!pressed || !chatPanel_) return;
                if (processingMode_ != ProcessingMode::Local)
                {
                    PushToast("Switch to local processing to send a screenshot.", ui::kColorWarning);
                    return;
                }
                if (!chat_ || !chat_->IsAvailable())
                {
                    PushToast("Configure a chat provider to send a screenshot.", ui::kColorWarning);
                    return;
                }

                if (!chat_->SupportsImages())
                {
                    PushToast("Set image arguments for this CLI in AI Backend before using F10.", ui::kColorWarning);
                    return;
                }
                CapturedFrame frame;
                GdiScreenCapture capture;
                if (!capture.CaptureActiveWindow(frame))
                {
                    PushToast("No capturable window found. Open the exercise and try F10 again.", ui::kColorWarning);
                    return;
                }

                auto image = jpeg::Encode(frame.pixels.data(), frame.width, frame.height, 93);
                if (image.empty() || !chatPanel_->SendScreenshot(std::move(image)))
                {
                    PushToast("Screenshot not sent. Wait for the current chat reply and try again.", ui::kColorWarning);
                    return;
                }

                showChat_ = true;
                spdlog::info("[UI] Queued F10 screenshot ({}x{})", frame.width, frame.height);
                PushToast("Screenshot sent to chat.", ui::kColorConnected);
            };
        }
#endif

        // Wire AppConfig into SDL2App for hotkey dispatch
        if (app)
        {
            auto* sdl2app = dynamic_cast<SDL2App*>(app);
            if (sdl2app)
                sdl2app->SetAppConfig(&config_);
        }
    }

    void UI::Init()
    {
        ui::ApplyDefaultTheme();

        httpClient_ = std::make_unique<HttpClient>(engine_->threadRegistry_);

        // AI chat
        AIChat::Config aiConfig;
        const char* claudeKey = std::getenv("CLAUDE_API_KEY");
        if (claudeKey) aiConfig.apiKey = claudeKey;
        chat_ = std::make_unique<AIChat>(*httpClient_, aiConfig);

        // Env var registry
        auto regEnv = [this](const char* key, bool secret) {
            const char* val = std::getenv(key);
            envOverrides_.entries[key] = {val ? val : "", false, secret};
        };
        regEnv("CLAUDE_API_KEY", true);

        // Load overrides
        if (engine_->globals_)
        {
            std::string envPath = engine_->globals_->GetWorkingFolder() + ".env";
            envOverrides_.LoadFromFile(envPath);
        }

        // Load persisted AI settings
        if (engine_->globals_)
        {
            chat_->LoadProfiles(engine_->globals_->Get(gk::prefix::APP, gk::key::CLI_PROFILES));
            std::string cli = engine_->globals_->Get(gk::prefix::APP, gk::key::USE_CLI);
            if (!cli.empty())
                chat_->SetBackend(cli == "codex" ? AIChat::Backend::CodexCli :
                    cli == "gemini" ? AIChat::Backend::GeminiCli :
                    cli == "custom" ? AIChat::Backend::CustomCli :
                    cli == "1" ? AIChat::Backend::ClaudeCli : AIChat::Backend::AnthropicApi);
        }

        // Audio & Speech services
        audioService_ = std::make_unique<AudioService>();
        audioService_->RegisterBackend(std::make_unique<SDL2AudioCapture>());
        audioService_->RegisterBackend(std::make_unique<WasapiCapture>());
        audioService_->RegisterBackend(std::make_unique<MiniAudioCapture>());
        audioService_->RegisterBackend(std::make_unique<PortAudioCapture>());

        // Audio playback service
        playbackService_ = std::make_unique<AudioPlaybackService>();
        playbackService_->RegisterBackend(std::make_unique<SDL2AudioPlayback>());
        playbackService_->RegisterBackend(std::make_unique<WasapiPlayback>());

        speechService_ = std::make_unique<SpeechService>(*audioService_, engine_->threadRegistry_);
        speechService_->RegisterEngine(std::make_unique<VoskRecognizer>());
        speechService_->RegisterEngine(std::make_unique<WhisperRecognizer>());

        // Service layer: start in local/monolith mode
        localService_ = std::make_unique<LocalAppService>();
        activeService_ = localService_.get();

        BuildContext();
        SetupConfigCallbacks();

        // Capture stream service
        captureStream_ = std::make_unique<CaptureStream>();
        captureStream_->SetThreadRegistry(&engine_->threadRegistry_);
        captureStream_->SetPlaybackService(playbackService_.get());

        // Create panels
        dashboardPanel_      = std::make_unique<DashboardPanel>(ctx_);
        serverLauncherPanel_ = std::make_unique<ServerLauncherPanel>(ctx_);
        chatPanel_           = std::make_unique<ChatPanel>(ctx_, engine_->threadRegistry_, chatHistory_);
        chatHistoryPanel_    = std::make_unique<ChatHistoryPanel>(chatHistory_);
        keybindingPanel_     = std::make_unique<KeybindingPanel>(config_);
        screenViewerPanel_   = std::make_unique<ScreenViewerPanel>(ctx_, *captureStream_, playbackService_.get(), audioService_.get());

        statsPanel_ = std::make_unique<StatsPanel>(ctx_);
        statsPanel_->SetCaptureStream(captureStream_.get());
        statsPanel_->SetPlaybackService(playbackService_.get());

        // Seed clipboard sequence so current content doesn't fire on first unfocus
        {
            auto* sdl2app = dynamic_cast<SDL2App*>(engine_->appInstance_.get());
            if (sdl2app)
                lastClipboardSeq_ = sdl2app->GetPlatform().GetClipboardSequence();
        }

        spdlog::info("[UI] Initialized");
#ifdef _WIN32
        const char* voice = std::getenv("EIGHTY_CODEX_VOICE");
        if (voice && std::string(voice) == "1")
        {
            chat_->SetBackend(AIChat::Backend::CodexCli);
            ApplyViewMode(ViewMode::ChatOnly);
            audioService_->SetActiveBackend("WASAPI");
            if (audioService_->ActiveBackendName() == "WASAPI")
            {
                SelectAudioDevice(IAudioCapture::kCaptureAllDevices);
                autoSendOutput_ = true;
                spdlog::info("[UI] Codex CLI, WASAPI All Devices");
                ToggleListening();
            }
        }
#endif
    }

    void UI::Update()
    {
        TickUI();
    }

    void UI::UpdateUI()
    {
        TickUI();

        if (chatPanel_ && (viewMode_ == ViewMode::Hidden ||
                          (viewMode_ == ViewMode::Normal && !showChat_)))
            chatPanel_->DrainResponses();

        // Sync keyboard focus state from AppConfig
        if (chatPanel_)
        {
            bool capture = config_.Get("keyboard_focus");
            if (capture != chatPanel_->keyboardFocus)
            {
                chatPanel_->keyboardFocus = capture;
                if (capture)
                {
                    showChat_ = true;
                    ImGui::SetWindowFocus("Chat");
                    chatPanel_->ScrollToBottom();
                }
            }
        }

        // Branch rendering based on view mode
        if (viewMode_ == ViewMode::Normal)
        {
            ShowDockSpace();

            if (showChatHistory_)
            {
                chatHistoryPanel_->Draw(&showChatHistory_);
                if (chatHistoryPanel_->ConversationChanged() && chatPanel_)
                    chatPanel_->ScrollToBottom();
            }

            if (showChat_)
                chatPanel_->Draw(&showChat_);

            if (showDashboard_)
                dashboardPanel_->Draw(&showDashboard_);

            if (showServerLauncher_)
                serverLauncherPanel_->Draw(&showServerLauncher_);

            if (showThreadsDebugger_)
                ShowThreadsDebugger();

            if (showStyleEditor_)
            {
                ImGui::Begin("Style Editor", &showStyleEditor_);
                ImGui::ShowStyleEditor();
                ImGui::End();
            }

            if (showOptions_)
                ShowOptions();

            if (showKeybindings_)
                keybindingPanel_->Draw(&showKeybindings_);

            if (showScreenViewer_)
                screenViewerPanel_->Draw(&showScreenViewer_);

            if (showStats_)
                statsPanel_->Draw(&showStats_);
        }
        else if (viewMode_ == ViewMode::ChatOnly)
        {
            // Full-window chat overlay — no dock space, no other panels
            if (chatPanel_)
                chatPanel_->DrawOverlay();

            DrawOverlayStatus(ImGui::GetMainViewport());
        }
        // Hidden mode: render nothing (transparent window)

        if (viewMode_ != ViewMode::Hidden)
            RenderToasts();
    }

    void UI::TickUI()
    {
        // Update telemetry
        const auto& td = engine_->threadDebugInfo_;
        telemetry_.avgFrameMs = td.updatePhaseMs + td.presentPhaseMs;
        static auto startTime = std::chrono::steady_clock::now();
        telemetry_.uptimeSec = std::chrono::duration<float>(
            std::chrono::steady_clock::now() - startTime).count();

        // Refresh remote service status + client list (rate-limited internally)
        if (remoteService_ && activeService_ == remoteService_.get())
            remoteService_->Poll();

        PollClipboard();
        PollSpeechResults();

        // Ctrl+Shift press-and-release cycles view mode
        {
            bool ctrlDown  = ImGui::GetIO().KeyCtrl;
            bool shiftDown = ImGui::GetIO().KeyShift;
            bool down = ctrlDown && shiftDown;
            if (!down && ctrlShiftWasDown_)
            {
                // Released — cycle
                ViewMode next;
                switch (viewMode_)
                {
                case ViewMode::Normal:   next = ViewMode::ChatOnly; break;
                case ViewMode::ChatOnly: next = ViewMode::Hidden;   break;
                case ViewMode::Hidden:   next = ViewMode::Normal;   break;
                default:                 next = ViewMode::Normal;    break;
                }
                ApplyViewMode(next);
            }
            ctrlShiftWasDown_ = down;
        }

        // Feed hook scroll delta to chat panel
        if (chatPanel_)
        {
            auto* app = engine_->appInstance_.get();
            if (app)
            {
                float scroll = app->ConsumeHookScrollDelta();
                if (scroll != 0.f)
                    chatPanel_->AddScrollDelta(scroll);
            }
        }
    }

    void UI::PollClipboard()
    {
        const bool enabled = config_.Get("clipboard_watch") && chatPanel_;
        if (clipboardRead_.valid())
        {
            if (clipboardRead_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;

            auto text = clipboardRead_.get();
            if (enabled && !text.empty() && text != lastClipboard_)
            {
                lastClipboard_ = std::move(text);
                showChat_ = true;
                chatPanel_->SetPendingInput(lastClipboard_);
                spdlog::info("[UI] Clipboard text sent to chat ({} chars)", lastClipboard_.size());
            }
        }
        if (!enabled) return;

        auto sdl2app = std::dynamic_pointer_cast<SDL2App>(engine_->appInstance_);
        if (!sdl2app || sdl2app->HasFocus()) return;
        auto& platform = sdl2app->GetPlatform();

        // Cheap check: only open clipboard when the OS sequence number changes
        uint32_t seq = platform.GetClipboardSequence();
        if (seq == lastClipboardSeq_) return;
        lastClipboardSeq_ = seq;

        // Windows may ask the clipboard owner to render data on demand.
        clipboardRead_ = engine_->threadRegistry_.Submit([sdl2app, seq]() {
            auto& platform = sdl2app->GetPlatform();
            if (platform.GetClipboardSequence() != seq) return std::string{};
            auto text = platform.GetClipboardText();
            return platform.GetClipboardSequence() == seq ? text : std::string{};
        });
    }

    void UI::ShowDockSpace()
    {
        ImGuiWindowFlags windowFlags =
            ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
            ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_MenuBar;

        ImGuiViewport* vp = ImGui::GetMainViewport();
        ImVec2 pos  = vp->WorkPos;
        ImVec2 size = vp->WorkSize;

        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::SetNextWindowViewport(vp->ID);

        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::Begin("##DockHost", nullptr, windowFlags);
        ImGui::PopStyleVar(3);

        ShowMenuBar();

        ImGuiID dockId = ImGui::GetID("MainDockSpace");
        ImGui::DockSpace(dockId, ImVec2(0, 0), ImGuiDockNodeFlags_PassthruCentralNode);

        if (!dockLayoutBuilt_)
        {
            dockLayoutBuilt_ = true;
            ImGui::DockBuilderRemoveNode(dockId);
            ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dockId, size);

            ImGuiID left, right;
            ImGui::DockBuilderSplitNode(dockId, ImGuiDir_Left, 0.3f, &left, &right);

            ImGuiID leftTop, leftBottom;
            ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.4f, &leftBottom, &leftTop);

            ImGui::DockBuilderDockWindow("Dashboard", leftTop);
            ImGui::DockBuilderDockWindow("Chat History", leftTop);
            ImGui::DockBuilderDockWindow("Settings", leftBottom);
            ImGui::DockBuilderDockWindow("Chat", right);
            ImGui::DockBuilderFinish(dockId);
        }

        ImGui::End();
    }

    void UI::ShowMenuBar()
    {
        if (!ImGui::BeginMenuBar()) return;

        if (ImGui::BeginMenu("View"))
        {
            ImGui::MenuItem("Chat",           nullptr, &showChat_);
            ImGui::MenuItem("Chat History",   nullptr, &showChatHistory_);
            ImGui::MenuItem("Dashboard",      nullptr, &showDashboard_);
            ImGui::MenuItem("Server Launcher", nullptr, &showServerLauncher_);
            ImGui::MenuItem("Screen Viewer",   nullptr, &showScreenViewer_);
            ImGui::MenuItem("Stats",           nullptr, &showStats_);
            ImGui::Separator();
            ImGui::MenuItem("Threads Debugger", nullptr, &showThreadsDebugger_);
            ImGui::MenuItem("Style Editor",     nullptr, &showStyleEditor_);
            ImGui::Separator();
            ImGui::MenuItem("Settings",         nullptr, &showOptions_);
            ImGui::MenuItem("Keybindings",      nullptr, &showKeybindings_);
            ImGui::EndMenu();
        }

        // Right-aligned status bar: colored labels separated by " | " then FPS
        struct StatusPart { char text[48]; ImVec4 color; };
        StatusPart parts[10];
        int n = 0;

        if (config_.Get("click_through"))
        {
            auto* e = config_.Find("click_through");
            snprintf(parts[n].text, 48, "PASSTHRU(%s)", e ? e->keyLabel.c_str() : "?");
            parts[n++].color = ui::kColorError;
        }
        if (config_.Get("keyboard_focus"))
        {
            auto* e = config_.Find("keyboard_focus");
            snprintf(parts[n].text, 48, "KB(%s)", e ? e->keyLabel.c_str() : "?");
            parts[n++].color = ui::kColorError;
        }
        if (config_.Get("clipboard_watch"))
        {
            snprintf(parts[n].text, 48, "CLIP");
            parts[n++].color = ui::kColorWarning;
        }
        if (config_.Get("always_on_top"))
        {
            snprintf(parts[n].text, 48, "TOP");
            parts[n++].color = ui::kColorNeutral;
        }
        if (ctx_.remoteService && ctx_.remoteService->IsConnected())
        {
            snprintf(parts[n].text, 48, "NET");
            parts[n++].color = ui::kColorConnected;
        }
        if (ctx_.processingMode && *ctx_.processingMode == ProcessingMode::Remote)
        {
            snprintf(parts[n].text, 48, "REM");
            parts[n++].color = ui::kColorMonitoring;
        }

        // FPS from smoothed wall-clock time
        auto* app = engine_->appInstance_.get();
        float wallMs = app ? app->GetWallFrameMs() : 0.f;
        float fps = wallMs > 0.1f ? 1000.f / wallMs : 0.f;
        char fpsText[32];
        snprintf(fpsText, sizeof(fpsText), "%4.0f FPS  %5.1f ms", fps, wallMs);

        // Measure total width
        float sepW = ImGui::CalcTextSize("  ").x;
        float totalW = ImGui::CalcTextSize(fpsText).x;
        for (int i = 0; i < n; i++)
            totalW += ImGui::CalcTextSize(parts[i].text).x + sepW;

        ImGui::SameLine(ImGui::GetWindowWidth() - totalW - 10.f);

        for (int i = 0; i < n; i++)
        {
            ImGui::TextColored(parts[i].color, "%s", parts[i].text);
            ImGui::SameLine(0, sepW);
        }
        ImGui::TextDisabled("%s", fpsText);

        ImGui::EndMenuBar();
    }

    void UI::ShowOptions()
    {
        ImGui::Begin("Settings", &showOptions_);

        auto* app = engine_->appInstance_.get();
        auto* g   = ctx_.engine ? ctx_.engine->globals_.get() : nullptr;

        if (g)
            ImGui::Text("Working Folder: %s", g->GetWorkingFolder().c_str());

        ImGui::Separator();

        if (app)
        {
            // Opacity
            float opacity = app->GetOpacity();
            if (ImGui::SliderFloat("Window Opacity", &opacity, 0.1f, 1.0f, "%.2f"))
            {
                app->SetOpacity(opacity);
                if (g)
                    g->Set(gk::prefix::APP, gk::key::OPACITY, std::to_string(opacity));
            }
        }

        ImGui::Separator();

        // All config toggles rendered automatically
        if (ImGui::CollapsingHeader("Controls", ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (auto& entry : config_.All())
            {
                ImGui::PushID(entry.id.c_str());
                std::string label = entry.displayName;
                if (entry.vkKey != 0)
                    label += " (" + entry.keyLabel + ")";

                // Render cycle actions as buttons, not checkboxes
                if (entry.id == "view_mode_cycle")
                {
                    const char* modeLabel =
                        viewMode_ == ViewMode::Normal   ? "Normal" :
                        viewMode_ == ViewMode::ChatOnly ? "Chat Only" : "Hidden";
                    std::string btnLabel = label + "  [" + modeLabel + "]";
                    if (ImGui::Button(btnLabel.c_str()))
                    {
                        if (entry.onChange) entry.onChange(true);
                    }
                }
                else if (ImGui::Checkbox(label.c_str(), &entry.value))
                {
                    if (entry.onChange) entry.onChange(entry.value);
                }

                if (!entry.tooltip.empty())
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(?)");
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", entry.tooltip.c_str());
                }
                ImGui::PopID();
            }
        }

        ImGui::Separator();

        // AI Backend
        if (ImGui::CollapsingHeader("AI Backend", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (ctx_.chat)
            {
                using Backend = AIChat::Backend;
                int backend = static_cast<int>(ctx_.chat->GetBackend());
                const char* const labels[] = { "Anthropic API", "Claude Code CLI", "Codex CLI", "Gemini CLI", "Custom CLI" };
                const char* const savedValues[] = { "0", "1", "codex", "gemini", "custom" };
                if (ImGui::Combo("Provider", &backend, labels, IM_ARRAYSIZE(labels)))
                {
                    ctx_.chat->SetBackend(static_cast<Backend>(backend));
                    if (g)
                        g->Set(gk::prefix::APP, gk::key::USE_CLI, savedValues[backend]);
                }
                ImGui::SameLine();
                ImGui::TextDisabled("(?)");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Choose a signed-in CLI or use Anthropic with an API key.");

                if (backend != static_cast<int>(Backend::AnthropicApi))
                {
                    const auto selected = static_cast<Backend>(backend);
                    auto profile = ctx_.chat->Profile(selected);
                    ImGui::PushID(backend);
                    bool edited = ImGui::InputText("Command", &profile.command);
                    edited |= ImGui::InputText("Arguments", &profile.args);
                    edited |= ImGui::InputText("Image arguments", &profile.imageArgs);
                    if (ImGui::SmallButton("Restore defaults"))
                    {
                        profile = AIChat::Defaults(selected);
                        edited = true;
                    }
                    ImGui::PopID();
                    if (edited)
                    {
                        ctx_.chat->SetProfile(selected, profile);
                        if (g) g->Set(gk::prefix::APP, gk::key::CLI_PROFILES, ctx_.chat->SaveProfiles());
                    }
                    ImGui::TextWrapped("Executable name or path. Prompts use stdin. Settings are stored in plain text. Keep secrets out of arguments.");
                    ImGui::TextWrapped(selected == Backend::ClaudeCli
                        ? "Image arguments replace text arguments and use Claude stream JSON."
                        : "For F10, add {image} to image arguments. Leave empty for text only.");
                }
                else
                {
                    bool envChanged = false;
                    for (auto& [key, entry] : envOverrides_.entries)
                    {
                        ImGui::PushID(key.c_str());

                        // Use the entry value directly as the edit buffer
                        std::string current = envOverrides_.Get(key);
                        if (!entry.overridden)
                            entry.value = current;

                        ImGuiInputTextFlags flags = ImGuiInputTextFlags_None;
                        if (entry.isSecret)
                            flags |= ImGuiInputTextFlags_Password;

                        if (ImGui::InputText(key.c_str(), &entry.value, flags))
                        {
                            entry.overridden = true;
                            envChanged = true;
                        }

                        ImGui::PopID();
                    }

                    if (envChanged)
                    {
                        auto it = envOverrides_.entries.find("CLAUDE_API_KEY");
                        if (it != envOverrides_.entries.end() && ctx_.chat)
                            ctx_.chat->SetApiKey(envOverrides_.Get("CLAUDE_API_KEY"));

                        if (ctx_.saveEnv)
                            ctx_.saveEnv();
                    }
                }
            }
        }

        ImGui::Separator();

        bool isHost = !ctx_.processingMode || *ctx_.processingMode == ProcessingMode::Local;

        // Audio Capture & Speech — only relevant for host (captures mic)
        if (isHost && audioService_ && speechService_)
            ShowAudioSpeechSettings();

        if (isHost)
            ImGui::Separator();

        // Audio Playback — only relevant for receiver (remote viewer)
        if (!isHost && playbackService_)
            ShowAudioPlaybackSettings();

        if (!isHost)
            ImGui::Separator();

        // Screen Capture & Streaming — only relevant for host (sharer)
        if (isHost && captureStream_)
            ShowStreamSettings();

        ImGui::Separator();
        ImGui::TextDisabled("Settings are saved automatically.");
        ImGui::End();
    }

    void UI::ShowThreadsDebugger()
    {
        ImGui::Begin("Threads Debugger", &showThreadsDebugger_);

        auto& td = engine_->threadDebugInfo_;
        float avail = ImGui::GetContentRegionAvail().x;

        DrawChannelTimingsTable(td, avail);
        ImGui::Spacing();
        DrawFrameTimeline(td, avail);
        ImGui::Spacing();
        DrawHistoryPlots(td, td.historyOffset, avail);

        ImGui::Separator();

        // Thread pool status
        auto status = engine_->threadRegistry_.GetStatus();
        ImGui::Text("Worker threads: %zu", status.size());
        for (auto& info : status)
        {
            const char* stateStr = "?";
            switch (info.state)
            {
                case WorkerThread::State::Idle:     stateStr = "Idle"; break;
                case WorkerThread::State::Running:  stateStr = "Running"; break;
                case WorkerThread::State::Stopping: stateStr = "Stopping"; break;
                case WorkerThread::State::Stopped:  stateStr = "Stopped"; break;
            }
            ImGui::BulletText("%s [%s] iter=%lld last=%.2fms",
                              info.name.c_str(), stateStr,
                              (long long)info.iterations, info.lastDurationMs);
        }

        ImGui::End();
    }

    void UI::DrawChannelTimingsTable(const ThreadDebugInfo& td, float /*avail*/)
    {
        if (ImGui::BeginTable("##timings", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
        {
            ImGui::TableSetupColumn("Channel");
            ImGui::TableSetupColumn("Duration (ms)");
            ImGui::TableSetupColumn("Mode");
            ImGui::TableHeadersRow();

            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("Main");
            ImGui::TableNextColumn(); ImGui::Text("%.2f", td.mainThread.durationMs);
            ImGui::TableNextColumn(); ImGui::Text("%s", td.mainThread.async ? "Async" : "Sync");

            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("Rendering");
            ImGui::TableNextColumn(); ImGui::Text("%.2f", td.rendering.durationMs);
            ImGui::TableNextColumn(); ImGui::Text("%s", td.rendering.async ? "Async" : "Sync");

            ImGui::EndTable();
        }
    }

    void UI::DrawFrameTimeline(const ThreadDebugInfo& td, float avail)
    {
        float totalMs = td.updatePhaseMs + td.presentPhaseMs;
        if (totalMs <= 0.f) return;

        float updateFrac  = td.updatePhaseMs / totalMs;

        ImVec2 cursor = ImGui::GetCursorScreenPos();
        float barH = 18.f;

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(cursor, ImVec2(cursor.x + avail * updateFrac, cursor.y + barH),
                          IM_COL32(80, 150, 230, 200));
        dl->AddRectFilled(ImVec2(cursor.x + avail * updateFrac, cursor.y),
                          ImVec2(cursor.x + avail, cursor.y + barH),
                          IM_COL32(230, 150, 80, 200));

        char label[64];
        snprintf(label, sizeof(label), "Update %.1fms | Present %.1fms (Total %.1fms)",
                 td.updatePhaseMs, td.presentPhaseMs, totalMs);
        dl->AddText(ImVec2(cursor.x + 4, cursor.y + 2), IM_COL32(255, 255, 255, 220), label);

        ImGui::Dummy(ImVec2(avail, barH + 4));
    }

    void UI::DrawHistoryPlots(const ThreadDebugInfo& td, int off, float /*avail*/)
    {
        ImGui::PlotLines("Main##hist", td.mainThreadHistory.data(),
                         (int)td.mainThreadHistory.size(), off, nullptr, 0.f, 16.f, ImVec2(0, 40));
        ImGui::PlotLines("Render##hist", td.renderingHistory.data(),
                         (int)td.renderingHistory.size(), off, nullptr, 0.f, 16.f, ImVec2(0, 40));
        ImGui::PlotLines("Frame##hist", td.frameHistory.data(),
                         (int)td.frameHistory.size(), off, nullptr, 0.f, 33.3f, ImVec2(0, 40));
    }

    void UI::PushToast(const std::string& msg, const ImVec4& color, float duration)
    {
        toasts_.push_back({msg, color, duration, duration});
    }

    void UI::RenderToasts()
    {
        if (toasts_.empty()) return;

        float dt = ImGui::GetIO().DeltaTime;
        float y  = 60.f;
        const auto* viewport = ImGui::GetMainViewport();
        const float padX = 16.f;

        for (int i = (int)toasts_.size() - 1; i >= 0; --i)
        {
            auto& t = toasts_[i];
            t.lifetime -= dt;
            if (t.lifetime <= 0.f) continue;

            float alpha = std::min(t.lifetime, 1.f);
            ImGui::SetNextWindowBgAlpha(0.85f * alpha);
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + padX, viewport->WorkPos.y + y));

            char id[32];
            snprintf(id, sizeof(id), "##toast%d", i);
            ImGui::Begin(id, nullptr,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoInputs);

            ImVec4 col = t.color;
            col.w *= alpha;
            ImGui::TextColored(col, "%s", t.message.c_str());
            y += ImGui::GetWindowHeight() + 4.f;
            ImGui::End();
        }

        toasts_.erase(
            std::remove_if(toasts_.begin(), toasts_.end(),
                [](const Toast& t) { return t.lifetime <= 0.f; }),
            toasts_.end());
    }

    void UI::ShowStreamSettings()
    {
        if (!ImGui::CollapsingHeader("Screen Capture & Streaming"))
            return;

        auto cfg = captureStream_->GetConfig();
        bool changed = false;

        // Video codec
        const char* codecLabels[] = { "JPEG", "H.264" };
        int codecIdx = static_cast<int>(cfg.videoCodec);
        if (ImGui::Combo("Video Codec", &codecIdx, codecLabels, 2))
        {
            cfg.videoCodec = static_cast<VideoCodec>(codecIdx);
            changed = true;
        }

        // H.264 backend (only relevant when H264 selected)
        if (cfg.videoCodec == VideoCodec::H264)
        {
            const char* backendLabels[] = { "Media Foundation", "OpenH264" };
            int backendIdx = static_cast<int>(cfg.h264Backend);
            if (ImGui::Combo("H.264 Backend", &backendIdx, backendLabels, 2))
            {
                cfg.h264Backend = static_cast<H264Backend>(backendIdx);
                changed = true;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Media Foundation: uses GPU (NVENC/AMF/QSV) then Windows SW encoder.\n"
                                  "OpenH264: Cisco pure software encoder, no GPU needed.");
        }

        // Capture backend
        const char* captureLabels[] = { "DXGI", "GDI" };
        int captureIdx = (captureStream_->GetBackendName() == "GDI") ? 1 : 0;
        if (ImGui::Combo("Capture Backend", &captureIdx, captureLabels, 2))
        {
            captureStream_->SetBackend(captureIdx == 0 ? "DXGI" : "GDI");
        }

        // FPS
        if (ImGui::SliderInt("Target FPS", &cfg.targetFps, 1, 60))
            changed = true;

        // Quality (JPEG)
        if (cfg.videoCodec == VideoCodec::JPEG)
        {
            if (ImGui::SliderInt("JPEG Quality", &cfg.jpegQuality, 10, 100))
                changed = true;
        }

        // Scale
        if (ImGui::SliderFloat("Scale", &cfg.scaleFactor, 0.1f, 1.0f, "%.2f"))
            changed = true;

        // Screen / Audio toggles
        if (ImGui::Checkbox("Screen Capture", &cfg.screenEnabled))
            changed = true;
        ImGui::SameLine();
        if (ImGui::Checkbox("Audio Capture", &cfg.audioEnabled))
            changed = true;

        // Region capture
        if (ImGui::Checkbox("Region Capture", &cfg.regionCapture))
            changed = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("When zoomed in, capture only the visible\n"
                              "viewport rect at higher quality.");

        if (changed)
            captureStream_->SetConfig(cfg);
    }

    void UI::ShowAudioPlaybackSettings()
    {
        if (!ImGui::CollapsingHeader("Audio Playback"))
            return;

        auto info = playbackService_->GetInfo();

        // Status indicator
        ImVec4 stateColor;
        const char* stateLabel;
        switch (info.state) {
            case AudioPlaybackState::Playing:
                stateColor = ui::kColorConnected; stateLabel = "PLAYING"; break;
            case AudioPlaybackState::Error:
                stateColor = ui::kColorError; stateLabel = "ERROR"; break;
            case AudioPlaybackState::Unavailable:
                stateColor = ui::kColorDisabled; stateLabel = "UNAVAILABLE"; break;
            default:
                stateColor = ui::kColorNeutral; stateLabel = "IDLE"; break;
        }
        ImGui::TextColored(stateColor, "[%s]", stateLabel);
        ImGui::SameLine();
        ImGui::Text("Backend: %s", info.backendName.c_str());

        if (info.state == AudioPlaybackState::Playing)
        {
            ImGui::SameLine();
            float rawLevel = std::clamp((info.levelDb + 60.f) / 60.f, 0.f, 1.f);
            smoothedPlaybackLevel_ = smoothedPlaybackLevel_ * 0.85f + rawLevel * 0.15f;
            ImGui::ProgressBar(smoothedPlaybackLevel_, ImVec2(80, 14), "");
            ImGui::SameLine();
            ImGui::Text("%.0f dB | %s", info.levelDb, info.deviceName.c_str());
        }

        if (!info.error.empty())
            ImGui::TextColored(ui::kColorError, "  %s", info.error.c_str());

        // Backend selector
        auto backendNames = playbackService_->AvailableBackendNames();
        if (!backendNames.empty())
        {
            std::string current = playbackService_->ActiveBackendName();
            if (ImGui::BeginCombo("Playback Backend", current.c_str()))
            {
                for (auto& name : backendNames)
                {
                    bool selected = (name == current);
                    if (ImGui::Selectable(name.c_str(), selected))
                    {
                        playbackService_->StopPlayback();
                        playbackService_->SetActiveBackend(name);
                    }
                }
                ImGui::EndCombo();
            }
        }

        // Output device selector
        auto devices = playbackService_->EnumerateDevices();
        if (!devices.empty())
        {
            std::string currentDev;
            if (selectedPlaybackDevice_ < 0)
                currentDev = "Default";
            else
            {
                for (auto& d : devices)
                    if (d.index == selectedPlaybackDevice_)
                        currentDev = d.name;
                if (currentDev.empty()) currentDev = "Default";
            }

            if (ImGui::BeginCombo("Output Device", currentDev.c_str()))
            {
                if (ImGui::Selectable("Default", selectedPlaybackDevice_ == -1))
                {
                    selectedPlaybackDevice_ = -1;
                    playbackService_->SetSelectedDevice(-1);
                }

                ImGui::Separator();
                for (auto& d : devices)
                {
                    std::string label = d.name;
                    if (d.isDefault) label += " *";
                    if (ImGui::Selectable(label.c_str(), d.index == selectedPlaybackDevice_))
                    {
                        selectedPlaybackDevice_ = d.index;
                        playbackService_->SetSelectedDevice(d.index);
                    }
                }
                ImGui::EndCombo();
            }
        }

        // Volume slider (0-100)
        int volPct = static_cast<int>(playbackService_->GetVolume() * 100.f + 0.5f);
        if (ImGui::SliderInt("Playback Volume", &volPct, 0, 100, "%d%%"))
            playbackService_->SetVolume(volPct / 100.f);

        // Test audio button
        if (!playbackService_->IsPlaying())
        {
            if (ImGui::Button("Test Audio"))
            {
                playbackService_->StartPlayback(-1, 16000, 1);

                // Generate a short 440Hz sine tone (0.5s)
                constexpr int kSampleRate = 16000;
                constexpr int kDuration   = kSampleRate / 2;  // 0.5 seconds
                std::vector<int16_t> tone(kDuration);
                for (int i = 0; i < kDuration; ++i)
                {
                    float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
                    float sample = std::sin(2.0f * 3.14159265f * 440.0f * t) * 0.3f;
                    tone[i] = static_cast<int16_t>(sample * 32767.0f);
                }
                playbackService_->WriteSamples(tone.data(), tone.size());
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Play a short test tone through the selected output device.");
        }
        else
        {
            if (ImGui::Button("Stop Playback"))
                playbackService_->StopPlayback();
        }

        // All backends status
        if (ImGui::TreeNode("All Playback Backends"))
        {
            for (auto& b : playbackService_->GetBackends())
            {
                auto bInfo = b->GetInfo();
                ImVec4 col = b->IsAvailable() ? ui::kColorConnected : ui::kColorDisabled;
                ImGui::TextColored(col, "  %s: %s",
                    b->Name().c_str(),
                    b->IsAvailable() ? "Available" : bInfo.error.c_str());
            }
            ImGui::TreePop();
        }
    }

    void UI::ToggleListening()
    {
        if (!speechService_) return;
        if (speechService_->IsListening())
        {
            PollInterviewee(false);
            speechService_->StopListening();
            if (outputSession_)
            {
                pendingOutput_.clear();
                speechService_->ConsumeResult();
            }
            PushToast("Transcription stopped.", ui::kColorNeutral);
            return;
        }

        outputSession_ = false;
#ifdef _WIN32
        if (auto* capture = dynamic_cast<WasapiCapture*>(audioService_->GetActiveBackend()))
        {
            if (autoSendOutput_ && selectedAudioDevice_ == IAudioCapture::kCaptureAllDevices)
                outputSession_ = true;
            else if (autoSendOutput_ && selectedAudioDevice_ >= 0)
                for (const auto& dev : capture->EnumerateDevices())
                    if (dev.index == selectedAudioDevice_) outputSession_ = dev.isLoopback;
            if (capture->IsCapturing()) capture->Stop();
            capture->SetOutputOnly(outputSession_);
        }
#endif
        pendingOutput_.clear();
        if (outputSession_) speechService_->ConsumeResult();
        speechService_->StartListening();
        if (speechService_->IsListening())
            PushToast(outputSession_ ? "Auto-send system audio ON. F11 to stop." :
                      "Transcription listening. Press F11 to stop.", ui::kColorConnected);
        else
            PushToast(speechService_->GetStatus().error, ui::kColorWarning);
    }

    void UI::SelectAudioDevice(int device)
    {
        if (selectedAudioDevice_ == device) return;
        const bool listening = speechService_->IsListening();
        if (listening)
            ToggleListening();
        selectedAudioDevice_ = device;
        audioService_->SetSelectedDevice(device);
        spdlog::info("[UI] Selected capture device index {}", device);
        if (listening)
            ToggleListening();
    }

    void UI::PollInterviewee(bool active)
    {
        if (!chatPanel_) return;
        chatPanel_->SetInterviewMode(active);
        if (!chatPanel_->ShowInterviewee())
        {
            if (micSpeech_)
            {
                micSpeech_->StopListening();
                chatPanel_->AddIntervieweeTurn(micSpeech_->ConsumeResult());
                micSpeech_.reset();
                micAudio_.reset();
            }
            return;
        }

        // A separate input and recognizer prevent microphone samples from
        // entering the loopback recognizer or its automatic submission queue.
        if (!micSpeech_)
        {
            micAudio_ = std::make_unique<AudioService>();
            micAudio_->RegisterBackend(std::make_unique<WasapiCapture>());
            micSpeech_ = std::make_unique<SpeechService>(*micAudio_, engine_->threadRegistry_);
            micSpeech_->RegisterEngine(std::make_unique<VoskRecognizer>());
            micSpeech_->SetModelPath(speechService_->GetModelPath());
            micSpeech_->StartListening();
        }
        if (!micSpeech_->IsListening())
        {
            PushToast("Mic unavailable. Check Windows input settings.", ui::kColorWarning);
            chatPanel_->SetInterviewMode(false);
            micSpeech_.reset();
            micAudio_.reset();
            return;
        }
        if (micSpeech_->HasResult())
            chatPanel_->AddIntervieweeTurn(micSpeech_->ConsumeResult());
    }

    void UI::PollSpeechResults()
    {
        if (!speechService_ || !chatPanel_) return;
        PollInterviewee(outputSession_ && speechService_->IsListening());
        const auto status = speechService_->GetStatus();
        if (outputSession_)
        {
            if (!speechService_->IsListening())
            {
                pendingOutput_.clear();
                speechService_->ConsumeResult();
                chatPanel_->SetSpeechPreview({});
                return;
            }
            auto text = speechService_->ConsumeResult();
            if (!text.empty())
            {
                if (!pendingOutput_.empty()) pendingOutput_ += " ";
                pendingOutput_ += text;
                // Keep a short follow-up in the same turn as the first sentence.
                outputReadyAt_ = ImGui::GetTime() + 1.1;
            }
            if (!pendingOutput_.empty() && status.partialText.empty() &&
                ImGui::GetTime() >= outputReadyAt_ && chatPanel_->SendSpeech(pendingOutput_))
            {
                pendingOutput_.clear();
                showChat_ = true;
                spdlog::info("[UI] System audio submitted automatically");
            }
            chatPanel_->SetSpeechPreview(pendingOutput_.empty()
                ? "Auto-send ON (system audio) " + status.partialText
                : "Queued (system audio) " + pendingOutput_);
            return;
        }
        chatPanel_->SetSpeechPreview(speechService_->IsListening() ? status.partialText : std::string{});
        if (speechService_->HasResult())
        {
            std::string text = speechService_->ConsumeResult();
            if (!text.empty())
            {
                chatPanel_->AppendToInput(text);
                showChat_ = true;
            }
        }
    }

    void UI::ShowAudioSpeechSettings()
    {
        // ---- Audio Capture ----
        if (ImGui::CollapsingHeader("Audio Capture", ImGuiTreeNodeFlags_DefaultOpen))
        {
            auto info = audioService_->GetInfo();

            // Status indicator
            ImVec4 stateColor;
            const char* stateLabel;
            switch (info.state) {
                case AudioBackendState::Capturing:
                    stateColor = ui::kColorConnected; stateLabel = "CAPTURING"; break;
                case AudioBackendState::Error:
                    stateColor = ui::kColorError; stateLabel = "ERROR"; break;
                case AudioBackendState::Unavailable:
                    stateColor = ui::kColorDisabled; stateLabel = "UNAVAILABLE"; break;
                default:
                    stateColor = ui::kColorNeutral; stateLabel = "IDLE"; break;
            }
            ImGui::TextColored(stateColor, "[%s]", stateLabel);
            ImGui::SameLine();
            ImGui::Text("Backend: %s", info.backendName.c_str());

            if (info.state == AudioBackendState::Capturing)
            {
                ImGui::SameLine();
                // Level meter
                float normalizedLevel = (info.levelDb + 60.f) / 60.f;
                if (normalizedLevel < 0.f) normalizedLevel = 0.f;
                if (normalizedLevel > 1.f) normalizedLevel = 1.f;
                ImGui::ProgressBar(normalizedLevel, ImVec2(80, 14), "");
                ImGui::SameLine();
                ImGui::Text("%.0f dB | %s", info.levelDb, info.deviceName.c_str());
            }

            if (!info.error.empty())
                ImGui::TextColored(ui::kColorError, "  %s", info.error.c_str());

            // Backend selector
            auto backendNames = audioService_->AvailableBackendNames();
            if (!backendNames.empty())
            {
                std::string current = audioService_->ActiveBackendName();
                if (ImGui::BeginCombo("Audio Backend", current.c_str()))
                {
                    for (auto& name : backendNames)
                    {
                        bool selected = (name == current);
                        if (ImGui::Selectable(name.c_str(), selected))
                        {
                            if (speechService_->IsListening()) ToggleListening();
                            audioService_->StopCapture();
                            audioService_->SetActiveBackend(name);
                            SelectAudioDevice(-1);
                        }
                    }
                    ImGui::EndCombo();
                }
            }

            // Device selector
            auto devices = audioService_->EnumerateDevices();
            if (!devices.empty())
            {
                std::string currentDev;
                if (selectedAudioDevice_ == IAudioCapture::kCaptureAllDevices)
                    currentDev = "All Devices";
                else if (selectedAudioDevice_ < 0)
                    currentDev = "Default";
                else
                {
                    for (auto& d : devices)
                        if (d.index == selectedAudioDevice_)
                        {
                            currentDev = d.name;
                            if (d.isLoopback) currentDev += " (Output)";
                        }
                    if (currentDev.empty()) currentDev = "Default";
                }

                if (ImGui::BeginCombo("Capture Device", currentDev.c_str()))
                {
                    if (ImGui::Selectable("Default", selectedAudioDevice_ == -1))
                    {
                        SelectAudioDevice(-1);
                    }
                    if (ImGui::Selectable("All Devices", selectedAudioDevice_ == IAudioCapture::kCaptureAllDevices))
                    {
                        SelectAudioDevice(IAudioCapture::kCaptureAllDevices);
                    }

                    // Input devices section
                    bool hasInputs = false, hasOutputs = false;
                    for (auto& d : devices)
                    {
                        if (!d.isLoopback) hasInputs = true;
                        else hasOutputs = true;
                    }

                    if (hasInputs)
                    {
                        ImGui::Separator();
                        ImGui::TextColored(ui::kColorNeutral, "-- Inputs --");
                        for (auto& d : devices)
                        {
                            if (d.isLoopback) continue;
                            std::string label = d.name;
                            if (d.isDefault) label += " *";
                            if (ImGui::Selectable(label.c_str(), d.index == selectedAudioDevice_))
                            {
                                SelectAudioDevice(d.index);
                            }
                        }
                    }

                    if (hasOutputs)
                    {
                        ImGui::Separator();
                        ImGui::TextColored(ui::kColorNeutral, "-- Outputs (Loopback) --");
                        for (auto& d : devices)
                        {
                            if (!d.isLoopback) continue;
                            std::string label = d.name;
                            if (d.isDefault) label += " *";
                            if (ImGui::Selectable(label.c_str(), d.index == selectedAudioDevice_))
                            {
                                SelectAudioDevice(d.index);
                            }
                        }
                    }

                    ImGui::EndCombo();
                }
            }

            // All backends status
            if (ImGui::TreeNode("All Backends"))
            {
                for (auto& b : audioService_->GetBackends())
                {
                    auto bInfo = b->GetInfo();
                    ImVec4 col = b->IsAvailable() ? ui::kColorConnected : ui::kColorDisabled;
                    ImGui::TextColored(col, "  %s: %s",
                        b->Name().c_str(),
                        b->IsAvailable() ? "Available" : bInfo.error.c_str());
                }
                ImGui::TreePop();
            }
        }

        ImGui::Separator();

        // ---- Speech Recognition ----
        if (ImGui::CollapsingHeader("Speech Recognition", ImGuiTreeNodeFlags_DefaultOpen))
        {
            auto status = speechService_->GetStatus();

            // Status indicator
            ImVec4 stateColor;
            const char* stateLabel;
            switch (status.state) {
                case SpeechServiceState::Listening:
                    stateColor = ui::kColorConnected; stateLabel = "LISTENING"; break;
                case SpeechServiceState::Processing:
                    stateColor = ui::kColorActive; stateLabel = "PROCESSING"; break;
                case SpeechServiceState::Error:
                    stateColor = ui::kColorError; stateLabel = "ERROR"; break;
                default:
                    stateColor = ui::kColorNeutral; stateLabel = "IDLE"; break;
            }
            ImGui::TextColored(stateColor, "[%s]", stateLabel);
            ImGui::SameLine();
            ImGui::Text("Engine: %s", speechService_->ActiveEngineName().c_str());

            if (!status.partialText.empty())
            {
                ImGui::TextColored(ui::kColorNeutral, "  Hearing: \"%s\"", status.partialText.c_str());
            }

            if (!status.error.empty())
                ImGui::TextColored(ui::kColorError, "  %s", status.error.c_str());

            // Recognition latency
            if (status.totalRecognitions > 0)
            {
                ImGui::TextColored(ui::kColorNeutral,
                    "  Last: %s | Avg: %s | Count: %d",
                    Stopwatch::FormatElapsed(status.lastRecognitionMs).c_str(),
                    Stopwatch::FormatElapsed(status.avgRecognitionMs).c_str(),
                    status.totalRecognitions);
            }

            // Engine selector
            auto engineNames = speechService_->AvailableEngineNames();
            if (!engineNames.empty())
            {
                std::string current = speechService_->ActiveEngineName();
                if (ImGui::BeginCombo("STT Engine", current.c_str()))
                {
                    for (auto& name : engineNames)
                    {
                        bool selected = (name == current);
                        if (ImGui::Selectable(name.c_str(), selected))
                        {
                            speechService_->StopListening();
                            speechService_->SetActiveEngine(name);
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            else
            {
                ImGui::TextColored(ui::kColorWarning,
                    "No STT engines available. Install Vosk or Whisper.cpp.");
            }

            // Model selector
            auto models = speechService_->EnumerateModels();
            if (!models.empty())
            {
                // Show just folder names, store full paths
                std::string currentModel = status.modelName.empty() ? "(auto)" : status.modelName;
                if (ImGui::BeginCombo("Model", currentModel.c_str()))
                {
                    for (auto& modelPath : models)
                    {
                        namespace fs = std::filesystem;
                        std::string name = fs::path(modelPath).filename().string();
                        bool selected = (name == currentModel);
                        if (ImGui::Selectable(name.c_str(), selected))
                        {
                            speechService_->SwitchModel(modelPath);
                        }
                    }
                    ImGui::EndCombo();
                }
            }

            if (audioService_->ActiveBackendName() == "WASAPI")
            {
                if (ImGui::Checkbox("Auto-send system audio", &autoSendOutput_) && speechService_->IsListening())
                {
                    ToggleListening();
                    ToggleListening();
                }
                ImGui::TextWrapped("All Devices or Output: sends system speech to AI. Mic-only stays manual.");
            }
            // Start/Stop button
            if (speechService_->IsListening())
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f, 0.2f, 0.2f, 1.f));
                if (ImGui::Button("Stop Listening"))
                    ToggleListening();
                ImGui::PopStyleColor();
            }
            else
            {
                bool canListen = !speechService_->AvailableEngineNames().empty();
                if (!canListen) ImGui::BeginDisabled();
                if (ImGui::Button("Start Listening"))
                    ToggleListening();
                if (!canListen) ImGui::EndDisabled();
            }

            // All engines status
            if (ImGui::TreeNode("All Engines"))
            {
                for (auto& e : speechService_->GetEngines())
                {
                    auto eInfo = e->GetInfo();
                    ImVec4 col = e->IsAvailable() ? ui::kColorConnected : ui::kColorDisabled;
                    ImGui::TextColored(col, "  %s: %s",
                        e->Name().c_str(),
                        e->IsAvailable() ? "Available" : eInfo.error.c_str());
                }
                ImGui::TreePop();
            }
        }
    }

    void UI::ApplyViewMode(ViewMode mode)
    {
        auto* app = engine_->appInstance_.get();
        auto* sdl2app = dynamic_cast<SDL2App*>(app);
        SDL_Window* win = sdl2app ? sdl2app->GetMainWindow() : nullptr;

        ViewMode prevMode = viewMode_;
        viewMode_ = mode;
        if (chatPanel_)
            chatPanel_->SetCompactReplies(mode == ViewMode::ChatOnly);

        // Save geometry when leaving Normal mode so we can restore it later
        if (prevMode == ViewMode::Normal && mode != ViewMode::Normal && win)
        {
            SDL_GetWindowPosition(win, &savedWinX_, &savedWinY_);
            SDL_GetWindowSize(win, &savedWinW_, &savedWinH_);
            savedGeometry_ = true;
        }

        if (!win)
        {
            spdlog::info("[UI] ViewMode -> {} (no SDL window)",
                mode == ViewMode::Normal ? "Normal" :
                mode == ViewMode::ChatOnly ? "ChatOnly" : "Hidden");
            return;
        }

        switch (mode)
        {
        case ViewMode::Normal:
            sdl2app->GetPlatform().SetTransparentComposition(false);
            SDL_SetWindowBordered(win, SDL_TRUE);
            SDL_SetWindowResizable(win, SDL_TRUE);
            sdl2app->SetClearColor(0.1f, 0.1f, 0.1f, 1.0f);
            SDL_SetWindowOpacity(win, sdl2app->GetOpacity());
            if (savedGeometry_)
            {
                SDL_SetWindowSize(win, savedWinW_, savedWinH_);
                SDL_SetWindowPosition(win, savedWinX_, savedWinY_);
                savedGeometry_ = false;
            }
            // Force dock layout rebuild so Chat returns to its docked position
            dockLayoutBuilt_ = false;
            break;

        case ViewMode::ChatOnly:
        {
            // Borderless, transparent, overlay-sized (margins at window level = click-through edges)
            SDL_SetWindowBordered(win, SDL_FALSE);
            SDL_SetWindowResizable(win, SDL_FALSE);
            SDL_SetWindowOpacity(win, 1.0f);  // per-pixel alpha handles transparency
            sdl2app->SetClearColor(0.f, 0.f, 0.f, 0.f);
            sdl2app->GetPlatform().SetTransparentComposition(true);

            int displayIdx = SDL_GetWindowDisplayIndex(win);
            SDL_Rect bounds{};
            if (SDL_GetDisplayUsableBounds(displayIdx >= 0 ? displayIdx : 0, &bounds) == 0)
            {
                const int width = static_cast<int>(bounds.w * ui::kOverlayWidthFrac);
                const int height = static_cast<int>(bounds.h * ui::kOverlayHeightFrac);
                SDL_SetWindowSize(win, width, height);
                SDL_SetWindowPosition(win, bounds.x + (bounds.w - width) / 2,
                                           bounds.y + (bounds.h - height) / 2);
            }

            if (prevMode == ViewMode::Hidden)
            {
                SDL_ShowWindow(win);
                SDL_RaiseWindow(win);
            }
            break;
        }

        case ViewMode::Hidden:
            // Just hide the window — hotkeys still work, clicks pass through naturally
            SDL_HideWindow(win);
            break;
        }

        // Bring window to foreground when returning to Normal
        if (prevMode == ViewMode::Hidden && mode == ViewMode::Normal)
        {
            SDL_ShowWindow(win);
            SDL_RaiseWindow(win);
        }

        spdlog::info("[UI] ViewMode -> {}",
            mode == ViewMode::Normal ? "Normal" :
            mode == ViewMode::ChatOnly ? "ChatOnly" : "Hidden");
    }

    void UI::DrawOverlayStatus(ImGuiViewport* vp)
    {
        // Small label pinned to top-right of the SDL window (not screen)
        const char* hint = "F9: cycle view";

        ImVec2 textSize = ImGui::CalcTextSize(hint);
        float pad = 6.f;
        // Position relative to SDL window's right edge (vp->Pos is window origin)
        ImVec2 pos(vp->Pos.x + vp->Size.x - textSize.x - pad * 3,
                   vp->Pos.y + pad);

        ImGui::SetNextWindowViewport(vp->ID);
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowBgAlpha(0.25f);
        ImGui::Begin("##OverlayStatus", nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking |
            ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
        ImGui::TextDisabled("%s", hint);
        ImGui::End();
    }

} // namespace eighty
