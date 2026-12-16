#pragma once

#include <imgui.h>
#include <string>
#include <cstdio>
#include <cstdint>

namespace eighty::ui
{

    // Semantic colors (ImGui dark theme compatible)
    inline constexpr ImVec4 kColorSuccess    = {0.30f, 0.80f, 0.45f, 1.f};
    inline constexpr ImVec4 kColorError      = {0.90f, 0.30f, 0.30f, 1.f};
    inline constexpr ImVec4 kColorNeutral    = {0.60f, 0.60f, 0.65f, 1.f};
    inline constexpr ImVec4 kColorWarning    = {0.95f, 0.75f, 0.20f, 1.f};
    inline constexpr ImVec4 kColorDisabled   = {0.50f, 0.50f, 0.50f, 0.55f};
    inline constexpr ImVec4 kColorAccent     = {0.40f, 0.65f, 1.00f, 1.f};
    inline constexpr ImVec4 kColorHighlight  = {0.70f, 0.45f, 0.90f, 1.f};

    // Connection / status
    inline constexpr ImVec4 kColorConnected   = {0.30f, 0.80f, 0.45f, 1.f};
    inline constexpr ImVec4 kColorDisconnected= {0.90f, 0.30f, 0.30f, 1.f};
    inline constexpr ImVec4 kColorActive      = {0.40f, 0.65f, 1.00f, 1.f};
    inline constexpr ImVec4 kColorMonitoring  = {0.55f, 0.40f, 0.90f, 1.f};

    // Severity
    inline constexpr ImVec4 kSevInfo    = {0.40f, 0.65f, 1.00f, 1.f};
    inline constexpr ImVec4 kSevWarning = {0.95f, 0.75f, 0.20f, 1.f};
    inline constexpr ImVec4 kSevAlert   = {0.90f, 0.30f, 0.30f, 1.f};

    // Toast colors
    inline constexpr ImVec4 kToastSuccess = {0.30f, 0.80f, 0.45f, 1.f};
    inline constexpr ImVec4 kToastError   = {0.90f, 0.30f, 0.30f, 1.f};
    inline constexpr ImVec4 kToastInfo    = {0.40f, 0.65f, 1.00f, 1.f};
    inline constexpr ImVec4 kToastWarning = {0.95f, 0.65f, 0.20f, 1.f};

    // Table row backgrounds
    inline constexpr ImVec4 kTableRowBg    = {0.f, 0.f, 0.f, 0.f};
    inline constexpr ImVec4 kTableRowBgAlt = {1.f, 1.f, 1.f, 0.03f};

    // Latency color
    inline ImVec4 LatencyColor(float ms)
    {
        if (ms < 50.f)  return kColorConnected;
        if (ms < 150.f) return kColorWarning;
        return kColorDisconnected;
    }

    // Format helpers
    inline void FormatAge(char* buf, int bufSize, int64_t elapsed)
    {
        int64_t days  = elapsed / 86400;
        int64_t hours = (elapsed % 86400) / 3600;
        int64_t mins  = (elapsed % 3600) / 60;
        int64_t secs  = elapsed % 60;

        if (days > 0)
            snprintf(buf, bufSize, "%lldd %lldh %lldm %llds",
                     (long long)days, (long long)hours, (long long)mins, (long long)secs);
        else if (hours > 0)
            snprintf(buf, bufSize, "%lldh %lldm %llds",
                     (long long)hours, (long long)mins, (long long)secs);
        else if (mins > 0)
            snprintf(buf, bufSize, "%lldm %llds",
                     (long long)mins, (long long)secs);
        else
            snprintf(buf, bufSize, "%llds", (long long)secs);
    }

    inline void FormatDuration(char* buf, int bufSize, int64_t secs)
    {
        if (secs < 60)         snprintf(buf, bufSize, "%llds",  (long long)secs);
        else if (secs < 3600)  snprintf(buf, bufSize, "%lldm",  (long long)(secs / 60));
        else if (secs < 86400) snprintf(buf, bufSize, "%lldh",  (long long)(secs / 3600));
        else                   snprintf(buf, bufSize, "%lldd",   (long long)(secs / 86400));
    }

    // --- ChatOnly / Overlay view mode layout ---
    // Margins applied at the SDL window level (the window IS the overlay).
    // This means the margins are real screen space with no window, so clicks pass through.
    inline constexpr float kOverlayWidthFrac  = 0.50f;
    inline constexpr float kOverlayHeightFrac = 0.46f;

    // --- Overlay theme colors (dim, high-contrast text) ---
    inline constexpr float  kOverlayBgAlpha     = 0.25f;
    inline constexpr ImVec4 kOverlayBg          = {0.03f, 0.03f, 0.05f, kOverlayBgAlpha};
    inline constexpr ImVec4 kOverlayChildBg     = {0.04f, 0.04f, 0.06f, kOverlayBgAlpha};
    inline constexpr ImVec4 kOverlayText        = {0.92f, 0.92f, 0.95f, 0.95f};
    inline constexpr ImVec4 kOverlayTextDim     = {0.55f, 0.55f, 0.60f, 0.80f};
    inline constexpr ImVec4 kOverlayBorder      = {0.30f, 0.30f, 0.35f, 0.20f};
    inline constexpr ImVec4 kOverlayFrameBg     = {0.08f, 0.08f, 0.12f, 0.50f};
    inline constexpr ImVec4 kOverlayButton      = {0.12f, 0.12f, 0.18f, 0.50f};
    inline constexpr ImVec4 kOverlayButtonHover = {0.22f, 0.22f, 0.30f, 0.65f};
    inline constexpr ImVec4 kOverlayScrollbar   = {0.08f, 0.08f, 0.12f, 0.30f};
    inline constexpr ImVec4 kOverlayScrollGrab  = {0.25f, 0.25f, 0.32f, 0.45f};

    // Apply ImGui's built-in dark theme
    inline void ApplyDefaultTheme()
    {
        ImGui::StyleColorsDark();
    }

    // Push overlay theme colors (call PopOverlayTheme after drawing)
    inline void PushOverlayTheme()
    {
        ImGui::PushStyleColor(ImGuiCol_WindowBg,        kOverlayBg);
        ImGui::PushStyleColor(ImGuiCol_ChildBg,         kOverlayChildBg);
        ImGui::PushStyleColor(ImGuiCol_Text,            kOverlayText);
        ImGui::PushStyleColor(ImGuiCol_TextDisabled,    kOverlayTextDim);
        ImGui::PushStyleColor(ImGuiCol_Border,          kOverlayBorder);
        ImGui::PushStyleColor(ImGuiCol_FrameBg,         kOverlayFrameBg);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,  kOverlayButtonHover);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive,   kOverlayFrameBg);
        ImGui::PushStyleColor(ImGuiCol_Button,          kOverlayButton);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,   kOverlayButtonHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,    kOverlayButton);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg,     kOverlayScrollbar);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab,   kOverlayScrollGrab);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, kOverlayScrollGrab);
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive,  kOverlayScrollGrab);
        ImGui::PushStyleColor(ImGuiCol_Separator,       kOverlayBorder);
    }
    inline constexpr int kOverlayThemeColorCount = 16;

    inline void PopOverlayTheme()
    {
        ImGui::PopStyleColor(kOverlayThemeColorCount);
    }

} // namespace eighty::ui
