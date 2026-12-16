#include <Server/HttpApiServer.hpp>
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <ctime>

// Windows headers #define SendMessage → SendMessageA/W which breaks our method calls.
#ifdef SendMessage
#undef SendMessage
#endif

using json = nlohmann::json;

namespace eighty
{
    HttpApiServer::HttpApiServer(AIChat* chat)
        : HttpApiServer(chat, Config{})
    {}

    HttpApiServer::HttpApiServer(AIChat* chat, const Config& config)
        : config_(config), chat_(chat), feedServer_(config.feed)
    {
        httpServer_ = std::make_unique<httplib::Server>();

        // Wire up chat relay: when host client responds, wake up the pending HTTP request
        feedServer_.SetChatResponseCallback(
            [this](uint32_t requestId, const std::string& content, bool ok)
            {
                std::lock_guard<std::mutex> lock(relayMutex_);
                auto it = pendingRelays_.find(requestId);
                if (it != pendingRelays_.end())
                {
                    it->second.content = content;
                    it->second.ok = ok;
                    it->second.completed = true;
                    relayCv_.notify_all();
                }
            });

        SetupRoutes();
    }

    HttpApiServer::~HttpApiServer()
    {
        Stop();
    }

    std::string HttpApiServer::GetUrl() const
    {
        return "http://" + config_.host + ":" + std::to_string(config_.port);
    }

    void HttpApiServer::Start()
    {
        if (running_) return;
        running_ = true;

        feedServer_.Start();

        thread_ = std::thread([this]() {
            spdlog::info("[HttpApi] Listening on {}:{}", config_.host, config_.port);
            httpServer_->listen(config_.host, config_.port);
            running_ = false;
            spdlog::info("[HttpApi] Stopped");
        });
    }

    void HttpApiServer::Stop()
    {
        // Wake pending relay waits FIRST so HTTP handlers can return
        // (otherwise httpServer_->stop() waits for handlers, which wait on relayCv_)
        {
            std::lock_guard<std::mutex> lock(relayMutex_);
            for (auto& [id, r] : pendingRelays_)
                r.completed = true;
            relayCv_.notify_all();
        }

        feedServer_.Stop();
        if (httpServer_)
            httpServer_->stop();
        if (thread_.joinable())
            thread_.join();
        running_ = false;
    }

    void HttpApiServer::BroadcastData(const std::string& topic, float v1,
                                       float v2, float v3, float v4, float v5, int64_t timestamp)
    {
        NetDataPayload data;
        data.value1    = v1;
        data.value2    = v2;
        data.value3    = v3;
        data.value4    = v4;
        data.value5    = v5;
        data.timestamp = timestamp;
        feedServer_.BroadcastData(topic, data);
    }

