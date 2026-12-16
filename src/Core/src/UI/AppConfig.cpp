#include <UI/AppConfig.hpp>
#include <spdlog/spdlog.h>

namespace eighty
{

AppConfig::AppConfig() = default;

ToggleEntry& AppConfig::Register(const std::string& id,
                                  const std::string& displayName,
                                  bool defaultValue,
                                  int vkKey,
                                  const std::string& tooltip)
{
    ToggleEntry entry;
    entry.id          = id;
    entry.displayName = displayName;
    entry.tooltip     = tooltip;
    entry.value       = defaultValue;
    entry.vkKey       = vkKey;
    entry.keyLabel    = VkToLabel(vkKey);

    size_t idx = entries_.size();
    entries_.push_back(std::move(entry));
    index_[id] = idx;
    return entries_.back();
}

ToggleEntry* AppConfig::Find(const std::string& id)
{
    auto it = index_.find(id);
    if (it == index_.end()) return nullptr;
    return &entries_[it->second];
}

const ToggleEntry* AppConfig::Find(const std::string& id) const
{
    auto it = index_.find(id);
    if (it == index_.end()) return nullptr;
    return &entries_[it->second];
}

bool AppConfig::Get(const std::string& id) const
{
    auto* e = Find(id);
    return e ? e->value : false;
}

void AppConfig::Set(const std::string& id, bool value)
{
    auto* e = Find(id);
    if (!e || e->value == value) return;
    e->value = value;
    if (e->onChange) e->onChange(value);
}

void AppConfig::Toggle(const std::string& id)
{
    auto* e = Find(id);
    if (!e) return;
    e->value = !e->value;
    if (e->onChange) e->onChange(e->value);
}

bool AppConfig::DispatchHotkey(int vkKey)
{
    if (vkKey == 0) return false;
    for (auto& e : entries_)
    {
        if (e.vkKey == vkKey)
        {
            e.value = !e.value;
            spdlog::info("[AppConfig] Hotkey {} toggled '{}' -> {}",
                         e.keyLabel, e.displayName, e.value);
            if (e.onChange) e.onChange(e.value);
            return true;
        }
    }
    return false;
}

void AppConfig::Rebind(const std::string& id, int newVk)
{
    auto* e = Find(id);
    if (!e) return;

    // Unregister old hotkey, register new one
    e->vkKey    = newVk;
    e->keyLabel = VkToLabel(newVk);
    spdlog::info("[AppConfig] Rebound '{}' to {}", e->displayName, e->keyLabel);
}

void AppConfig::RegisterDefaults()
{
    Register("click_through", "Click-Through",
             false, 0x75 /*VK_F6*/,
             "Makes the window transparent to mouse clicks.\nPress the hotkey to toggle.");

    Register("keyboard_focus", "Keyboard Focus",
             false, 0x72 /*VK_F3*/,
             "Captures all keyboard input into the chat.\nPress the hotkey or Escape to disable.");

    Register("always_on_top", "Always on Top",
             true, 0x77 /*VK_F8*/,
             "Keeps the window above all other windows.");

    Register("clipboard_watch", "Clipboard to Chat",
             true, 0x76 /*VK_F7*/,
             "When enabled, text copied to clipboard while\nthe app is unfocused is sent to the chat.");

    Register("exclude_capture", "Exclude from Screen Capture",
             true, 0,
             "Hides this window from screenshots and screen recordings.\nWindows only (WDA_EXCLUDEFROMCAPTURE).");

    Register("view_mode_cycle", "Cycle View Mode",
             false, 0x78 /*VK_F9*/,
             "Cycles between Normal, Chat Only, and Hidden modes.");

#ifdef _WIN32
    Register("capture_to_chat", "Send Active Window to Chat",
             false, 0x79 /*VK_F10*/,
             "Sends the visible area of the active window, or the window behind Eighty, to the selected chat provider.");
    Register("toggle_listening", "Start or Stop Listening",
             false, 0x7A /*VK_F11*/,
             "Starts or stops transcription using the selected audio device.");
    Register("send_chat_draft", "Send Chat Draft",
             false, 0x73 /*VK_F4*/,
             "Sends the text in Chat even when another window has focus.");
#endif
}

std::string AppConfig::VkToLabel(int vk)
{
    if (vk == 0) return "None";

    // Function keys
    if (vk >= 0x70 && vk <= 0x87)
    {
        return "F" + std::to_string(vk - 0x70 + 1);
    }
    // Letters
    if (vk >= 'A' && vk <= 'Z')
    {
        return std::string(1, (char)vk);
    }
    // Numbers
    if (vk >= '0' && vk <= '9')
    {
        return std::string(1, (char)vk);
    }

    switch (vk)
    {
    case 0x20: return "Space";
    case 0x09: return "Tab";
    case 0x0D: return "Enter";
    case 0x1B: return "Escape";
    case 0x08: return "Backspace";
    case 0x2D: return "Insert";
    case 0x2E: return "Delete";
    case 0x24: return "Home";
    case 0x23: return "End";
    case 0x21: return "PageUp";
    case 0x22: return "PageDown";
    case 0x25: return "Left";
    case 0x26: return "Up";
    case 0x27: return "Right";
    case 0x28: return "Down";
    case 0x14: return "CapsLock";
    case 0x91: return "ScrollLock";
    case 0x90: return "NumLock";
    case 0x2C: return "PrintScreen";
    case 0x13: return "Pause";
    default:   return "0x" + ([&]{
        char buf[8];
        snprintf(buf, sizeof(buf), "%02X", vk);
        return std::string(buf);
    })();
    }
}

int AppConfig::LabelToVk(const std::string& label)
{
    if (label == "None" || label.empty()) return 0;

    // Function keys
    if (label.size() >= 2 && label[0] == 'F')
    {
        int num = std::atoi(label.c_str() + 1);
        if (num >= 1 && num <= 24)
            return 0x70 + num - 1;
    }

    // Single letter
    if (label.size() == 1 && label[0] >= 'A' && label[0] <= 'Z')
        return (int)label[0];
    if (label.size() == 1 && label[0] >= '0' && label[0] <= '9')
        return (int)label[0];

    if (label == "Space")       return 0x20;
    if (label == "Tab")         return 0x09;
    if (label == "Enter")       return 0x0D;
    if (label == "Escape")      return 0x1B;
    if (label == "Backspace")   return 0x08;
    if (label == "Insert")      return 0x2D;
    if (label == "Delete")      return 0x2E;
    if (label == "Home")        return 0x24;
    if (label == "End")         return 0x23;
    if (label == "PageUp")      return 0x21;
    if (label == "PageDown")    return 0x22;
    if (label == "Left")        return 0x25;
    if (label == "Up")          return 0x26;
    if (label == "Right")       return 0x27;
    if (label == "Down")        return 0x28;

    return 0;
}

} // namespace eighty
