#pragma once

#include <UI/UIContext.hpp>
#include <UI/SyntaxHighlight.hpp>
#include <UI/ChatHistory.hpp>
#include <AI/IChatProvider.hpp>
#include <AI/ClaudeChat.hpp>
#include <Threading/ThreadRegistry.hpp>
#include <imgui.h>

#include <atomic>
#include <string>
#include <vector>

namespace eighty
{
    class ChatPanel
    {
    public:
        explicit ChatPanel(UIContext& ctx, ThreadRegistry& threads, ChatHistory& history);
        void Draw(bool* open);
        void DrawOverlay();  // borderless, no title bar — for ChatOnly view mode
        void SetPendingInput(const std::string& text);
        void AppendToInput(const std::string& text);
        void SetSpeechPreview(std::string text) { speechPreview_ = std::move(text); }
        bool SendScreenshot(std::vector<uint8_t> screenshot);
        bool SendDraft();
        bool SendSpeech(const std::string& text);
        void AddIntervieweeTurn(std::string text);
        void SetInterviewMode(bool active)
        {
            interviewMode_ = active;
            if (!active) showInterviewee_ = false;
        }
        bool ShowInterviewee() const { return showInterviewee_; }
        void DrainResponses();
        void SetCompactReplies(bool enabled) { compactReplies_ = enabled; }

        bool keyboardFocus = false;  // keep keyboard focus on chat input
        void ScrollToBottom() { scrollToBottom_ = true; }
        void AddScrollDelta(float delta) { pendingScrollDelta_ += delta; }

    private:
        void DrawContent();       // full content (history + input bar)
        void DrawOverlayContent();// history + compact input bar
        void DrawHistory(float inputBarHeight, bool compact = false);
        void DrawInputBar(bool compact);
        void SendMessage(std::vector<uint8_t> screenshot = {}, const std::string& speech = {});

        UIContext&       ctx_;
        ThreadRegistry& threads_;
        ChatHistory&    history_;

        std::string     inputBuf_;
        bool            reloadInput_ = false;
        std::string     pendingInput_;
        std::string     speechPreview_;
        bool scrollToBottom_ = false;
        bool scrollToReply_ = false;
        bool compactReplies_ = false;
        bool interviewMode_ = false;
        bool showInterviewee_ = false;
        std::atomic<bool> waiting_{false};
        double waitStartTime_ = 0.0;
        int   copiedIndex_   = -1;
        float copiedTimer_   = 0.f;
        bool  aiEnabled_     = true;
        float pendingScrollDelta_ = 0.f;
    };

} // namespace eighty
