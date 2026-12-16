#pragma once

#include <AI/AIChat.hpp>
#include <Net/UdpFeed.hpp>

#include <memory>
#include <string>
#include <thread>
#include <atomic>
#include <chrono>
#include <mutex>
#include <condition_variable>
#include <unordered_map>

namespace httplib { class Server; }

namespace eighty
{
    class HttpApiServer
    {
    public:
        struct Config
        {
            std::string host = "0.0.0.0";
            int         port = 8099;
            NetFeedConfig feed;
        };

        // chat can be nullptr if server is in pure relay mode
        HttpApiServer(AIChat* chat, const Config& config);
        explicit HttpApiServer(AIChat* chat);
        ~HttpApiServer();

        void Start();
        void Stop();
        bool IsRunning() const { return running_.load(); }

        std::string GetUrl() const;

        int GetConnectedClients() const { return feedServer_.GetClientCount(); }
        FeedServer& GetFeedServer() { return feedServer_; }

        // Check if a host client is connected for relay processing
        bool HasHostClient() const { return feedServer_.HasHostClient(); }

        void BroadcastData(const std::string& topic, float v1,
                           float v2, float v3, float v4, float v5, int64_t timestamp);

    private:
        void SetupRoutes();

        Config                           config_;
        AIChat*                      chat_;
        std::unique_ptr<httplib::Server> httpServer_;
        std::thread                      thread_;
        std::atomic<bool>                running_{false};

        FeedServer                       feedServer_;

        std::atomic<int64_t>             requestCount_{0};
        std::chrono::steady_clock::time_point startTime_ = std::chrono::steady_clock::now();

        // Pending chat relay responses (requestId -> response)
        struct PendingRelay
        {
            std::string content;
            bool        ok = false;
            bool        completed = false;
        };
        std::mutex                                       relayMutex_;
        std::condition_variable                          relayCv_;
        std::unordered_map<uint32_t, PendingRelay>       pendingRelays_;
    };

} // namespace eighty
