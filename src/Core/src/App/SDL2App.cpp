#include <App/SDL2App.hpp>
#include <UI/AppConfig.hpp>
#include <Engine.hpp>
#include <Dependencies/Globals.hpp>
#include <GlobalKeys.hpp>
#include <Dependency.hpp>
#include <spdlog/spdlog.h>
#include <iostream>
#include <functional>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <chrono>

#ifdef _WIN32
#include <App/Win32PlatformWindow.hpp>
#include <SDL_syswm.h>
#endif

#include <imgui.h>
#include <backends/imgui_impl_sdl2.h>
#include <backends/imgui_impl_opengl3.h>

namespace eighty
{
    void (*SDL2App::s_origCreateWindow_)(ImGuiViewport*) = nullptr;

    void SDL2App::ViewportCreateWindowHook(ImGuiViewport* vp)
    {
        // Strip NoDecoration so the backend creates a bordered window
        vp->Flags &= ~ImGuiViewportFlags_NoDecoration;

        // Call the original SDL2 backend CreateWindow
        if (s_origCreateWindow_)
            s_origCreateWindow_(vp);

        // Ensure the SDL window has OS decorations (title bar + controls)
        // The ImGui SDL2 backend stores a window ID in PlatformHandle.
        const auto windowId = static_cast<Uint32>(reinterpret_cast<uintptr_t>(vp->PlatformHandle));
        SDL_Window* sdlWin = SDL_GetWindowFromID(windowId);
        if (sdlWin)
            SDL_SetWindowBordered(sdlWin, SDL_TRUE);

#ifdef _WIN32
        // Set Win32 owner so child viewports (popups, combos, tooltips) stay
        // above their parent window and inherit its z-order behavior.
        // The SDL2 backend doesn't do this (the native Win32 backend does).
        HWND childHwnd = (HWND)vp->PlatformHandleRaw;
        HWND parentHwnd = nullptr;
        if (ImGuiViewport* parentVp = ImGui::FindViewportByID(vp->ParentViewportId))
            parentHwnd = (HWND)parentVp->PlatformHandleRaw;
        if (childHwnd && parentHwnd)
        {
            ::SetWindowLongPtr(childHwnd, GWLP_HWNDPARENT, (LONG_PTR)parentHwnd);

            // Inherit topmost state from parent
            if (::GetWindowLong(parentHwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)
                ::SetWindowPos(childHwnd, HWND_TOPMOST, 0, 0, 0, 0,
                               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

            // Inherit exclude-from-capture affinity and tool-window style.
            // Without this, child viewports (popups, tooltips) appear as separate
            // windows in browser/Discord/Teams screen sharing pickers.
            DWORD affinity = 0;
            if (::GetWindowDisplayAffinity(parentHwnd, &affinity) && affinity != WDA_NONE)
                ::SetWindowDisplayAffinity(childHwnd, affinity);

            LONG parentEx = ::GetWindowLong(parentHwnd, GWL_EXSTYLE);
            if (parentEx & WS_EX_TOOLWINDOW)
            {
                LONG childEx = ::GetWindowLong(childHwnd, GWL_EXSTYLE);
                childEx |= WS_EX_TOOLWINDOW;
                childEx &= ~WS_EX_APPWINDOW;
                ::SetWindowLong(childHwnd, GWL_EXSTYLE, childEx);
            }
        }
#endif
    }

    SDL2App::SDL2App(const char * windowTitle, bool enableTrayIcon)
        : runningStatus_(true), windowTitle_(windowTitle), initialized_(false), enableTrayIcon_(enableTrayIcon)
    {
        currentAppTime_ =0;

        // Create platform-specific handler
#ifdef _WIN32
        platform_ = std::make_unique<Win32PlatformWindow>();
#else
        platform_ = std::make_unique<NullPlatformWindow>();
#endif
    }

    SDL2App::~SDL2App()
    {
        this->Dispose();
    }

    int SDL2App::Init(int argc, char **argv)
    {
        // Initialize SDL
        if (SDL_Init(SDL_INIT_VIDEO) != 0)
        {
            // Handle SDL initialization error
            return 0;
        }

        // Set OpenGL attributes — must be before SDL_CreateWindow
#if defined(IMGUI_IMPL_OPENGL_ES3)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#endif
        // Request alpha channel in framebuffer — required for per-pixel transparency
        // (DWM compositing uses the alpha from glClearColor to make pixels transparent)
        SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);

        // Create SDL window — read persisted size from Globals if available
        int initW = 1200, initH = 800;
        {
            auto globals = Dependency::Get<Globals>();
            if (globals)
            {
                std::string rw = globals->Get(gk::prefix::APP, gk::key::RESOLUTION_W);
                std::string rh = globals->Get(gk::prefix::APP, gk::key::RESOLUTION_H);
                if (!rw.empty() && !rh.empty())
                {
                    initW = std::max(640, std::atoi(rw.c_str()));
                    initH = std::max(480, std::atoi(rh.c_str()));
                }
            }
        }
        window_ = SDL_CreateWindow(windowTitle_, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, initW, initH, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
        if (!window_)
        {
            // Handle window creation error
            SDL_Quit();
            return 1;
        }

        // Open GL initialization
        glContext_ = SDL_GL_CreateContext(window_);
        SDL_GL_MakeCurrent(window_, glContext_);
        SDL_GL_SetSwapInterval(0);   // disable vsync

        if (!glContext_)
        {
            spdlog::error("Error creating OpenGL context: {}", SDL_GetError());
            SDL_DestroyWindow(window_);
            SDL_Quit();
            return 1;
        }
        else
        {
            spdlog::warn("OpenGL Version: {}", reinterpret_cast<const char *>(glGetString(GL_VERSION)));
        }

#ifdef EIGHTY_HAS_GLEW
        // Initialize GLEW (desktop only — ES platforms load GL functions natively)
        GLenum glewError = glewInit();
        if (glewError != GLEW_OK) {
            const char* glewErrorString = reinterpret_cast<const char*>(glewGetErrorString(glewError));
            std::cerr << "Error initializing GLEW: " << glewGetErrorString(glewError) << std::endl;
            SDL_GL_DeleteContext(glContext_);
            SDL_DestroyWindow(window_);
            SDL_Quit();
            return 1;
        }

        if (!GLEW_VERSION_3_3)
        {
            spdlog::error("OpenGL 3.3 not supported");
            SDL_GL_DeleteContext(glContext_);
            SDL_DestroyWindow(window_);
            SDL_Quit();
            return 1;
        }
#endif

        // Underlying window graphics initialization
        RenderingInit();

        // Engine initialization
        currentEngine_ = Dependency::Get<Engine>();
        currentEngine_->Init();

        // Apply defaults then override with persisted settings
        SetOpacity(opacity_);
        SetAlwaysOnTop(alwaysOnTop_);
        SetExcludeFromCapture(excludeFromCapture_);
        {
            auto globals = Dependency::Get<Globals>();
            if (globals)
            {
                std::string wm = globals->Get(gk::prefix::APP, gk::key::WINDOW_MODE);
                if (!wm.empty()) SetWindowMode(static_cast<WindowMode>(std::atoi(wm.c_str())));

                std::string vs = globals->Get(gk::prefix::APP, gk::key::VSYNC);
                if (!vs.empty()) SetVSync(vs == "1");

                std::string rw = globals->Get(gk::prefix::APP, gk::key::RESOLUTION_W);
                std::string rh = globals->Get(gk::prefix::APP, gk::key::RESOLUTION_H);
                if (!rw.empty() && !rh.empty())
                    SetResolution(std::atoi(rw.c_str()), std::atoi(rh.c_str()));

                std::string ft = globals->Get(gk::prefix::APP, gk::key::FPS_TARGET);
                if (!ft.empty()) fpsTarget_ = std::max(144, std::atoi(ft.c_str()));

                std::string op = globals->Get(gk::prefix::APP, gk::key::OPACITY);
                if (!op.empty()) SetOpacity(std::stof(op));

                std::string ec = globals->Get(gk::prefix::APP, gk::key::EXCLUDE_CAPTURE);
                if (!ec.empty()) SetExcludeFromCapture(ec == "1");

                std::string aot = globals->Get(gk::prefix::APP, gk::key::ALWAYS_ON_TOP);
                if (!aot.empty()) SetAlwaysOnTop(aot == "1");
            }
        }

        // From here you can start using IMGUI + GL
        for(auto execution : executionPipelines_)
        {
            execution->Init();
        }

        // Platform-specific initialization (must come after SDL window exists)
        platform_->Init(window_);

        // Re-apply platform-dependent settings that were set before hwnd was available
        SetAlwaysOnTop(alwaysOnTop_);
        SetExcludeFromCapture(excludeFromCapture_);

        // SetAppConfig already registered the full set during pipeline init.
        if (!appConfig_)
        {
            platform_->RegisterGlobalHotkey(1, 0x75);  // VK_F6
            platform_->RegisterGlobalHotkey(2, 0x72);  // VK_F3
        }

        // If tray icon is enabled, hide from taskbar and show in system tray
        if (enableTrayIcon_)
        {
            platform_->HideFromTaskbar();
            platform_->CreateTrayIcon("Eighty", [this]() { SetRunningStatus(false); });
        }

        // well if we reached this point it means all was initialized successfully
        initialized_ = true;
        return 0;
    }

    void SDL2App::RenderingInit() {
        // Setup ImGui
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();

        // Enable docking + multi-viewport before backend init so SDL2
        // installs the platform viewport handlers (CreateWindow, etc.)
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
#if !defined(__ANDROID__)
        // Multi-viewport (multiple OS windows) — not supported on mobile
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
        io.ConfigViewportsNoDecoration = false;
#endif

        // Load JetBrains Mono as the default font (IntelliJ IDEA font)
        // Try exe-relative path first (works with POST_BUILD copy and packaged zips),
        // then fall back to EIGHTY_SOURCE_DIR (dev builds without the copy step).
        {
            // Extended glyph range for Unicode support: covers Latin, Latin Extended,
            // Greek, Cyrillic, and common symbols.  The font file must contain these
            // glyphs or ImGui will fall back to the missing-glyph placeholder.
            static const ImWchar glyphRanges[] = {
                0x0020, 0x00FF, // Basic Latin + Latin Supplement
                0x0100, 0x024F, // Latin Extended-A + B
                0x0370, 0x03FF, // Greek and Coptic
                0x0400, 0x04FF, // Cyrillic
                0x2000, 0x206F, // General Punctuation
                0x2100, 0x214F, // Letterlike Symbols
                0x2190, 0x21FF, // Arrows
                0x2200, 0x22FF, // Mathematical Operators
                0x2500, 0x257F, // Box Drawing
                0x25A0, 0x25FF, // Geometric Shapes
                0x2600, 0x26FF, // Miscellaneous Symbols
                0,
            };

            auto tryLoadFont = [&](const std::string& path) -> bool {
                FILE* f = fopen(path.c_str(), "rb");
                if (!f) return false;
                fclose(f);
                io.Fonts->AddFontFromFileTTF(path.c_str(), 15.0f, nullptr, glyphRanges);
                spdlog::info("[SDL2App] Loaded font: {}", path);
                return true;
            };

            bool loaded = tryLoadFont("config/fonts/JetBrainsMono-Regular.ttf");
#ifdef EIGHTY_SOURCE_DIR
            if (!loaded)
                loaded = tryLoadFont(std::string(EIGHTY_SOURCE_DIR) + "/config/fonts/JetBrainsMono-Regular.ttf");
#endif
            if (!loaded)
            {
                spdlog::warn("[SDL2App] JetBrains Mono not found, using default font");
                io.Fonts->AddFontDefault();
            }
        }

        ImGui_ImplSDL2_InitForOpenGL(window_, glContext_);
#if defined(IMGUI_IMPL_OPENGL_ES3)
        ImGui_ImplOpenGL3_Init("#version 300 es");
#else
        ImGui_ImplOpenGL3_Init("#version 330 core");
#endif

        // Hook viewport window creation so undocked panels get OS window decorations
        // (title bar, minimize/maximize/close) instead of being borderless.
        {
            ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
            s_origCreateWindow_ = pio.Platform_CreateWindow;
            pio.Platform_CreateWindow = &SDL2App::ViewportCreateWindowHook;
        }

        SDL_GetWindowSize(window_, &mainWindowSize_.x, &mainWindowSize_.y);
    }

    void SDL2App::PrepareFrame()
    {
        // Start the ImGui frame
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        // Keep window size in sync (covers resize events we might miss)
        SDL_GetWindowSize(window_, &mainWindowSize_.x, &mainWindowSize_.y);

        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(clearColor_[0], clearColor_[1], clearColor_[2], clearColor_[3]);
        glEnable(GL_DEPTH_TEST);
        glViewport(0, 0, mainWindowSize_.x, mainWindowSize_.y);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }

    void SDL2App::PresentFrame()
    {
        // User code render calls
        currentEngine_->PresentFrame();

        // Also this is for imgui... (editor use it...)
        for(auto execution : executionPipelines_)
        {
            execution->UpdateUI();
        }

        // ImGui render call
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        // Multi-viewport: render ImGui windows that were dragged outside the main window
        ImGuiIO& io = ImGui::GetIO();
        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
        {
            SDL_Window*   backupWindow  = SDL_GL_GetCurrentWindow();
            SDL_GLContext backupContext = SDL_GL_GetCurrentContext();
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            SDL_GL_MakeCurrent(backupWindow, backupContext);
        }

        // Swap buffers
        SDL_GL_SwapWindow(window_);
    }

    // WARNING: MAIN ENTRY POINT/THREAD (TECHNICALLY)
    int SDL2App::Exec()
    {
        // Calculate delta time
        uint32_t prevTicks =  SDL_GetTicks();
        uint32_t currentTicks = prevTicks;

        using HiClock = std::chrono::steady_clock;
        auto frameStartHi = HiClock::now();

        while (this->IsRunning())
        {
            currentTicks = SDL_GetTicks();
            currentDeltaTime_= (currentTicks - prevTicks) / 1000.0f;
            currentAppTime_ += currentDeltaTime_;

            // Poll global hotkeys via platform abstraction
            int hotkeyVk = platform_->PollHotkey();
            while (hotkeyVk != 0)
            {
                if (appConfig_)
                    appConfig_->DispatchHotkey(hotkeyVk);
                else
                {
                    if (hotkeyVk == 0x75)       // VK_F6
                        SetIgnoreFocus(!ignoreFocus_);
                    else if (hotkeyVk == 0x72)  // VK_F3
                        SetKeyboardCapture(!keyboardCapture_);
                }
                hotkeyVk = platform_->PollHotkey();
            }

            // Check if the LL hook requested a toggle-off (user pressed F3/Esc in hook)
            if (keyboardCapture_ && platform_->WasHookToggleRequested())
            {
                SetKeyboardCapture(false);
                if (appConfig_)
                {
                    auto* e = appConfig_->Find("keyboard_focus");
                    if (e) e->value = false;
                }
            }

            AppInput();
            currentEngine_->Update();
            PrepareFrame();
            PresentFrame();

            prevTicks = currentTicks;

            // FPS limiter — sleep the full remaining budget, no spin-wait.
            if (fpsTarget_ > 0)
            {
                auto targetDur = std::chrono::microseconds(1'000'000 / fpsTarget_);
                auto deadline  = frameStartHi + targetDur;
                auto remaining = deadline - HiClock::now();
                if (remaining > std::chrono::microseconds(0))
                    std::this_thread::sleep_for(remaining);
            }

            // Track wall-clock frame time for FPS display
            auto now = HiClock::now();
            float wallMs = std::chrono::duration<float, std::milli>(now - frameStartHi).count();
            wallFrameMs_ = wallFrameMs_ * 0.95f + wallMs * 0.05f;  // EMA smoothing
            frameStartHi = now;
        }
        return 0;
    }

    void SDL2App::Dispose()
    {
        if (initialized_)
        {
            // Unregister hotkeys before Shutdown (they're registered on hwnd_)
            if (appConfig_)
            {
                int id = 1;
                for (auto& entry : appConfig_->All())
                    if (entry.vkKey != 0)
                        platform_->UnregisterGlobalHotkey(id++);
            }
            else
            {
                platform_->UnregisterGlobalHotkey(1);
                platform_->UnregisterGlobalHotkey(2);
            }
            platform_->Shutdown();

            // Cleanup ImGui
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplSDL2_Shutdown();
            ImGui::DestroyContext();

            // Destroy gl and window...
            SDL_GL_DeleteContext(glContext_);
            SDL_DestroyWindow(window_);
            SDL_Quit();
        }
    }

    float SDL2App::GetDeltaTime()
    {
        return currentDeltaTime_;
    }

    float SDL2App::GetAppTime()
    {
        return currentAppTime_;
    }

    glm::ivec2 SDL2App::GetMainWindowSize()
    {
        return mainWindowSize_;
    }

    void SDL2App::AddExecutionPipeline(std::shared_ptr<ExecutionPipeline> editor)
    {
        executionPipelines_.emplace_back(editor);
    }

    void SDL2App::SetRunningStatus(bool running)
    {
        this->runningStatus_ = running;
    }

    bool SDL2App::IsRunning()
    {
        return this->runningStatus_;
    }

    void SDL2App::AppInput()
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            ImGui_ImplSDL2_ProcessEvent(&event);
            auto input = currentEngine_->GetInputSystem();

            if (input == nullptr)
            {
                spdlog::error("SDL2App::AppInput(): input system was nullptr");
                return;
            }

            switch (event.type)
            {
            case SDL_QUIT:
                SetRunningStatus(false);
                return;
            case SDL_WINDOWEVENT:
                if (event.window.windowID != SDL_GetWindowID(window_)) break;
                if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                    event.window.event == SDL_WINDOWEVENT_RESIZED)
                {
                    mainWindowSize_.x = event.window.data1;
                    mainWindowSize_.y = event.window.data2;
                    glViewport(0, 0, mainWindowSize_.x, mainWindowSize_.y);
                }
                else if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
                    hasFocus_ = true;
                else if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
                {
                    hasFocus_ = false;
                    platform_->ReassertTopMost();
                }
                break;
            case SDL_KEYDOWN:
                if (event.key.keysym.sym == SDLK_F6)
                    SetIgnoreFocus(!ignoreFocus_);
                input->SetKey(event.key.keysym.sym, true);
                break;
            case SDL_KEYUP:
                input->SetKey(event.key.keysym.sym, false);
                break;
            case SDL_MOUSEMOTION:
                input->SetMousePos(event.motion.x, event.motion.y);
                input->SetMouseDelta(event.motion.xrel, event.motion.yrel);
                break;
            case SDL_MOUSEBUTTONDOWN:
                input->SetMouseButton(event.button.button, true);
                break;
            case SDL_MOUSEBUTTONUP:
                input->SetMouseButton(event.button.button, false);
                break;
            case SDL_MOUSEWHEEL:
                input->SetWheel(event.wheel.x, event.wheel.y);
                break;
            }
        }

