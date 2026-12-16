#pragma once

#include <Server/IServerAction.hpp>
#include <Http/HttpClient.hpp>
#include <Threading/ThreadRegistry.hpp>
#include <AI/AIChat.hpp>
#include <Db/Database.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <vector>
#include <string>

namespace eighty
{
    class AppServer
    {
    public:
        struct Config
        {
            int pollIntervalSec = 30;
            std::string dbName  = "app.db";
        };

        explicit AppServer();
        explicit AppServer(const Config& config);
        ~AppServer();

        AppServer(const AppServer&) = delete;
        AppServer& operator=(const AppServer&) = delete;

        void AddAction(std::unique_ptr<IServerAction> action);

        // Blocking run loop. Returns when Stop() is called.
        void Run();
        void Stop();
        bool IsRunning() const { return running_.load(); }

        // Access services
        ThreadRegistry& GetThreads() { return threads_; }
        HttpClient&     GetHttp()    { return *http_; }

        using IdleCallback = std::function<void()>;
        void SetIdleCallback(IdleCallback cb) { idleCallback_ = std::move(cb); }

    private:
        void PollCycle();
        void FireActions(const ServerEvent& event) const;

        Config config_;

        ThreadRegistry                  threads_;
        std::unique_ptr<HttpClient>     http_;

        std::vector<std::unique_ptr<IServerAction>> actions_;

        IdleCallback idleCallback_;

        std::atomic<bool> running_{false};
    };

} // namespace eighty
