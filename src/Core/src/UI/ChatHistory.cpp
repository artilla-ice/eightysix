#include <UI/ChatHistory.hpp>
#include <algorithm>

namespace eighty
{

    std::vector<ChatMessage> ChatHistory::empty_;

    ChatHistory::ChatHistory()
    {
        // Start with one default conversation
        NewConversation();
    }

    int ChatHistory::NewConversation()
    {
        Conversation c;
        c.id        = nextId_++;
        c.title     = "New Chat";
        c.createdAt = std::time(nullptr);
        c.updatedAt = c.createdAt;
        conversations_.push_back(std::move(c));
        activeId_ = conversations_.back().id;
        return activeId_;
    }

    void ChatHistory::SetActive(int id)
    {
        if (Find(id))
            activeId_ = id;
    }

    std::vector<ChatMessage>& ChatHistory::ActiveMessages()
    {
        auto* c = Find(activeId_);
        return c ? c->messages : empty_;
    }

    const std::vector<ChatMessage>& ChatHistory::ActiveMessages() const
    {
        auto* c = Find(activeId_);
        return c ? c->messages : empty_;
    }

    void ChatHistory::AddMessage(ChatMessage msg)
    {
        auto* c = Find(activeId_);
        if (!c) return;

        // Auto-title from first user message
        if (c->title == "New Chat" && msg.role == "user" && !msg.content.empty())
        {
            c->title = msg.content.substr(0, 40);
            if (msg.content.size() > 40)
                c->title += "...";
        }

        c->updatedAt = std::time(nullptr);
        c->messages.push_back(std::move(msg));
    }

    std::vector<ChatMessage> ChatHistory::ProviderMessages() const
    {
        std::vector<ChatMessage> result;
        for (const auto& msg : ActiveMessages())
            if (msg.role != "interviewee") result.push_back(msg);
        return result;
    }

    void ChatHistory::ClearActive()
    {
        auto* c = Find(activeId_);
        if (c)
        {
            c->messages.clear();
            c->title = "New Chat";
            c->updatedAt = std::time(nullptr);
        }
    }

    void ChatHistory::Delete(int id)
    {
        conversations_.erase(
            std::remove_if(conversations_.begin(), conversations_.end(),
                [id](const Conversation& c) { return c.id == id; }),
            conversations_.end());

        // If we deleted the active, pick another or create new
        if (activeId_ == id)
        {
            if (!conversations_.empty())
                activeId_ = conversations_.back().id;
            else
                NewConversation();
        }
    }

    Conversation* ChatHistory::Find(int id)
    {
        for (auto& c : conversations_)
            if (c.id == id) return &c;
        return nullptr;
    }

    const Conversation* ChatHistory::Find(int id) const
    {
        for (auto& c : conversations_)
            if (c.id == id) return &c;
        return nullptr;
    }

} // namespace eighty
