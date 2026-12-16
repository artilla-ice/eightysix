#pragma once

#ifdef _WIN32
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

namespace eighty
{
    // Return screen coordinates, including negative offsets on extended desktops.
    inline bool ResolveActiveWindow(HWND& foreground, RECT& bounds)
    {
        foreground = GetForegroundWindow();
        DWORD owner = 0;
        if (!foreground || !GetWindowThreadProcessId(foreground, &owner) ||
            !GetWindowRect(foreground, &bounds))
            return false;

        HWND window = foreground;
        if (owner == GetCurrentProcessId())
        {
            struct Search
            {
                HWND foreground;
                POINT point;
                DWORD ownProcess;
                bool belowForeground = false;
                HWND target = nullptr;
            } search{foreground, {}, owner};

            if (!GetCursorPos(&search.point) || !PtInRect(&bounds, search.point))
            {
                search.point = {bounds.left + (bounds.right - bounds.left) / 2,
                                bounds.top + (bounds.bottom - bounds.top) / 2};
            }

            EnumWindows([](HWND candidate, LPARAM data) -> BOOL {
                auto& search = *reinterpret_cast<Search*>(data);
                if (!search.belowForeground)
                {
                    search.belowForeground = candidate == search.foreground;
                    return TRUE;
                }

                DWORD owner = 0, cloaked = 0;
                RECT rect{};
                if (!IsWindowVisible(candidate) || IsIconic(candidate) ||
                    candidate == GetDesktopWindow() || candidate == GetShellWindow() ||
                    !GetWindowRect(candidate, &rect) || !PtInRect(&rect, search.point) ||
                    !GetWindowThreadProcessId(candidate, &owner) || owner == search.ownProcess ||
                    (SUCCEEDED(DwmGetWindowAttribute(candidate, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
                     cloaked != 0))
                    return TRUE;

                search.target = candidate;
                return FALSE;
            }, reinterpret_cast<LPARAM>(&search));

            window = search.target;
            if (!window || !GetWindowRect(window, &bounds))
                return false;
        }

        DWORD affinity = WDA_NONE;
        if (window == GetDesktopWindow() || window == GetShellWindow() ||
            (GetWindowDisplayAffinity(window, &affinity) && affinity != WDA_NONE))
            return false;

        const int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
        RECT desktop{x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                     y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
        if (!IntersectRect(&bounds, &bounds, &desktop))
            return false;
        return true;
    }
}
#endif
