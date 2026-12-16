#pragma once

#include <AI/IChatProvider.hpp>
#include <Http/HttpClient.hpp>
#include <Threading/ThreadRegistry.hpp>
#include <atomic>
#include <array>
#include <cstdint>
#include <mutex>

namespace eighty
{
    class AIChat : public IChatProvider
    {
    public:
        enum class Backend { AnthropicApi, ClaudeCli, CodexCli, GeminiCli, CustomCli, Count };
        struct CliProfile
        {
            std::string command;
            std::string args;
            std::string imageArgs;
        };

        static CliProfile Defaults(Backend backend);
        CliProfile Profile(Backend backend) const;
        void SetProfile(Backend backend, const CliProfile& profile);
        std::string SaveProfiles() const;
        void LoadProfiles(const std::string& json);
        bool SupportsImages() const;

        struct Config
        {
            std::string apiKey;
            std::string model      = "claude-sonnet-4-20250514";
            std::string promptsDir = "config/prompts/";
            int         maxTokens  = 2048;
            bool        useCLI     = true;
            int         maxHistoryMessages = 20;
            int         cliTimeoutSeconds  = 90;
        };

        AIChat(HttpClient& http, const Config& config);

        std::string Name() const override { return "AI Chat"; }
        bool IsAvailable() const override;
        void SetApiKey(const std::string& key) { config_.apiKey = key; }
        void SetBackend(Backend backend) { backend_.store(backend); }
        Backend GetBackend() const { return backend_.load(); }

        ChatResponse SendMessage(
            const std::string& message,
            const std::vector<ChatMessage>& history = {}) override;

        ChatResponse SendMessageWithSystem(
            const std::string& systemPrompt,
            const std::string& message,
            const std::vector<ChatMessage>& history = {}) override;

        void SendMessageAsync(
            const std::string& message,
            const std::vector<ChatMessage>& history,
            ThreadRegistry& threads,
            std::vector<uint8_t> image = {},
            bool compactReply = false);

        template <typename Fn>
        size_t DrainResults(Fn&& fn)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            size_t count = pending_.size();
            for (auto& r : pending_)
                fn(std::move(r));
            pending_.clear();
            return count;
        }

    private:
        ChatResponse CallApi(const std::string& systemPrompt,
                             const std::string& message,
                             const std::vector<ChatMessage>& history,
                             const std::vector<uint8_t>& image = {});
        ChatResponse CallCLI(Backend backend, const CliProfile& profile, const std::string& systemPrompt,
                             const std::string& message,
                             const std::vector<ChatMessage>& history,
                             const std::vector<uint8_t>& image = {});
        ChatResponse ParseResponse(const std::string& responseBody);
        std::vector<ChatMessage> TrimHistory(const std::vector<ChatMessage>& history) const;

        HttpClient& http_;
        Config      config_;
        std::atomic<Backend> backend_;
        mutable std::mutex profilesMutex_;
        std::array<CliProfile, static_cast<size_t>(Backend::Count)> profiles_;
        std::string systemPrompt_;

        std::mutex                  mutex_;
        std::vector<ChatResponse>   pending_;
    };

} // namespace eighty
