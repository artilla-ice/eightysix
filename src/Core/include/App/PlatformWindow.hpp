#pragma once

#include <string>
#include <vector>
#include <utility>
#include <cstdint>
#include <functional>

struct SDL_Window;

namespace eighty
{
    // Platform-specific key event (from low-level keyboard hook or similar)
    struct PlatformKeyEvent
    {
        int  imguiKey = 0;  // ImGuiKey enum value (0 = unmapped)
        bool pressed  = false;
        uint16_t ch   = 0;  // Unicode character (0 for non-printable)
    };

    // Abstract interface for platform-specific window operations.
    // SDL handles most cross-platform concerns, but some features
    // (tray icons, keyboard hooks, display affinity, global hotkeys)
    // are inherently OS-specific. This interface isolates those.
    class PlatformWindow
    {
    public:
        virtual ~PlatformWindow() = default;

        // Called once after SDL window is created
        virtual void Init(SDL_Window* window) = 0;
        // Called once during shutdown
        virtual void Shutdown() = 0;

        // --- Display affinity (hide from screen capture) ---
        virtual void SetExcludeFromCapture(bool enabled) = 0;

        // --- Always-on-top with Z-order fix ---
        virtual void SetAlwaysOnTop(bool enabled) = 0;
        virtual void ReassertTopMost() = 0;  // called on focus-lost

        // --- Click-through (transparent to input) ---
        virtual void SetClickThrough(bool enabled) = 0;

        // --- Global hotkeys ---
        virtual void RegisterGlobalHotkey(int id, int vk) = 0;
        virtual void UnregisterGlobalHotkey(int id) = 0;
        // Returns VK of hotkey pressed this frame, or 0
        virtual int PollHotkey() = 0;

        // --- Keyboard hook (global key capture) ---
        virtual void InstallKeyboardHook() = 0;
        virtual void RemoveKeyboardHook() = 0;
        virtual bool IsKeyboardHookInstalled() const = 0;
        virtual bool WasHookToggleRequested() = 0;
        virtual void DrainHookEvents(std::vector<PlatformKeyEvent>& out) = 0;
        virtual void DrainHookMouseWheel(float& deltaY) = 0;
        // Drain mouse button events captured by global hook (button: 0=L,1=R,2=M)
        virtual void DrainHookMouseButtons(std::vector<std::pair<int,bool>>& out) = 0;
        // Get global cursor position in client (window) coordinates. Returns false if unavailable.
        virtual bool GetCursorClientPos(int& x, int& y) = 0;

        // --- System tray ---
        virtual void CreateTrayIcon(const char* tooltip, std::function<void()> onExit) = 0;
        virtual void RemoveTrayIcon() = 0;
        virtual void HideFromTaskbar() = 0;

        // --- Clipboard ---
        virtual uint32_t GetClipboardSequence() = 0;
        virtual std::string GetClipboardText() = 0;
        virtual void SetTransparentComposition(bool enabled) = 0;
    };

    // No-op implementation for platforms without these features
    class NullPlatformWindow : public PlatformWindow
    {
    public:
        void Init(SDL_Window*) override {}
        void Shutdown() override {}
        void SetExcludeFromCapture(bool) override {}
        void SetAlwaysOnTop(bool) override {}
        void ReassertTopMost() override {}
        void SetClickThrough(bool) override {}
        void RegisterGlobalHotkey(int, int) override {}
        void UnregisterGlobalHotkey(int) override {}
        int  PollHotkey() override { return 0; }
        void InstallKeyboardHook() override {}
        void RemoveKeyboardHook() override {}
        bool IsKeyboardHookInstalled() const override { return false; }
        bool WasHookToggleRequested() override { return false; }
        void DrainHookEvents(std::vector<PlatformKeyEvent>&) override {}
        void DrainHookMouseWheel(float&) override {}
        void DrainHookMouseButtons(std::vector<std::pair<int,bool>>&) override {}
        bool GetCursorClientPos(int&, int&) override { return false; }
        void CreateTrayIcon(const char*, std::function<void()>) override {}
        void RemoveTrayIcon() override {}
        void HideFromTaskbar() override {}
        uint32_t GetClipboardSequence() override { return 0; }
        std::string GetClipboardText() override { return {}; }
        void SetTransparentComposition(bool) override {}
    };

} // namespace eighty
