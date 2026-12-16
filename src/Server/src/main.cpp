#include <Server/AppServer.hpp>
#include <Server/HttpApiServer.hpp>
#include <AI/AIChat.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/sinks/basic_file_sink.h>

#include <csignal>
#include <cstdlib>
#include <string>
#include <memory>
#include <vector>

static eighty::AppServer* g_server = nullptr;

void SignalHandler(int sig)
{
    spdlog::info("[Server] Received signal {}, shutting down...", sig);
    if (g_server)
        g_server->Stop();
}

void SetupLogger(const std::string& logFile)
{
    auto console = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    auto file    = std::make_shared<spdlog::sinks::basic_file_sink_mt>(logFile, false);

    console->set_level(spdlog::level::info);
    file->set_level(spdlog::level::info);

    std::vector<spdlog::sink_ptr> sinks{console, file};
    auto logger = std::make_shared<spdlog::logger>("eighty", sinks.begin(), sinks.end());
    logger->set_level(spdlog::level::info);
    logger->flush_on(spdlog::level::info);

    spdlog::set_default_logger(logger);
}

bool prepareEnv(int argc,
                char **argv,
                eighty::AppServer::Config &serverConfig,
                eighty::HttpApiServer::Config &apiConfig,
                eighty::AIChat::Config &chatConfig)
{
    // Pre-scan for --log before setting up logger
    std::string logFile = "data/eighty-server.log";
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--log" && i + 1 < argc)
            logFile = argv[++i];

    SetupLogger(logFile);
    spdlog::info("=== Eighty Application Server ===");

    // Read the API key from the environment
    if (const char* envClaude = std::getenv("CLAUDE_API_KEY")) chatConfig.apiKey = envClaude;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];

        if (arg == "--interval" && i + 1 < argc)
            serverConfig.pollIntervalSec = std::atoi(argv[++i]);
        else if (arg == "--claude-key" && i + 1 < argc)
            chatConfig.apiKey = argv[++i];
        else if (arg == "--db" && i + 1 < argc)
            serverConfig.dbName = argv[++i];
        else if (arg == "--log" && i + 1 < argc)
            ++i; // Already handled
        else if (arg == "--port" && i + 1 < argc)
            apiConfig.port = std::atoi(argv[++i]);
        else if (arg == "--feed-port" && i + 1 < argc)
            apiConfig.feed.port = static_cast<uint16_t>(std::atoi(argv[++i]));
        else if (arg == "--host" && i + 1 < argc)
            apiConfig.host = argv[++i];
        else if (arg == "--help" || arg == "-h")
        {
            spdlog::info("Usage: eighty-server [options]");
            spdlog::info("  --interval <sec>     Poll interval (default: 30)");
            spdlog::info("  --port <port>        HTTP API port (default: 8099)");
            spdlog::info("  --feed-port <port>   ENet feed port (default: 8100)");
            spdlog::info("  --host <host>        HTTP API bind address (default: 0.0.0.0)");
            spdlog::info("  --claude-key <key>   Claude API key (or set CLAUDE_API_KEY env)");
            spdlog::info("  --db <name>          Database filename (default: app.db)");
            spdlog::info("  --log <path>         Log file path (default: data/eighty-server.log)");
            return true;
        }
    }
    return false;
}

int main(int argc, char* argv[])
{
    eighty::AppServer::Config serverConfig;
    eighty::HttpApiServer::Config apiConfig;
    eighty::AIChat::Config chatConfig;

    if (prepareEnv(argc, argv, serverConfig, apiConfig, chatConfig)) return 1;

    // Register signal handlers
    std::signal(SIGINT, SignalHandler);
    std::signal(SIGTERM, SignalHandler);

    // Create server
    eighty::AppServer server(serverConfig);
    g_server = &server;

    // Honor API credentials supplied to the server, independently of desktop CLI settings.
    chatConfig.useCLI = chatConfig.apiKey.empty();
    eighty::AIChat chat(server.GetHttp(), chatConfig);

    // Start HTTP API server (includes ENet feed server)
    eighty::HttpApiServer http(&chat, apiConfig);
    http.Start();

    // Poll ENet during idle periods
    server.SetIdleCallback([&http]() {
        http.GetFeedServer().Poll();
    });

    // Run main loop (blocks until Ctrl+C or Stop())
    spdlog::info("[Server] Starting with {}s poll / API on port {} / ENet feed on port {}...",
                 serverConfig.pollIntervalSec, apiConfig.port, apiConfig.feed.port);
    server.Run();

    http.Stop();
    g_server = nullptr; //TODO: Not quite sure about and g instance and static pointer...
    spdlog::info("[Server] Clean exit");
    return 0;
}
