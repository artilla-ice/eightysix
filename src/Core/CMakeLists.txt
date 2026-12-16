cmake_minimum_required(VERSION 3.20)

project(EIGHTY_CORE CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(EIGHTY_HEADLESS "Build without graphics (SDL2, OpenGL, ImGui, UI)" OFF)
option(EIGHTY_HAS_VOSK "Enable Vosk speech recognition" ON)

set(EIGHTY_CORE_HEADERS
    include/EnumTraits.hpp
    include/Framework.hpp
    include/Paths.hpp
    include/Stopwatch.hpp
    include/Engine.hpp
    include/Transform.hpp
    include/Dependency.hpp
    include/Platform.hpp
    include/App/App.hpp
    include/App/EnginePipeline.hpp
    include/App/ExecutionPipeline.hpp
    include/GlobalKeys.hpp
    include/Dependencies/Globals.hpp
    include/Threading/ThreadPool.hpp
    include/Threading/AsyncQueue.hpp
    include/Threading/WorkerThread.hpp
    include/Threading/ThreadRegistry.hpp
    # HTTP
    include/Http/HttpClient.hpp
    # Database
    include/Db/DbStore.hpp
    include/Db/Database.hpp
    include/Db/MigrationRunner.hpp
    include/Db/Queries.hpp
    # AI
    include/AI/IChatProvider.hpp
    include/AI/AIChat.hpp
    include/AI/PromptTemplate.hpp
    # Net
    include/Net/UdpFeed.hpp
    include/Net/IWebSocketClient.hpp
    include/Net/WebSocketClient.hpp
    # Server
    include/Server/IServerAction.hpp
    include/Server/AppServer.hpp
    include/Server/HttpApiServer.hpp
    # Service
    include/Service/IAppService.hpp
    include/Service/LocalAppService.hpp
    include/Service/RemoteAppService.hpp
)

set(EIGHTY_CORE_SOURCES
    src/Framework.cpp
    src/Engine.cpp
    # HTTP
    src/Http/HttpClient.cpp
    # Database
    src/Db/Database.cpp
    src/Db/MigrationRunner.cpp
    # AI
    src/AI/AIChat.cpp
    # Net
    src/Net/UdpFeed.cpp
    src/Net/WebSocketClient.cpp
    # Server
    src/Server/AppServer.cpp
    src/Server/HttpApiServer.cpp
    # Service
    src/Service/RemoteAppService.cpp
)

if(NOT EIGHTY_HEADLESS)
    list(APPEND EIGHTY_CORE_HEADERS
        # Audio
        include/Audio/AudioDevice.hpp
        include/Audio/IAudioCapture.hpp
        include/Audio/IAudioPlayback.hpp
        include/Audio/AudioService.hpp
        include/Audio/AudioPlaybackService.hpp
        include/Audio/AudioCaptureTap.hpp
        include/Audio/SDL2AudioCapture.hpp
        include/Audio/SDL2AudioPlayback.hpp
        include/Audio/WasapiCapture.hpp
        include/Audio/WasapiPlayback.hpp
        include/Audio/MiniAudioCapture.hpp
        include/Audio/PortAudioCapture.hpp
        include/Audio/OpusCodec.hpp
        # Speech
        include/Speech/ISpeechRecognizer.hpp
        include/Speech/SpeechService.hpp
        include/Speech/VoskRecognizer.hpp
        include/Speech/WhisperRecognizer.hpp
        # Capture
        include/Capture/IScreenCapture.hpp
        include/Capture/ScreenCapture.hpp
        include/Capture/DxgiScreenCapture.hpp
        include/Capture/H264Codec.hpp
        include/Capture/OpenH264Codec.hpp
        include/Capture/CaptureStream.hpp
        # App / Graphics / UI
        include/App/PlatformWindow.hpp
        include/App/Win32PlatformWindow.hpp
        include/App/SDL2App.hpp
        include/Graphics/Rendering.hpp
        include/Graphics/Rendering/RenderingContext.hpp
        include/Graphics/Rendering/Renderable.hpp
        include/Graphics/Rendering/FrameBuffer.hpp
        include/Graphics/Rendering/Frustum.hpp
        include/Graphics/Rendering/Entities/Camera.hpp
        include/Graphics/Shading/Shader.hpp
        include/Graphics/Shading/ShaderPipeline.hpp
        include/Input/PlayerInput.hpp
        include/Input/KeyboardHook.hpp
        include/UI/UI.hpp
        include/UI/UIContext.hpp
        include/UI/UIConstants.hpp
        include/UI/EnvOverrides.hpp
        include/UI/ChatHistory.hpp
        include/UI/ChatPanel.hpp
        include/UI/ChatHistoryPanel.hpp
        include/UI/DashboardPanel.hpp
        include/UI/ServerLauncherPanel.hpp
        include/UI/AppConfig.hpp
        include/UI/KeybindingPanel.hpp
        include/UI/ScreenViewerPanel.hpp
        include/UI/StatsPanel.hpp
        include/UI/SyntaxHighlight.hpp
        # IMGUI LIBRARY HEADERS
        external/imgui/imgui.h
        external/imgui/imgui_internal.h
        external/imgui/imstb_rectpack.h
        external/imgui/imstb_truetype.h
        external/imgui/imstb_textedit.h
        external/imgui/imconfig.h
        external/imgui/backends/imgui_impl_sdl2.h
        external/imgui/backends/imgui_impl_opengl3.h
        external/imgui/misc/cpp/imgui_stdlib.h)

    list(APPEND EIGHTY_CORE_SOURCES
        # Audio
        src/Audio/AudioService.cpp
        src/Audio/AudioPlaybackService.cpp
        src/Audio/SDL2AudioCapture.cpp
        src/Audio/SDL2AudioPlayback.cpp
        src/Audio/WasapiCapture.cpp
        src/Audio/WasapiPlayback.cpp
        src/Audio/OpusCodec.cpp
        # Speech
        src/Speech/SpeechService.cpp
        src/Speech/VoskRecognizer.cpp
        src/Speech/WhisperRecognizer.cpp
        # Capture
        src/Capture/StbImpl.cpp
        src/Capture/GdiScreenCapture.cpp
        src/Capture/DxgiScreenCapture.cpp
        src/Capture/H264Codec.cpp
        src/Capture/OpenH264Codec.cpp
        src/Capture/CaptureStream.cpp
        # App / Graphics / UI
        src/App/SDL2App.cpp
        src/App/Win32PlatformWindow.cpp
        src/Graphics/Rendering.cpp
        src/Graphics/Rendering/Renderable.cpp
        src/Graphics/Rendering/FrameBuffer.cpp
        src/Graphics/Rendering/Entities/Camera.cpp
        src/Graphics/Shading/Shader.cpp
        src/Graphics/Shading/ShaderPipeline.cpp
        src/Input/PlayerInput.cpp
        src/Input/KeyboardHook.cpp
        src/UI/UI.cpp
        src/UI/ChatHistory.cpp
        src/UI/ChatPanel.cpp
        src/UI/ChatHistoryPanel.cpp
        src/UI/DashboardPanel.cpp
        src/UI/ServerLauncherPanel.cpp
        src/UI/AppConfig.cpp
        src/UI/KeybindingPanel.cpp
        src/UI/ScreenViewerPanel.cpp
        src/UI/StatsPanel.cpp
        src/UI/SyntaxHighlight.cpp
        # IMGUI LIBRARY SOURCES
        external/imgui/imgui.cpp
        external/imgui/imgui_demo.cpp
        external/imgui/imgui_draw.cpp
        external/imgui/imgui_tables.cpp
        external/imgui/imgui_widgets.cpp
        external/imgui/backends/imgui_impl_sdl2.cpp
        external/imgui/backends/imgui_impl_opengl3.cpp
        external/imgui/misc/cpp/imgui_stdlib.cpp)
endif()

find_package(Threads REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(cereal CONFIG REQUIRED)
find_package(cpr CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(unofficial-enet CONFIG REQUIRED)
find_package(ixwebsocket CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)

if(NOT EIGHTY_HEADLESS)
    find_package(Stb REQUIRED)
    find_package(SDL2 REQUIRED)
    find_package(glm CONFIG REQUIRED)
    if(NOT ANDROID)
        find_package(GLEW REQUIRED)
        include_directories(${GLEW_INCLUDE_DIRS})
    endif()
endif()

add_library(EIGHTY_CORE STATIC ${EIGHTY_CORE_SOURCES} ${EIGHTY_CORE_HEADERS})

set_target_properties(EIGHTY_CORE PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_compile_definitions(EIGHTY_CORE
    PUBLIC
        $<$<PLATFORM_ID:Windows>:NOMINMAX>
        $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN>
        $<$<BOOL:${EIGHTY_HEADLESS}>:EIGHTY_HEADLESS>
        $<$<PLATFORM_ID:Android>:IMGUI_IMPL_OPENGL_ES3>
    PRIVATE
        EIGHTY_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../..")

target_include_directories(EIGHTY_CORE
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(NOT EIGHTY_HEADLESS)
    target_include_directories(EIGHTY_CORE
        PUBLIC ${Stb_INCLUDE_DIR}
        PUBLIC ${SDL2_INCLUDE_DIRS}
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external/imgui
               ${CMAKE_CURRENT_SOURCE_DIR}/external/imgui/misc/cpp
               ${CMAKE_CURRENT_SOURCE_DIR}/external/portable-file-dialogs
        PUBLIC ${GLM_INCLUDE_DIRS})
endif()

# --- Base libraries (always needed, including headless server) ---
target_link_libraries(EIGHTY_CORE
    PUBLIC Threads::Threads
    PUBLIC spdlog::spdlog
    PUBLIC cereal::cereal
    PUBLIC cpr::cpr
    PUBLIC nlohmann_json::nlohmann_json
    PUBLIC unofficial::sqlite3::sqlite3
    PUBLIC httplib::httplib
    PUBLIC unofficial::enet::enet
    PUBLIC ixwebsocket::ixwebsocket
    PUBLIC OpenSSL::SSL OpenSSL::Crypto)

# std::filesystem needs explicit linking on GCC < 9
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS "9.0")
    target_link_libraries(EIGHTY_CORE PUBLIC stdc++fs)
endif()

# --- GUI/capture-only libraries (not needed for headless server) ---
if(NOT EIGHTY_HEADLESS)
    # DXGI Desktop Duplication + Media Foundation H.264 (Windows only)
    if(WIN32)
        target_link_libraries(EIGHTY_CORE PUBLIC d3d11 dxgi mfplat mfuuid mf strmiids)
    endif()

    # OpenH264 video codec (optional)
    find_package(OpenH264 CONFIG QUIET)
    if(OpenH264_FOUND)
        target_link_libraries(EIGHTY_CORE PUBLIC OpenH264::openh264)
        target_compile_definitions(EIGHTY_CORE PUBLIC HAS_OPENH264)
        message(STATUS "OpenH264: enabled")
    else()
        message(STATUS "OpenH264: not found (H264 will use MF only)")
    endif()

    # Opus audio codec (optional)
    find_package(Opus CONFIG QUIET)
    if(Opus_FOUND)
        target_link_libraries(EIGHTY_CORE PUBLIC Opus::opus)
        target_compile_definitions(EIGHTY_CORE PUBLIC HAS_OPUS)
        message(STATUS "Opus: enabled")
    else()
        message(STATUS "Opus: not found (audio will use PCM only)")
    endif()

    target_link_libraries(EIGHTY_CORE
        PUBLIC ${SDL2_LIBRARIES}
        PUBLIC glm::glm)
    if(NOT ANDROID)
        target_link_libraries(EIGHTY_CORE PUBLIC GLEW::GLEW)
    endif()

    # Vosk speech recognition (optional)
    if(EIGHTY_HAS_VOSK)
        set(VOSK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/vosk")
        if(EXISTS "${VOSK_DIR}/vosk_api.h" AND EXISTS "${VOSK_DIR}/libvosk.lib")
            target_compile_definitions(EIGHTY_CORE PUBLIC HAS_VOSK)
            target_include_directories(EIGHTY_CORE PUBLIC "${VOSK_DIR}")
            target_link_libraries(EIGHTY_CORE PUBLIC "${VOSK_DIR}/libvosk.lib")
            message(STATUS "Vosk: enabled (${VOSK_DIR})")
        else()
            message(WARNING "EIGHTY_HAS_VOSK=ON but vosk_api.h/libvosk.lib not found in ${VOSK_DIR}")
        endif()
    endif()
endif()
