#ifdef _WIN32

#include <App/Win32PlatformWindow.hpp>
#include <SDL.h>
#include <SDL_syswm.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <spdlog/spdlog.h>

#pragma comment(lib, "dwmapi.lib")

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

#define WM_TRAYICON (WM_APP + 1)
#define IDM_EXIT    40001

namespace eighty
{

    static HWND GetHWNDFromSDL(SDL_Window* window)
    {
        if (!window) return nullptr;
        SDL_SysWMinfo wmInfo;
        SDL_VERSION(&wmInfo.version);
        if (SDL_GetWindowWMInfo(window, &wmInfo))
            return wmInfo.info.win.window;
        return nullptr;
    }

    void Win32PlatformWindow::Init(SDL_Window* window)
    {
        hwnd_ = GetHWNDFromSDL(window);
        initialized_ = (hwnd_ != nullptr);
        if (!initialized_)
        {
            spdlog::warn("[Win32Platform] Failed to get HWND from SDL window");
            return;
        }

        // Install persistent window proc subclass — handles WM_HOTKEY and WM_TRAYICON.
        // This must be done early so hotkeys registered later are delivered reliably
        // through the window proc instead of being lost as thread messages.
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        origWndProc_ = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(WndProc)));
    }

    void Win32PlatformWindow::Shutdown()
    {
        if (!initialized_) return;
        RemoveTrayIcon();
        keyboardHook_.Remove();
        DestroyHiddenOwner();

        // Restore original window proc
        if (origWndProc_ && hwnd_)
        {
            SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(origWndProc_));
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            origWndProc_ = nullptr;
        }
        initialized_ = false;
    }

    void Win32PlatformWindow::CreateHiddenOwner()
    {
        if (hiddenOwner_) return;
        static const wchar_t* kClass = L"EightyHiddenOwner";
        static bool registered = false;
        if (!registered)
        {
            WNDCLASSW wc = {};
            wc.lpfnWndProc  = DefWindowProcW;
            wc.hInstance     = GetModuleHandleW(nullptr);
            wc.lpszClassName = kClass;
            RegisterClassW(&wc);
            registered = true;
        }
        hiddenOwner_ = CreateWindowExW(
            WS_EX_TOOLWINDOW, kClass, L"", WS_POPUP,
            0, 0, 0, 0, nullptr, nullptr,
            GetModuleHandleW(nullptr), nullptr);
    }

    void Win32PlatformWindow::DestroyHiddenOwner()
    {
        if (!hiddenOwner_) return;
        // Un-parent before destroying so the main window isn't affected
        if (hwnd_)
            ::SetWindowLongPtr(hwnd_, GWLP_HWNDPARENT, 0);
        DestroyWindow(hiddenOwner_);
        hiddenOwner_ = nullptr;
    }

    void Win32PlatformWindow::SetExcludeFromCapture(bool enabled)
    {
        if (!hwnd_) return;

        BOOL affinityOk = SetWindowDisplayAffinity(hwnd_, enabled ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);

        // Three-layer approach to hide from screen sharing pickers:
        //  1. WDA_EXCLUDEFROMCAPTURE — content is black + excluded from GraphicsCapture API
        //  2. WS_EX_TOOLWINDOW — standard filter used by EnumWindows-based pickers
        //  3. Hidden owner window — owned windows without WS_EX_APPWINDOW are always
        //     skipped by Chrome, Edge, Firefox, Discord, Teams, Meet window pickers.
        //     This is the most reliable method.
        LONG exStyle = GetWindowLong(hwnd_, GWL_EXSTYLE);
        if (enabled)
        {
            exStyle |= WS_EX_TOOLWINDOW;
            exStyle &= ~WS_EX_APPWINDOW;

            CreateHiddenOwner();
            if (hiddenOwner_)
                ::SetWindowLongPtr(hwnd_, GWLP_HWNDPARENT, (LONG_PTR)hiddenOwner_);
        }
        else
        {
            exStyle &= ~WS_EX_TOOLWINDOW;
            exStyle |= WS_EX_APPWINDOW;

            ::SetWindowLongPtr(hwnd_, GWLP_HWNDPARENT, 0);
            DestroyHiddenOwner();
        }
        SetWindowLong(hwnd_, GWL_EXSTYLE, exStyle);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

        LONG verify = GetWindowLong(hwnd_, GWL_EXSTYLE);
        HWND owner  = GetWindow(hwnd_, GW_OWNER);
        spdlog::info("[Win32Platform] ExcludeFromCapture={} affinity={} toolWin={} appWin={} owner={}",
            enabled, affinityOk ? "OK" : "FAIL",
            (verify & WS_EX_TOOLWINDOW) ? 1 : 0,
            (verify & WS_EX_APPWINDOW) ? 1 : 0,
            owner ? "yes" : "none");
    }

    void Win32PlatformWindow::SetAlwaysOnTop(bool enabled)
    {
        alwaysOnTop_ = enabled;
        if (!hwnd_) return;
        SetWindowPos(hwnd_, enabled ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    void Win32PlatformWindow::ReassertTopMost()
    {
        if (!hwnd_ || !alwaysOnTop_) return;
        SetWindowPos(hwnd_, HWND_TOPMOST,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    void Win32PlatformWindow::SetClickThrough(bool enabled)
    {
        if (!hwnd_) return;
        LONG exStyle = GetWindowLong(hwnd_, GWL_EXSTYLE);
        if (enabled)
            exStyle |= (WS_EX_TRANSPARENT | WS_EX_LAYERED);
        else
            exStyle &= ~WS_EX_TRANSPARENT;
        SetWindowLong(hwnd_, GWL_EXSTYLE, exStyle);
    }

    void Win32PlatformWindow::RegisterGlobalHotkey(int id, int vk)
    {
        const UINT modifiers = vk == VK_F4 || vk == VK_F10 || vk == VK_F11 ? MOD_NOREPEAT : 0;
        BOOL ok = ::RegisterHotKey(hwnd_, id, modifiers, vk);
        if (!ok)
        {
            // Fallback: register as thread message (hwnd=NULL)
            ok = ::RegisterHotKey(nullptr, id, modifiers, vk);
        }
        spdlog::info("[Win32Platform] RegisterHotKey id={} vk=0x{:02X} -> {}",
                     id, vk, ok ? "OK" : "FAIL");
    }

    void Win32PlatformWindow::UnregisterGlobalHotkey(int id)
    {
        // Unregister both window and thread variants
        ::UnregisterHotKey(hwnd_, id);
        ::UnregisterHotKey(nullptr, id);
    }

    int Win32PlatformWindow::PollHotkey()
    {
        // Extract WM_HOTKEY directly from the message queue BEFORE SDL's PollEvent.
        // This is the most reliable method — PollHotkey() runs at the top of the
        // main loop, before SDL_PollEvent() which could eat thread messages.
        MSG msg;
        while (PeekMessage(&msg, nullptr, WM_HOTKEY, WM_HOTKEY, PM_REMOVE))
            hotkeyQueue_.push_back(static_cast<int>(HIWORD(msg.lParam)));

        if (hotkeyQueue_.empty()) return 0;
        int vk = hotkeyQueue_.front();
        hotkeyQueue_.erase(hotkeyQueue_.begin());
        return vk;
    }

    void Win32PlatformWindow::InstallKeyboardHook()
    {
        keyboardHook_.Install();
    }

    void Win32PlatformWindow::RemoveKeyboardHook()
    {
        keyboardHook_.Remove();
    }

    bool Win32PlatformWindow::IsKeyboardHookInstalled() const
    {
        return keyboardHook_.IsInstalled();
    }

    bool Win32PlatformWindow::WasHookToggleRequested()
    {
        return keyboardHook_.WasToggleRequested();
    }

    void Win32PlatformWindow::DrainHookEvents(std::vector<PlatformKeyEvent>& out)
    {
        std::vector<HookKeyEvent> hookEvents;
        keyboardHook_.Drain(hookEvents);
        out.reserve(hookEvents.size());
        for (auto& ev : hookEvents)
            out.push_back({static_cast<int>(ev.key), ev.pressed, static_cast<uint16_t>(ev.ch)});
    }

    void Win32PlatformWindow::DrainHookMouseWheel(float& deltaY)
    {
        keyboardHook_.DrainMouseWheel(deltaY);
    }

    void Win32PlatformWindow::DrainHookMouseButtons(std::vector<std::pair<int,bool>>& out)
    {
        std::vector<HookMouseButtonEvent> raw;
        keyboardHook_.DrainMouseButtons(raw);
        out.reserve(raw.size());
        for (auto& ev : raw)
            out.push_back({ev.button, ev.pressed});
    }

    bool Win32PlatformWindow::GetCursorClientPos(int& x, int& y)
    {
        if (!hwnd_) return false;
        POINT pt;
        if (!::GetCursorPos(&pt)) return false;
        ::ScreenToClient(hwnd_, &pt);
        x = pt.x;
        y = pt.y;
        return true;
    }

    void Win32PlatformWindow::HideFromTaskbar()
    {
        if (!hwnd_) return;
        LONG exStyle = GetWindowLong(hwnd_, GWL_EXSTYLE);
        exStyle |= WS_EX_TOOLWINDOW;
        exStyle &= ~WS_EX_APPWINDOW;
        SetWindowLong(hwnd_, GWL_EXSTYLE, exStyle);
        SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }

    void Win32PlatformWindow::CreateTrayIcon(const char* tooltip, std::function<void()> onExit)
    {
        if (!hwnd_) return;
        trayExitCallback_ = std::move(onExit);

        NOTIFYICONDATAW nid = {};
        nid.cbSize   = sizeof(nid);
        nid.hWnd     = hwnd_;
        nid.uID      = 1;
        nid.uFlags   = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        nid.uCallbackMessage = WM_TRAYICON;

        HICON appIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
        nid.hIcon = appIcon ? appIcon : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));

        if (tooltip)
        {
            int len = MultiByteToWideChar(CP_UTF8, 0, tooltip, -1, nullptr, 0);
            if (len > 0 && len < 128)
                MultiByteToWideChar(CP_UTF8, 0, tooltip, -1, nid.szTip, 128);
        }

        if (Shell_NotifyIconW(NIM_ADD, &nid))
        {
            trayCreated_ = true;
            spdlog::info("[Win32Platform] System tray icon created");
        }
        else
            spdlog::warn("[Win32Platform] Failed to create tray icon");
    }

    void Win32PlatformWindow::RemoveTrayIcon()
    {
        if (!trayCreated_ || !hwnd_) return;

        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd   = hwnd_;
        nid.uID    = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        trayCreated_ = false;
    }

    uint32_t Win32PlatformWindow::GetClipboardSequence()
    {
        return GetClipboardSequenceNumber();
    }

    std::string Win32PlatformWindow::GetClipboardText()
    {
        std::string result;
        if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return result;
        if (!OpenClipboard(nullptr)) return result;
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData)
        {
            auto* wstr = static_cast<const wchar_t*>(GlobalLock(hData));
            if (wstr)
            {
                int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
                if (len > 1)
                {
                    result.resize(len - 1);
                    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, result.data(), len, nullptr, nullptr);
                }
                GlobalUnlock(hData);
            }
        }
        CloseClipboard();
        return result;
    }

    void Win32PlatformWindow::SetTransparentComposition(bool enabled)
    {
        if (!hwnd_) return;

        if (enabled)
        {
            // DWM blur-behind with full-window region enables per-pixel alpha compositing.
            // glClearColor(0,0,0,0) pixels become fully transparent; ImGui content stays opaque.
            // This is the same technique ImGui_ImplWin32_EnableAlphaCompositing uses.
            HRGN region = CreateRectRgn(0, 0, -1, -1);
            DWM_BLURBEHIND bb = {};
            bb.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
            bb.hRgnBlur = region;
            bb.fEnable = TRUE;
            DwmEnableBlurBehindWindow(hwnd_, &bb);
            DeleteObject(region);

            MARGINS margins = { -1, -1, -1, -1 };
            DwmExtendFrameIntoClientArea(hwnd_, &margins);
        }
        else
        {
            // Disable blur-behind and reset DWM frame
            DWM_BLURBEHIND bb = {};
            bb.dwFlags = DWM_BB_ENABLE;
            bb.fEnable = FALSE;
            DwmEnableBlurBehindWindow(hwnd_, &bb);

            MARGINS margins = { 0, 0, 0, 0 };
            DwmExtendFrameIntoClientArea(hwnd_, &margins);
        }
    }

    LRESULT CALLBACK Win32PlatformWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<Win32PlatformWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self || !self->origWndProc_)
            return DefWindowProcW(hwnd, msg, wParam, lParam);

        // Global hotkeys — queued here, drained by PollHotkey on the main thread.
        // Using the window proc (instead of PeekMessage for thread messages) guarantees
        // hotkeys are never lost to SDL's internal message pump.
        if (msg == WM_HOTKEY)
        {
            self->hotkeyQueue_.push_back(static_cast<int>(HIWORD(lParam)));
            return 0;
        }

        if (msg == WM_TRAYICON && self->trayCreated_)
        {
            UINT event = LOWORD(lParam);
            if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU)
            {
                POINT pt;
                GetCursorPos(&pt);

                HMENU hMenu = CreatePopupMenu();
                AppendMenuW(hMenu, MF_STRING, IDM_EXIT, L"Exit");

                SetForegroundWindow(hwnd);
                int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_NONOTIFY,
                    pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(hMenu);
                PostMessage(hwnd, WM_NULL, 0, 0);

                if (cmd == IDM_EXIT && self->trayExitCallback_)
                    self->trayExitCallback_();
            }
            return 0;
        }

        return CallWindowProcW(self->origWndProc_, hwnd, msg, wParam, lParam);
    }

} // namespace eighty

#endif // _WIN32