    void HttpApiServer::SetupRoutes()
    {
        auto& svr = *httpServer_;

        svr.set_pre_routing_handler([this](const httplib::Request&, httplib::Response&) {
            requestCount_++;
            return httplib::Server::HandlerResponse::Unhandled;
        });

        // GET /api/status
        svr.Get("/api/status", [this](const httplib::Request&, httplib::Response& res) {
            auto uptime = std::chrono::steady_clock::now() - startTime_;
            int64_t uptimeSec = std::chrono::duration_cast<std::chrono::seconds>(uptime).count();

            json j;
            j["ok"]              = true;
            j["timestamp"]       = std::time(nullptr);
            j["clients"]         = feedServer_.GetClientCount();
            j["has_host_client"] = feedServer_.HasHostClient();
            j["uptime_sec"]      = uptimeSec;
            j["requests_served"] = requestCount_.load();
            j["chat_available"]  = feedServer_.HasHostClient() || (chat_ && chat_->IsAvailable());
            res.set_content(j.dump(), "application/json");
        });

        // GET /api/clients — list connected clients
        svr.Get("/api/clients", [this](const httplib::Request&, httplib::Response& res) {
            auto clients = feedServer_.GetConnectedClients();
            json arr = json::array();
            for (auto& c : clients)
            {
                json cj;
                cj["address"]   = c.address;
                cj["label"]     = c.label;
                cj["role"]      = c.role == NetClientRole::HostClient ? "host" : "ui";
                cj["connected"] = c.connectedAt;
                cj["rtt_ms"]    = c.rttMs;
                arr.push_back(cj);
            }
            json j;
            j["ok"] = true;
            j["clients"] = arr;
            res.set_content(j.dump(), "application/json");
        });

        // POST /api/chat - send a message; relay to host client if available, else use local Claude
        svr.Post("/api/chat", [this](const httplib::Request& req, httplib::Response& res) {
            try
            {
                auto body = json::parse(req.body);
                std::string message = body.value("message", "");
                std::string systemPrompt = body.value("system", "");

                if (message.empty())
                {
                    res.status = 400;
                    res.set_content(R"({"error":"message required"})", "application/json");
                    return;
                }

                // Strategy: if a host client is connected, relay to it (portable/no CLI on server).
                // Otherwise fall back to local Claude if available.
                // Broadcast the user message to all connected clients
                int64_t now = std::time(nullptr);
                feedServer_.BroadcastChat("user", message, now);

                if (feedServer_.HasHostClient())
                {
                    uint32_t reqId = feedServer_.RelayChatToHost(message, systemPrompt);
                    if (reqId == 0)
                    {
                        res.status = 503;
                        res.set_content(R"({"error":"host client relay failed"})", "application/json");
                        return;
                    }

                    // Create pending entry and wait for response (with timeout)
                    {
                        std::lock_guard<std::mutex> lock(relayMutex_);
                        pendingRelays_[reqId] = {};
                    }

                    std::unique_lock<std::mutex> lock(relayMutex_);
                    bool ok = relayCv_.wait_for(lock, std::chrono::seconds(120), [&]() {
                        auto it = pendingRelays_.find(reqId);
                        return it != pendingRelays_.end() && it->second.completed;
                    });

                    if (!ok)
                    {
                        pendingRelays_.erase(reqId);
                        res.status = 504;
                        res.set_content(R"({"error":"host client timeout"})", "application/json");
                        return;
                    }

                    // Extract before erasing — reference would dangle after erase
                    std::string relayContent = std::move(pendingRelays_[reqId].content);
                    bool relayOk = pendingRelays_[reqId].ok;
                    pendingRelays_.erase(reqId);

                    json j;
                    j["ok"]      = relayOk;
                    j["content"] = relayContent;
                    j["relay"]   = true;
                    res.set_content(j.dump(), "application/json");

                    // Broadcast assistant response to all clients
                    if (relayOk)
                        feedServer_.BroadcastChat("assistant", relayContent, std::time(nullptr));
                }
                else if (chat_)
                {
                    // Local fallback (monolith server or server with Claude configured)
                    std::vector<ChatMessage> history;
                    if (body.contains("history") && body["history"].is_array())
                    {
                        for (auto& h : body["history"])
                        {
                            ChatMessage msg;
                            msg.role    = h.value("role", "user");
                            msg.content = h.value("content", "");
                            history.push_back(msg);
                        }
                    }

                    ChatResponse response;
                    if (systemPrompt.empty())
                        response = chat_->SendMessage(message, history);
                    else
                        response = chat_->SendMessageWithSystem(systemPrompt, message, history);

                    json j;
                    j["ok"]        = response.ok;
                    j["content"]   = response.content;
                    j["error"]     = response.error;
                    j["timestamp"] = response.timestamp;
                    res.set_content(j.dump(), "application/json");

                    // Broadcast assistant response to all clients
                    if (response.ok)
                        feedServer_.BroadcastChat("assistant", response.content, response.timestamp);
                }
                else
                {
                    res.status = 503;
                    res.set_content(R"({"error":"no chat backend: no host client connected and no local Claude configured"})", "application/json");
                }
            }
            catch (const std::exception& e)
            {
                res.status = 400;
                json j;
                j["error"] = std::string("Invalid request: ") + e.what();
                res.set_content(j.dump(), "application/json");
            }
        });
    }

} // namespace eighty
