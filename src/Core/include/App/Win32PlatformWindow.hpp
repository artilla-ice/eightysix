#pragma once
#ifdef _WIN32

#include <App/PlatformWindow.hpp>
#include <Input/KeyboardHook.hpp>

#include <windows.h>
#include <functional>

struct SDL_Window;

namespace eighty
{

    class Win32PlatformWindow : public PlatformWindow
    {
    public:
        Win32PlatformWindow() = default;
        ~Win32PlatformWindow() override { Shutdown(); }

        void Init(SDL_Window* window) override;
        void Shutdown() override;

        void SetExcludeFromCapture(bool enabled) override;
        void SetAlwaysOnTop(bool enabled) override;
        void ReassertTopMost() override;
        void SetClickThrough(bool enabled) override;

        void RegisterGlobalHotkey(int id, int vk) override;
        void UnregisterGlobalHotkey(int id) override;
        int  PollHotkey() override;

        void InstallKeyboardHook() override;
        void RemoveKeyboardHook() override;
        bool IsKeyboardHookInstalled() const override;
        bool WasHookToggleRequested() override;
        void DrainHookEvents(std::vector<PlatformKeyEvent>& out) override;
        void DrainHookMouseWheel(float& deltaY) override;
        void DrainHookMouseButtons(std::vector<std::pair<int,bool>>& out) override;
        bool GetCursorClientPos(int& x, int& y) override;

        void CreateTrayIcon(const char* tooltip, std::function<void()> onExit) override;
        void RemoveTrayIcon() override;
        void HideFromTaskbar() override;

        uint32_t GetClipboardSequence() override;
        std::string GetClipboardText() override;
        void SetTransparentComposition(bool enabled) override;

        HWND GetHWND() const { return hwnd_; }

    private:
        static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

        void CreateHiddenOwner();
        void DestroyHiddenOwner();

        HWND    hwnd_         = nullptr;
        HWND    hiddenOwner_  = nullptr;   // invisible owner - hides main window from EnumWindows pickers
        WNDPROC origWndProc_  = nullptr;
        bool    trayCreated_  = false;
        bool    alwaysOnTop_  = false;
        bool    initialized_  = false;

        KeyboardHook keyboardHook_;
        std::function<void()> trayExitCallback_;
        std::vector<int> hotkeyQueue_;     // VK codes from WM_HOTKEY, drained by PollHotkey
    };

} // namespace eighty

#endif // _WIN32
