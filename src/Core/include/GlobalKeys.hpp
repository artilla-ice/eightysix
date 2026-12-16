#pragma once

namespace eighty::gk
{
    inline constexpr const char* JSON_ROOT     = "eighty_data";
    inline constexpr const char* JSON_FILENAME = "eighty.json";

    inline constexpr const char* ENV_ASSETS_ROOT = "ASSETS_EIGHTY";

    namespace prefix
    {
        inline constexpr const char* APP     = "app";
        inline constexpr const char* PATHS   = "paths";
        inline constexpr const char* STATE   = "state";
        inline constexpr const char* ENGINE  = "engine";
    }

    namespace key
    {
        inline constexpr const char* APP_TITLE      = "title";
        inline constexpr const char* APP_FLAGS       = "flags";
        inline constexpr const char* APP_RESOLUTION  = "resolution";

        inline constexpr const char* PATH_CONFIG     = "config";
        inline constexpr const char* PATH_SHADERS    = "shaders";

        inline constexpr const char* ENGINE_EXE_DIR     = "exe_dir";
        inline constexpr const char* ENGINE_WORKING_DIR = "working_dir";

        // Display settings (persisted)
        inline constexpr const char* WINDOW_MODE       = "window_mode";
        inline constexpr const char* VSYNC             = "vsync";
        inline constexpr const char* RESOLUTION_W      = "resolution_w";
        inline constexpr const char* RESOLUTION_H      = "resolution_h";
        inline constexpr const char* FPS_TARGET        = "fps_target";
        inline constexpr const char* OPACITY           = "opacity";
        inline constexpr const char* EXCLUDE_CAPTURE   = "exclude_capture";
        inline constexpr const char* ALWAYS_ON_TOP     = "always_on_top";
        inline constexpr const char* CLI_PROFILES      = "cli_profiles";
        inline constexpr const char* USE_CLI           = "use_cli";
    }

} // namespace eighty::gk
