#pragma once
#ifdef _WIN32

#include <windows.h>
#include <imgui.h>
#include <vector>
#include <mutex>

namespace eighty
{
    struct HookKeyEvent
    {
        ImGuiKey key;      // ImGuiKey_None for unmapped keys
        bool pressed;
        wchar_t ch;        // Unicode character (0 for non-printable / control keys)
    };

    struct HookMouseButtonEvent
    {
        int button;   // 0=left, 1=right, 2=middle (ImGui convention)
        bool pressed;
    };

    // Global low-level keyboard + mouse hook.
    // Installed on the calling thread (must have a message pump — SDL's main loop qualifies).
    class KeyboardHook
    {
    public:
        KeyboardHook() = default;
        ~KeyboardHook() { Remove(); }

        KeyboardHook(const KeyboardHook&) = delete;
        KeyboardHook& operator=(const KeyboardHook&) = delete;

        void Install();
        void Remove();
        bool IsInstalled() const { return s_hook_ != nullptr; }

        void Drain(std::vector<HookKeyEvent>& out);
        void DrainMouseWheel(float& deltaY);
        void DrainMouseButtons(std::vector<HookMouseButtonEvent>& out);

        // Returns true if F3 or Escape was pressed while hook was active
        bool WasToggleRequested();

    private:
        static LRESULT CALLBACK LowLevelProc(int nCode, WPARAM wParam, LPARAM lParam);
        static LRESULT CALLBACK MouseLowLevelProc(int nCode, WPARAM wParam, LPARAM lParam);
        static ImGuiKey VKToImGuiKey(DWORD vk);

        static HHOOK s_hook_;
        static HHOOK s_mouseHook_;
        static std::mutex s_mutex_;
        static std::vector<HookKeyEvent> s_events_;
        static std::vector<HookMouseButtonEvent> s_mouseButtonEvents_;
        static bool s_toggleRequested_;
        static float s_wheelDeltaY_;
    };

} // namespace eighty

#endif
