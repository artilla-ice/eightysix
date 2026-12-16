#pragma once

#include <AI/IChatProvider.hpp>
#include <string>
#include <vector>
#include <ctime>

namespace eighty
{

    struct Conversation
    {
        int         id        = 0;
        std::string title;
        std::vector<ChatMessage> messages;
        int64_t     createdAt = 0;
        int64_t     updatedAt = 0;
    };

    class ChatHistory
    {
    public:
        ChatHistory();

        // Create a new conversation and make it active. Returns its id.
        int  NewConversation();

        // Active conversation
        int  ActiveId() const { return activeId_; }
        void SetActive(int id);

        // Messages of the active conversation (empty if none)
        std::vector<ChatMessage>&       ActiveMessages();
        const std::vector<ChatMessage>& ActiveMessages() const;

        // Append a message to the active conversation (auto-titles on first user msg)
        void AddMessage(ChatMessage msg);
        // Local microphone turns are for display only, including on later requests.
        std::vector<ChatMessage> ProviderMessages() const;

        // All conversations for listing
        const std::vector<Conversation>& All() const { return conversations_; }

        // Clear messages in active conversation
        void ClearActive();

        // Delete a conversation by id
        void Delete(int id);

        size_t Count() const { return conversations_.size(); }

    private:
        Conversation*       Find(int id);
        const Conversation* Find(int id) const;

        std::vector<Conversation> conversations_;
        int activeId_ = -1;
        int nextId_   = 0;

        // Returned by reference when no active conversation exists
        static std::vector<ChatMessage> empty_;
    };

} // namespace eighty
