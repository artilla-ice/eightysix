#pragma once

#include <Engine.hpp>
#include <AI/AIChat.hpp>
#include <Service/IAppService.hpp>
#include <Service/RemoteAppService.hpp>
#include <UI/UIConstants.hpp>
#include <UI/EnvOverrides.hpp>

#include <vector>
#include <string>
#include <unordered_map>
#include <functional>
#include <cstdlib>
#include <imgui.h>

namespace eighty
{

    // Generic system toggles (not finance-specific)
    struct SystemToggles
    {
        bool ai             = true;
        bool serverMonitor  = false;
    };

    struct Toast
    {
        std::string message;
        ImVec4      color;
        float       lifetime = 5.f;
        float       maxLife  = 5.f;
    };

    struct Telemetry
    {
        int64_t httpRequests    = 0;
        int64_t chatMessages   = 0;
        int64_t dataBroadcast  = 0;
        float   uptimeSec      = 0.f;
        float   avgFrameMs     = 0.f;
    };

    // Processing mode: where AI / text processing runs
    enum class ProcessingMode
    {
        Local,      // AI runs on this machine (standalone / monolith)
        Remote,     // AI relayed via server → host client processes it
    };

    struct UIContext
    {
        Engine*         engine      = nullptr;
        AIChat*     chat        = nullptr;
        IAppService*    service     = nullptr;  // local or remote service

        std::vector<Toast>* toasts  = nullptr;
        Telemetry*       telemetry  = nullptr;
        EnvOverrides*    envOverrides = nullptr;
        SystemToggles*   systemToggles = nullptr;

        bool*            showDashboard      = nullptr;
        bool*            showServerLauncher = nullptr;

        ProcessingMode*       processingMode = nullptr;
        RemoteAppService*     remoteService  = nullptr;   // non-null when connected to remote

        std::function<void(const std::string& serverUrl)> connectToServer;
        std::function<void()> launchServer;   // launches embedded server process
        std::function<void()> saveEnv;

        void PushToast(const std::string& msg, const ImVec4& color, float duration = 5.f)
        {
            if (toasts)
                toasts->push_back({msg, color, duration, duration});
        }
    };

} // namespace eighty