        // Inject keyboard hook events into ImGui (when capture is active)
        DrainHookEvents();
    }

    SDL_Window *SDL2App::GetMainWindow()
    {
        return this->window_;
    }

    SDL_GLContext *SDL2App::GetGLContext()
    {
        return &this->glContext_;
    }


    void SDL2App::SetWindowMode(WindowMode mode)
    {
        windowMode_ = mode;
        if (!window_) return;

        switch (mode)
        {
        case WindowMode::Windowed:
            SDL_SetWindowFullscreen(window_, 0);
            SDL_SetWindowBordered(window_, SDL_TRUE);
            SDL_SetWindowResizable(window_, SDL_TRUE);
            break;
        case WindowMode::Fullscreen:
            SDL_SetWindowFullscreen(window_, SDL_WINDOW_FULLSCREEN);
            break;
        case WindowMode::Borderless:
            SDL_SetWindowFullscreen(window_, SDL_WINDOW_FULLSCREEN_DESKTOP);
            break;
        }

        SDL_GetWindowSize(window_, &mainWindowSize_.x, &mainWindowSize_.y);
        glViewport(0, 0, mainWindowSize_.x, mainWindowSize_.y);
    }

    WindowMode SDL2App::GetWindowMode() const
    {
        return windowMode_;
    }

    void SDL2App::SetVSync(bool enabled)
    {
        vsync_ = enabled;
        SDL_GL_SetSwapInterval(enabled ? 1 : 0);
    }

    bool SDL2App::GetVSync() const
    {
        return vsync_;
    }

    void SDL2App::SetResolution(int w, int h)
    {
        if (!window_ || w <= 0 || h <= 0) return;
        // Only resize in windowed mode — fullscreen uses native res
        if (windowMode_ == WindowMode::Windowed)
        {
            SDL_SetWindowSize(window_, w, h);
            SDL_SetWindowPosition(window_, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        }
        mainWindowSize_ = {w, h};
        glViewport(0, 0, w, h);
    }

    void SDL2App::SetFPSTarget(int fps)
    {
        fpsTarget_ = std::max(144, fps);
    }

    int SDL2App::GetFPSTarget() const
    {
        return fpsTarget_;
    }

    float SDL2App::GetOpacity() const
    {
        return opacity_;
    }

    void SDL2App::SetOpacity(float opacity)
    {
        opacity_ = std::max(0.1f, std::min(1.0f, opacity));
        if (window_)
            SDL_SetWindowOpacity(window_, opacity_);
    }

    void SDL2App::SetExcludeFromCapture(bool enabled)
    {
        excludeFromCapture_ = enabled;
        platform_->SetExcludeFromCapture(enabled);
    }

    bool SDL2App::GetExcludeFromCapture() const {
        return excludeFromCapture_;
    }

    void SDL2App::SetAlwaysOnTop(bool enabled)
    {
        alwaysOnTop_ = enabled;
        if (!window_) return;
        platform_->SetAlwaysOnTop(enabled);
#if !defined(_WIN32) && SDL_VERSION_ATLEAST(2, 0, 16)
        // Non-Windows fallback: SDL native always-on-top
        SDL_SetWindowAlwaysOnTop(window_, enabled ? SDL_TRUE : SDL_FALSE);
#endif
    }

    bool SDL2App::GetAlwaysOnTop() const
    {
        return alwaysOnTop_;
    }

    void SDL2App::SetIgnoreFocus(bool enabled)
    {
        ignoreFocus_ = enabled;
        platform_->SetClickThrough(enabled);
    }

    bool SDL2App::GetIgnoreFocus() const
    {
        return ignoreFocus_;
    }

    bool SDL2App::HasFocus() const
    {
        return hasFocus_;
    }

    void SDL2App::SetKeyboardCapture(bool enabled)
    {
        keyboardCapture_ = enabled;
        if (enabled)
            platform_->InstallKeyboardHook();
        else
            platform_->RemoveKeyboardHook();
        spdlog::info("[SDL2App] Keyboard capture {}", enabled ? "ON" : "OFF");
    }

    bool SDL2App::GetKeyboardCapture() const
    {
        return keyboardCapture_;
    }

    float SDL2App::ConsumeHookScrollDelta()
    {
        float d = hookScrollDelta_;
        hookScrollDelta_ = 0.f;
        return d;
    }

    void SDL2App::SetAppConfig(AppConfig* config)
    {
        appConfig_ = config;
        RegisterAllHotkeys();
    }

    void SDL2App::RegisterAllHotkeys()
    {
        if (!appConfig_ || !platform_) return;

        // Register all AppConfig toggle hotkeys as global OS hotkeys
        int hotkeyId = 1;
        for (auto& entry : appConfig_->All())
        {
            if (entry.vkKey != 0)
            {
                platform_->RegisterGlobalHotkey(hotkeyId++, entry.vkKey);
                spdlog::info("[SDL2App] Registered global hotkey {} -> '{}'",
                             entry.keyLabel, entry.displayName);
            }
        }
    }

    void SDL2App::DrainHookEvents()
    {
        if (!keyboardCapture_) return;

        std::vector<PlatformKeyEvent> events;
        platform_->DrainHookEvents(events);

        ImGuiIO& io = ImGui::GetIO();
        for (auto& ev : events)
        {
            if (ev.imguiKey != 0)
                io.AddKeyEvent(static_cast<ImGuiKey>(ev.imguiKey), ev.pressed);

            if (ev.pressed && ev.ch != 0)
                io.AddInputCharacterUTF16(static_cast<ImWchar16>(ev.ch));
        }

        // Drain mouse scroll captured by global hook — accumulate for ChatPanel
        // (don't use io.AddMouseWheelEvent, it only scrolls the window under cursor)
        float wheelY = 0.f;
        platform_->DrainHookMouseWheel(wheelY);
        if (wheelY != 0.f)
            hookScrollDelta_ += wheelY;

        // Inject global cursor position into ImGui so mouse delta works outside the window.
        // GetCursorPos+ScreenToClient gives us the cursor in client coords regardless of focus.
        int cx, cy;
        if (platform_->GetCursorClientPos(cx, cy))
            io.AddMousePosEvent(static_cast<float>(cx), static_cast<float>(cy));

        // Inject mouse button events captured by global hook
        std::vector<std::pair<int,bool>> btnEvents;
        platform_->DrainHookMouseButtons(btnEvents);
        for (auto& [btn, pressed] : btnEvents)
            io.AddMouseButtonEvent(btn, pressed);
    }
}
